#include "core/Init.hpp"
#include "core/ThreadLocalCache.hpp"
#include "utils/ThreadPinning.hpp"
#include <chrono>
#include <iostream>
#include <string>

struct Order {
    uint64_t order_id;
    double price;
    int quantity;
};

using Clock = std::chrono::steady_clock;

struct BenchStats {
    std::string name;
    double ns_per_op;
    size_t iterations;
    Core::ThreadLocalCache<Order>::Metrics metrics;
};

BenchStats run_hit_benchmark(size_t iterations) {
    Core::ThreadLocalCache<Order>::flush_cache();
    // Prime cache so all measured ops are hits
    Order* warm = Core::ThreadLocalCache<Order>::allocate();
    if (warm) {
        Core::ThreadLocalCache<Order>::deallocate(warm);
    }
    Core::ThreadLocalCache<Order>::reset_metrics();

    auto start = Clock::now();
    for (size_t i = 0; i < iterations; ++i) {
        Order* o = Core::ThreadLocalCache<Order>::allocate();
        Core::ThreadLocalCache<Order>::deallocate(o);
    }
    auto end = Clock::now();

    BenchStats stats;
    stats.name = "cache-hit";
    stats.iterations = iterations;
    stats.metrics = Core::ThreadLocalCache<Order>::get_metrics();
    stats.ns_per_op = std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count() /
                      static_cast<double>(iterations);
    return stats;
}

BenchStats run_miss_benchmark(size_t iterations) {
    Core::ThreadLocalCache<Order>::flush_cache();
    Core::ThreadLocalCache<Order>::reset_metrics();

    auto start = Clock::now();
    for (size_t i = 0; i < iterations; ++i) {
        // Force cache empty each iteration so allocate pulls from global
        Core::ThreadLocalCache<Order>::flush_cache();
        Order* o = Core::ThreadLocalCache<Order>::allocate();
        Core::ThreadLocalCache<Order>::deallocate(o);
    }
    auto end = Clock::now();

    BenchStats stats;
    stats.name = "cache-miss";
    stats.iterations = iterations;
    stats.metrics = Core::ThreadLocalCache<Order>::get_metrics();
    stats.ns_per_op = std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count() /
                      static_cast<double>(iterations);
    return stats;
}

BenchStats run_mixed_benchmark(size_t iterations, size_t flush_every) {
    Core::ThreadLocalCache<Order>::flush_cache();
    // Prime cache then measure mixed workload
    Order* warm = Core::ThreadLocalCache<Order>::allocate();
    if (warm) {
        Core::ThreadLocalCache<Order>::deallocate(warm);
    }
    Core::ThreadLocalCache<Order>::reset_metrics();

    auto start = Clock::now();
    for (size_t i = 0; i < iterations; ++i) {
        if (flush_every && (i % flush_every == 0)) {
            Core::ThreadLocalCache<Order>::flush_cache();
        }
        Order* o = Core::ThreadLocalCache<Order>::allocate();
        Core::ThreadLocalCache<Order>::deallocate(o);
    }
    auto end = Clock::now();

    BenchStats stats;
    stats.name = "mixed";
    stats.iterations = iterations;
    stats.metrics = Core::ThreadLocalCache<Order>::get_metrics();
    stats.ns_per_op = std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count() /
                      static_cast<double>(iterations);
    return stats;
}

void print_stats(const BenchStats& s) {
    std::cout << "=== " << s.name << " ===" << '\n';
    std::cout << "iterations: " << s.iterations << '\n';
    std::cout << "ns/op:      " << s.ns_per_op << '\n';
    std::cout << "alloc_hits: " << s.metrics.alloc_hits << '\n';
    std::cout << "alloc_miss: " << s.metrics.alloc_misses << '\n';
    std::cout << "deallocs:   " << s.metrics.deallocations << '\n';
    std::cout << "returned:   " << s.metrics.returned_to_global << '\n';
    std::cout << "flushes:    " << s.metrics.cache_flushes << '\n';
    std::cout << "cache_size: " << Core::ThreadLocalCache<Order>::cache_size() << "\n\n";
}

int main() {
    if (!Core::Init::init("config.ini")) {
        std::cerr << "Failed to load config.ini" << std::endl;
        return 1;
    }

    Utils::ThreadPinning::pin_to_cpu(0);

    constexpr size_t iters = 2000000;

    auto hit = run_hit_benchmark(iters);
    auto miss = run_miss_benchmark(iters / 16); // miss path is slower; fewer iterations
    auto mixed = run_mixed_benchmark(iters, 1024);

    print_stats(hit);
    print_stats(miss);
    print_stats(mixed);

    return 0;
}
