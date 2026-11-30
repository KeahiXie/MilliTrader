#pragma once
#include<array>
#include<cstdint>
#include "core/types.hpp"

namespace mt{
    struct Position
    {
        int64_t qty = 0; // total quantity 
        MicroDollars open_cost = 0; // how much i have paid
        MicroDollars realized = 0; // profit so far
        MicroDollars fees = 0; // total fee
        int64_t volume = 0; // contracts traded in both directoin(buy and sell)
        Price mark{}; // last mid price, for unrealized PnL
        bool has_mark = false;

        MicroDollars unrealized() const;
        MicroDollars net_pnl() const{
            return realized + unrealized() - fees;
        }

    };

    class PositionKeeper{
    public: 
        void on_fill(InstrumentId instrument, Side side, Price price, Qty qty, MicroDollars fee);
        void on_mark(InstrumentId instrument, Price mid);  //the engine calls this when the mid changes
        const Position& position(InstrumentId instrument) const{
            return positions_[instrument];
        }
        MicroDollars total_net_pnl() const{
            MicroDollars total = 0;
            for(const Position& p: positions_){
                total += p.net_pnl();
            }
            return total;
        }
        int64_t total_volume() const;
        uint64_t state_hash() const;



    
    private:
        std::array<Position, kMaxInstruments> positions_{};
    };

    
    

}