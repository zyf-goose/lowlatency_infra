// Example usage of the low-latency infrastructure
// This demonstrates how to initialize and use the memory pool and thread utilities

#include "core/Init.hpp"
#include "core/ThreadLocalCache.hpp"
#include "core/PipelineDeallocQueue.hpp"
#include "utils/ThreadPinning.hpp"
#include <thread>
#include <vector>
#include <iostream>

// Example struct to allocate
struct Order {
    uint64_t order_id;
    double price;
    int quantity;
};

void worker_thread(int cpu_id, int thread_id) {
    if (!Utils::ThreadPinning::pin_to_cpu(cpu_id)) {
        std::cerr << "Failed to pin thread " << thread_id << " to CPU " << cpu_id << std::endl;
    }
    
    std::vector<Order*> orders;
    for (int i = 0; i < 100; ++i) {
        Order* order = Core::ThreadLocalCache<Order>::allocate();
        if (order) {
            order->order_id = i;
            order->price = 100.0 + i;
            order->quantity = 10;
            orders.push_back(order);
        }
    }
    
    for (Order* order : orders) {
        Core::ThreadLocalCache<Order>::deallocate(order);
    }
}

// Example pipeline stage setup
void pipeline_example() {
    // Create deallocation queue (downstream -> upstream)
    Core::PipelineDeallocQueue<Order> dealloc_queue;
    
    // Downstream stage: enqueue for deallocation
    Order* order = Core::ThreadLocalCache<Order>::allocate();
    // ... use order ...
    dealloc_queue.enqueue(order);  // Queue for upstream to deallocate
    
    // Upstream stage: process deallocations in batches
    dealloc_queue.process_deallocations(64);  // Process up to 64 at a time
}

int main() {
    // 1. Initialize the infrastructure (loads config.ini)
    if (!Core::Init::init("config.ini")) {
        std::cerr << "Failed to initialize infrastructure" << std::endl;
        return 1;
    }
    
    // 2. Pin main thread to CPU 0
    Utils::ThreadPinning::pin_to_cpu(0);
    
    // 3. Create worker threads
    std::vector<std::thread> threads;
    int num_threads = 4;
    
    for (int i = 0; i < num_threads; ++i) {
        threads.emplace_back(worker_thread, i + 1, i);
    }
    
    // 4. Wait for threads to complete
    for (auto& t : threads) {
        t.join();
    }
    
    std::cout << "Example completed successfully" << std::endl;
    return 0;
}
