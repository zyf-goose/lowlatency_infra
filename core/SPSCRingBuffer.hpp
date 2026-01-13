#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

namespace Core {

constexpr std::size_t cacheline_size = 64;  // x86_64 cache line size

struct alignas(cacheline_size) cacheline_pad {
    char pad[cacheline_size];
};

// Single-Producer Single-Consumer lock-free ring buffer
// Uses sequence-numbered slots for synchronization
template <typename T, std::size_t Capacity>
class SPSCRingBuffer {
    static_assert(Capacity && ((Capacity & (Capacity - 1)) == 0),
                  "Capacity must be a power of two");
    
    static_assert(std::is_nothrow_move_constructible_v<T> ||
                  std::is_nothrow_copy_constructible_v<T>,
                  "T must be nothrow move/copy constructible for safety");

    static constexpr std::size_t mask = Capacity - 1;

    struct Slot {
        std::atomic<std::size_t> seq;  // Sequence number for synchronization
        alignas(T) std::byte storage[sizeof(T)];

        T* ptr() noexcept { return std::launder(reinterpret_cast<T*>(storage)); }
    };

public:
    SPSCRingBuffer() noexcept : head_(0), tail_(0) {
        for (std::size_t i = 0; i < Capacity; ++i) {
            slots_[i].seq.store(i, std::memory_order_relaxed);
        }
    }

    ~SPSCRingBuffer() {
        if constexpr (!std::is_trivially_destructible_v<T>) {
            std::size_t tail = tail_.load(std::memory_order_relaxed);
            const std::size_t head = head_.load(std::memory_order_relaxed);
            while (tail != head) {
                slots_[tail & mask].ptr()->~T();
                ++tail;
            }
        }
    }

    SPSCRingBuffer(const SPSCRingBuffer&) = delete;
    SPSCRingBuffer& operator=(const SPSCRingBuffer&) = delete;

    template <typename... Args>
    bool try_emplace(Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args...>) {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        Slot& slot = slots_[head & mask];

        // If seq != head, slot is still being consumed (full)
        if (slot.seq.load(std::memory_order_acquire) != head) {
            return false;
        }

        new (slot.ptr()) T(std::forward<Args>(args)...);
        slot.seq.store(head + 1, std::memory_order_release);  // Signal ready
        head_.store(head + 1, std::memory_order_relaxed);
        return true;
    }

    bool try_push(T&& value) noexcept(std::is_nothrow_move_constructible_v<T>) {
        return try_emplace(std::move(value));
    }

    bool try_push(const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
        return try_emplace(value);
    }

    bool try_pop(T& out) noexcept {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        Slot& slot = slots_[tail & mask];

        // If seq != tail + 1, producer hasn't committed yet (empty)
        if (slot.seq.load(std::memory_order_acquire) != tail + 1) {
            return false;
        }

        out = std::move(*slot.ptr());
        if constexpr (!std::is_trivially_destructible_v<T>) {
            slot.ptr()->~T();
        }

        // Signal slot free for next lap around the ring
        slot.seq.store(tail + Capacity, std::memory_order_release);
        tail_.store(tail + 1, std::memory_order_relaxed);
        return true;
    }

    // Batch API: reserve slots to reduce atomic contention
    std::size_t reserve(std::size_t request_count, std::size_t& start_idx) noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        
        // Use cached tail to minimize atomic loads
        if (head + request_count > cached_tail_ + Capacity) {
            cached_tail_ = tail_.load(std::memory_order_acquire);
            if (head + request_count > cached_tail_ + Capacity) {
                request_count = (cached_tail_ + Capacity) - head;
            }
        }
        
        start_idx = head;
        return request_count;
    }

    void publish(std::size_t start_idx, std::size_t count) noexcept {
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t pos = start_idx + i;
            slots_[pos & mask].seq.store(pos + 1, std::memory_order_release);
        }
        head_.store(start_idx + count, std::memory_order_relaxed);
    }

    T* get_slot(std::size_t idx) noexcept {
        return slots_[idx & mask].ptr();
    }

    std::size_t size() const noexcept {
        return head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire);
    }

    bool is_empty() const noexcept {
        return head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire);
    }

    std::size_t capacity() const noexcept { return Capacity; }

private:
    // Producer-owned cache line
    alignas(cacheline_size) std::atomic<std::size_t> head_;
    std::size_t cached_tail_{0};  // Shadow tail to reduce atomic loads
    cacheline_pad pad1_;
    
    // Consumer-owned cache line
    alignas(cacheline_size) std::atomic<std::size_t> tail_;
    std::size_t cached_head_{0};
    cacheline_pad pad2_;

    Slot slots_[Capacity];
};

} // namespace Core