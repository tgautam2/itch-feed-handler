#pragma once
// Parser for BinaryFILE framed ITCH 5.0 data held in memory.
//
// Layer 1: decode_* functions turn one payload into a message struct.
// Layer 2: parse_buffer walks the 2 byte length framing, checks lengths,
//          dispatches on the type byte and calls the handler.
//
// Nothing here allocates. The handler is a template parameter, so calls are
// resolved at compile time. A handler needs these methods:
//   on_system_event, on_stock_directory, on_add_order, on_order_executed,
//   on_order_executed_with_price, on_order_cancel, on_order_delete,
//   on_order_replace
// each taking a const reference to the matching struct in messages.hpp.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "itch/endian.hpp"
#include "itch/messages.hpp"

namespace itch {

// Total payload length of each known type, from the ITCH 5.0 specification.
// Tests do not use these constants, they use plain numbers.
constexpr std::size_t kLenSystemEvent = 12;
constexpr std::size_t kLenStockDirectory = 39;
constexpr std::size_t kLenAddOrder = 36;
constexpr std::size_t kLenAddOrderMpid = 40;
constexpr std::size_t kLenOrderExecuted = 31;
constexpr std::size_t kLenOrderExecutedWithPrice = 36;
constexpr std::size_t kLenOrderCancel = 23;
constexpr std::size_t kLenOrderDelete = 19;
constexpr std::size_t kLenOrderReplace = 35;

enum class ParseStatus {
    EndOfBuffer,      // every byte was used, no end marker was seen
    EndOfSession,     // zero length marker found, parsing stopped there
    TruncatedHeader,  // one byte left, not enough for the 2 byte length
    TruncatedPayload, // the length says more bytes than the buffer holds
    BadLength,        // known type with the wrong length
    BadSide,          // add order side is not 'B' or 'S'
    BadPrintable,     // execution printable flag is not 'Y' or 'N'
};

const char* parse_status_text(ParseStatus status);

struct ParseResult {
    ParseStatus status = ParseStatus::EndOfBuffer;

    // Bytes of whole frames that were handled, counted from the start of the
    // buffer. Never more than the size given. Parsing stopped at this offset,
    // so a caller can continue or report from here.
    std::size_t bytes_consumed = 0;

    // Start of the frame (its length prefix) where parsing stopped. Equal to
    // bytes_consumed unless the status is EndOfSession.
    std::size_t frame_offset = 0;

    // For BadSide and BadPrintable, the offset of the offending byte. For all
    // other statuses it equals frame_offset.
    std::size_t error_offset = 0;

    // For EndOfSession, how many bytes follow the marker. They are not parsed.
    std::size_t bytes_after_end = 0;

