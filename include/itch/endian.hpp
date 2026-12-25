#pragma once
// Reads big-endian integers from a byte pointer.
//
// Each read copies the bytes into a local integer with memcpy and then swaps
// them. We never cast the buffer pointer to a wider type, because that is
// undefined behavior for unaligned or differently typed memory. The compiler
// turns a fixed size memcpy into a single load, so this costs nothing.
#include <bit>
#include <cstdint>
#include <cstring>

#include <intrin.h>

namespace itch {

static_assert(std::endian::native == std::endian::little,
              "the byte swaps below assume a little endian host");

inline std::uint16_t load_be16(const std::uint8_t* p) {
    std::uint16_t value;
    std::memcpy(&value, p, sizeof(value));
    return _byteswap_ushort(value);
}

inline std::uint32_t load_be32(const std::uint8_t* p) {
    std::uint32_t value;
    std::memcpy(&value, p, sizeof(value));
    return _byteswap_ulong(value);
}

inline std::uint64_t load_be64(const std::uint8_t* p) {
    std::uint64_t value;
    std::memcpy(&value, p, sizeof(value));
    return _byteswap_uint64(value);
}

// ITCH timestamps are 48 bits (6 bytes). Place them in the low six bytes of an
// 8 byte big-endian field, then read that as a normal 64 bit value.
inline std::uint64_t load_be48(const std::uint8_t* p) {
    std::uint8_t padded[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    std::memcpy(padded + 2, p, 6);
    return load_be64(padded);
}

}  // namespace itch
