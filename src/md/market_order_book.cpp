// MarketOrderBook: everything that changes the book or loops.
// The one-line reads (best_bid, best_ask, qty_at, level_count, is_crossed) stay in the header so they can be inlined.
#include "market_order_book.hpp"
#include <bit>

namespace mt{

void MarketOrderBook::clear(){
    bids_ = BookSide{};
    asks_ = BookSide{};
}

bool MarketOrderBook::set_level(Side side, Price price, Qty qty){
    if(!in_range(price) || qty.hundredths < 0) return false;
    write_level(side, price.ticks, qty.hundredths);
    return true;
}

bool MarketOrderBook::apply_delta(Side side, Price price, Qty delta){
    if(!in_range(price)) return false;
    const BookSide& book_side = (side == Side::Buy ? bids_ : asks_);
    const int64_t new_qty = book_side.qty[price.ticks] + delta.hundredths;
    if (new_qty < 0) return false;
    write_level(side, price.ticks, new_qty);
    return true;
}

void MarketOrderBook::write_level(Side side, int p, int64_t q){
    BookSide& book_side = (side == Side::Buy ? bids_ : asks_);
    const bool had_size_before = book_side.qty[p] > 0;
    const bool has_size_now = q >0;
    book_side.qty[p] = q;

    const int word = p / 64;
    const int bit = p % 64;
    // case 1: new level 0 -> X
    if (!had_size_before && has_size_now) {

        // turn this price's bit on
        // uint64_t{1} = 000...001
        // uint64_t{1} << bit = 000...100   (e.g. bit = 2)
        // OR: turn that one bit on, leave the rest
        book_side.bitmap[word] |= (uint64_t{1} << bit); 
        book_side.level_count += 1;

        if(book_side.best < 0){ // side was empty: this is the best
            book_side.best = p;
        }
        else if (side == Side::Buy && p > book_side.best){ // a higher bid
            book_side.best = p;
        }
        else if (side == Side::Sell && p < book_side.best){ // a lower ask
            book_side.best = p;
        }

    }

    // case 2 : a level vanished X -> 0
    if (had_size_before && !has_size_now){
        book_side.bitmap[word] &= ~(uint64_t{1} << bit); // turn this price's bit off
        book_side.level_count -= 1;

        // if the current price is the best
        if (p == book_side.best){ 
            if(side == Side::Buy)
                book_side.best = next_bid_below(p);
            else
                book_side.best = next_ask_above(p);
        }
    }

    // case 3: existing level updating the quantity
    // (had_size_before && has_size_now)
    // do nothing


}

int MarketOrderBook::next_bid_below(int p) const{
    // read a word as a number: high price on the left (bit 63), low price on the right (bit 0)
    int word = p/64;
    const int bit = p % 64;
    const uint64_t below_p = (uint64_t{1} << bit) - 1;

    // 1. p's own word: keep only the prices below p
    uint64_t bits = bids_.bitmap[word] & below_p;

    //2. nothing there we need to go down one word
    while (bits == 0){
        word -= 1;
        if(word < 0) return -1;
        bits = bids_.bitmap[word];
    }

    // 3. the highest 1 in this word is the next best bid
    int how_many_zeros_til_first_1 = std::countl_zero(bits);
    int first_1_pos = 63 - how_many_zeros_til_first_1;
    return word * 64 + first_1_pos;

}

int MarketOrderBook::next_ask_above(int p) const{
    // read a word as a number: high price on the left (bit 63), low price on the right (bit 0)
    int word = p/64;
    const int bit = p % 64;
    const uint64_t below_p = (uint64_t{1} << bit) - 1;

    //the word holds $1.00
    const int last_word = (kPriceLevels-1) / 64;

    // 1. p's own word: keep p and the prices above p
    // (p's bit was just cleared in write_level, so this finds the asks above p)
    uint64_t bits = asks_.bitmap[word] & ~below_p;

    //2. nothing there: go up one word (the box to the right)
    while (bits == 0){
        word += 1;
        if(word > last_word) return -1;
        bits = asks_.bitmap[word];
    }

    // 3. the lowest 1 in this word is the next best ask
    return word * 64 + std::countr_zero(bits);
}

uint64_t MarketOrderBook::state_hash() const{
    uint64_t hash = 14695981039346656037ULL;
    auto mix = [&hash](uint64_t value){
        hash ^= value;
        hash *= 1099511628211ULL; 
    };
    const int num_words = (kPriceLevels + 63) / 64;

    for (int side = 0; side < 2; side++){
        const BookSide& book_side = (side == 0? bids_ : asks_);
        for(int word = 0; word < num_words; word++){
            uint64_t bits = book_side.bitmap[word];
            while(bits != 0){
                const int p = word * 64 + std::countr_zero(bits);
                mix(static_cast<uint64_t>(side));
                mix(static_cast<uint64_t>(p));
                mix(static_cast<uint64_t>(book_side.qty[p]));
                bits &= bits - 1; // turn off the lowest bit 1
            } 

        }
    }
    return hash;

}

} //ns
