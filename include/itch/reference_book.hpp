#pragma once
// Slow, simple order book used as the reference for the fast book (M4).
// Speed does not matter here. It must be easy to read and obviously correct.
//
// ITCH reports what already happened, so this book never matches orders. It
// only applies events to the book.
//
// Structure
//   - One SymbolBook per stock locate.
//   - Each side of a SymbolBook is a std::map from integer price to a
//     std::list of orders in time order (oldest first).
//   - One std::unordered_map from order reference to the order's location,
//     shared by all symbols.
//
// Contract for every mutating function
//   - On success it returns BookError::None.
//   - On any error it returns that error and leaves the book exactly as it
//     was. Every check happens before the first change.
//   - Checks run in this order, and the first one that fails is reported:
//       1. reference problems     (UnknownReference, DuplicateReference)
//       2. locate problem         (LocateMismatch)
//       3. share count problems   (ZeroShares, then TooManyShares)
//   - A message that carries zero shares is rejected with ZeroShares. Real
//     ITCH should never send one, so seeing it means something is wrong.
#include <array>
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

#include "itch/messages.hpp"

namespace itch {

enum class BookError : std::uint8_t {
    None = 0,
    UnknownReference,    // no live order has this reference
    DuplicateReference,  // a live order already has this (new) reference
    LocateMismatch,      // the order lives in a different symbol's book
    ZeroShares,          // the message carries zero shares
    TooManyShares,       // more shares removed than the order has left
    Count_               // number of kinds, keep last
};

constexpr std::size_t kBookErrorKinds = static_cast<std::size_t>(BookError::Count_);

const char* book_error_text(BookError error);

// What the handler adapter counts while a file is replayed.
struct BookStats {
    std::uint64_t applied = 0;  // messages that changed the book
    std::array<std::uint64_t, kBookErrorKinds> errors{};  // indexed by BookError
    std::uint64_t locked_after_update = 0;   // best bid == best ask after an update
    std::uint64_t crossed_after_update = 0;  // best bid  > best ask after an update

    std::uint64_t total_errors() const {
        std::uint64_t total = 0;
        for (std::size_t i = 1; i < errors.size(); i++) {  // index 0 is None
            total += errors[i];
        }
        return total;
    }
};

// ---- Read-only views, used by tests and by the comparison in M4 ---------------

struct LevelInfo {
    std::uint32_t price = 0;
    std::uint64_t total_shares = 0;
    std::uint32_t order_count = 0;
};

struct QueuedOrder {
    std::uint64_t ref = 0;
    std::uint32_t shares = 0;
};

struct OrderInfo {
    std::uint16_t locate = 0;
    Side side = Side::Buy;
    std::uint32_t price = 0;
    std::uint32_t shares = 0;  // shares left
    char stock[8] = {};
};

class ReferenceBook {
public:
    ReferenceBook() = default;

    // Not copyable. orders_ stores iterators into the lists inside books_. A
    // copy would get new lists, but its iterators would still point into the
    // lists of the original book, so any use of the copy would be undefined.
    // Deleting the copy operations also stops the compiler from making moves.
    ReferenceBook(const ReferenceBook&) = delete;
    ReferenceBook& operator=(const ReferenceBook&) = delete;

    // ---- Mutating functions. YOU write these (src/reference_book.cpp). --------

    // A or F. Puts a new order at the back of the queue at its price.
    // Errors: DuplicateReference, ZeroShares.
    BookError add(const AddOrder& m);

    // E. Removes executed_shares from the order. The order keeps its place in
    // its queue. If no shares are left, the order is removed, and so is its
    // level if that was the last order there.
    // Errors: UnknownReference, LocateMismatch, ZeroShares, TooManyShares.
    BookError execute(const OrderExecuted& m);

    // C. Same as E. The order is found by its reference and reduced at its own
    // price. execution_price and printable are ignored, because printable only
    // affects time and sales and the execution price may differ from the
    // displayed price.
    BookError execute_with_price(const OrderExecutedWithPrice& m);

    // X. Removes cancelled_shares from the order. Same rules as E. It does not
    // delete the order unless no shares are left.
    BookError cancel(const OrderCancel& m);

    // D. Removes the order and its level if the level becomes empty.
    // Errors: UnknownReference, LocateMismatch.
    BookError remove(const OrderDelete& m);

    // U. Removes the old order and adds a new order with the new reference,
    // shares and price at the BACK of the queue (even at the same price). Side
    // and stock are copied from the old order. The new quantity is the total,
    // it is not added to what was left.
    // Errors, in the order they are checked: UnknownReference (old reference),
    // DuplicateReference (the new reference is live, including when it equals
    // the old reference), LocateMismatch, ZeroShares.
    BookError replace(const OrderReplace& m);

    // ---- Handler adapter for parse_buffer. Already written. -------------------
    // Calls the function above, then updates the stats.
    void on_system_event(const SystemEvent&) {}
    void on_stock_directory(const StockDirectory&) {}
    void on_add_order(const AddOrder& m);
    void on_order_executed(const OrderExecuted& m);
    void on_order_executed_with_price(const OrderExecutedWithPrice& m);
    void on_order_cancel(const OrderCancel& m);
    void on_order_delete(const OrderDelete& m);
    void on_order_replace(const OrderReplace& m);

    const BookStats& stats() const { return stats_; }

    // ---- Read-only queries. Already written. ----------------------------------
    std::size_t live_orders() const { return orders_.size(); }
    std::optional<OrderInfo> find_order(std::uint64_t ref) const;
    std::vector<std::uint16_t> locates() const;  // every locate that has a book

    std::optional<LevelInfo> best_bid(std::uint16_t locate) const;
    std::optional<LevelInfo> best_ask(std::uint16_t locate) const;

    // Best price first: highest first for bids, lowest first for asks.
    std::vector<LevelInfo> levels(std::uint16_t locate, Side side) const;

    // Orders at one price, oldest first. Empty if there is no such level.
    std::vector<QueuedOrder> queue_at(std::uint16_t locate, Side side, std::uint32_t price) const;

private:
    struct Order {
        std::uint64_t ref;
        std::uint32_t shares;
        char stock[8];
    };
    using Queue = std::list<Order>;          // oldest at the front
    using Levels = std::map<std::uint32_t, Queue>;  // price -> queue

    struct SymbolBook {
        Levels bids;  // best bid is the LAST entry (highest price)
        Levels asks;  // best ask is the FIRST entry (lowest price)
    };

    struct Location {
        std::uint16_t locate;
        Side side;
        std::uint32_t price;
        Queue::iterator where;  // list iterators stay valid when others are erased
    };

    std::map<std::uint16_t, SymbolBook> books_;
    std::unordered_map<std::uint64_t, Location> orders_;
    BookStats stats_;

    // Helpers that are already written.
    static Levels& levels_of(SymbolBook& book, Side side);
    static const Levels& levels_of(const SymbolBook& book, Side side);
    void record(BookError error, std::uint16_t locate);
    void count_lock_or_cross(std::uint16_t locate);

    // Shared by E, C and X. Does the checks, then lowers the share count, or
    // removes the order if no shares are left.
    BookError reduce(std::uint64_t ref, std::uint16_t locate, std::uint32_t shares);

    // Takes the order out of its queue, takes out the level if that queue is
    // now empty, and forgets the reference. `location` is passed by value on
    // purpose: the entry in orders_ it came from is erased inside this function.
    void erase_order(Location location);
};

}  // namespace itch
