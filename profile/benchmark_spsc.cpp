#include "core/SPSCRingBuffer.hpp"
#include "utils/ThreadPinning.hpp"
#include <chrono>
#include <iostream>
#include <thread>
#include <atomic>

using Clock = std::chrono::steady_clock;

struct Payload {
    uint64_t seq;
};

struct Result {
    const char* name;
    double ns_per_op;
    double mops;
    size_t iterations;
};

Result benchmark_spsc(size_t iterations) {
    Core::SPSCRingBuffer<Payload, 1024> ring;
    std::atomic<bool> start{false};
    std::atomic<bool> done{false};

    auto producer = [&]() {
        Utils::ThreadPinning::pin_to_cpu(0);
        while (!start.load(std::memory_order_acquire)) {
        }
        for (size_t i = 0; i < iterations; ++i) {
            Payload p{static_cast<uint64_t>(i)};
            while (!ring.try_push(p)) {
            }
        }
        done.store(true, std::memory_order_release);
    };

    auto consumer = [&]() {
        Utils::ThreadPinning::pin_to_cpu(1);
        Payload p;
        while (!start.load(std::memory_order_acquire)) {
        }

        size_t received = 0;
        while (received < iterations) {
            if (ring.try_pop(p)) {
                ++received;
            }
        }
    };

    std::thread prod(producer);
    std::thread cons(consumer);

    auto t0 = Clock::now();
    start.store(true, std::memory_order_release);

    cons.join();
    prod.join();
    auto t1 = Clock::now();

    double total_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
    Result r;
    r.name = "spsc";
    r.iterations = iterations;
    r.ns_per_op = total_ns / static_cast<double>(iterations);
    r.mops = iterations / (total_ns / 1e9) / 1e6; // million ops/sec
    return r;
}

void print_result(const Result& r) {
    std::cout << "=== " << r.name << " ===\n";
    std::cout << "iterations: " << r.iterations << "\n";
    std::cout << "ns/op:      " << r.ns_per_op << "\n";
    std::cout << "Mops:       " << r.mops << "\n\n";
}

int main() {
    constexpr size_t iterations = 5'000'000;
    auto res = benchmark_spsc(iterations);
    print_result(res);
    return 0;
}
