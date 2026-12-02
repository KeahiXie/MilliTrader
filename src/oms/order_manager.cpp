#include "order_manager.hpp"

#include <algorithm>
#include<stdexcept>

namespace mt {

const char* to_string(OrderState state){
    switch(state){
        case OrderState::PendingNew:      return "PendingNew";
        case OrderState::New:             return "New";
        case OrderState::PartiallyFilled: return "PartiallyFilled";
        case OrderState::Filled:          return "Filled";
        case OrderState::PendingCancel:   return "PendingCancel";
        case OrderState::PendingReplace:  return "PendingReplace";
        case OrderState::Canceled:        return "Canceled";
        case OrderState::Rejected:        return "Rejected";
        case OrderState::Unknown:         return "Unknown";
    }
    return "?";
}

bool is_final(OrderState state){
    return state == OrderState::Filled
          || state == OrderState::Canceled
          || state == OrderState::Rejected;

}

OrderManager::OrderManager(int64_t timeout_ns, size_t expected_orders){
    timeout_ns_ = timeout_ns;
    orders_.reserve(expected_orders);
}

Qty OrderManager::open_qty(InstrumentId instrument, Side side) const{
    Qty total{};
    for(const Order& o: orders_){
        if(o.instrument == instrument && o.side == side && !is_final(o.state)){
            total += o.leaves();
        }
    }
    return total;
}

int OrderManager::open_order_count() const{
    int n = 0;
    for (const Order& o: orders_){
        if(!is_final(o.state)){
            n++;
        }
    }
    return n;
}

int OrderManager::unknown_count() const{
    int n = 0;
    for(const Order& o: orders_){
        if(o.state == OrderState::Unknown){
            n++;
        }
    }
    return n;
}

uint64_t OrderManager::state_hash() const{
    uint64_t hash = 14695981039346656037ULL;
    auto mix = [&hash](uint64_t value){
        hash ^= value;
        hash *= 1099511628211ULL;

    };

    for(const Order& o: orders_){
        mix(static_cast<uint64_t>(o.id));
        mix(static_cast<uint64_t>(o.state));
        mix(static_cast<uint64_t>(o.filled.hundredths));
        mix(static_cast<uint64_t>(o.price.ticks));
        mix(static_cast<uint64_t>(o.qty.hundredths));
    }
    return hash;
}

const Order& OrderManager::create(OrderId id, InstrumentId instrument, Side side, Price price, Qty qty, int64_t now_ns){
    if(id != orders_.size() + 1){
        throw std::logic_error("order ids must be sequential");
    }
    Order o;
    o.id = id;
    o.instrument = instrument;
    o.side = side;
    o.price = price;
    o.qty = qty;
    o.created_ns = now_ns;
    o.deadline_ns = now_ns + timeout_ns_; //wait for an answer until then
    orders_.push_back(o);
    
    return orders_.back();
}

const Order* OrderManager::find(OrderId id) const{
    if(id == 0 || id > orders_.size()){
        return nullptr;
    }
    return &orders_[id-1];
}

OrderUpdate OrderManager::on_gateway_event(const GatewayEvent& e, int64_t now_ns){
    OrderUpdate u;
    const Order* o = find(e.order_id);
    if(o == nullptr){
        ignored_++;
        return u;
    }
    u.known = true;
    u.old_state = o->state;
    Qty filled_before = o->filled;
    int64_t duplicates_before = duplicate_fills_;

    bool applied = false;
    switch(e.type){
        case GatewayEventType::Accepted:
            applied = on_new_accepted(e.order_id);
            break;
        case GatewayEventType::Rejected:
            // a refused replace can come back as a plain reject
            if(o->state == OrderState::PendingReplace){
                applied = on_replace_rejected(e.order_id);
            } else{
                applied = on_new_rejected(e.order_id);
            }
            break;
        case GatewayEventType::Fill:
            applied = on_fill(e.order_id, e.fill_id, e.qty, now_ns);
            break;
        case GatewayEventType::Canceled:
            applied = on_cancel_accepted(e.order_id);
            break;
        case GatewayEventType::CancelRejected:
            // FIX refuses a replace with a Cancel Reject too
            if(o->state == OrderState::PendingReplace){
                applied = on_replace_rejected(e.order_id);
            } else {
                applied = on_cancel_rejected(e.order_id, now_ns);
            }
            break;
        case GatewayEventType::Replaced:
            applied = on_replace_accepted(e.order_id, e.price, e.qty);
            break;
        case GatewayEventType::StatusReport:
            applied = on_status_report(e.order_id, e.status, e.cumulative_filled);
            break;

    }
     // write the receipt by comparing before and after
    u.fill_qty = o->filled - filled_before;
    // fill happened
    if(u.fill_qty.hundredths > 0){
        if(e.type == GatewayEventType::Fill){
            u.is_taker = e.is_taker;    // the engine needs these two for the fee
            u.fee = e.fee;
        }
        // new price
        if(e.price.ticks > 0){
            u.fill_price = e.price;
        } else {
            //same price
            u.fill_price = o->price;
        }
    }
    u.duplicate = duplicate_fills_> duplicates_before;
    u.ignored = !applied && !u.duplicate;
    u.new_state = o->state;
    return u;
}

bool OrderManager::request_cancel(OrderId id, int64_t now_ns){
    Order* o = find_mutable(id);
    if(o == nullptr){
        return false;
    }
    if (o->state != OrderState::New && o->state != OrderState::PartiallyFilled){
        return false;
    }
    // Only submit a new reject after one second
    if (o->last_cancel_reject_ns != 0 && now_ns - o->last_cancel_reject_ns < kCancelRetryBackoff){
        return false;
    }
    o->state = OrderState::PendingCancel;
    o->deadline_ns = now_ns + timeout_ns_;
    return true;
}

bool OrderManager::request_replace(OrderId id, Price new_price, Qty new_qty, int64_t now_ns){
    Order* o = find_mutable(id);
    if(o == nullptr){
        return false;
    }
    if(o->state != OrderState::New && o->state != OrderState::PartiallyFilled){
        return false;
    }
    o->state = OrderState::PendingReplace;
    o->replace_price = new_price;
    o->replace_qty = new_qty;
    o->deadline_ns = now_ns + timeout_ns_;
    return true;
}

void OrderManager::on_timer(int64_t now_ns, std::vector<OrderId>* became_unknown){
    for(Order& o: orders_){
        bool waiting = o.state == OrderState::PendingNew
                    || o.state == OrderState::PendingCancel
                    || o.state == OrderState::PendingReplace
                    || o.state == OrderState::Unknown;
        // skip if not waiting for anything
        if (!waiting){
            continue;
        }
        // skip if waiting but not late yet 
        if (now_ns < o.deadline_ns){
            continue;
        }

        if (o.state != OrderState::Unknown){
            o.state_before_unknown = o.state;
            o.state = OrderState::Unknown;
        }
        o.deadline_ns = now_ns + timeout_ns_;
        if(became_unknown != nullptr){
            became_unknown->push_back(o.id);
        }

    }
}

Order* OrderManager::find_mutable(OrderId id){
    if(id == 0 || id > orders_.size()){
        return nullptr;
    }
    return &orders_[id-1];
}

OrderState OrderManager::working_state(const Order* o) const{
    if(o->leaves().hundredths <= 0){
        return OrderState::Filled;
    }
    if (o->filled.hundredths == 0){
        return OrderState::New;
    }

    return OrderState::PartiallyFilled;
}

bool OrderManager::on_new_accepted(OrderId id){
    Order* o = find_mutable(id);
    if( o == nullptr){
        ignored_++;
        return false;
    }

    // only updates:
    // 1. PendingNew
    // 2. lost track while waiting for ack
    bool waiting_for_ack = o->state == OrderState::PendingNew
                        || (o->state == OrderState::Unknown && o->state_before_unknown == OrderState::PendingNew);
    if(!waiting_for_ack){
        ignored_++;
        return false;
    }

    o->state = OrderState::New;
    return true;
}

bool OrderManager::on_new_rejected(OrderId id){
    Order* o = find_mutable(id);
    if( o == nullptr){
        ignored_++;
        return false;
    }

    bool waiting_for_ack = o->state == OrderState::PendingNew
                        || (o->state == OrderState::Unknown && o->state_before_unknown == OrderState::PendingNew);
    if(!waiting_for_ack){
        ignored_++;
        return false;
    }
    o->state = OrderState::Rejected;
    return true;
}

bool OrderManager::on_cancel_accepted(OrderId id){
    Order* o = find_mutable(id);
    if( o == nullptr){
        ignored_++;
        return false;
    }
                
    if(is_final(o->state)){
        ignored_++;
        return false;
    }
    o->state = OrderState::Canceled;
    return true;
}

bool OrderManager::on_cancel_rejected(OrderId id, int64_t now_ns){
    Order* o = find_mutable(id);
    if( o == nullptr){
        ignored_++;
        return false;
    }
    if(o->state != OrderState::PendingCancel && o->state != OrderState::Unknown){
        ignored_++;
        return false;
    }
    if(o->state == OrderState::PendingCancel){
        o->last_cancel_reject_ns = now_ns;
    }
    o->state = working_state(o);
    return true;
}

bool OrderManager::on_replace_accepted(OrderId id, Price price, Qty qty){
    Order* o = find_mutable(id);
    if(o == nullptr || o->state != OrderState::PendingReplace){
        ignored_++;
        return false;
    }

    if(price.ticks > 0){
        o->price = price;
    }
    else {
        // when it's 0 means means it didn't say, use what we asked for
        o->price = o->replace_price;
    }

    if(qty.hundredths > 0){
        o->qty = qty;
    } else{
        o->qty = o->replace_qty;
    }

    o->state = working_state(o);
    return true;
}

bool OrderManager::on_replace_rejected(OrderId id){
    Order* o = find_mutable(id);
    if(o == nullptr){
        ignored_++;
        return false;
    }
    if(o->state != OrderState::PendingReplace && o->state != OrderState::Unknown){
        ignored_++;
        return false;
    }
    // price and qty were never touched, go back to what the fills say
    o->state = working_state(o);
    return true;
}

bool OrderManager::on_fill(OrderId id, uint64_t fill_id, Qty fill_qty, int64_t now_ns){
    Order* o = find_mutable(id);
    if( o == nullptr){
        ignored_++;
        return false;
    }
    
    //duplicate fills
    if(fill_id != 0){
        if(seen_fills_.contains(fill_id)){
            duplicate_fills_++;
            return false;
        }
        seen_fills_.insert(fill_id);
    }

    // never book more than what's left; a bigger fill is most likely one we counted twice
    Qty booked = std::min(fill_qty, o->leaves());
    if(booked.hundredths <= 0){
        ignored_++;
        return false;
    }
    o->filled += booked;

    //picking new state
    if(o->leaves().hundredths <= 0){
        o->state = OrderState::Filled;
        return true;
    }
    if(o->state == OrderState::PendingNew || o->state == OrderState::New){
        o->state = OrderState::PartiallyFilled;
    }
    // PendingCancel stays pendingCancal on a fill respone
    else if (o->state == OrderState::Unknown){
        //prove it's still alive
        if(o->state_before_unknown == OrderState::PendingCancel) {
            o->state = OrderState::PendingCancel;
        }

        else o->state = OrderState::PartiallyFilled;
        o->deadline_ns = now_ns + timeout_ns_;
    }
    // PartiallyFilled, PendingCancel, Canceled, Rejected: state stays as it is
    return true;

}

bool OrderManager::on_status_report(OrderId id, ExchangeOrderStatus status, Qty total_filled){
    Order* o = find_mutable(id);
    if (o==nullptr){
        ignored_++;
        return false;
    }

    if(o->state != OrderState::Unknown){
        ignored_++;                     // we already know: a late answer
        return false;
    }
    // The exchange's total is the ground truth
    if(total_filled > o->filled){
        Qty missed = std::min(total_filled - o->filled, o->leaves());
        o->filled += missed;
    }

    if (status == ExchangeOrderStatus::Resting){
        o->state = working_state(o);
    }

    else if (status == ExchangeOrderStatus::Filled) o->state = OrderState::Filled;
    else if (status == ExchangeOrderStatus::Canceled) o->state = OrderState::Canceled;
    else {
        if(o->state_before_unknown == OrderState::PendingNew){
            o->state = OrderState::Rejected;
        }
        else
            o->state = OrderState::Canceled;
    }
    return true;
}

}  // namespace mt
