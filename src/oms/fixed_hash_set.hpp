#pragma once
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace mt{
// A set of fill ids that never asks for memory after it's built.
class FixedHashSet{
public:
    // grab all the lockers once, at startup
    explicit FixedHashSet(size_t capacity) 
    : slots_(capacity, kEmpty)
    {
        if(capacity < 2){
            throw std::invalid_argument("FixedHashSet needs at least 2 slots");
        }
    }

    size_t size() const{
        return size_;
    }

    bool insert(uint64_t value){
        if(value == kEmpty){
            value = kEmptyReplacement;
        }

        size_t index = mix(value) % slots_.size();

        while(slots_[index] != kEmpty){
        
                if(slots_[index] == value){
                    return false; //duplicate
                }
                index = (index + 1) % slots_.size();
            }
        
        // always keep one locker empty 
        // otherwise the while loop will stuck
        if(size_ + 1 == slots_.size()){
            throw std::length_error("FixedHashSet is full");
        }

        slots_[index] = value;
        size_++;
        return true;

    }

    bool contains(uint64_t value) const{
        if(value == kEmpty){
            value = kEmptyReplacement;
        }
        size_t index = mix(value) % slots_.size();
        while(slots_[index] != kEmpty){
            if(slots_[index] == value){
                return true;
            }
            index = (index + 1) % slots_.size();

        }
        return false;
    }

private:
    static constexpr uint64_t kEmpty = 0;  
    static constexpr uint64_t kEmptyReplacement = 0x9E3779B97F4A7C15ULL;
    // splitmix64: scrambles an id so 1, 2, 3... spread out across the lockers
    static uint64_t mix(uint64_t x){
        x ^= x >> 30;
        x *= 0xBF58476D1CE4E5B9ULL;
        x ^= x >> 27;
        x *= 0x94D049BB133111EBULL;
        return x ^ (x >> 31);
    }

    std::vector<uint64_t> slots_;   
    size_t size_ = 0;               
};

// FNV-1a over the bytes of a text id, one byte at a time (the way FNV is meant to be fed).
// The Kalshi gateway uses it to turn a trade id string into a 64-bit fill_id.
inline uint64_t hash_string(const char* data, size_t length){
    uint64_t hash = 14695981039346656037ULL;
    for(size_t i = 0; i < length; i++){
        hash ^= static_cast<unsigned char>(data[i]);
        hash *= 1099511628211ULL;
    }
    return hash;
}

}  // namespace mt