    std::uint64_t known_messages = 0;
    std::uint64_t unknown_messages = 0;
    std::array<std::uint64_t, 256> count_by_type{};  // indexed by type byte
};

namespace detail {

enum class FrameResult { Handled, BadLength, BadSide, BadPrintable };

inline Header decode_header(const std::uint8_t* p) {
    Header header;
    header.stock_locate = load_be16(p + 1);
    header.tracking_number = load_be16(p + 3);
    header.timestamp_ns = load_be48(p + 5);
    return header;
}

inline bool decode_side(std::uint8_t byte, Side& side) {
    if (byte == 'B') {
        side = Side::Buy;
        return true;
    }
    if (byte == 'S') {
        side = Side::Sell;
        return true;
    }
    return false;
}

inline void decode_system_event(const std::uint8_t* p, SystemEvent& m) {
    m.header = decode_header(p);
    m.event_code = static_cast<char>(p[11]);
}

inline void decode_stock_directory(const std::uint8_t* p, StockDirectory& m) {
    m.header = decode_header(p);
    std::memcpy(m.stock, p + 11, 8);
    m.market_category = static_cast<char>(p[19]);
    m.financial_status = static_cast<char>(p[20]);
    m.round_lot_size = load_be32(p + 21);
    m.round_lots_only = static_cast<char>(p[25]);
    m.issue_classification = static_cast<char>(p[26]);
    std::memcpy(m.issue_sub_type, p + 27, 2);
    m.authenticity = static_cast<char>(p[29]);
    m.short_sale_threshold = static_cast<char>(p[30]);
    m.ipo_flag = static_cast<char>(p[31]);
    m.luld_reference_price_tier = static_cast<char>(p[32]);
    m.etp_flag = static_cast<char>(p[33]);
    m.etp_leverage = load_be32(p + 34);
    m.inverse_indicator = static_cast<char>(p[38]);
}

// Returns false if the side byte (at payload offset 19) is invalid.
inline bool decode_add_order(const std::uint8_t* p, bool attributed, AddOrder& m) {
    if (!decode_side(p[19], m.side)) {
        return false;
    }
    m.header = decode_header(p);
    m.order_ref = load_be64(p + 11);
    m.shares = load_be32(p + 20);
    std::memcpy(m.stock, p + 24, 8);
    m.price = load_be32(p + 32);
    m.attributed = attributed;
    if (attributed) {
        std::memcpy(m.attribution, p + 36, 4);
    }
    return true;
}

inline void decode_order_executed(const std::uint8_t* p, OrderExecuted& m) {
    m.header = decode_header(p);
    m.order_ref = load_be64(p + 11);
    m.executed_shares = load_be32(p + 19);
    m.match_number = load_be64(p + 23);
}

// Returns false if the printable byte (at payload offset 31) is invalid.
inline bool decode_order_executed_with_price(const std::uint8_t* p, OrderExecutedWithPrice& m) {
    if (p[31] != 'Y' && p[31] != 'N') {
        return false;
    }
    m.header = decode_header(p);
    m.order_ref = load_be64(p + 11);
    m.executed_shares = load_be32(p + 19);
    m.match_number = load_be64(p + 23);
    m.printable = (p[31] == 'Y');
    m.execution_price = load_be32(p + 32);
    return true;
}

inline void decode_order_cancel(const std::uint8_t* p, OrderCancel& m) {
    m.header = decode_header(p);
    m.order_ref = load_be64(p + 11);
    m.cancelled_shares = load_be32(p + 19);
}

inline void decode_order_delete(const std::uint8_t* p, OrderDelete& m) {
    m.header = decode_header(p);
    m.order_ref = load_be64(p + 11);
}

inline void decode_order_replace(const std::uint8_t* p, OrderReplace& m) {
    m.header = decode_header(p);
    m.original_order_ref = load_be64(p + 11);
    m.new_order_ref = load_be64(p + 19);
    m.shares = load_be32(p + 27);
    m.price = load_be32(p + 31);
}

// Handles one complete frame. `bad_field_offset` is the payload offset of the
// byte that made a BadSide or BadPrintable result.
template <class Handler>
FrameResult handle_frame(const std::uint8_t* p, std::size_t length, Handler& handler,
                         ParseResult& result, std::size_t& bad_field_offset) {
    const std::uint8_t type = p[0];

    // The length is checked before any field is read, so a short payload can
    // never be read past its end.
    switch (type) {
        case 'S': {
            if (length != kLenSystemEvent) {
                return FrameResult::BadLength;
            }
            SystemEvent m;
            decode_system_event(p, m);
            handler.on_system_event(m);
            break;
        }
        case 'R': {
            if (length != kLenStockDirectory) {
                return FrameResult::BadLength;
            }
            StockDirectory m;
            decode_stock_directory(p, m);
            handler.on_stock_directory(m);
            break;
        }
        case 'A':
        case 'F': {
            std::size_t expected = (type == 'A') ? kLenAddOrder : kLenAddOrderMpid;
            if (length != expected) {
                return FrameResult::BadLength;
            }
            AddOrder m;
            if (!decode_add_order(p, type == 'F', m)) {
                bad_field_offset = 19;
                return FrameResult::BadSide;
            }
            handler.on_add_order(m);
            break;
        }
        case 'E': {
            if (length != kLenOrderExecuted) {
                return FrameResult::BadLength;
            }
            OrderExecuted m;
            decode_order_executed(p, m);
            handler.on_order_executed(m);
            break;
        }
        case 'C': {
            if (length != kLenOrderExecutedWithPrice) {
                return FrameResult::BadLength;
            }
            OrderExecutedWithPrice m;
            if (!decode_order_executed_with_price(p, m)) {
                bad_field_offset = 31;
                return FrameResult::BadPrintable;
            }
            handler.on_order_executed_with_price(m);
            break;
        }
        case 'X': {
            if (length != kLenOrderCancel) {
                return FrameResult::BadLength;
            }
            OrderCancel m;
            decode_order_cancel(p, m);
            handler.on_order_cancel(m);
            break;
        }
        case 'D': {
            if (length != kLenOrderDelete) {
                return FrameResult::BadLength;
            }
            OrderDelete m;
            decode_order_delete(p, m);
            handler.on_order_delete(m);
            break;
        }
        case 'U': {
            if (length != kLenOrderReplace) {
                return FrameResult::BadLength;
            }
            OrderReplace m;
            decode_order_replace(p, m);
            handler.on_order_replace(m);
            break;
        }
        default:
            // Unknown type: count it and let the caller skip it by its length.
            ++result.unknown_messages;
            ++result.count_by_type[type];
            return FrameResult::Handled;
    }

    ++result.known_messages;
    ++result.count_by_type[type];
    return FrameResult::Handled;
}

}  // namespace detail

template <class Handler>
ParseResult parse_buffer(const std::uint8_t* data, std::size_t size, Handler& handler) {
    ParseResult result;
    std::size_t pos = 0;

    for (;;) {
        std::size_t remaining = size - pos;
        result.frame_offset = pos;
        result.error_offset = pos;

        if (remaining == 0) {
            result.status = ParseStatus::EndOfBuffer;
            break;
        }
        if (remaining < 2) {
            result.status = ParseStatus::TruncatedHeader;
            break;
        }

        std::size_t length = load_be16(data + pos);
        if (length == 0) {
            // End of session marker. Whatever follows it is not parsed.
            pos += 2;
            result.status = ParseStatus::EndOfSession;
            result.bytes_after_end = size - pos;
            break;
        }
        if (remaining - 2 < length) {
            result.status = ParseStatus::TruncatedPayload;
            break;
        }

        const std::uint8_t* payload = data + pos + 2;
        std::size_t bad_field_offset = 0;
        detail::FrameResult frame =
            detail::handle_frame(payload, length, handler, result, bad_field_offset);

        if (frame == detail::FrameResult::BadLength) {
            result.status = ParseStatus::BadLength;
            break;
        }
        if (frame == detail::FrameResult::BadSide) {
            result.status = ParseStatus::BadSide;
            result.error_offset = pos + 2 + bad_field_offset;
            break;
        }
        if (frame == detail::FrameResult::BadPrintable) {
            result.status = ParseStatus::BadPrintable;
            result.error_offset = pos + 2 + bad_field_offset;
            break;
        }

        pos += 2 + length;
    }

    result.bytes_consumed = pos;
    return result;
}

}  // namespace itch
