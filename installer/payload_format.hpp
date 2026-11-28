#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace storygraph::installer {

constexpr char kPayloadMagic[4] = {'S', 'G', 'P', 'K'};
constexpr char kRawPayloadMagic[4] = {'S', 'G', 'P', 'R'};

inline void append_u32(std::vector<uint8_t>& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    }
}

inline void append_u64(std::vector<uint8_t>& out, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    }
}

inline bool read_u32(const uint8_t* data, size_t size, size_t& offset, uint32_t& out) {
    if (offset + 4 > size) return false;
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        v |= static_cast<uint32_t>(data[offset + i]) << (i * 8);
    }
    offset += 4;
    out = v;
    return true;
}

inline bool read_u64(const uint8_t* data, size_t size, size_t& offset, uint64_t& out) {
    if (offset + 8 > size) return false;
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(data[offset + i]) << (i * 8);
    }
    offset += 8;
    out = v;
    return true;
}

} // namespace storygraph::installer
