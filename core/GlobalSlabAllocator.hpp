#pragma once
#include "NumaAllocator.hpp"
#include "Config.hpp"
#include <vector>
#include <mutex>
#include <unordered_map>
#include <cstddef>

namespace Core {
// Node structure with embedded NUMA node ID for cross-thread deallocation
struct Node { 
    Node* next;
    int node_id;  // NUMA node this node belongs to
    
    Node() : next(nullptr), node_id(-1) {}
};

class GlobalSlabAllocator {
private:
    struct SlabHeader {
        void* raw_ptr;      // Original allocated memory
        size_t size;
        int node_id;
        SlabHeader* next;   // Linked list of all slabs for cleanup
    };

    struct alignas(64) NodePool {
        std::mutex mtx;
        Node* freeList{nullptr};
        SlabHeader* slabs{nullptr};  // Track all allocated slabs
    };

    std::vector<NodePool*> pools;
    size_t slab_size_;
    size_t batch_size_;

    GlobalSlabAllocator() {
        Config& config = Config::instance();
        slab_size_ = config.get_size("slab_size", 2097152);
        batch_size_ = config.get_size("batch_size", 64);
        
        if (slab_size_ < 65536) {
            slab_size_ = 2097152;
        }
        int num_nodes = (numa_available() < 0) ? 1 : numa_max_node() + 1;
        pools.reserve(num_nodes);
        for (int i = 0; i < num_nodes; ++i) {
            pools.push_back(new NodePool());
        }
    }

    ~GlobalSlabAllocator() {
        for (auto* pool : pools) {
            if (!pool) continue;
            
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
        pools.clear();
    }

    // Allocates a new slab and splits it into linked blocks
    bool allocate_slab(NodePool& pool, int node_id, size_t objSize) {
        char* raw = static_cast<char*>(NumaAllocator::alloc_huge_pages(slab_size_, node_id));
        if (!raw) {
            return false;
        }

        SlabHeader* header = new SlabHeader{raw, slab_size_, node_id, pool.slabs};
        pool.slabs = header;

        size_t num_blocks = slab_size_ / objSize;
        for (size_t i = 0; i < num_blocks; ++i) {
            Node* b = reinterpret_cast<Node*>(raw + (i * objSize));
            b->next = pool.freeList;
            b->node_id = node_id;  // Tag each node with its NUMA node
            pool.freeList = b;
        }

        return true;
    }

public:
    static GlobalSlabAllocator& instance() {
        static GlobalSlabAllocator inst;
        return inst;
    }

    // Returns a batch of nodes (up to batch_size_), not the entire free list
    Node* get_batch(int node_id, size_t objSize) {
        if (objSize == 0 || objSize > slab_size_) {
            return nullptr;
        }

        if (node_id < 0 || node_id >= static_cast<int>(pools.size())) {
            node_id = 0;
        }
        
        auto& pool = *pools[node_id];
        std::lock_guard<std::mutex> lock(pool.mtx);

        if (!pool.freeList) {
            if (!allocate_slab(pool, node_id, objSize)) {
                return nullptr;
            }
        }

        Node* batch = pool.freeList;
        Node* current = batch;
        size_t count = 1;
        
        while (count < batch_size_ && current->next) {
            current = current->next;
            ++count;
        }
        
        pool.freeList = current->next;
        current->next = nullptr;
        
        return batch;
    }

    // Cross-thread deallocation: groups nodes by NUMA node and routes to correct pools
    void return_batch(Node* batch) {
        if (!batch) return;

        std::unordered_map<int, std::pair<Node*, Node*>> node_groups;  // node_id -> {head, tail}
        
        Node* current = batch;
        while (current) {
            Node* next = current->next;
            int node_id = current->node_id;
            
            if (node_id < 0 || node_id >= static_cast<int>(pools.size())) {
                node_id = 0;
                current->node_id = node_id;
            }
            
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
        
        for (auto& [node_id, group] : node_groups) {
            if (node_id >= 0 && node_id < static_cast<int>(pools.size()) && group.first) {
                auto& pool = *pools[node_id];
                std::lock_guard<std::mutex> lock(pool.mtx);
                
                if (group.second) {
                    group.second->next = pool.freeList;
                    pool.freeList = group.first;
                }
            }
        }
    }
    
    void return_batch(int node_id, Node* batch) {
        if (!batch) return;

        if (node_id < 0 || node_id >= static_cast<int>(pools.size())) {
            node_id = 0;
        }

        auto& pool = *pools[node_id];
        std::lock_guard<std::mutex> lock(pool.mtx);

        Node* current = batch;
        while (current->next) {
            current = current->next;
        }
        current->next = pool.freeList;
        pool.freeList = batch;
    }
};
}
