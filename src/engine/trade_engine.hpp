#pragma once

#include<algorithm>
#include<cstdint>
#include<vector>
#include "core/events.hpp"
#include "oms/order_manager.hpp"   
#include "oms/position_keeper.hpp"    
#include "md/market_order_book.hpp"  
#include "oms/risk_manager.hpp"
#include "engine/strategy.hpp"

namespace mt{

class OrderSink{
public:
    virtual ~OrderSink() = default;
    virtual void send_order(const OrderRequest& request) = 0;
    virtual void on_risk_reject(const OrderRequest& request, RiskCheckResult reason) = 0;
};

class TradeEngine: public StrategyActions{ 
public:
    explicit TradeEngine(OrderSink& sink, int64_t request_timeout_ns = 5'000'000'000, MicroDollars max_loss=5'000'000)
    : sink_(sink), oms_(request_timeout_ns), max_loss_(max_loss), books_(kMaxInstruments)
    {
        late_ids_.reserve(1024);
    }

    const Order& create_order(InstrumentId instrument, Side side, Price price, Qty qty){
        return oms_.create(next_order_id_++, instrument, side, price, qty, now_ns_);
    }

    void on_feed_event(const FeedEvent& event){
        if(event.instrument >= kMaxInstruments) return;
        advance_clock(event.receive_ns);
        BookState& state = books_[event.instrument];

        switch(event.type){
            case FeedEventType::BookClear:
                state.book.clear();
                state.valid = false;
                return; // whole function is done
            case FeedEventType::BookLevel:
                state.book.set_level(event.side, event.price, event.qty);
                return;
            case FeedEventType::BookSnapshotDone:
                state.valid = true;
                break; // the book can be trusted, calculate the mark and the loss
            case FeedEventType::BookDelta:
                if(!state.book.apply_delta(event.side, event.price, event.qty)){
                    state.valid = false;
                }
                break; // the book can be trusted, calculate the mark and the loss
            // the feed thread tell you there was some sequence number skipped
            case FeedEventType::BookStale:
                state.valid = false;
                break;

            default:
                return;
        }

        update_mark(event.instrument, state);
        run_strategy(event.instrument);


        
    }

    void on_gateway_event(const GatewayEvent& event){
        // 1. move the engine's clock up to this message's time
        advance_clock(event.receive_ns);

        // 2. the OMS udpates the order and hands back a receipt
        const OrderUpdate update = oms_.on_gateway_event(event, now_ns_);

        // 3. a new fill: book it in the position keeper
        if(!update.known) return;
        const Order* order = oms_.find(event.order_id);
        if(update.fill_qty.hundredths >0){
            positions_.on_fill(order->instrument, order->side,
                               update.fill_price, update.fill_qty,
                                update.fee);
            fills_++;

            // 4. here we only check after the new fill
            check_loss_limit();
        }

        run_strategy(order->instrument);


        
    }

    OrderId place(InstrumentId instrument, Side side, Price price, Qty qty) override{

        if(instrument >= kMaxInstruments) return 0;

        int side_index = (side == Side::Buy ? 0 : 1);
        int64_t& last_reject = last_reject_ns_[instrument][side_index];
        int64_t waited_time = now_ns_-last_reject;
        if(last_reject != 0 && waited_time < kRejectBackoffNs){
            placements_suppressed_++;
            return 0;
        }

        OrderRequest request;
        request.type = OrderRequestType::New;
        request.instrument = instrument;
        request.side = side;
        request.price = price;
        request.qty = qty;
        request.post_only = true;

        const RiskCheckResult result = risk_.check_new_order(request, make_risk_context(instrument));
        if(result != RiskCheckResult::Allowed){
            sink_.on_risk_reject(request, result);
            last_reject = now_ns_;
            return 0;
        }

        request.order_id = next_order_id_++;
        oms_.create(request.order_id, instrument, side, price, qty, now_ns_);
        sink_.send_order(request);

        if(side == Side::Buy)
            books_[instrument].bid_quote = request.order_id;
        else
            books_[instrument].ask_quote = request.order_id;

        return request.order_id;

    }

    void cancel(OrderId id) override{
        const Order* order = oms_.find(id);
        if(order == nullptr) return;

        if(now_ns_ - cancel_second_start_ns_ >= kOneSecondNs){
            cancel_second_start_ns_ = now_ns_;
            cancels_this_second_ = 0;
        }

        if(cancels_this_second_ >= kMaxCancelsPerSecond){
            cancels_suppressed_++;
            return;
        }

        if(!oms_.request_cancel(id, now_ns_)) return;
        cancels_this_second_++;

        OrderRequest request;
        request.type = OrderRequestType::Cancel;
        request.order_id = id;
        request.instrument = order->instrument;
        request.side = order->side;
        request.price = order->price;
        request.qty = order->qty;
        sink_.send_order(request);

    }

    void on_control_event(const ControlEvent& event){
        advance_clock(event.now_ns);
        switch(event.type){
            case ControlEventType::Timer:
                handle_timer();
                return;
            case ControlEventType::KillSwitchOn:
                turn_kill_switch_on();
                return;
            case ControlEventType::KillSwitchOff:
                kill_switch_ = false;
                return;
            case ControlEventType::SetMaxOrderQty:{
                RiskLimits limits = risk_.limits();
                limits.max_order_qty = Qty{event.value};
                risk_.set_limits(limits);
                return;
            }
            case ControlEventType::SetMaxPosition:{
                RiskLimits limits = risk_.limits();
                limits.max_position = Qty{event.value};
                risk_.set_limits(limits);
                return;
            }
            case ControlEventType::Shutdown:
                shutdown_requested_ = true;
                turn_kill_switch_on();
                return;
        }
    }

    uint64_t state_hash() const{
        uint64_t hash = 14695981039346656037ULL;   // FNV-1a starting number (the original lost the last digit)
        auto mix = [&hash](uint64_t value){
            hash ^= value;
            hash *= 1099511628211ULL;               // FNV prime
        };
        for(InstrumentId id = 0; id < kMaxInstruments; ++id){
            const BookState& state = books_[id];
            mix(state.valid ? state.book.state_hash() : 0);   // an untrusted book counts as 0
            mix(state.bid_quote);
            mix(state.ask_quote);
        }
        mix(oms_.state_hash());
        mix(positions_.state_hash());
        mix(next_order_id_);
        mix(kill_switch_ ? 1 : 0);
        mix(static_cast<uint64_t>(risk_.total_rejects()));
        mix(static_cast<uint64_t>(cancels_suppressed_));
        mix(static_cast<uint64_t>(placements_suppressed_));
        return hash;
    }
    
    int64_t now_ns() const {return now_ns_; }
    int64_t fills() const {return fills_;}
    const OrderManager& orders() const{return oms_;}
    const PositionKeeper& positions() const{return positions_;}
    bool kill_switch() const {return kill_switch_;}
    const MarketOrderBook& book(InstrumentId id) const{return books_[id].book;}
    bool book_valid(InstrumentId id) const{return books_[id].valid;}
    int placements_suppressed() const{return placements_suppressed_;}
    int64_t cancels_suppressed() const {return cancels_suppressed_;}
    bool shutdown_requested() const {return shutdown_requested_;}

    void set_strategy_on() {strategy_on_ = true;}

private:

    static constexpr int64_t kRejectBackoffNs = 250'000'000;   // 250 ms
    static constexpr int64_t kOneSecondNs = 1'000'000'000;
    static constexpr int kMaxCancelsPerSecond = 20;

    struct BookState{
        MarketOrderBook book;
        bool valid = false;
        OrderId bid_quote =0;
        OrderId ask_quote =0;
    };
    OrderSink& sink_;
    int64_t now_ns_ = 0;
    int64_t fills_ = 0;
    OrderManager oms_;
    PositionKeeper positions_;
    RiskManager risk_{RiskLimits{}};// from risk_manager.hpp
    OrderId next_order_id_ = 1;
    MicroDollars max_loss_;
    std::vector<BookState> books_;
    std::vector<PriceRange> tick_grid_ = one_cent_grid(); // from types.hpp
    bool kill_switch_ = false;
    int64_t last_reject_ns_[kMaxInstruments][2] = {};
    int64_t placements_suppressed_ = 0;
    int64_t cancel_second_start_ns_ = 0;
    int cancels_this_second_ = 0;
    int64_t cancels_suppressed_ = 0;
    std::vector<OrderId> late_ids_;
    bool shutdown_requested_ = false;
    JoinBestStrategy strategy_{StrategyConfig{}};
    bool strategy_on_ = false;
    

    
    // The engine's clock: moves up to the message's time
    void advance_clock(int64_t event_ns){
        now_ns_ = std::max(event_ns, now_ns_);
    }

    void check_loss_limit(){
        if(!kill_switch_ && positions_.total_net_pnl() < -max_loss_) {
            turn_kill_switch_on();
        }   
    }


    void cancel_all_open_orders(){
        for(const Order& order: oms_.all_orders()){
            if(order.state == OrderState::New || order.state == OrderState::PendingNew
                || order.state == OrderState::PartiallyFilled){
                    cancel(order.id);
                }
        }
    }
    void turn_kill_switch_on(){
        kill_switch_ = true;
        cancel_all_open_orders();
    }

    void handle_timer(){
        late_ids_.clear();
        oms_.on_timer(now_ns_, &late_ids_);
        for(OrderId id: late_ids_){
            const Order* order = oms_.find(id);
            OrderRequest request;
            request.type = OrderRequestType::Reconcile;
            request.order_id = id;
            request.instrument = order->instrument;
            request.side = order->side;
            sink_.send_order(request);
        }

        if(kill_switch_) cancel_all_open_orders();
    }

    void update_mark(InstrumentId instrument, const BookState& state){
        if(!state.valid) return;
        const auto bid = state.book.best_bid();
        const auto ask = state.book.best_ask();
        if(!bid || !ask) return; 
        const Price mid{(bid->price.ticks + ask->price.ticks)/2};

        const Position& position = positions_.position(instrument);
        if(position.has_mark && position.mark == mid) return;
        positions_.on_mark(instrument, mid);
        check_loss_limit();
    }

    QuoteState quote_state(OrderId& slot){
        QuoteState quote;
        if(slot == 0) return quote; // no quote on
        const Order* order = oms_.find(slot);
        if(order == nullptr || is_final(order->state)){
            slot = 0;
            return quote;
        }
        quote.order_id = slot;
        quote.price = order->price;
        quote.cancelable = (order->state == OrderState::New || order->state == OrderState::PartiallyFilled);
        return quote;
    }

    void run_strategy(InstrumentId instrument){
        if(!strategy_on_) return;
        BookState& state = books_[instrument];
        const QuoteState bid = quote_state(state.bid_quote);
        const QuoteState ask = quote_state(state.ask_quote);
        const bool tradable = state.valid && !kill_switch_;
        if(!tradable && bid.order_id == 0 && ask.order_id == 0) return;
        strategy_.on_book(instrument, state.book, tradable, positions_.position(instrument).qty, bid, ask, *this);
    }
    RiskContext make_risk_context(InstrumentId instrument) const{
        const BookState& state = books_[instrument];
        RiskContext context;
        context.kill_switch = kill_switch_;
        context.market_open = state.valid; // no trading hour yet
        context.book_fresh = state.valid;
        context.tick_ranges = tick_grid_.data();
        context.tick_range_count = tick_grid_.size();

        const auto bid = state.book.best_bid();
        const auto ask = state.book.best_ask();
        if (bid){
            context.has_bid = true;
            context.best_bid = bid->price;
        }
        if(ask){
            context.has_ask = true;
            context.best_ask = ask->price;
        }

        context.position = positions_.position(instrument).qty;
        context.open_buy_qty = oms_.open_qty(instrument, Side::Buy);
        context.open_sell_qty = oms_.open_qty(instrument, Side::Sell);
        context.open_orders = oms_.open_order_count();
        context.net_pnl = positions_.total_net_pnl();
        context.traded_volume = positions_.total_volume();
        context.now_ns = now_ns_;
        return context;
    }
};

} //mt
