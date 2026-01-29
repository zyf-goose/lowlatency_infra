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
    struct alignas(64) Metrics {
        size_t alloc_hits{0};      // Fast path: served from thread cache
        size_t alloc_misses{0};    // Slow path: pulled from global slab allocator
        size_t deallocations{0};   // Returned to thread cache
        size_t returned_to_global{0}; // Batches sent back to global pool
        size_t cache_flushes{0};   // Explicit flushes by benchmarks/tools
    };

private:
    static thread_local Metrics t_metrics;

public:
    static T* allocate() {
        if (__builtin_expect(!t_cache.head, 0)) {
            ++t_metrics.alloc_misses;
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
        ++t_metrics.alloc_hits;
        return reinterpret_cast<T*>(b);
    }

    static void deallocate(T* ptr) {
        if (!ptr) return;

        Node* b = reinterpret_cast<Node*>(ptr);
        b->next = t_cache.head;
        t_cache.head = b;
        ++t_cache.count;
        ++t_metrics.deallocations;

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
            ++t_metrics.returned_to_global;
            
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

    // Returns current thread's metrics snapshot
    static Metrics get_metrics() {
        return t_metrics;
    }

    // Resets counters for the calling thread (does not touch cache contents)
    static void reset_metrics() {
        t_metrics = Metrics{};
    }

    // Returns the current number of cached nodes for this thread
    static size_t cache_size() {
        return t_cache.count;
    }

    // Flushes the thread-local cache back to the global pool (used by benchmarks/tests)
    static void flush_cache() {
        if (!t_cache.head) {
            return;
        }

        Node* batch = t_cache.head;
        t_cache.head = nullptr;
        t_cache.count = 0;
        ++t_metrics.cache_flushes;
        GlobalSlabAllocator::instance().return_batch(t_cache.node_id, batch);
    }
};

template <typename T>
thread_local typename ThreadLocalCache<T>::InternalCache ThreadLocalCache<T>::t_cache;

template <typename T>
thread_local typename ThreadLocalCache<T>::Metrics ThreadLocalCache<T>::t_metrics;
}
