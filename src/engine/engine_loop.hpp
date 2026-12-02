#pragma once 
// the purpose of engine loop is taking the event from different queue to the engine

#include "core/events.hpp"
#include "core/spsc_queue.hpp"
#include "engine/trade_engine.hpp"
#include <chrono>
#include <thread>

#include "core/clock.hpp"



namespace mt{

class Journal{
public:
    virtual ~Journal() = default;
    virtual void record(const FeedEvent& event) =0;
    virtual void record(const GatewayEvent& event) = 0;
    virtual void record(const ControlEvent& event) = 0;
    virtual void record_order(const OrderRequest& request, int64_t now_ns) = 0;
    virtual void record_reject(const OrderRequest& request, RiskCheckResult reason, int64_t now_ns) =0;
};

class EngineLoop: public OrderSink{
public:
    struct Queues{
        SpscQueue<FeedEvent>* feed = nullptr;
        SpscQueue<GatewayEvent>* gateway_events = nullptr;
        SpscQueue<ControlEvent>* control = nullptr;
        SpscQueue<OrderRequest>* orders_out = nullptr;
    };

    explicit EngineLoop(Queues queues, bool spin=true, Journal* journal=nullptr) 
    : queues_(queues), engine_(*this), spin_(spin) , journal_(journal)
    {}
    
    void run(){
        ControlEvent control_event;
        GatewayEvent gateway_event;
        FeedEvent   feed_event;
        // priority: control signal > exchange replies -> market data update
        // control and replies: drained until empty; market data: at most kFeedPerPass per pass
        while(true){
            bool update = false;
            // try_pop transfer one event to the address then return true
            while (queues_.control->try_pop(control_event)){
                update = true;
                if(journal_) journal_->record(control_event);
                engine_.on_control_event(control_event);              
            }
            while (queues_.gateway_events->try_pop(gateway_event)){
                update = true;
                if(journal_) journal_->record(gateway_event);
                engine_.on_gateway_event(gateway_event);
            }

            int feed_handled = 0;
            while (feed_handled < kFeedPerPass && queues_.feed->try_pop(feed_event)){
                update = true;
                if(journal_) journal_->record(feed_event);
                engine_.on_feed_event(feed_event);
                feed_handled++;
            }
            if (engine_.shutdown_requested() && engine_.orders().open_order_count() == 0) 
                break;

            if(!update){
                if(spin_){
                    cpu_relax();
                }
                else{
                    std::this_thread::sleep_for(std::chrono::microseconds(50));
                }
            }
        }
    }

    void send_order(const OrderRequest& request) override{
        if(journal_) journal_->record_order(request, engine_.now_ns());
        while(!queues_.orders_out->try_push(request)){
            cpu_relax();
        }
    }

    void on_risk_reject(const OrderRequest& request, RiskCheckResult reason) override{
        if(journal_) journal_->record_reject(request, reason, engine_.now_ns());
    }

    TradeEngine& engine() {
        return engine_;
    }

private:
    static constexpr int kFeedPerPass = 256;
    Queues queues_;
    TradeEngine engine_;
    bool spin_;
    Journal* journal_;
};


} //mt

