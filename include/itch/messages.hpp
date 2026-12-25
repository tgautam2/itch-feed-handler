#pragma once
// Decoded ITCH 5.0 messages. Fields are host order integers. Prices stay
// integers with four implied decimal places, so 1234500 means 123.4500.
// Alpha fields stay as raw ASCII, right padded with spaces, exactly as sent.
#include <cstdint>

namespace itch {

struct Header {
    std::uint16_t stock_locate = 0;
    std::uint16_t tracking_number = 0;
    std::uint64_t timestamp_ns = 0;  // 48 bits used, nanoseconds since midnight
};

enum class Side : std::uint8_t { Buy, Sell };

struct SystemEvent {
    Header header;
    char event_code = 0;
};

struct StockDirectory {
    Header header;
    char stock[8] = {};
    char market_category = 0;
    char financial_status = 0;
    std::uint32_t round_lot_size = 0;
    char round_lots_only = 0;
    char issue_classification = 0;
    char issue_sub_type[2] = {};
    char authenticity = 0;
    char short_sale_threshold = 0;
    char ipo_flag = 0;
    char luld_reference_price_tier = 0;
    char etp_flag = 0;
    std::uint32_t etp_leverage = 0;
    char inverse_indicator = 0;
};

// Message types A (no attribution) and F (with attribution).
struct AddOrder {
    Header header;
    std::uint64_t order_ref = 0;
    Side side = Side::Buy;
    std::uint32_t shares = 0;
    char stock[8] = {};
    std::uint32_t price = 0;
    bool attributed = false;  // true for F
    char attribution[4] = {};  // only meaningful when attributed
};

// Message type E.
struct OrderExecuted {
    Header header;
    std::uint64_t order_ref = 0;
    std::uint32_t executed_shares = 0;
    std::uint64_t match_number = 0;
};

// Message type C.
struct OrderExecutedWithPrice {
    Header header;
    std::uint64_t order_ref = 0;
    std::uint32_t executed_shares = 0;
    std::uint64_t match_number = 0;
    bool printable = false;
    std::uint32_t execution_price = 0;
};

// Message type X. Removes `cancelled_shares` from the order, it does not
// delete the order.
struct OrderCancel {
    Header header;
    std::uint64_t order_ref = 0;
    std::uint32_t cancelled_shares = 0;
};

// Message type D.
struct OrderDelete {
    Header header;
    std::uint64_t order_ref = 0;
};

// Message type U. Side and stock are not in the message, the book must keep
// them from the original add.
struct OrderReplace {
    Header header;
    std::uint64_t original_order_ref = 0;
    std::uint64_t new_order_ref = 0;
    std::uint32_t shares = 0;
    std::uint32_t price = 0;
};

}  // namespace itch
