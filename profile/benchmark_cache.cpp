#include "core/Init.hpp"
#include "core/ThreadLocalCache.hpp"
#include "utils/ThreadPinning.hpp"
#include <chrono>
#include <cstdint>
#include <iostream>
#include <new>
#include <string>

struct Order {
    std::uint64_t order_id;
    double price;
    int quantity;
};

struct QuoteUpdate {
    std::uint64_t quote_id;
    double bid;
    double ask;
    int bid_qty;
    int ask_qty;
    char venue[24];
};

using Clock = std::chrono::steady_clock;

template <typename T>
T* allocate_object() {
    void* storage = Core::ThreadLocalCache::allocate(sizeof(T));
    if (!storage) {
        return nullptr;
    }

    return new (storage) T{};
}

template <typename T>
void deallocate_object(T* ptr) {
    if (!ptr) {
        return;
    }

    ptr->~T();
    Core::ThreadLocalCache::deallocate(ptr, sizeof(T));
}

struct BenchStats {
    std::string name;
    double ns_per_op;
    std::size_t iterations;
    Core::ThreadLocalCache::Metrics metrics;
    std::string cache_state;
};

BenchStats run_hit_benchmark(std::size_t iterations) {
    Core::ThreadLocalCache::flush_size_class(sizeof(Order));
    Order* warm = allocate_object<Order>();
    if (warm) {
        deallocate_object(warm);
    }
    Core::ThreadLocalCache::reset_metrics();

    auto start = Clock::now();
    for (std::size_t i = 0; i < iterations; ++i) {
        Order* order = allocate_object<Order>();
        deallocate_object(order);
    }
    auto end = Clock::now();

    return BenchStats{
        "cache-hit",
        std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count() /
            static_cast<double>(iterations),
        iterations,
        Core::ThreadLocalCache::get_metrics(),
        "order=" + std::to_string(Core::ThreadLocalCache::cache_size(sizeof(Order)))
    };
}

BenchStats run_miss_benchmark(std::size_t iterations) {
    Core::ThreadLocalCache::flush_size_class(sizeof(Order));
    Core::ThreadLocalCache::reset_metrics();

    auto start = Clock::now();
    for (std::size_t i = 0; i < iterations; ++i) {
        Core::ThreadLocalCache::flush_size_class(sizeof(Order));
        Order* order = allocate_object<Order>();
        deallocate_object(order);
    }
    auto end = Clock::now();

    return BenchStats{
        "cache-miss",
        std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count() /
            static_cast<double>(iterations),
        iterations,
        Core::ThreadLocalCache::get_metrics(),
        "order=" + std::to_string(Core::ThreadLocalCache::cache_size(sizeof(Order)))
    };
}

BenchStats run_mixed_benchmark(std::size_t iterations, std::size_t flush_every) {
    Core::ThreadLocalCache::flush_size_class(sizeof(Order));
    Order* warm = allocate_object<Order>();
    if (warm) {
        deallocate_object(warm);
    }
    Core::ThreadLocalCache::reset_metrics();

    auto start = Clock::now();
    for (std::size_t i = 0; i < iterations; ++i) {
        if (flush_every && (i % flush_every == 0)) {
            Core::ThreadLocalCache::flush_size_class(sizeof(Order));
        }

        Order* order = allocate_object<Order>();
        deallocate_object(order);
    }
    auto end = Clock::now();

    return BenchStats{
        "mixed",
        std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count() /
            static_cast<double>(iterations),
        iterations,
        Core::ThreadLocalCache::get_metrics(),
        "order=" + std::to_string(Core::ThreadLocalCache::cache_size(sizeof(Order)))
    };
}

BenchStats run_mixed_size_benchmark(std::size_t iterations, std::size_t flush_every) {
    Core::ThreadLocalCache::flush_all();
    Order* warm_order = allocate_object<Order>();
    QuoteUpdate* warm_quote = allocate_object<QuoteUpdate>();
    deallocate_object(warm_quote);
    deallocate_object(warm_order);
    Core::ThreadLocalCache::reset_metrics();

    auto start = Clock::now();
    for (std::size_t i = 0; i < iterations; ++i) {
        if (flush_every && (i % flush_every == 0)) {
            Core::ThreadLocalCache::flush_all();
        }

        if ((i & 1U) == 0U) {
            Order* order = allocate_object<Order>();
            deallocate_object(order);
        } else {
            QuoteUpdate* quote = allocate_object<QuoteUpdate>();
            deallocate_object(quote);
        }
    }
    auto end = Clock::now();

    return BenchStats{
        "mixed-size",
        std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count() /
            static_cast<double>(iterations),
        iterations,
        Core::ThreadLocalCache::get_metrics(),
        "order=" + std::to_string(Core::ThreadLocalCache::cache_size(sizeof(Order))) +
            " quote=" + std::to_string(Core::ThreadLocalCache::cache_size(sizeof(QuoteUpdate)))
    };
}

void print_stats(const BenchStats& stats) {
    std::cout << "=== " << stats.name << " ===" << '\n';
    std::cout << "iterations: " << stats.iterations << '\n';
    std::cout << "ns/op:      " << stats.ns_per_op << '\n';
    std::cout << "alloc_hits: " << stats.metrics.alloc_hits << '\n';
    std::cout << "alloc_miss: " << stats.metrics.alloc_misses << '\n';
    std::cout << "deallocs:   " << stats.metrics.deallocations << '\n';
    std::cout << "returned:   " << stats.metrics.returned_to_global << '\n';
    std::cout << "flushes:    " << stats.metrics.cache_flushes << '\n';
    std::cout << "cache_size: " << stats.cache_state << "\n\n";
}

int main() {
    if (!Core::Init::init("config.ini")) {
        std::cerr << "Failed to load config.ini" << std::endl;
        return 1;
    }

    Utils::ThreadPinning::pin_to_cpu(0);

    constexpr std::size_t iters = 2000000;

    const auto hit = run_hit_benchmark(iters);
    const auto miss = run_miss_benchmark(iters / 16);
    const auto mixed = run_mixed_benchmark(iters, 1024);
    const auto mixed_size = run_mixed_size_benchmark(iters, 1024);

    print_stats(hit);
    print_stats(miss);
    print_stats(mixed);
    print_stats(mixed_size);

    return 0;
}
