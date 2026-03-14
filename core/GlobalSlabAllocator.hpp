#pragma once
#include "NumaAllocator.hpp"
#include "Config.hpp"
#include <cstddef>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Core {

namespace AllocatorSizeClass {

constexpr std::size_t normalize_min_class_size(std::size_t size) noexcept {
    return size < 16 ? 16 : size;
}

constexpr std::size_t floor_log2(std::size_t value) noexcept {
    std::size_t shift = 0;
    while (value > 1) {
        value >>= 1;
        ++shift;
    }
    return shift;
}

constexpr std::size_t round_down_pow2(std::size_t value) noexcept {
    return value == 0 ? 0 : (std::size_t{1} << floor_log2(value));
}

constexpr std::size_t round_up_pow2(std::size_t value) noexcept {
    if (value <= 1) {
        return 1;
    }

    --value;
    for (std::size_t shift = 1; shift < (sizeof(std::size_t) * 8); shift <<= 1) {
        value |= value >> shift;
    }
    return value + 1;
}

} // namespace AllocatorSizeClass

// Intrusive free-list node stored inside returned slot storage.
struct Node {
    Node* next;
    int node_id;

    Node() : next(nullptr), node_id(-1) {}
};

class GlobalSlabAllocator {
private:
    struct SlabHeader {
        void* raw_ptr;
        std::size_t size;
        int node_id;
        SlabHeader* next;
    };

    // Mutex acquire/release provides ordering for central freelist access.
    struct alignas(64) NodePool {
        std::mutex mtx;
        Node* free_list{nullptr};
        SlabHeader* slabs{nullptr};
    };

    std::vector<NodePool*> pools_;
    std::size_t slab_size_{0};
    std::size_t batch_size_{0};
    std::size_t num_nodes_{0};
    std::size_t num_classes_{0};
    std::size_t max_class_size_{0};

    GlobalSlabAllocator() {
        Config& config = Config::instance();
        slab_size_ = config.get_size("slab_size", 2097152);
        batch_size_ = config.get_size("batch_size", 64);

        if (slab_size_ < 65536) {
            slab_size_ = 2097152;
        }
        if (batch_size_ == 0) {
            batch_size_ = 64;
        }

        num_nodes_ = static_cast<std::size_t>((numa_available() < 0) ? 1 : (numa_max_node() + 1));
        max_class_size_ = AllocatorSizeClass::round_down_pow2(slab_size_);
        if (max_class_size_ < kMinClassSize) {
            max_class_size_ = kMinClassSize;
        }
        num_classes_ = class_id_for_size(max_class_size_) + 1;

        pools_.reserve(num_nodes_ * num_classes_);
        for (std::size_t i = 0; i < num_nodes_ * num_classes_; ++i) {
            pools_.push_back(new NodePool());
        }
    }

    ~GlobalSlabAllocator() {
        for (auto* pool : pools_) {
            if (!pool) {
                continue;
            }

            std::lock_guard<std::mutex> lock(pool->mtx);
            SlabHeader* slab = pool->slabs;
            while (slab) {
                SlabHeader* next = slab->next;
                NumaAllocator::free_mem(slab->raw_ptr, slab->size);
                delete slab;
                slab = next;
            }
            delete pool;
        }
        pools_.clear();
    }

    std::size_t pool_index(int node_id, std::size_t class_id) const noexcept {
        return static_cast<std::size_t>(node_id) * num_classes_ + class_id;
    }

    int normalize_node_id(int node_id) const noexcept {
        if (node_id < 0 || static_cast<std::size_t>(node_id) >= num_nodes_) {
            return 0;
        }
        return node_id;
    }

    bool is_valid_class(std::size_t class_id, std::size_t slot_size) const noexcept {
        return class_id < num_classes_ &&
               slot_size == class_size_from_id(class_id) &&
               slot_size <= max_class_size_;
    }

    NodePool& pool_for(int node_id, std::size_t class_id) {
        return *pools_[pool_index(normalize_node_id(node_id), class_id)];
    }

