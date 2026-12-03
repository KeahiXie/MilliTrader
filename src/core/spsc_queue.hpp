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
        const std::size_t w = next_write_index.load(std::memory_order_relaxed);   // my own counter: only I write it
        const std::size_t r = next_read_index.load(std::memory_order_acquire);    // hear "slot free"
        if (w - r == n) {
            return false;
        }
        else {
            shelf[w % n] = plate;
            next_write_index.store(w + 1, std::memory_order_release);
            return true;
        }
    }
    bool try_push(T&& plate) {
        const std::size_t w = next_write_index.load(std::memory_order_relaxed);   // my own counter: only I write it
        const std::size_t r = next_read_index.load(std::memory_order_acquire);    // hear "slot free"
        if (w - r == n) {
            return false;
        }
        else {
            shelf[w % n] = std::move(plate);
            next_write_index.store(w + 1, std::memory_order_release);
            return true;
        }
    }

    // consumer thread only
    bool try_pop(T& plate) {
        const std::size_t r = next_read_index.load(std::memory_order_relaxed);    // my own counter: only I write it
        const std::size_t w = next_write_index.load(std::memory_order_acquire);   // hear "plate ready"
        if (w - r == 0) {
            return false; //empty
        }
        else {
            plate = std::move(shelf[r % n]);
            next_read_index.store(r + 1, std::memory_order_release); // one slot is free
            return true;
        }
    }

    std::size_t capacity() const { return n; }

    // roughly how many plates are on the shelf (the other thread may be mid-push or mid-pop). stats only.
    std::size_t size_approx() const {
        const std::size_t r = next_read_index.load(std::memory_order_acquire);    // read the read side first: the write side is never behind it,
        const std::size_t w = next_write_index.load(std::memory_order_acquire);   // so w - r can't wrap around
        return w - r;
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
    // both only count up; % n turns them into a slot number
    std::atomic<std::size_t> next_read_index = 0;    // consumer owns: next slot to read
    std::atomic<std::size_t> next_write_index = 0;   // producer owns: next slot to write
};

}  // namespace mt