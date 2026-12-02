#include "position_keeper.hpp"
#include <algorithm>

namespace mt{
    void PositionKeeper::on_fill(InstrumentId instrument, Side side, Price price, Qty qty, MicroDollars fee){
        if (instrument >= kMaxInstruments || qty.hundredths <= 0) return;
        Position& p = positions_[instrument];
        p.fees += fee;
        p.volume += qty.hundredths;

        const MicroDollars price_ticks = price.ticks;
        int64_t left = qty.hundredths;

        if(side == Side::Sell){
            if(p.qty>0){
                const int64_t holding = p.qty;
                const int64_t closing = std::min(left, holding);
                const MicroDollars paid_before = p.open_cost * closing / holding;
                const MicroDollars got_now = price_ticks * closing;
                p.realized += got_now - paid_before;
                p.qty -= closing;
                p.open_cost -= paid_before;
                left -= closing;
            }
            p.qty -= left;
            p.open_cost -= price_ticks * left;
        }

        else {
            if(p.qty<0){
                const int64_t owing = -p.qty;
                const int64_t closing = std::min(left, owing);
                const MicroDollars got_before = -p.open_cost * closing / owing;
                const MicroDollars paid_now = price_ticks * closing;
                p.realized += (got_before - paid_now);
                p.qty += closing;
                p.open_cost += got_before;
                left -= closing;
            }
            p.qty += left;
            p.open_cost += price_ticks * left;
        }

        
    }

    MicroDollars Position::unrealized() const{
        if(!has_mark || qty ==0) return 0;
        const MicroDollars mark_ticks = mark.ticks;
        return mark_ticks * qty - open_cost;  // worth now - what it cost
    }

    void PositionKeeper::on_mark(InstrumentId instrument, Price mid){
        if(instrument >= kMaxInstruments) return;
        positions_[instrument].mark = mid;
        positions_[instrument].has_mark = true;
    }

    int64_t PositionKeeper::total_volume() const {
        int64_t total = 0;
        for (const Position& p : positions_) total += p.volume;
        return total;
    }

    uint64_t PositionKeeper::state_hash() const {
        uint64_t hash = 14695981039346656037ULL;
        auto mix = [&hash](uint64_t value) { hash ^= value; hash *= 1099511628211ULL; };
        for (const Position& p : positions_) {
            mix(static_cast<uint64_t>(p.qty));
            mix(static_cast<uint64_t>(p.open_cost));
            mix(static_cast<uint64_t>(p.realized));
            mix(static_cast<uint64_t>(p.fees));
        }
        return hash;
    }




}