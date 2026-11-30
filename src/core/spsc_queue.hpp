#pragma once
// spsc_queue.hpp: single-producer, single-consumer queue.
// Exactly one thread pushes and one thread pops, which is why it needs no locks.

#include <atomic>
#include <cstddef>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>

namespace mt {

template<typename T>
class SpscQueue {
public:

    explicit SpscQueue(std::size_t capacity)
    : n(check_capacity(capacity)), shelf(std::make_unique<T[]>(capacity))
    {
    }
    SpscQueue(const SpscQueue&) = delete;              // no making a new queue as a copy
    SpscQueue& operator=(const SpscQueue&) = delete;   // no "q2 = q" onto an existing queue

    // producer thread only
    bool try_push(const T& plate) {
        const std::size_t t = tail.load(std::memory_order_relaxed);   // my own counter: only I write it
        const std::size_t h = head.load(std::memory_order_acquire);   // hear "slot free"
        if (t - h == n) {
            return false;
        }
        else {
            shelf[t % n] = plate;
            tail.store(t + 1, std::memory_order_release);
            return true;
        }
    }
    bool try_push(T&& plate) {
        const std::size_t t = tail.load(std::memory_order_relaxed);   // my own counter: only I write it
        const std::size_t h = head.load(std::memory_order_acquire);   // hear "slot free"
        if (t - h == n) {
            return false;
        }
        else {
            shelf[t % n] = std::move(plate);
            tail.store(t + 1, std::memory_order_release);
            return true;
        }
    }

    // consumer thread only
    bool try_pop(T& plate) {
        const std::size_t h = head.load(std::memory_order_relaxed);   // my own counter: only I write it
        const std::size_t t = tail.load(std::memory_order_acquire);   // hear "plate ready"
        if (t - h == 0) {
            return false; //empty
        }
        else {
            plate = std::move(shelf[h % n]);
            head.store(h + 1, std::memory_order_release); // one slot is free
            return true;
        }
    }

    std::size_t capacity() const { return n; }

    // roughly how many plates are on the shelf (the other thread may be mid-push or mid-pop). stats only.
    std::size_t size_approx() const {
        const std::size_t h = head.load(std::memory_order_acquire);   // read head first: tail is never behind it,
        const std::size_t t = tail.load(std::memory_order_acquire);   // so t - h can't wrap around
        return t - h;
    }

private:
    // runs before shelf is allocated, because n is declared before shelf.
    // a negative int turns into a huge size_t, and make_unique would throw
    // bad_array_new_length on it before the constructor body ever ran.
    static std::size_t check_capacity(std::size_t capacity) {
        if (capacity == 0 || capacity > std::numeric_limits<std::size_t>::max() / sizeof(T)) {
            throw std::invalid_argument("capacity must be at least 1 (and not negative)");
        }
        return capacity;
    }

    const std::size_t n;
    std::unique_ptr<T[]> shelf;
    std::atomic<std::size_t> head = 0;       // next ticket to take
    std::atomic<std::size_t> tail = 0;       // next ticket to hand out
};

}  // namespace mt
