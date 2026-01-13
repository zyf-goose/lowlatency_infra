#pragma once
#include "GlobalSlabAllocator.hpp"
#include "Config.hpp"
#include <sched.h>
#include <numa.h>
#include <cstddef>

namespace Core {
template <typename T>
class ThreadLocalCache {
private:
    struct InternalCache {
        Node* head{nullptr};
        int node_id{-1};    // NUMA node this thread is on
        size_t count{0};    // Number of nodes in cache

        InternalCache() {
            if (numa_available() < 0) {
                node_id = 0;
            } else {
                int cpu = sched_getcpu();
                if (cpu >= 0) {
                    node_id = numa_node_of_cpu(cpu);
                    if (node_id < 0) {
                        node_id = 0;
                    }
                } else {
                    node_id = 0;
                }
            }
        }
    };

    static thread_local InternalCache t_cache;
    
    static size_t get_max_cache_size() {
        Config& config = Config::instance();
        return config.get_size("max_cache_size", 128);
    }

public:
    static T* allocate() {
        if (__builtin_expect(!t_cache.head, 0)) {
            Node* batch = GlobalSlabAllocator::instance().get_batch(t_cache.node_id, sizeof(T));
            if (!batch) {
                return nullptr;
            }
            t_cache.head = batch;
            
            Node* current = batch;
            t_cache.count = 0;
            while (current) {
                ++t_cache.count;
                current = current->next;
            }
        }

        if (!t_cache.head) {
            return nullptr;
        }

        Node* b = t_cache.head;
        t_cache.head = b->next;
        --t_cache.count;
        return reinterpret_cast<T*>(b);
    }

    static void deallocate(T* ptr) {
        if (!ptr) return;

        Node* b = reinterpret_cast<Node*>(ptr);
        b->next = t_cache.head;
        t_cache.head = b;
        ++t_cache.count;

        // Return half of cache to global pool if too large
        size_t max_cache = get_max_cache_size();
        if (t_cache.count > max_cache) {
            size_t to_return = t_cache.count / 2;
            Node* batch = t_cache.head;
            Node* current = batch;
            
            for (size_t i = 1; i < to_return && current->next; ++i) {
                current = current->next;
            }
            
            t_cache.head = current->next;
            current->next = nullptr;
            t_cache.count -= to_return;
            
            GlobalSlabAllocator::instance().return_batch(batch);
        }
    }

    // For cross-thread deallocation - routes to correct NUMA node automatically
    static void deallocate_cross_thread(T* ptr) {
        if (!ptr) return;

        Node* b = reinterpret_cast<Node*>(ptr);
        b->next = nullptr;
        GlobalSlabAllocator::instance().return_batch(b);
    }
};

template <typename T>
thread_local typename ThreadLocalCache<T>::InternalCache ThreadLocalCache<T>::t_cache;
}