#pragma once
#include "Config.hpp"
#include "GlobalSlabAllocator.hpp"
#include <array>
#include <cstddef>
#include <numa.h>
#include <sched.h>

namespace Core {

class ThreadLocalCache {
private:
    struct InternalCache {
        std::array<Node*, GlobalSlabAllocator::kMaxSizeClasses> heads{};
        std::array<std::size_t, GlobalSlabAllocator::kMaxSizeClasses> counts{};
        int node_id{-1};

        InternalCache() {
            if (numa_available() < 0) {
                node_id = 0;
                return;
            }

            const int cpu = sched_getcpu();
            if (cpu < 0) {
                node_id = 0;
                return;
            }

            node_id = numa_node_of_cpu(cpu);
            if (node_id < 0) {
                node_id = 0;
            }
        }
    };

    static thread_local InternalCache t_cache;

    static std::size_t get_max_cache_size() {
        Config& config = Config::instance();
        return config.get_size("max_cache_size", 128);
    }

    static bool classify_size(std::size_t size, std::size_t& class_id) {
        if (size == 0) {
            return false;
        }

        GlobalSlabAllocator& allocator = GlobalSlabAllocator::instance();
        if (!allocator.supports_request_size(size)) {
            return false;
        }

        class_id = GlobalSlabAllocator::class_id_for_size(size);
        return true;
    }

public:
    struct alignas(64) Metrics {
        std::size_t alloc_hits{0};
        std::size_t alloc_misses{0};
        std::size_t deallocations{0};
        std::size_t returned_to_global{0};
        std::size_t cache_flushes{0};
    };

private:
    static thread_local Metrics t_metrics;

public:
    static void* allocate(std::size_t size) {
        std::size_t class_id = 0;
        if (!classify_size(size, class_id)) {
            return nullptr;
        }
        const std::size_t slot_size = GlobalSlabAllocator::class_size_for_request(size);

        Node*& head = t_cache.heads[class_id];
        std::size_t& count = t_cache.counts[class_id];

        if (__builtin_expect(!head, 0)) {
            ++t_metrics.alloc_misses;
            Node* batch = GlobalSlabAllocator::instance().get_batch(t_cache.node_id, class_id, slot_size);
            if (!batch) {
                return nullptr;
            }

            head = batch;
            count = 0;
            for (Node* current = batch; current; current = current->next) {
                ++count;
            }
        }

        Node* block = head;
        head = block->next;
        --count;
        ++t_metrics.alloc_hits;
        return block;
    }

    static void deallocate(void* ptr, std::size_t size) {
        if (!ptr) {
            return;
        }

        std::size_t class_id = 0;
        if (!classify_size(size, class_id)) {
            return;
        }

        Node* block = reinterpret_cast<Node*>(ptr);
        Node*& head = t_cache.heads[class_id];
        std::size_t& count = t_cache.counts[class_id];

        block->next = head;
        block->node_id = t_cache.node_id;
        head = block;
        ++count;
        ++t_metrics.deallocations;

        const std::size_t max_cache = get_max_cache_size();
        if (count <= max_cache) {
            return;
        }

        const std::size_t to_return = count / 2;
        Node* batch = head;
        Node* current = batch;
        for (std::size_t i = 1; i < to_return && current->next; ++i) {
            current = current->next;
        }

        head = current->next;
        current->next = nullptr;
        count -= to_return;
        ++t_metrics.returned_to_global;
        GlobalSlabAllocator::instance().return_batch(t_cache.node_id, class_id, batch);
    }

    static void deallocate_cross_thread(void* ptr, std::size_t size) {
        if (!ptr) {
            return;
        }

        std::size_t class_id = 0;
        if (!classify_size(size, class_id)) {
            return;
        }

        Node* block = reinterpret_cast<Node*>(ptr);
        block->next = nullptr;
        GlobalSlabAllocator::instance().return_batch(class_id, block);
    }

    static Metrics get_metrics() {
        return t_metrics;
    }

    static void reset_metrics() {
        t_metrics = Metrics{};
    }

    static std::size_t cache_size(std::size_t size) {
        std::size_t class_id = 0;
        if (!classify_size(size, class_id)) {
            return 0;
        }

        return t_cache.counts[class_id];
    }

    static void flush_size_class(std::size_t size) {
        std::size_t class_id = 0;
        if (!classify_size(size, class_id)) {
            return;
        }

        Node*& head = t_cache.heads[class_id];
        std::size_t& count = t_cache.counts[class_id];
        if (!head) {
            return;
        }

        Node* batch = head;
        head = nullptr;
        count = 0;
        ++t_metrics.cache_flushes;
        GlobalSlabAllocator::instance().return_batch(t_cache.node_id, class_id, batch);
    }

    static void flush_all() {
        for (std::size_t class_id = 0; class_id < GlobalSlabAllocator::instance().num_classes(); ++class_id) {
            Node*& head = t_cache.heads[class_id];
            std::size_t& count = t_cache.counts[class_id];
            if (!head) {
                continue;
            }

            Node* batch = head;
            head = nullptr;
            count = 0;
            ++t_metrics.cache_flushes;
            GlobalSlabAllocator::instance().return_batch(t_cache.node_id, class_id, batch);
        }
    }
};

inline thread_local ThreadLocalCache::InternalCache ThreadLocalCache::t_cache;
inline thread_local ThreadLocalCache::Metrics ThreadLocalCache::t_metrics;

} // namespace Core
