#pragma once

#include <bit>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace itch {

using OrderId = std::uint64_t;
using Price = std::uint32_t; // ITCH price units are 1/10,000 USD.
using Quantity = std::uint32_t;

enum class Side : std::uint8_t { buy, sell };
enum class Action : std::uint8_t { add, reduce, erase, replace };

struct Event {
    std::uint64_t timestamp{};
    OrderId id{};
    OrderId replacement{};
    Price price{};
    Quantity quantity{};
    Side side{};
    Action action{};
};

struct Order {
    Price price{};
    Quantity quantity{};
    Side side{};
    auto operator<=>(const Order&) const = default;
};

struct Level {
    std::uint64_t quantity{};
    std::size_t orders{};
    auto operator<=>(const Level&) const = default;
};

struct Quote {
    Price price{};
    Level level{};
    auto operator<=>(const Quote&) const = default;
};

struct Bbo {
    std::optional<Quote> bid;
    std::optional<Quote> ask;
    auto operator<=>(const Bbo&) const = default;
};

struct OrderHash {
    std::size_t operator()(OrderId id) const noexcept {
        // MurmurHash3's 64-bit finalizer mixes IDs whose low bits repeat.
        id ^= id >> 33;
        id *= 0xff51afd7ed558ccdULL;
        id ^= id >> 33;
        id *= 0xc4ceb9fe1a85ec53ULL;
        id ^= id >> 33;
        return static_cast<std::size_t>(id);
    }
};

class HashOrders {
public:
    explicit HashOrders(std::size_t reserve) { orders_.reserve(reserve); }

    Order* find(OrderId id) {
        const auto it = orders_.find(id);
        return it == orders_.end() ? nullptr : &it->second;
    }

    void insert(OrderId id, Order order) { orders_.emplace(id, order); }
    void erase(OrderId id) { orders_.erase(id); }
    void replace(OrderId old, OrderId id, Order order) {
        insert(id, order);
        erase(old);
    }
    std::size_t size() const { return orders_.size(); }

private:
    std::unordered_map<OrderId, Order, OrderHash> orders_;
};

// A bounded index for active orders. A separate occupancy bit permits every
// possible order ID. Backward-shift deletion preserves probe chains without
// leaving tombstones in long-running replay.
class FlatOrders {
public:
    explicit FlatOrders(std::size_t capacity)
        : slots_(slot_count(capacity)), mask_(slots_.size() - 1), capacity_(capacity) {}

    Order* find(OrderId id) {
        auto& slot = slots_[locate(id)];
        return slot.occupied ? &slot.order : nullptr;
    }

    void insert(OrderId id, Order order) {
        if (size_ == capacity_) {
            throw std::runtime_error("flat order index capacity exceeded");
        }
        slots_[locate(id)] = Slot{id, order, true};
        ++size_;
    }

    void erase(OrderId id) {
        std::size_t hole = locate(id);
        std::size_t next = (hole + 1) & mask_;
        while (slots_[next].occupied) {
            const std::size_t home = bucket(slots_[next].id);
            if (((hole - home) & mask_) < ((next - home) & mask_)) {
                slots_[hole] = slots_[next];
                hole = next;
            }
            next = (next + 1) & mask_;
        }
        slots_[hole].occupied = false;
        --size_;
    }

    void replace(OrderId old, OrderId id, Order order) {
        erase(old);
        insert(id, order);
    }

    std::size_t size() const { return size_; }

private:
    struct Slot {
        OrderId id{};
        Order order{};
        bool occupied{};
    };

    static std::size_t slot_count(std::size_t capacity) {
        constexpr auto max = std::numeric_limits<std::size_t>::max() / 4;
        if (capacity == 0 || capacity > max) {
            throw std::invalid_argument("invalid flat order index capacity");
        }
        return std::bit_ceil(capacity * 2);
    }

    std::size_t bucket(OrderId id) const {
        return OrderHash{}(id) & mask_;
    }

