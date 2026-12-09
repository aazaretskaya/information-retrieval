#pragma once
#include "original_index.h"

namespace lab11 {

enum Codec { CODEC_VB, CODEC_GAMMA };

inline const char* codec_name(Codec c) { return c == CODEC_VB ? "vb" : "gamma"; }
inline bool parse_codec(const char* s, Codec& c) {
    if (!strcmp(s, "vb")) { c = CODEC_VB; return true; }
    if (!strcmp(s, "gamma")) { c = CODEC_GAMMA; return true; }
    return false;
}

// Variable Byte из лекции: семь информационных бит; старший бит равен 1 у последнего байта числа.
inline void vb_put(Vec<unsigned char>& out, uint32_t value) {
    unsigned char parts[5];
    int n = 0;
    do { parts[n++] = static_cast<unsigned char>(value & 0x7F); value >>= 7; } while (value);
    for (int i = n - 1; i >= 0; i--) out.push(static_cast<unsigned char>(parts[i] | (i == 0 ? 0x80 : 0)));
}

inline bool vb_get(const unsigned char*& p, const unsigned char* end, uint32_t& value) {
    uint64_t v = 0;
    int bytes = 0;
    while (p < end && bytes < 5) {
        unsigned char b = *p++;
        v = (v << 7) | (b & 0x7F);
        bytes++;
        if (b & 0x80) {
            if (v == 0 || v > 0xFFFFFFFFULL) return false;
            value = static_cast<uint32_t>(v);
            return true;
        }
    }
    return false;
}

class BitWriter {
public:
    void bit(unsigned value) {
        current_ |= static_cast<unsigned char>((value & 1U) << (7 - used_));
        used_++;
        bits_++;
        if (used_ == 8) flush_byte();
    }
    void finish() { if (used_) flush_byte(); }
    uint64_t bits() const { return bits_; }
    const Vec<unsigned char>& bytes() const { return bytes_; }
private:
    void flush_byte() { bytes_.push(current_); current_ = 0; used_ = 0; }
    Vec<unsigned char> bytes_;
    unsigned char current_ = 0;
    unsigned used_ = 0;
    uint64_t bits_ = 0;
};

class BitReader {
public:
    BitReader(const unsigned char* data, size_t bytes) : data_(data), total_(bytes * 8) {}
    bool bit(unsigned& value) {
        if (position_ >= total_) return false;
        value = (data_[position_ / 8] >> (7 - position_ % 8)) & 1U;
        position_++;
        return true;
    }
private:
    const unsigned char* data_;
    size_t total_;
    size_t position_ = 0;
};

inline void gamma_put(BitWriter& writer, uint32_t value) {
    unsigned length = 0;
    for (uint32_t t = value; t > 1; t >>= 1) length++;
    for (unsigned i = 0; i < length; i++) writer.bit(1);
    writer.bit(0);
    for (int i = static_cast<int>(length) - 1; i >= 0; i--) writer.bit((value >> i) & 1U);
}

inline bool gamma_get(BitReader& reader, uint32_t& value) {
    unsigned length = 0, b = 0;
    while (true) {
        if (!reader.bit(b)) return false;
        if (!b) break;
        if (++length >= 32) return false;
    }
    uint64_t v = 1;
    for (unsigned i = 0; i < length; i++) {
        if (!reader.bit(b)) return false;
        v = (v << 1) | b;
    }
    value = static_cast<uint32_t>(v);
    return true;
}

inline bool encode_postings(const Vec<uint32_t>& docs, Codec codec, Vec<unsigned char>& encoded, uint64_t* exact_bits = nullptr) {
    encoded.clear();
    uint32_t previous = 0;
    if (codec == CODEC_VB) {
        for (size_t i = 0; i < docs.size(); i++) {
            if (i && docs[i] <= previous) return false;
            uint32_t gap = i == 0 ? docs[i] + 1U : docs[i] - previous;
            if (!gap) return false;
            vb_put(encoded, gap);
            previous = docs[i];
        }
        if (exact_bits) *exact_bits = encoded.size() * 8;
    } else {
        BitWriter writer;
        for (size_t i = 0; i < docs.size(); i++) {
            if (i && docs[i] <= previous) return false;
            uint32_t gap = i == 0 ? docs[i] + 1U : docs[i] - previous;
            if (!gap) return false;
            gamma_put(writer, gap);
            previous = docs[i];
        }
        if (exact_bits) *exact_bits = writer.bits();
        writer.finish();
        encoded.append(writer.bytes().data(), writer.bytes().size());
    }
    return true;
}

inline bool decode_postings(const unsigned char* data, size_t bytes, uint32_t count, Codec codec, Vec<uint32_t>& docs) {
    docs.clear(); docs.reserve(count);
    uint32_t previous = 0;
    if (codec == CODEC_VB) {
        const unsigned char* p = data;
        const unsigned char* end = data + bytes;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t gap = 0;
            if (!vb_get(p, end, gap)) return false;
            uint64_t value = i == 0 ? static_cast<uint64_t>(gap - 1U) : static_cast<uint64_t>(previous) + gap;
            if (value > 0xFFFFFFFFULL || (i && value <= previous)) return false;
            previous = static_cast<uint32_t>(value); docs.push(previous);
        }
        return p == end;
    }
    BitReader reader(data, bytes);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t gap = 0;
        if (!gamma_get(reader, gap) || !gap) return false;
        uint64_t value = i == 0 ? static_cast<uint64_t>(gap - 1U) : static_cast<uint64_t>(previous) + gap;
        if (value > 0xFFFFFFFFULL || (i && value <= previous)) return false;
        previous = static_cast<uint32_t>(value); docs.push(previous);
    }
    return true;
}

inline uint16_t common_prefix(const char* a, uint16_t an, const char* b, uint16_t bn) {
    uint16_t n = an < bn ? an : bn;
    uint16_t i = 0;
    while (i < n && a[i] == b[i]) i++;
    return i;
}

}  // namespace lab11

