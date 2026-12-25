// Local check tool, not a unit test. Loads a decoded ITCH file, applies every
// message to the reference book, and prints the error counts and book state.
//
//   itch_replay_ref <file> [max_bytes]
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "itch/parser.hpp"
#include "itch/reference_book.hpp"

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: itch_replay_ref <file> [max_bytes]\n");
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

    itch::ReferenceBook book;
    auto start = std::chrono::steady_clock::now();
    itch::ParseResult parsed = itch::parse_buffer(data.data(), data.size(), book);
    auto elapsed = std::chrono::steady_clock::now() - start;

    const itch::BookStats& stats = book.stats();
    std::printf("bytes loaded        : %zu\n", data.size());
    std::printf("parser status       : %s (stopped at offset %zu, %zu bytes not parsed)\n",
                itch::parse_status_text(parsed.status), parsed.frame_offset,
                data.size() - parsed.bytes_consumed);
    std::printf("messages parsed     : %llu known, %llu unknown\n",
                static_cast<unsigned long long>(parsed.known_messages),
                static_cast<unsigned long long>(parsed.unknown_messages));
    std::printf("book updates applied: %llu\n", static_cast<unsigned long long>(stats.applied));
    for (std::size_t i = 1; i < itch::kBookErrorKinds; i++) {
        std::printf("error %-30s: %llu\n", itch::book_error_text(static_cast<itch::BookError>(i)),
                    static_cast<unsigned long long>(stats.errors[i]));
    }
    std::printf("total errors        : %llu\n", static_cast<unsigned long long>(stats.total_errors()));
    std::printf("live orders         : %zu\n", book.live_orders());
    std::printf("symbols with a book : %zu\n", book.locates().size());
    std::printf("locked after update : %llu\n", static_cast<unsigned long long>(stats.locked_after_update));
    std::printf("crossed after update: %llu\n", static_cast<unsigned long long>(stats.crossed_after_update));
    std::printf("replay time         : %.1f ms\n",
                std::chrono::duration<double, std::milli>(elapsed).count());
    return 0;
}
