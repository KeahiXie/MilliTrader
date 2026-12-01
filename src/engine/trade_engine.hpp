#pragma once

#include<algorithm>
#include<cstdint>

#include "core/events.hpp"
#include "oms/order_manager.hpp"   
#include "oms/position_keeper.hpp"      

namespace mt{

class TradeEngine{
public:
    explicit TradeEngine(int64_t request_timeout_ns = 5'000'000'000, MicroDollars max_loss=5'000'000)
    : oms_(request_timeout_ns), max_loss_(max_loss)
    {}

    const Order& create_order(InstrumentId instrument, Side side, Price price, Qty qty){
        return oms_.create(next_order_id_++, instrument, side, price, qty, now_ns_);
    }

    void on_gateway_event(const GatewayEvent& event){
        // 1. move the engine's clock up to this message's time
        advance_clock(event.receive_ns);

        // 2. the OMS udpates the order and hands back a receipt
        const OrderUpdate update = oms_.on_gateway_event(event, now_ns_);

        // 3. a new fill: book it in the position keeper
        if(!update.known) return;
        if(update.fill_qty.hundredths >0){
            const Order* order = oms_.find(event.order_id);
            positions_.on_fill(order->instrument, order->side,
                               update.fill_price, update.fill_qty,
                                update.fee);
            fills_++;

            // 4. here we only check after the new fill
            if(!kill_switch_ && positions_.total_net_pnl() < -max_loss_) {
                kill_switch_  = true;
            }
        }


        
    }

    int64_t now_ns() const {return now_ns_; }
    int64_t fills() const {return fills_;}
    const OrderManager& orders() const{return oms_;}
    const PositionKeeper& positions() const{return positions_;}
    bool kill_switch() const {return kill_switch_;}

private:
    int64_t now_ns_ = 0;
    int64_t fills_ = 0;
    OrderManager oms_;
    PositionKeeper positions_;
    OrderId next_order_id_ = 1;
    MicroDollars max_loss_;
    bool kill_switch_ = false;
    
    // The engine's clock: moves up to the message's time
    void advance_clock(int64_t event_ns){
        now_ns_ = std::max(event_ns, now_ns_);
    }
};

} //mt