    std::size_t locate(OrderId id) const {
        auto index = bucket(id);
        while (slots_[index].occupied && slots_[index].id != id) {
            index = (index + 1) & mask_;
        }
        return index;
    }

    std::vector<Slot> slots_;
    std::size_t mask_;
    std::size_t capacity_;
    std::size_t size_{};
};

template <typename OrderIndex>
class OrderBook {
public:
    explicit OrderBook(std::size_t capacity) : orders_(capacity) {}

    void apply(const Event& event) {
        const OrderId id = event.id;
        if (event.action == Action::add) {
            if (orders_.find(id) || event.quantity == 0) {
                throw std::runtime_error("duplicate order or zero add quantity");
            }
            add(id, {event.price, event.quantity, event.side});
            return;
        }

        Order* active = orders_.find(id);
        if (!active) {
            throw std::runtime_error("update references an unknown order");
        }
        const Order previous = *active;
        switch (event.action) {
        case Action::reduce:
            if (event.quantity == 0 || event.quantity > previous.quantity) {
                throw std::runtime_error("invalid reduction quantity");
            }
            subtract(id, previous, event.quantity);
            if (event.quantity < previous.quantity) {
                active->quantity -= event.quantity;
            }
            break;
        case Action::erase:
            subtract(id, previous, previous.quantity);
            break;
        case Action::replace:
            if (orders_.find(event.replacement) || event.quantity == 0) {
                throw std::runtime_error("duplicate replacement ID or zero replacement quantity");
            }
            replace(id, event.replacement, previous,
                    {event.price, event.quantity, previous.side});
            break;
        case Action::add:
            break;
        }
    }

    Bbo bbo() const {
        Bbo result;
        if (!bids_.empty()) {
            const auto& [price, level] = *bids_.rbegin();
            result.bid = Quote{price, level};
        }
        if (!asks_.empty()) {
            const auto& [price, level] = *asks_.begin();
            result.ask = Quote{price, level};
        }
        return result;
    }

    std::optional<Order> order(OrderId id) {
        const Order* found = orders_.find(id);
        return found ? std::optional<Order>(*found) : std::nullopt;
    }

    std::optional<Level> level(Side side, Price price) const {
        const auto& levels = side == Side::buy ? bids_ : asks_;
        const auto it = levels.find(price);
        return it == levels.end() ? std::nullopt : std::optional<Level>(it->second);
    }

    std::size_t size() const { return orders_.size(); }

private:
    void add(OrderId id, Order order) {
        auto& levels = order.side == Side::buy ? bids_ : asks_;
        auto [it, created] = levels.try_emplace(order.price);
        try {
            orders_.insert(id, order);
        } catch (...) {
            if (created) {
                levels.erase(it);
            }
            throw;
        }
        it->second.quantity += order.quantity;
        ++it->second.orders;
    }

    void subtract(OrderId id, Order order, Quantity quantity) {
        const bool remove = quantity == order.quantity;
        if (remove) {
            orders_.erase(id);
        }
        reduce_level(order, quantity, remove);
    }

    void reduce_level(Order order, Quantity quantity, bool remove) {
        auto& levels = order.side == Side::buy ? bids_ : asks_;
        auto it = levels.find(order.price);
        it->second.quantity -= quantity;
        if (remove && --it->second.orders == 0) {
            levels.erase(it);
        }
    }

    void replace(OrderId old_id, OrderId new_id, Order previous, Order replacement) {
        auto& levels = replacement.side == Side::buy ? bids_ : asks_;
        auto [it, created] = levels.try_emplace(replacement.price);
        try {
            orders_.replace(old_id, new_id, replacement);
        } catch (...) {
            if (created) {
                levels.erase(it);
            }
            throw;
        }
        it->second.quantity += replacement.quantity;
        ++it->second.orders;
        reduce_level(previous, previous.quantity, true);
    }

    OrderIndex orders_;
    std::map<Price, Level> bids_;
    std::map<Price, Level> asks_;
};

using ReferenceBook = OrderBook<HashOrders>;
using FlatBook = OrderBook<FlatOrders>;

} // namespace itch
