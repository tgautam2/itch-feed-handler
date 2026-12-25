// Parser tests. Every offset below is a plain number copied from the ITCH 5.0
// specification. The tests do not use the parser's constants, and the byte
// builder does not share code with the parser, so one mistake cannot hide in
// both places.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <new>
#include <random>
#include <string>
#include <vector>

#include "itch/parser.hpp"

// ---- Heap allocation counter -------------------------------------------------
// Replaces global new and delete for this test program, so one test can prove
// that parsing does not allocate. Counting is off except inside that test.
namespace {
std::atomic<bool> g_counting{false};
std::atomic<std::size_t> g_allocations{0};
}  // namespace

void* operator new(std::size_t size) {
    if (g_counting.load()) {
        g_allocations.fetch_add(1);
    }
    void* p = std::malloc(size == 0 ? 1 : size);
    if (p == nullptr) {
        throw std::bad_alloc();
    }
    return p;
}
void* operator new[](std::size_t size) { return operator new(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {

using Bytes = std::vector<std::uint8_t>;

// ---- Byte builder, written independently of the parser ------------------------

class Builder {
public:
    explicit Builder(std::size_t total_length) : bytes_(total_length, 0) {}

    Builder& u8(std::size_t offset, unsigned value) {
        bytes_.at(offset) = static_cast<std::uint8_t>(value);
        return *this;
    }

    // Writes `width` bytes, most significant byte first.
    Builder& be(std::size_t offset, std::uint64_t value, std::size_t width) {
        for (std::size_t i = 0; i < width; i++) {
            std::size_t shift = 8 * (width - 1 - i);
            bytes_.at(offset + i) = static_cast<std::uint8_t>((value >> shift) & 0xFF);
        }
        return *this;
    }

    Builder& text(std::size_t offset, const std::string& s) {
        for (std::size_t i = 0; i < s.size(); i++) {
            bytes_.at(offset + i) = static_cast<std::uint8_t>(s[i]);
        }
        return *this;
    }

    const Bytes& bytes() const { return bytes_; }

private:
    Bytes bytes_;
};

// Adds the 2 byte big-endian length in front of a payload.
Bytes framed(const Bytes& payload) {
    Bytes out;
    out.push_back(static_cast<std::uint8_t>((payload.size() >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>(payload.size() & 0xFF));
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

void append(Bytes& to, const Bytes& more) { to.insert(to.end(), more.begin(), more.end()); }

constexpr std::uint64_t kMax48 = 0xFFFFFFFFFFFFull;
constexpr std::uint64_t kMax64 = 0xFFFFFFFFFFFFFFFFull;
constexpr std::uint32_t kMax32 = 0xFFFFFFFFu;

// Common header: type 0, locate 1, tracking 3, timestamp 5.
Builder start(char type, std::size_t total, unsigned locate, unsigned tracking, std::uint64_t ts) {
    Builder b(total);
    b.u8(0, static_cast<unsigned>(type));
    b.be(1, locate, 2);
    b.be(3, tracking, 2);
    b.be(5, ts, 6);
    return b;
}

// ---- Message builders, offsets straight from the spec tables -------------------

Bytes make_system_event(unsigned locate, unsigned tracking, std::uint64_t ts, char code) {
    Builder b = start('S', 12, locate, tracking, ts);
    b.u8(11, static_cast<unsigned>(code));
    return b.bytes();
}

Bytes make_stock_directory(unsigned locate, unsigned tracking, std::uint64_t ts,
                           const std::string& stock, std::uint32_t round_lot, std::uint32_t leverage) {
    Builder b = start('R', 39, locate, tracking, ts);
    b.text(11, stock);
    b.u8(19, 'Q');       // market category
    b.u8(20, 'N');       // financial status
    b.be(21, round_lot, 4);
    b.u8(25, 'Y');       // round lots only
    b.u8(26, 'C');       // issue classification
    b.text(27, "AB");    // issue sub-type
    b.u8(29, 'P');       // authenticity
    b.u8(30, 'N');       // short sale threshold
    b.u8(31, 'Y');       // ipo flag
    b.u8(32, '2');       // LULD tier
    b.u8(33, 'Y');       // ETP flag
    b.be(34, leverage, 4);
    b.u8(38, 'N');       // inverse
    return b.bytes();
}

Bytes make_add(char type, unsigned locate, unsigned tracking, std::uint64_t ts, std::uint64_t ref,
               unsigned side, std::uint32_t shares, const std::string& stock, std::uint32_t price,
               const std::string& mpid) {
    std::size_t total = (type == 'F') ? 40 : 36;
    Builder b = start(type, total, locate, tracking, ts);
    b.be(11, ref, 8);
    b.u8(19, side);
    b.be(20, shares, 4);
    b.text(24, stock);
    b.be(32, price, 4);
    if (type == 'F') {
        b.text(36, mpid);
    }
    return b.bytes();
}

Bytes make_executed(unsigned locate, unsigned tracking, std::uint64_t ts, std::uint64_t ref,
                    std::uint32_t shares, std::uint64_t match) {
    Builder b = start('E', 31, locate, tracking, ts);
    b.be(11, ref, 8);
    b.be(19, shares, 4);
    b.be(23, match, 8);
    return b.bytes();
}

Bytes make_executed_with_price(unsigned locate, unsigned tracking, std::uint64_t ts, std::uint64_t ref,
                               std::uint32_t shares, std::uint64_t match, unsigned printable,
                               std::uint32_t price) {
    Builder b = start('C', 36, locate, tracking, ts);
    b.be(11, ref, 8);
    b.be(19, shares, 4);
    b.be(23, match, 8);
    b.u8(31, printable);
    b.be(32, price, 4);
    return b.bytes();
}

Bytes make_cancel(unsigned locate, unsigned tracking, std::uint64_t ts, std::uint64_t ref,
                  std::uint32_t shares) {
    Builder b = start('X', 23, locate, tracking, ts);
    b.be(11, ref, 8);
    b.be(19, shares, 4);
    return b.bytes();
}

Bytes make_delete(unsigned locate, unsigned tracking, std::uint64_t ts, std::uint64_t ref) {
    Builder b = start('D', 19, locate, tracking, ts);
    b.be(11, ref, 8);
    return b.bytes();
}

Bytes make_replace(unsigned locate, unsigned tracking, std::uint64_t ts, std::uint64_t old_ref,
                   std::uint64_t new_ref, std::uint32_t shares, std::uint32_t price) {
    Builder b = start('U', 35, locate, tracking, ts);
    b.be(11, old_ref, 8);
    b.be(19, new_ref, 8);
    b.be(27, shares, 4);
    b.be(31, price, 4);
    return b.bytes();
}

// ---- Handlers ----------------------------------------------------------------

// Keeps a copy of every message, in order.
struct Recorder {
    std::vector<itch::SystemEvent> system_events;
    std::vector<itch::StockDirectory> directories;
    std::vector<itch::AddOrder> adds;
    std::vector<itch::OrderExecuted> executions;
    std::vector<itch::OrderExecutedWithPrice> priced_executions;
    std::vector<itch::OrderCancel> cancels;
    std::vector<itch::OrderDelete> deletes;
    std::vector<itch::OrderReplace> replaces;
    std::string order;  // one letter per call, in call order

    std::size_t total() const { return order.size(); }

    void on_system_event(const itch::SystemEvent& m) { system_events.push_back(m); order += 'S'; }
    void on_stock_directory(const itch::StockDirectory& m) { directories.push_back(m); order += 'R'; }
    void on_add_order(const itch::AddOrder& m) { adds.push_back(m); order += m.attributed ? 'F' : 'A'; }
    void on_order_executed(const itch::OrderExecuted& m) { executions.push_back(m); order += 'E'; }
    void on_order_executed_with_price(const itch::OrderExecutedWithPrice& m) { priced_executions.push_back(m); order += 'C'; }
    void on_order_cancel(const itch::OrderCancel& m) { cancels.push_back(m); order += 'X'; }
    void on_order_delete(const itch::OrderDelete& m) { deletes.push_back(m); order += 'D'; }
    void on_order_replace(const itch::OrderReplace& m) { replaces.push_back(m); order += 'U'; }
};

// Stores nothing, so it cannot allocate.
struct Counter {
    std::size_t calls = 0;
    void on_system_event(const itch::SystemEvent&) { calls++; }
    void on_stock_directory(const itch::StockDirectory&) { calls++; }
    void on_add_order(const itch::AddOrder&) { calls++; }
    void on_order_executed(const itch::OrderExecuted&) { calls++; }
    void on_order_executed_with_price(const itch::OrderExecutedWithPrice&) { calls++; }
    void on_order_cancel(const itch::OrderCancel&) { calls++; }
    void on_order_delete(const itch::OrderDelete&) { calls++; }
    void on_order_replace(const itch::OrderReplace&) { calls++; }
};

template <class Handler>
itch::ParseResult run(const Bytes& stream, Handler& handler) {
    return itch::parse_buffer(stream.data(), stream.size(), handler);
}

// One valid frame of every known type.
std::vector<Bytes> all_known_payloads() {
    std::vector<Bytes> payloads;
    payloads.push_back(make_system_event(0, 1, 100, 'O'));
    payloads.push_back(make_stock_directory(1, 2, 200, "AAPL    ", 100, 3));
    payloads.push_back(make_add('A', 1, 3, 300, 5, 'B', 100, "AAPL    ", 1000000, ""));
    payloads.push_back(make_add('F', 1, 4, 400, 6, 'S', 200, "MSFT    ", 2000000, "GSCO"));
    payloads.push_back(make_executed(1, 5, 500, 5, 50, 77));
    payloads.push_back(make_executed_with_price(1, 6, 600, 6, 60, 88, 'Y', 2100000));
    payloads.push_back(make_cancel(1, 7, 700, 5, 10));
    payloads.push_back(make_delete(1, 8, 800, 6));
    payloads.push_back(make_replace(1, 9, 900, 5, 7, 300, 1010000));
    return payloads;
}

Bytes all_known_stream() {
    Bytes stream;
    std::vector<Bytes> payloads = all_known_payloads();
    for (std::size_t i = 0; i < payloads.size(); i++) {
        append(stream, framed(payloads[i]));
    }
    return stream;
}

}  // namespace

// ================================================================================
// Real bytes from the first message of 12302019.NASDAQ_ITCH50
// ================================================================================

TEST(ParserRealBytes, FirstSystemEventOfTheDay) {
    // Copied from the real file: length 12, type S, locate 0, tracking 0,
    // timestamp 0x0a11ea0e8c43, event code 'O'.
    const Bytes stream = {0x00, 0x0c, 0x53, 0x00, 0x00, 0x00, 0x00, 0x0a,
                          0x11, 0xea, 0x0e, 0x8c, 0x43, 0x4f};
    Recorder rec;
    itch::ParseResult result = run(stream, rec);

    ASSERT_EQ(rec.system_events.size(), 1u);
    EXPECT_EQ(rec.system_events[0].header.timestamp_ns, 11072057543747ull);
    EXPECT_EQ(rec.system_events[0].event_code, 'O');
    EXPECT_EQ(rec.system_events[0].header.stock_locate, 0u);
    EXPECT_EQ(rec.system_events[0].header.tracking_number, 0u);
    EXPECT_EQ(result.status, itch::ParseStatus::EndOfBuffer);
    EXPECT_EQ(result.bytes_consumed, 14u);
}

// ================================================================================
// One test per message type: easy-to-spot byte pattern, then the largest values
// ================================================================================

TEST(ParserDecode, SystemEvent) {
    Recorder rec;
    // Pattern values: every byte differs, so a wrong swap shows up at once.
    run(framed(make_system_event(0x0102, 0x0304, 0x0A0B0C0D0E0Full, 'Q')), rec);
    ASSERT_EQ(rec.system_events.size(), 1u);
    EXPECT_EQ(rec.system_events[0].header.stock_locate, 0x0102u);
    EXPECT_EQ(rec.system_events[0].header.tracking_number, 0x0304u);
    EXPECT_EQ(rec.system_events[0].header.timestamp_ns, 0x0A0B0C0D0E0Full);
    EXPECT_EQ(rec.system_events[0].event_code, 'Q');

    Recorder big;
    run(framed(make_system_event(65535, 65535, kMax48, 'C')), big);
    ASSERT_EQ(big.system_events.size(), 1u);
    EXPECT_EQ(big.system_events[0].header.stock_locate, 65535u);
    EXPECT_EQ(big.system_events[0].header.tracking_number, 65535u);
    EXPECT_EQ(big.system_events[0].header.timestamp_ns, 281474976710655ull);
}

TEST(ParserDecode, StockDirectory) {
    Recorder rec;
    run(framed(make_stock_directory(0x0506, 0x0708, 0x010203040506ull, "ABCD    ", 0x11223344, 0x55667788)), rec);
    ASSERT_EQ(rec.directories.size(), 1u);
    const itch::StockDirectory& m = rec.directories[0];
    EXPECT_EQ(m.header.stock_locate, 0x0506u);
    EXPECT_EQ(m.header.tracking_number, 0x0708u);
    EXPECT_EQ(m.header.timestamp_ns, 0x010203040506ull);
    EXPECT_EQ(std::string(m.stock, 8), "ABCD    ");
    EXPECT_EQ(m.market_category, 'Q');
    EXPECT_EQ(m.financial_status, 'N');
    EXPECT_EQ(m.round_lot_size, 0x11223344u);
    EXPECT_EQ(m.round_lots_only, 'Y');
    EXPECT_EQ(m.issue_classification, 'C');
    EXPECT_EQ(std::string(m.issue_sub_type, 2), "AB");
    EXPECT_EQ(m.authenticity, 'P');
    EXPECT_EQ(m.short_sale_threshold, 'N');
    EXPECT_EQ(m.ipo_flag, 'Y');
    EXPECT_EQ(m.luld_reference_price_tier, '2');
    EXPECT_EQ(m.etp_flag, 'Y');
    EXPECT_EQ(m.etp_leverage, 0x55667788u);
    EXPECT_EQ(m.inverse_indicator, 'N');

    Recorder big;
    run(framed(make_stock_directory(65535, 65535, kMax48, "ZZZZZZZZ", kMax32, kMax32)), big);
    ASSERT_EQ(big.directories.size(), 1u);
    EXPECT_EQ(big.directories[0].round_lot_size, kMax32);
    EXPECT_EQ(big.directories[0].etp_leverage, kMax32);
    EXPECT_EQ(big.directories[0].header.timestamp_ns, kMax48);
}

TEST(ParserDecode, AddOrderWithoutAttribution) {
    Recorder rec;
    run(framed(make_add('A', 0x0A0B, 0x0C0D, 0x0102030405ull, 0x0102030405060708ull, 'B',
                        0x090A0B0C, "TSLA    ", 0x0D0E0F10, "")), rec);
    ASSERT_EQ(rec.adds.size(), 1u);
    const itch::AddOrder& m = rec.adds[0];
    EXPECT_EQ(m.header.stock_locate, 0x0A0Bu);
    EXPECT_EQ(m.header.tracking_number, 0x0C0Du);
    EXPECT_EQ(m.header.timestamp_ns, 0x0102030405ull);
    EXPECT_EQ(m.order_ref, 0x0102030405060708ull);
    EXPECT_EQ(m.side, itch::Side::Buy);
    EXPECT_EQ(m.shares, 0x090A0B0Cu);
    EXPECT_EQ(std::string(m.stock, 8), "TSLA    ");
    EXPECT_EQ(m.price, 0x0D0E0F10u);
    EXPECT_FALSE(m.attributed);

    Recorder big;
    run(framed(make_add('A', 65535, 65535, kMax48, kMax64, 'S', kMax32, "AAAAAAAA", kMax32, "")), big);
    ASSERT_EQ(big.adds.size(), 1u);
    EXPECT_EQ(big.adds[0].order_ref, kMax64);
    EXPECT_EQ(big.adds[0].shares, kMax32);
    EXPECT_EQ(big.adds[0].price, kMax32);
    EXPECT_EQ(big.adds[0].side, itch::Side::Sell);
}

TEST(ParserDecode, AddOrderWithAttribution) {
    Recorder rec;
    run(framed(make_add('F', 7, 8, 9, 0x1112131415161718ull, 'S', 1234, "NVDA    ", 4567, "GSCO")), rec);
    ASSERT_EQ(rec.adds.size(), 1u);
    const itch::AddOrder& m = rec.adds[0];
    EXPECT_TRUE(m.attributed);
    EXPECT_EQ(std::string(m.attribution, 4), "GSCO");
    EXPECT_EQ(m.order_ref, 0x1112131415161718ull);
    EXPECT_EQ(m.side, itch::Side::Sell);
    EXPECT_EQ(m.shares, 1234u);
    EXPECT_EQ(m.price, 4567u);

    Recorder big;
    run(framed(make_add('F', 65535, 65535, kMax48, kMax64, 'B', kMax32, "BBBBBBBB", kMax32, "ZZZZ")), big);
    ASSERT_EQ(big.adds.size(), 1u);
    EXPECT_EQ(big.adds[0].order_ref, kMax64);
    EXPECT_EQ(std::string(big.adds[0].attribution, 4), "ZZZZ");
}

TEST(ParserDecode, OrderExecuted) {
    Recorder rec;
    run(framed(make_executed(0x0102, 0x0304, 0x050607080910ull, 0x1112131415161718ull, 0x21222324,
                             0x3132333435363738ull)), rec);
    ASSERT_EQ(rec.executions.size(), 1u);
    const itch::OrderExecuted& m = rec.executions[0];
    EXPECT_EQ(m.header.timestamp_ns, 0x050607080910ull);
    EXPECT_EQ(m.order_ref, 0x1112131415161718ull);
    EXPECT_EQ(m.executed_shares, 0x21222324u);
    EXPECT_EQ(m.match_number, 0x3132333435363738ull);

    Recorder big;
    run(framed(make_executed(65535, 65535, kMax48, kMax64, kMax32, kMax64)), big);
    ASSERT_EQ(big.executions.size(), 1u);
    EXPECT_EQ(big.executions[0].order_ref, kMax64);
    EXPECT_EQ(big.executions[0].executed_shares, kMax32);
    EXPECT_EQ(big.executions[0].match_number, kMax64);
}

TEST(ParserDecode, OrderExecutedWithPrice) {
    Recorder rec;
    run(framed(make_executed_with_price(1, 2, 3, 0x1112131415161718ull, 0x21222324,
                                        0x3132333435363738ull, 'Y', 0x41424344)), rec);
    ASSERT_EQ(rec.priced_executions.size(), 1u);
    const itch::OrderExecutedWithPrice& m = rec.priced_executions[0];
    EXPECT_EQ(m.order_ref, 0x1112131415161718ull);
    EXPECT_EQ(m.executed_shares, 0x21222324u);
    EXPECT_EQ(m.match_number, 0x3132333435363738ull);
    EXPECT_TRUE(m.printable);
    EXPECT_EQ(m.execution_price, 0x41424344u);

    Recorder not_printable;
    run(framed(make_executed_with_price(1, 2, 3, 4, 5, 6, 'N', 7)), not_printable);
    ASSERT_EQ(not_printable.priced_executions.size(), 1u);
    EXPECT_FALSE(not_printable.priced_executions[0].printable);

    Recorder big;
    run(framed(make_executed_with_price(65535, 65535, kMax48, kMax64, kMax32, kMax64, 'Y', kMax32)), big);
    ASSERT_EQ(big.priced_executions.size(), 1u);
    EXPECT_EQ(big.priced_executions[0].execution_price, kMax32);
    EXPECT_EQ(big.priced_executions[0].match_number, kMax64);
}

TEST(ParserDecode, OrderCancel) {
    Recorder rec;
    run(framed(make_cancel(1, 2, 3, 0x1112131415161718ull, 0x21222324)), rec);
    ASSERT_EQ(rec.cancels.size(), 1u);
    EXPECT_EQ(rec.cancels[0].order_ref, 0x1112131415161718ull);
    EXPECT_EQ(rec.cancels[0].cancelled_shares, 0x21222324u);

    Recorder big;
    run(framed(make_cancel(65535, 65535, kMax48, kMax64, kMax32)), big);
    ASSERT_EQ(big.cancels.size(), 1u);
    EXPECT_EQ(big.cancels[0].order_ref, kMax64);
    EXPECT_EQ(big.cancels[0].cancelled_shares, kMax32);
}

TEST(ParserDecode, OrderDelete) {
    Recorder rec;
    run(framed(make_delete(1, 2, 3, 0x1112131415161718ull)), rec);
    ASSERT_EQ(rec.deletes.size(), 1u);
    EXPECT_EQ(rec.deletes[0].order_ref, 0x1112131415161718ull);

    Recorder big;
    run(framed(make_delete(65535, 65535, kMax48, kMax64)), big);
    ASSERT_EQ(big.deletes.size(), 1u);
    EXPECT_EQ(big.deletes[0].order_ref, kMax64);
    EXPECT_EQ(big.deletes[0].header.timestamp_ns, kMax48);
}

TEST(ParserDecode, OrderReplace) {
    Recorder rec;
    run(framed(make_replace(1, 2, 3, 0x1112131415161718ull, 0x2122232425262728ull, 0x31323334, 0x41424344)), rec);
    ASSERT_EQ(rec.replaces.size(), 1u);
    const itch::OrderReplace& m = rec.replaces[0];
    EXPECT_EQ(m.original_order_ref, 0x1112131415161718ull);
    EXPECT_EQ(m.new_order_ref, 0x2122232425262728ull);
    EXPECT_EQ(m.shares, 0x31323334u);
    EXPECT_EQ(m.price, 0x41424344u);

    Recorder big;
    run(framed(make_replace(65535, 65535, kMax48, kMax64, kMax64, kMax32, kMax32)), big);
    ASSERT_EQ(big.replaces.size(), 1u);
    EXPECT_EQ(big.replaces[0].original_order_ref, kMax64);
    EXPECT_EQ(big.replaces[0].new_order_ref, kMax64);
    EXPECT_EQ(big.replaces[0].shares, kMax32);
    EXPECT_EQ(big.replaces[0].price, kMax32);
}

TEST(ParserDecode, SpecMaximumPriceIsKeptAsAnInteger) {
    // 200,000.0000 is 2,000,000,000, hex 77359400. No floating point anywhere.
    Recorder rec;
    run(framed(make_add('A', 1, 1, 1, 1, 'B', 1, "AAAAAAAA", 0x77359400u, "")), rec);
    ASSERT_EQ(rec.adds.size(), 1u);
    EXPECT_EQ(rec.adds[0].price, 2000000000u);
}

// ================================================================================
// Streams, unknown types, framing
// ================================================================================

TEST(ParserStream, AllKnownTypesAreDispatchedInOrder) {
    Recorder rec;
    itch::ParseResult result = run(all_known_stream(), rec);
    EXPECT_EQ(rec.order, "SRAFECXDU");
    EXPECT_EQ(result.status, itch::ParseStatus::EndOfBuffer);
    EXPECT_EQ(result.known_messages, 9u);
    EXPECT_EQ(result.unknown_messages, 0u);
    EXPECT_EQ(result.bytes_consumed, all_known_stream().size());
    EXPECT_EQ(result.count_by_type['A'], 1u);
    EXPECT_EQ(result.count_by_type['U'], 1u);
}

TEST(ParserStream, EmptyBufferIsAcceptedEvenWithANullPointer) {
    Recorder rec;
    itch::ParseResult result = itch::parse_buffer(nullptr, 0, rec);
    EXPECT_EQ(result.status, itch::ParseStatus::EndOfBuffer);
    EXPECT_EQ(result.bytes_consumed, 0u);
    EXPECT_EQ(rec.total(), 0u);
}

TEST(ParserStream, UnknownTypesAreCountedAndSkipped) {
    // H (25 bytes), I (50 bytes) and a made-up type Z with a 1 byte payload.
    Bytes stream;
    append(stream, framed(make_system_event(0, 0, 1, 'O')));
    Bytes h(25, 0);
    h[0] = 'H';
    append(stream, framed(h));
    Bytes i(50, 0);
    i[0] = 'I';
    append(stream, framed(i));
    append(stream, framed(Bytes{'Z'}));
    append(stream, framed(make_delete(1, 1, 2, 9)));
    append(stream, framed(h));

    Recorder rec;
    itch::ParseResult result = run(stream, rec);
    EXPECT_EQ(rec.order, "SD");
    EXPECT_EQ(result.status, itch::ParseStatus::EndOfBuffer);
    EXPECT_EQ(result.known_messages, 2u);
    EXPECT_EQ(result.unknown_messages, 4u);
    EXPECT_EQ(result.count_by_type['H'], 2u);
    EXPECT_EQ(result.count_by_type['I'], 1u);
    EXPECT_EQ(result.count_by_type['Z'], 1u);
    EXPECT_EQ(result.bytes_consumed, stream.size());
}

TEST(ParserStream, LargestPossibleFrameIsSkipped) {
    Bytes big(65535, 0xAB);
    big[0] = 'Z';
    Bytes stream = framed(big);
    append(stream, framed(make_delete(1, 1, 2, 9)));
    Recorder rec;
    itch::ParseResult result = run(stream, rec);
    EXPECT_EQ(rec.order, "D");
    EXPECT_EQ(result.unknown_messages, 1u);
    EXPECT_EQ(result.status, itch::ParseStatus::EndOfBuffer);
}

TEST(ParserStream, EndMarkerStopsParsingAndReportsTheBytesLeft) {
    Bytes stream = framed(make_system_event(0, 0, 1, 'C'));
    const std::size_t before_marker = stream.size();
    stream.push_back(0x00);
    stream.push_back(0x00);
    // A perfectly valid message after the marker must not be parsed.
    Bytes after = framed(make_delete(1, 1, 2, 9));
    append(stream, after);
    stream.push_back(0xFF);

    Recorder rec;
    itch::ParseResult result = run(stream, rec);
    EXPECT_EQ(result.status, itch::ParseStatus::EndOfSession);
    EXPECT_EQ(rec.order, "S");
    EXPECT_EQ(result.frame_offset, before_marker);
    EXPECT_EQ(result.bytes_consumed, before_marker + 2);
    EXPECT_EQ(result.bytes_after_end, after.size() + 1);
}

TEST(ParserStream, EndMarkerAsTheLastBytesLeavesNothing) {
    Bytes stream = framed(make_system_event(0, 0, 1, 'C'));
    stream.push_back(0x00);
    stream.push_back(0x00);
    Recorder rec;
    itch::ParseResult result = run(stream, rec);
    EXPECT_EQ(result.status, itch::ParseStatus::EndOfSession);
    EXPECT_EQ(result.bytes_after_end, 0u);
    EXPECT_EQ(result.bytes_consumed, stream.size());
}

TEST(ParserStream, BufferThatIsOnlyAnEndMarker) {
    Recorder rec;
    itch::ParseResult result = run(Bytes{0x00, 0x00}, rec);
    EXPECT_EQ(result.status, itch::ParseStatus::EndOfSession);
    EXPECT_EQ(result.bytes_consumed, 2u);
    EXPECT_EQ(rec.total(), 0u);
}

TEST(ParserStream, WorksFromEveryStartingAlignment) {
    // The stream is copied to eight different start addresses inside an
    // aligned buffer. Reads at odd addresses must give the same answer.
    const Bytes stream = all_known_stream();
    alignas(16) std::array<std::uint8_t, 1024> storage{};

    Recorder baseline;
    run(stream, baseline);

    for (std::size_t shift = 0; shift < 8; shift++) {
        std::memset(storage.data(), 0xEE, storage.size());
        std::memcpy(storage.data() + shift, stream.data(), stream.size());
        Recorder rec;
        itch::ParseResult result = itch::parse_buffer(storage.data() + shift, stream.size(), rec);

        EXPECT_EQ(result.status, itch::ParseStatus::EndOfBuffer) << "shift " << shift;
        EXPECT_EQ(rec.order, "SRAFECXDU") << "shift " << shift;
        ASSERT_EQ(rec.adds.size(), 2u);
        EXPECT_EQ(rec.adds[0].order_ref, baseline.adds[0].order_ref) << "shift " << shift;
        EXPECT_EQ(rec.adds[0].header.timestamp_ns, 300u) << "shift " << shift;
        EXPECT_EQ(rec.adds[1].price, 2000000u) << "shift " << shift;
        ASSERT_EQ(rec.replaces.size(), 1u);
        EXPECT_EQ(rec.replaces[0].new_order_ref, 7u) << "shift " << shift;
        EXPECT_EQ(rec.replaces[0].price, 1010000u) << "shift " << shift;
    }
}

// ================================================================================
// Errors
// ================================================================================

TEST(ParserErrors, KnownTypeWithWrongLengthIsAnError) {
    struct Case {
        char type;
        std::size_t correct_length;
    };
    // Correct lengths written out here as plain numbers from the spec.
    const Case cases[] = {{'S', 12}, {'R', 39}, {'A', 36}, {'F', 40}, {'E', 31},
                          {'C', 36}, {'X', 23}, {'D', 19}, {'U', 35}};

    for (std::size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        const std::size_t wrong_lengths[] = {1, cases[c].correct_length - 1, cases[c].correct_length + 1,
                                             cases[c].correct_length + 100};
        for (std::size_t w = 0; w < 4; w++) {
            Bytes payload(wrong_lengths[w], 0);
            payload[0] = static_cast<std::uint8_t>(cases[c].type);

            // A good message first, so the error offset is not zero.
            Bytes stream = framed(make_system_event(0, 0, 1, 'O'));
            const std::size_t bad_at = stream.size();
            append(stream, framed(payload));
            append(stream, framed(make_delete(1, 1, 2, 9)));

            Recorder rec;
            itch::ParseResult result = run(stream, rec);
            EXPECT_EQ(result.status, itch::ParseStatus::BadLength)
                << "type " << cases[c].type << " length " << wrong_lengths[w];
            EXPECT_EQ(result.frame_offset, bad_at);
            EXPECT_EQ(result.error_offset, bad_at);
            EXPECT_EQ(result.bytes_consumed, bad_at);
            EXPECT_EQ(rec.order, "S") << "handler must not see the bad message or anything after it";
        }
    }
}

TEST(ParserErrors, InvalidSideIsReportedWithTheByteOffset) {
    const unsigned bad_sides[] = {'X', 0, 'b', 's', ' ', 0xFF};
    const char types[] = {'A', 'F'};
    for (std::size_t t = 0; t < 2; t++) {
        for (std::size_t s = 0; s < 6; s++) {
            Bytes stream = framed(make_system_event(0, 0, 1, 'O'));
            const std::size_t frame_at = stream.size();
            append(stream, framed(make_add(types[t], 1, 1, 1, 1, bad_sides[s], 100, "AAPL    ", 5, "ABCD")));
            append(stream, framed(make_delete(1, 1, 2, 9)));

            Recorder rec;
            itch::ParseResult result = run(stream, rec);
            EXPECT_EQ(result.status, itch::ParseStatus::BadSide);
            EXPECT_EQ(result.frame_offset, frame_at);
            // 2 byte length prefix, then the side byte is at payload offset 19.
            EXPECT_EQ(result.error_offset, frame_at + 2 + 19);
            EXPECT_EQ(result.bytes_consumed, frame_at);
            EXPECT_EQ(rec.order, "S");
            EXPECT_TRUE(rec.adds.empty());
        }
    }
}

TEST(ParserErrors, InvalidPrintableIsReportedWithTheByteOffset) {
    const unsigned bad_flags[] = {'X', 0, 'y', 'n', ' '};
    for (std::size_t i = 0; i < 5; i++) {
        Bytes stream = framed(make_system_event(0, 0, 1, 'O'));
        append(stream, framed(make_delete(1, 1, 2, 9)));
        const std::size_t frame_at = stream.size();
        append(stream, framed(make_executed_with_price(1, 1, 1, 1, 1, 1, bad_flags[i], 5)));
        append(stream, framed(make_delete(1, 1, 3, 9)));

        Recorder rec;
        itch::ParseResult result = run(stream, rec);
        EXPECT_EQ(result.status, itch::ParseStatus::BadPrintable);
        EXPECT_EQ(result.frame_offset, frame_at);
        EXPECT_EQ(result.error_offset, frame_at + 2 + 31);
        EXPECT_EQ(rec.order, "SD");
        EXPECT_TRUE(rec.priced_executions.empty());
    }
}

TEST(ParserErrors, LengthIsCheckedBeforeFieldValues) {
    // Wrong length and a bad side byte: the length error wins, and nothing
    // reads past the short payload.
    Bytes payload(30, 0);
    payload[0] = 'A';
    payload[19] = 'X';
    Recorder rec;
    itch::ParseResult result = run(framed(payload), rec);
    EXPECT_EQ(result.status, itch::ParseStatus::BadLength);
}

// ================================================================================
// Truncation at every byte position
// ================================================================================

TEST(ParserTruncation, EveryKnownTypeCutAtEveryPosition) {
    std::vector<Bytes> payloads = all_known_payloads();
    Bytes unknown(30, 0);
    unknown[0] = 'H';
    payloads.push_back(unknown);

    for (std::size_t p = 0; p < payloads.size(); p++) {
        const Bytes frame = framed(payloads[p]);
        for (std::size_t cut = 0; cut < frame.size(); cut++) {
            Recorder rec;
            itch::ParseResult result = itch::parse_buffer(frame.data(), cut, rec);

            itch::ParseStatus expected = itch::ParseStatus::TruncatedPayload;
            if (cut == 0) {
                expected = itch::ParseStatus::EndOfBuffer;
            } else if (cut == 1) {
                expected = itch::ParseStatus::TruncatedHeader;
            }
            EXPECT_EQ(result.status, expected) << "type " << static_cast<char>(payloads[p][0]) << " cut " << cut;
            EXPECT_EQ(rec.total(), 0u) << "a cut message must never reach the handler";
            EXPECT_EQ(result.bytes_consumed, 0u);
            EXPECT_EQ(result.frame_offset, 0u);
            EXPECT_EQ(result.known_messages + result.unknown_messages, 0u);
        }
    }
}

TEST(ParserTruncation, StreamCutAtEveryPositionKeepsTheCompleteMessages) {
    const Bytes stream = all_known_stream();

    // Where each frame ends, computed from the payload sizes.
    std::vector<std::size_t> frame_ends;
    std::size_t end = 0;
    std::vector<Bytes> payloads = all_known_payloads();
    for (std::size_t i = 0; i < payloads.size(); i++) {
        end += 2 + payloads[i].size();
        frame_ends.push_back(end);
    }
    ASSERT_EQ(end, stream.size());

    for (std::size_t cut = 0; cut <= stream.size(); cut++) {
        Recorder rec;
        itch::ParseResult result = itch::parse_buffer(stream.data(), cut, rec);

        std::size_t whole_frames = 0;
        std::size_t consumed = 0;
        for (std::size_t i = 0; i < frame_ends.size(); i++) {
            if (frame_ends[i] <= cut) {
                whole_frames = i + 1;
                consumed = frame_ends[i];
            }
        }
        EXPECT_EQ(rec.total(), whole_frames) << "cut " << cut;
        EXPECT_EQ(result.bytes_consumed, consumed) << "cut " << cut;
        EXPECT_LE(result.bytes_consumed, cut);

        std::size_t left = cut - consumed;
        if (left == 0) {
            EXPECT_EQ(result.status, itch::ParseStatus::EndOfBuffer) << "cut " << cut;
        } else if (left == 1) {
            EXPECT_EQ(result.status, itch::ParseStatus::TruncatedHeader) << "cut " << cut;
        } else {
            EXPECT_EQ(result.status, itch::ParseStatus::TruncatedPayload) << "cut " << cut;
        }
    }
}

// ================================================================================
// No allocation
// ================================================================================

TEST(ParserMemory, ParsingDoesNotAllocate) {
    // Build a big stream first. Allocation here is fine and is not counted.
    Bytes stream;
    const Bytes one_round = all_known_stream();
    for (int i = 0; i < 500; i++) {
        append(stream, one_round);
    }
    append(stream, framed(Bytes(40, 'Z')));

    Counter counter;
    g_allocations.store(0);
    g_counting.store(true);
    itch::ParseResult result = itch::parse_buffer(stream.data(), stream.size(), counter);
    g_counting.store(false);

    EXPECT_EQ(g_allocations.load(), 0u);
    EXPECT_EQ(counter.calls, 9u * 500u);
    EXPECT_EQ(result.known_messages, 9u * 500u);
    EXPECT_EQ(result.unknown_messages, 1u);
}

// ================================================================================
// Random input, fixed seed, meant to run under AddressSanitizer
// ================================================================================

namespace {

// Facts that must hold for any input at all.
void check_invariants(const itch::ParseResult& result, std::size_t size, std::size_t handler_calls) {
    EXPECT_LE(result.bytes_consumed, size);
    EXPECT_LE(result.frame_offset, size);
    EXPECT_LE(result.error_offset, size);
    EXPECT_LE(result.bytes_consumed, result.frame_offset + 2);
    EXPECT_EQ(result.known_messages, handler_calls);

    std::uint64_t sum = 0;
    for (std::size_t i = 0; i < result.count_by_type.size(); i++) {
        sum += result.count_by_type[i];
    }
    EXPECT_EQ(sum, result.known_messages + result.unknown_messages);

    if (result.status == itch::ParseStatus::EndOfSession) {
        EXPECT_EQ(result.bytes_consumed + result.bytes_after_end, size);
    }
    if (result.status == itch::ParseStatus::EndOfBuffer) {
        EXPECT_EQ(result.bytes_consumed, size);
    }
}

Bytes random_valid_payload(std::mt19937_64& rng) {
    const char types[] = {'S', 'R', 'A', 'F', 'E', 'C', 'X', 'D', 'U', 'H', 'Z'};
    const std::size_t lengths[] = {12, 39, 36, 40, 31, 36, 23, 19, 35, 25, 7};
    std::size_t pick = static_cast<std::size_t>(rng() % 11);

    Bytes payload(lengths[pick], 0);
    for (std::size_t i = 0; i < payload.size(); i++) {
        payload[i] = static_cast<std::uint8_t>(rng() & 0xFF);
    }
    payload[0] = static_cast<std::uint8_t>(types[pick]);
    // Mostly valid side and printable bytes, so deeper code runs.
    if (types[pick] == 'A' || types[pick] == 'F') {
        payload[19] = static_cast<std::uint8_t>((rng() & 3) ? ((rng() & 1) ? 'B' : 'S') : (rng() & 0xFF));
    }
    if (types[pick] == 'C') {
        payload[31] = static_cast<std::uint8_t>((rng() & 3) ? ((rng() & 1) ? 'Y' : 'N') : (rng() & 0xFF));
    }
    return payload;
}

}  // namespace

TEST(ParserRandom, PureRandomBytes) {
    std::mt19937_64 rng(0xC0FFEEull);
    for (int round = 0; round < 20000; round++) {
        Bytes data(static_cast<std::size_t>(rng() % 400));
        for (std::size_t i = 0; i < data.size(); i++) {
            data[i] = static_cast<std::uint8_t>(rng() & 0xFF);
        }
        Recorder rec;
        itch::ParseResult result = run(data, rec);
        check_invariants(result, data.size(), rec.total());
    }
}

TEST(ParserRandom, RandomValidFramesThenDamaged) {
    std::mt19937_64 rng(0xBADC0DEull);
    for (int round = 0; round < 5000; round++) {
        Bytes stream;
        std::size_t frames = static_cast<std::size_t>(rng() % 12);
        for (std::size_t f = 0; f < frames; f++) {
            append(stream, framed(random_valid_payload(rng)));
        }
        if (rng() % 4 == 0) {
            stream.push_back(0);
            stream.push_back(0);
            append(stream, framed(random_valid_payload(rng)));
        }

        // Damage: flip a few bytes, then maybe cut it short.
        std::size_t flips = static_cast<std::size_t>(rng() % 4);
        for (std::size_t k = 0; k < flips && !stream.empty(); k++) {
            std::size_t at = static_cast<std::size_t>(rng() % stream.size());
            stream[at] = static_cast<std::uint8_t>(rng() & 0xFF);
        }
        if (!stream.empty() && rng() % 2 == 0) {
            stream.resize(static_cast<std::size_t>(rng() % (stream.size() + 1)));
        }

        Recorder rec;
        itch::ParseResult result = run(stream, rec);
        check_invariants(result, stream.size(), rec.total());
    }
}

TEST(ParserRandom, ParsingAtOddAddressesNeverReadsOutOfBounds) {
    // Exact-size heap blocks at every alignment, so ASan sees any read past
    // the end of the block.
    std::mt19937_64 rng(0x5EEDull);
    for (int round = 0; round < 3000; round++) {
        std::size_t size = static_cast<std::size_t>(rng() % 120);
        std::vector<std::uint8_t> block(size + 7);
        std::size_t shift = static_cast<std::size_t>(rng() % 8);
        std::size_t length = std::min(size, block.size() - shift);
        std::uint8_t* start = block.data() + shift;
        for (std::size_t i = 0; i < length; i++) {
            start[i] = static_cast<std::uint8_t>(rng() & 0xFF);
        }
        // Make the first byte a plausible length so the walker goes deeper.
        if (length >= 2) {
            start[0] = 0;
            start[1] = static_cast<std::uint8_t>(rng() % 50);
        }
        Counter counter;
        itch::ParseResult result = itch::parse_buffer(start, length, counter);
        EXPECT_LE(result.bytes_consumed, length);
    }
}
