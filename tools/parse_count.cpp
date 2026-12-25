// Local check tool, not a unit test. Loads a decoded (not gzipped) ITCH file
// into memory, parses it, and prints the count per message type.
//
//   itch_parse_count <file> [max_bytes]
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "itch/parser.hpp"

namespace {

// Counts calls and keeps nothing.
struct CountingHandler {
    void on_system_event(const itch::SystemEvent&) {}
    void on_stock_directory(const itch::StockDirectory&) {}
    void on_add_order(const itch::AddOrder&) {}
    void on_order_executed(const itch::OrderExecuted&) {}
    void on_order_executed_with_price(const itch::OrderExecutedWithPrice&) {}
    void on_order_cancel(const itch::OrderCancel&) {}
    void on_order_delete(const itch::OrderDelete&) {}
    void on_order_replace(const itch::OrderReplace&) {}
};

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: itch_parse_count <file> [max_bytes]\n");
        return 2;
    }
    std::size_t limit = ~static_cast<std::size_t>(0);
    if (argc >= 3) {
        limit = static_cast<std::size_t>(std::strtoull(argv[2], nullptr, 10));
    }

    std::FILE* file = nullptr;
    if (fopen_s(&file, argv[1], "rb") != 0 || file == nullptr) {
        std::printf("cannot open %s\n", argv[1]);
        return 2;
    }
    std::vector<std::uint8_t> data;
    std::vector<std::uint8_t> chunk(1 << 20);
    while (data.size() < limit) {
        std::size_t want = std::min(chunk.size(), limit - data.size());
        std::size_t got = std::fread(chunk.data(), 1, want, file);
        if (got == 0) {
            break;
        }
        data.insert(data.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(got));
    }
    std::fclose(file);

    CountingHandler handler;
    auto start = std::chrono::steady_clock::now();
    itch::ParseResult result = itch::parse_buffer(data.data(), data.size(), handler);
    auto elapsed = std::chrono::steady_clock::now() - start;

    std::printf("bytes loaded     : %zu\n", data.size());
    std::printf("status           : %s\n", itch::parse_status_text(result.status));
    std::printf("bytes consumed   : %zu\n", result.bytes_consumed);
    std::printf("stopped at offset: %zu\n", result.frame_offset);
    std::printf("bytes not parsed : %zu\n", data.size() - result.bytes_consumed);
    std::printf("known messages   : %llu\n", static_cast<unsigned long long>(result.known_messages));
    std::printf("unknown messages : %llu\n", static_cast<unsigned long long>(result.unknown_messages));
    for (std::size_t t = 0; t < result.count_by_type.size(); t++) {
        if (result.count_by_type[t] != 0) {
            std::printf("  type %c : %llu\n", static_cast<char>(t),
                        static_cast<unsigned long long>(result.count_by_type[t]));
        }
    }
    std::printf("parse time       : %.1f ms\n", std::chrono::duration<double, std::milli>(elapsed).count());
    return 0;
}
