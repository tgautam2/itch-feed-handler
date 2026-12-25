#include "itch/parser.hpp"

namespace itch {

const char* parse_status_text(ParseStatus status) {
    switch (status) {
        case ParseStatus::EndOfBuffer:
            return "end of buffer, no end-of-session marker";
        case ParseStatus::EndOfSession:
            return "end-of-session marker found";
        case ParseStatus::TruncatedHeader:
            return "cut off inside the 2 byte length";
        case ParseStatus::TruncatedPayload:
            return "cut off inside a message payload";
        case ParseStatus::BadLength:
            return "known message type with the wrong length";
        case ParseStatus::BadSide:
            return "add order side is not B or S";
        case ParseStatus::BadPrintable:
            return "printable flag is not Y or N";
    }
    return "unknown status";
}

}  // namespace itch
