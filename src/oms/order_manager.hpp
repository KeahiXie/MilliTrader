#pragma once
#include<cstdint>
#include<vector>
#include "fixed_hash_set.hpp"
#include<algorithm>
#include "core/events.hpp"

namespace mt{

enum class OrderState : uint8_t {PendingNew, New, PartiallyFilled, Filled, PendingCancel, Canceled, PendingReplace, Rejected, Unknown};


const char* to_string(OrderState state);

bool is_final(OrderState state);

//  1 s: don't re-cancel sooner than this after a reject
constexpr int64_t kCancelRetryBackoff = 1'000'000'000;

struct Order 
{
    OrderId id = 0;
    InstrumentId instrument = kNoInstrument;   // which market
    Side side = Side::Buy;
    Price price{};
    Qty qty{};
    Qty filled{};
    OrderState state = OrderState::PendingNew;
    OrderState state_before_unknown = OrderState::PendingNew;
    int64_t created_ns = 0;                    // when the order was made (the audit app records it)
    int64_t deadline_ns = 0;
    int64_t last_cancel_reject_ns = 0;
    Price replace_price{};
    Qty replace_qty{};

    Qty leaves() const {return qty - filled;}
};


// What the order manager hands back to the engine: what changed, and what to book
struct OrderUpdate{
    bool known = false;
    bool duplicate = false;
    bool ignored = false;
    Qty fill_qty{};
    Price fill_price{};
    bool is_taker = false;     // passed through from the fill: the engine needs it for the fee
    MicroDollars fee = 0;      // passed through from the fill
    OrderState old_state = OrderState::PendingNew;
    OrderState new_state = OrderState::PendingNew;
};

class OrderManager{
public:
    explicit OrderManager(int64_t timeout_ns, size_t expected_orders = 1 << 16);

    int64_t count() const {
        return static_cast<int64_t>(orders_.size());
    }

    int64_t ignored() const{
        return ignored_;
    }

    int64_t duplicate_fills() const{
        return duplicate_fills_;
    }

    const std::vector<Order>& all_orders() const{
        return orders_;
    }

    Qty open_qty(InstrumentId instrument, Side side) const;

    int open_order_count() const;

    int unknown_count() const;

    // fingerprint of every order (FNV-1a hash): same history in, same number out
    uint64_t state_hash() const;

    // the engine picks the id; order N lives at slot N-1
    const Order& create(OrderId id, InstrumentId instrument, Side side, Price price, Qty qty, int64_t now_ns);

    const Order* find(OrderId id) const;

    OrderUpdate on_gateway_event(const GatewayEvent& e, int64_t now_ns);

    bool request_cancel(OrderId id, int64_t now_ns);

    bool request_replace(OrderId id, Price new_price, Qty new_qty, int64_t now_ns);

    void on_timer(int64_t now_ns, std::vector<OrderId>* became_unknown);

private: 
    std::vector<Order> orders_;
    int64_t ignored_ = 0;
    FixedHashSet seen_fills_{1 << 17}; 
    int64_t duplicate_fills_ = 0;
    int64_t timeout_ns_ = 0;

    Order* find_mutable(OrderId id);

    OrderState working_state(const Order* o) const;

     // The exchange accepted the order: PendingNew -> New
    bool on_new_accepted(OrderId id);
    // The exchange rejected the order: PendingNew - Rejected
    bool on_new_rejected(OrderId id);

    // The exchange canceled the order: PendingCancel -> Canceled
    bool on_cancel_accepted(OrderId id);

    bool on_cancel_rejected(OrderId id, int64_t now_ns);

    bool on_replace_accepted(OrderId id, Price price, Qty qty);

    bool on_replace_rejected(OrderId id);

    bool on_fill(OrderId id, uint64_t fill_id, Qty fill_qty, int64_t now_ns);

    bool on_status_report(OrderId id, ExchangeOrderStatus status, Qty total_filled);

};

} //namespace
