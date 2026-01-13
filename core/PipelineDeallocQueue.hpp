#pragma once
#include "SPSCRingBuffer.hpp"
#include "ThreadLocalCache.hpp"
#include <algorithm>
#include <array>
#include <cstddef>

namespace Core {

// Queue for batching deallocations from downstream to upstream pipeline stages
template <typename T, std::size_t QueueCapacity = 1024>
class PipelineDeallocQueue {
private:
    SPSCRingBuffer<T*, QueueCapacity> queue_;

public:
    // Downstream stage: enqueue pointer for deallocation
    bool enqueue(T* ptr) {
        return queue_.try_push(ptr);
    }

    // Upstream stage: dequeue batch of pointers
    std::size_t try_dequeue_batch(T* batch[], std::size_t batch_size) {
        std::size_t count = 0;
        T* ptr = nullptr;
        
        while (count < batch_size) {
            if (queue_.try_pop(ptr)) {
                if (ptr) {
                    batch[count++] = ptr;
                }
            } else {
                break;
            }
        }
        
        return count;
    }

    void deallocate_batch(T* batch[], std::size_t count) {
        for (std::size_t i = 0; i < count; ++i) {
            ThreadLocalCache<T>::deallocate_cross_thread(batch[i]);
        }
    }

    void process_deallocations(std::size_t max_batch_size = 64) {
        std::vector<T*> batch;
        batch.reserve(max_batch_size);
        
        T* ptr = nullptr;
        std::size_t count = 0;
        while (count < max_batch_size) {
            if (queue_.try_pop(ptr)) {
                if (ptr) {
                    batch.push_back(ptr);
                    ++count;
                }
            } else {
                break;
            }
        }
        
        if (count > 0) {
            deallocate_batch(batch.data(), count);
        }
    }

    bool is_empty() const {
        return queue_.is_empty();
    }

    std::size_t size() const {
        return queue_.size();
    }
};

} // namespace Core
