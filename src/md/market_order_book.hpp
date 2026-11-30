#pragma once
#include <array>
#include<cstdint>
#include<optional>
#include"core/types.hpp"

namespace mt{

struct BookTop{
    Price price;
    Qty qty;
};

class MarketOrderBook{
public:
    // one-line reads are written here so they can be inlined;
    // everything that changes the book or loops is in market_order_book.cpp
    static constexpr int kPriceLevels = kTicksPerDollar + 1;

    void clear();

    bool set_level(Side side, Price price, Qty qty);

    // Kalshi delta: "the size at price changed by delta" (delta can be negative)
    // false if the new size would be negative: we missed a message, the book is out of sync
    bool apply_delta(Side side, Price price, Qty delta);

    int level_count(Side side) const{
        return side == Side::Buy ? bids_.level_count : asks_.level_count;
    }

    // a bid at or above the best ask can't rest on a real exchange
    // missed a message
    bool is_crossed() const{
        if(bids_.best < 0 || asks_.best <0) return false;
        return bids_.best >= asks_.best; //locked or crossed
    }

    Qty qty_at(Side side, Price price) const{
        if(!in_range(price)) return Qty{};
        const BookSide& book_side = (side == Side::Buy ? bids_ : asks_);
        return Qty{book_side.qty[price.ticks]};
    }
    
    std::optional<BookTop> best_bid() const{
        if(bids_.best<0) return std::nullopt;
        return BookTop{Price{bids_.best}, Qty{bids_.qty[bids_.best]}};
    }

    std::optional<BookTop> best_ask() const{
        if(asks_.best<0) return std::nullopt;
        return BookTop{Price{asks_.best}, Qty{asks_.qty[asks_.best]}};
    }

    uint64_t state_hash() const;

private:
    struct BookSide{
        std::array<int64_t, kPriceLevels> qty{};

        // bit = 1  <=>  qty at that price > 0
        // read a word as a number: high price on the left (bit 63), low price on the right (bit 0)
        std::array<uint64_t, (kPriceLevels+63)/64> bitmap{}; 
        int level_count = 0;
        int best = -1;
    };

    BookSide bids_;
    BookSide asks_;

    static bool in_range(Price price){
        return price.ticks >= 0 && price.ticks < kPriceLevels;
    }

    void write_level(Side side, int p, int64_t q);

    int next_bid_below(int p) const;

    int next_ask_above(int p) const;

};

} //ns