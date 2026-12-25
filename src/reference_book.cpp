#include "itch/reference_book.hpp"

#include <iterator>
#include <stdexcept>

namespace itch {

namespace {

// Totals one price level. Works on any list of orders with a `shares` field,
// so this file does not need to name the book's private Queue type.
template <class Queue>
LevelInfo summarize_level(std::uint32_t price, const Queue& queue) {
    LevelInfo info;
    info.price = price;
    for (auto it = queue.begin(); it != queue.end(); ++it) {
        info.total_shares += it->shares;
        info.order_count++;
    }
    return info;
}

}  // namespace

const char* book_error_text(BookError error) {
    switch (error) {
        case BookError::None:
            return "none";
        case BookError::UnknownReference:
            return "unknown order reference";
        case BookError::DuplicateReference:
            return "duplicate order reference";
        case BookError::LocateMismatch:
            return "locate does not match the order";
        case BookError::ZeroShares:
            return "message carries zero shares";
        case BookError::TooManyShares:
            return "more shares removed than the order has";
        case BookError::Count_:
            break;
    }
    return "invalid error value";
}

// ============================================================================
// The six functions that change the book.
//
// Two rules hold everywhere:
//   1. Every check comes before the first change, so an error leaves the book
//      exactly as it was.
//   2. Once something is erased, every reference and iterator to it is dead.
//      Anything needed afterwards is copied into a local variable first.
// ============================================================================

// A and F: put a new order at the back of the queue at its price.
BookError ReferenceBook::add(const AddOrder& m) {
    // Checks first. Nothing is changed here.
    if (orders_.find(m.order_ref) != orders_.end()) {
        return BookError::DuplicateReference;
    }
    if (m.shares == 0) {
        return BookError::ZeroShares;
    }

    // Find the queue. [] creates the book or the level if it is missing. That
    // is safe only now, because the checks above have already passed.
    std::uint16_t locate = m.header.stock_locate;
    SymbolBook& book = books_[locate];
    Levels& side_levels = levels_of(book, m.side);
    Queue& queue = side_levels[m.price];

    // Put the order at the back.
    Order order;
    order.ref = m.order_ref;
    order.shares = m.shares;
    for (int i = 0; i < 8; i++) {
        order.stock[i] = m.stock[i];
    }
    queue.push_back(order);

    // Remember where it is. std::prev(end) is the element just added.
    Location location;
    location.locate = locate;
    location.side = m.side;
    location.price = m.price;
    location.where = std::prev(queue.end());
    orders_.emplace(m.order_ref, location);

    return BookError::None;
}

// E: reduce the order at its own price.
BookError ReferenceBook::execute(const OrderExecuted& m) {
    return reduce(m.order_ref, m.header.stock_locate, m.executed_shares);
}

// C: same as E. The execution price and the printable flag are ignored on
// purpose. The order is found by its reference, so it is reduced where it
// rests, not at the price it traded at.
BookError ReferenceBook::execute_with_price(const OrderExecutedWithPrice& m) {
    return reduce(m.order_ref, m.header.stock_locate, m.executed_shares);
}

// X: partial cancel, same reduction as an execution.
BookError ReferenceBook::cancel(const OrderCancel& m) {
    return reduce(m.order_ref, m.header.stock_locate, m.cancelled_shares);
}

// D: remove the whole order.
BookError ReferenceBook::remove(const OrderDelete& m) {
    auto found = orders_.find(m.order_ref);
    if (found == orders_.end()) {
        return BookError::UnknownReference;
    }

    Location location = found->second;  // a copy, so it is safe after erasing
    if (location.locate != m.header.stock_locate) {
        return BookError::LocateMismatch;
    }

    erase_order(location);
    return BookError::None;
}

// U: remove the old order, add a new one at the back of the queue.
BookError ReferenceBook::replace(const OrderReplace& m) {
    // All checks first, in the order the contract lists them.
    auto old_found = orders_.find(m.original_order_ref);
    if (old_found == orders_.end()) {
        return BookError::UnknownReference;
    }
    // This also catches new == old, because the old order is still live here.
    if (orders_.find(m.new_order_ref) != orders_.end()) {
        return BookError::DuplicateReference;
    }
    Location old_location = old_found->second;  // a copy, old_found dies below
    if (old_location.locate != m.header.stock_locate) {
        return BookError::LocateMismatch;
    }
    if (m.shares == 0) {
        return BookError::ZeroShares;
    }

    // Copy what the new order needs BEFORE the old one is erased. After the
    // erase, old_location.where points at a destroyed list element.
    Side side = old_location.side;
    char stock[8];
    for (int i = 0; i < 8; i++) {
        stock[i] = old_location.where->stock[i];
    }

    erase_order(old_location);

    // The new order is an ordinary add, so it goes to the back of its queue.
    AddOrder replacement;
    replacement.header.stock_locate = m.header.stock_locate;
    replacement.order_ref = m.new_order_ref;
    replacement.side = side;
    replacement.shares = m.shares;
    replacement.price = m.price;
    for (int i = 0; i < 8; i++) {
        replacement.stock[i] = stock[i];
    }
    return add(replacement);  // cannot fail: the checks above already passed
}

// Used by E, C and X.
BookError ReferenceBook::reduce(std::uint64_t ref, std::uint16_t locate, std::uint32_t shares) {
    auto found = orders_.find(ref);
    if (found == orders_.end()) {
        return BookError::UnknownReference;
    }

    Location location = found->second;
    if (location.locate != locate) {
        return BookError::LocateMismatch;
    }
    if (shares == 0) {
        return BookError::ZeroShares;
    }
    std::uint32_t left = location.where->shares;
    if (shares > left) {
        return BookError::TooManyShares;
    }

    if (shares == left) {
        // Nothing would remain, so the order goes away.
        erase_order(location);
    } else {
        // The order keeps its place in the queue.
        location.where->shares = left - shares;
    }
    return BookError::None;
}

// Removes an order that is known to exist.
void ReferenceBook::erase_order(Location location) {
    // The order exists, so its book and level must exist too. at() throws if
    // that is ever false, which would mean the book is corrupt.
    SymbolBook& book = books_.at(location.locate);
    Levels& side_levels = levels_of(book, location.side);
    auto level = side_levels.find(location.price);

    // Always checked, also in Release builds, where assert() is compiled out.
    // Using end() below would be undefined behavior, so stop loudly instead.
    if (level == side_levels.end()) {
        throw std::logic_error("reference book is corrupt: order has no price level");
    }

    // Read the reference before the element is erased.
    std::uint64_t ref = location.where->ref;

    level->second.erase(location.where);
    if (level->second.empty()) {
        // Without this the book would show a level with no orders behind it.
        side_levels.erase(level);
    }
    orders_.erase(ref);
}

// ============================================================================
// ALREADY WRITTEN: handler adapter, queries and small helpers.
// ============================================================================

ReferenceBook::Levels& ReferenceBook::levels_of(SymbolBook& book, Side side) {
    if (side == Side::Buy) {
        return book.bids;
    }
    return book.asks;
}

const ReferenceBook::Levels& ReferenceBook::levels_of(const SymbolBook& book, Side side) {
    if (side == Side::Buy) {
        return book.bids;
    }
    return book.asks;
}

void ReferenceBook::record(BookError error, std::uint16_t locate) {
    if (error != BookError::None) {
        stats_.errors[static_cast<std::size_t>(error)]++;
        return;
    }
    stats_.applied++;
    count_lock_or_cross(locate);
}

// Called after every successful update, for the symbol the message named.
// Only the two best prices are needed, so this reads the first and last map
// entries and never walks a queue.
void ReferenceBook::count_lock_or_cross(std::uint16_t locate) {
    auto book = books_.find(locate);
    if (book == books_.end()) {
        return;
    }
    const Levels& bids = book->second.bids;
    const Levels& asks = book->second.asks;
    if (bids.empty() || asks.empty()) {
        return;
    }
    std::uint32_t best_bid_price = bids.rbegin()->first;  // highest bid
    std::uint32_t best_ask_price = asks.begin()->first;   // lowest ask
    if (best_bid_price > best_ask_price) {
        stats_.crossed_after_update++;
    } else if (best_bid_price == best_ask_price) {
        stats_.locked_after_update++;
    }
}

void ReferenceBook::on_add_order(const AddOrder& m) {
    record(add(m), m.header.stock_locate);
}

void ReferenceBook::on_order_executed(const OrderExecuted& m) {
    record(execute(m), m.header.stock_locate);
}

void ReferenceBook::on_order_executed_with_price(const OrderExecutedWithPrice& m) {
    record(execute_with_price(m), m.header.stock_locate);
}

void ReferenceBook::on_order_cancel(const OrderCancel& m) {
    record(cancel(m), m.header.stock_locate);
}

void ReferenceBook::on_order_delete(const OrderDelete& m) {
    record(remove(m), m.header.stock_locate);
}

void ReferenceBook::on_order_replace(const OrderReplace& m) {
    record(replace(m), m.header.stock_locate);
}

std::optional<OrderInfo> ReferenceBook::find_order(std::uint64_t ref) const {
    auto found = orders_.find(ref);
    if (found == orders_.end()) {
        return std::nullopt;
    }
    const Location& where = found->second;
    OrderInfo info;
    info.locate = where.locate;
    info.side = where.side;
    info.price = where.price;
    info.shares = where.where->shares;
    for (int i = 0; i < 8; i++) {
        info.stock[i] = where.where->stock[i];
    }
    return info;
}

std::vector<std::uint16_t> ReferenceBook::locates() const {
    std::vector<std::uint16_t> result;
    for (auto it = books_.begin(); it != books_.end(); ++it) {
        result.push_back(it->first);
    }
    return result;
}

std::vector<LevelInfo> ReferenceBook::levels(std::uint16_t locate, Side side) const {
    std::vector<LevelInfo> result;
    auto book = books_.find(locate);
    if (book == books_.end()) {
        return result;
    }
    const Levels& all = levels_of(book->second, side);

    if (side == Side::Buy) {
        // Highest price first: walk the map backwards.
        for (auto it = all.rbegin(); it != all.rend(); ++it) {
            result.push_back(summarize_level(it->first, it->second));
        }
    } else {
        for (auto it = all.begin(); it != all.end(); ++it) {
            result.push_back(summarize_level(it->first, it->second));
        }
    }
    return result;
}

std::optional<LevelInfo> ReferenceBook::best_bid(std::uint16_t locate) const {
    auto book = books_.find(locate);
    if (book == books_.end() || book->second.bids.empty()) {
        return std::nullopt;
    }
    // The best bid is the highest price, the last entry of the map.
    auto best = book->second.bids.rbegin();
    return summarize_level(best->first, best->second);
}

std::optional<LevelInfo> ReferenceBook::best_ask(std::uint16_t locate) const {
    auto book = books_.find(locate);
    if (book == books_.end() || book->second.asks.empty()) {
        return std::nullopt;
    }
    // The best ask is the lowest price, the first entry of the map.
    auto best = book->second.asks.begin();
    return summarize_level(best->first, best->second);
}

std::vector<QueuedOrder> ReferenceBook::queue_at(std::uint16_t locate, Side side,
                                                 std::uint32_t price) const {
    std::vector<QueuedOrder> result;
    auto book = books_.find(locate);
    if (book == books_.end()) {
        return result;
    }
    const Levels& all = levels_of(book->second, side);
    auto level = all.find(price);
    if (level == all.end()) {
        return result;
    }
    for (auto it = level->second.begin(); it != level->second.end(); ++it) {
        QueuedOrder queued;
        queued.ref = it->ref;
        queued.shares = it->shares;
        result.push_back(queued);
    }
    return result;
}

}  // namespace itch