    bool allocate_slab(NodePool& pool, int node_id, std::size_t class_id, std::size_t slot_size) {
        if (!is_valid_class(class_id, slot_size)) {
            return false;
        }

        char* raw = static_cast<char*>(NumaAllocator::alloc_huge_pages(slab_size_, node_id));
        if (!raw) {
            return false;
        }

        SlabHeader* header = new SlabHeader{raw, slab_size_, node_id, pool.slabs};
        pool.slabs = header;

        const std::size_t num_blocks = slab_size_ / slot_size;
        for (std::size_t i = 0; i < num_blocks; ++i) {
            Node* block = reinterpret_cast<Node*>(raw + (i * slot_size));
            block->next = pool.free_list;
            block->node_id = node_id;
            pool.free_list = block;
        }

        return num_blocks != 0;
    }

public:
    static constexpr std::size_t round_up_pow2(std::size_t value) noexcept {
        return AllocatorSizeClass::round_up_pow2(value);
    }

    static constexpr std::size_t kMinClassSize =
        AllocatorSizeClass::normalize_min_class_size(AllocatorSizeClass::round_up_pow2(sizeof(Node)));
    static constexpr std::size_t kMinClassShift = AllocatorSizeClass::floor_log2(kMinClassSize);
    static constexpr std::size_t kMaxSizeClasses = (sizeof(std::size_t) * 8) - kMinClassShift;

    static constexpr std::size_t class_size_for_request(std::size_t requested_size) noexcept {
        const std::size_t normalized = requested_size < sizeof(Node) ? sizeof(Node) : requested_size;
        const std::size_t class_size = round_up_pow2(normalized);
        return class_size < kMinClassSize ? kMinClassSize : class_size;
    }

    static constexpr std::size_t class_id_for_size(std::size_t requested_size) noexcept {
        return AllocatorSizeClass::floor_log2(class_size_for_request(requested_size)) - kMinClassShift;
    }

    static constexpr std::size_t class_size_from_id(std::size_t class_id) noexcept {
        return kMinClassSize << class_id;
    }

    static GlobalSlabAllocator& instance() {
        static GlobalSlabAllocator inst;
        return inst;
    }

    std::size_t num_classes() const noexcept {
        return num_classes_;
    }

    bool supports_request_size(std::size_t requested_size) const noexcept {
        if (requested_size == 0) {
            return false;
        }

        const std::size_t slot_size = class_size_for_request(requested_size);
        const std::size_t class_id = class_id_for_size(requested_size);
        return is_valid_class(class_id, slot_size);
    }

    Node* get_batch(int node_id, std::size_t class_id, std::size_t slot_size) {
        if (!is_valid_class(class_id, slot_size)) {
            return nullptr;
        }

        node_id = normalize_node_id(node_id);
        auto& pool = pool_for(node_id, class_id);
        std::lock_guard<std::mutex> lock(pool.mtx);

        if (!pool.free_list && !allocate_slab(pool, node_id, class_id, slot_size)) {
            return nullptr;
        }

        Node* batch = pool.free_list;
        Node* current = batch;
        std::size_t count = 1;
        while (count < batch_size_ && current->next) {
            current = current->next;
            ++count;
        }

        pool.free_list = current->next;
        current->next = nullptr;
        return batch;
    }

    void return_batch(int node_id, std::size_t class_id, Node* batch) {
        if (!batch || class_id >= num_classes_) {
            return;
        }

        node_id = normalize_node_id(node_id);
        auto& pool = pool_for(node_id, class_id);
        std::lock_guard<std::mutex> lock(pool.mtx);

        Node* current = batch;
        while (current->next) {
            current = current->next;
        }
        current->next = pool.free_list;
        pool.free_list = batch;
    }

    void return_batch(std::size_t class_id, Node* batch) {
        if (!batch || class_id >= num_classes_) {
            return;
        }

        std::unordered_map<int, std::pair<Node*, Node*>> node_groups;
        Node* current = batch;
        while (current) {
            Node* next = current->next;
            int node_id = normalize_node_id(current->node_id);
            current->node_id = node_id;

            auto& group = node_groups[node_id];
            if (!group.first) {
                group.first = current;
                group.second = current;
                current->next = nullptr;
            } else {
                group.second->next = current;
                group.second = current;
                current->next = nullptr;
            }

            current = next;
        }

        for (auto& entry : node_groups) {
            auto& pool = pool_for(entry.first, class_id);
            std::lock_guard<std::mutex> lock(pool.mtx);
            entry.second.second->next = pool.free_list;
            pool.free_list = entry.second.first;
        }
    }
};

} // namespace Core
