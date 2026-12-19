/**
 * @file Unzip.cpp
 * @brief ZIP central directory, raw inflate and CRC-32.
 *
 * The inflater follows the canonical decoder of RFC 1951 (in the manner of
 * zlib's contrib/puff): Huffman codes decoded bit by bit from code counts and
 * sorted symbols. Slower than a table-driven decoder, but short and easy to
 * check, and a release asset of two megabytes is inflated in milliseconds.
 */

#include "Unzip.h"

#include <array>
#include <cstring>

namespace lv::zip {
namespace {

// --- Inflate ----------------------------------------------------------------

constexpr int kMaxBits = 15;       ///< Longest code in deflate.
constexpr int kMaxLitLen = 286;    ///< Literal/length codes that may occur (288 in the fixed code).
constexpr int kMaxDist = 30;       ///< Distance codes.
constexpr int kFixedLitLen = 288;  ///< Literal/length codes of the fixed code.

/// Canonical Huffman code: how many codes of each length, and the symbols sorted by code.
struct Huffman {
    std::array<std::uint16_t, kMaxBits + 1> count{};
    std::array<std::uint16_t, kFixedLitLen> symbol{};
};

class Inflater {
public:
    Inflater(std::string_view in, std::string& out, std::size_t maxSize)
        : in_(in), out_(out), limit_(out.size() + maxSize) {}

    bool Run() {
        bool last = false;
        do {
            last = Bits(1) != 0;
            const int type = Bits(2);
            bool ok = false;
            switch (type) {
            case 0: ok = Stored(); break;
            case 1: ok = Fixed(); break;
            case 2: ok = Dynamic(); break;
            default: ok = false; break;  // 3 is reserved
            }
            if (!ok || overrun_) return false;
        } while (!last);
        return true;
    }

private:
    /// Takes @p need bits (up to 16), least significant first.
    int Bits(int need) {
        std::uint32_t value = bitBuffer_;
        while (bitCount_ < need) {
            if (pos_ >= in_.size()) {
                overrun_ = true;
                return 0;
            }
            value |= static_cast<std::uint32_t>(static_cast<unsigned char>(in_[pos_++])) << bitCount_;
            bitCount_ += 8;
        }
        bitBuffer_ = value >> need;
        bitCount_ -= need;
        return static_cast<int>(value & ((1u << need) - 1u));
    }

    bool Stored() {
        // The rest of the current byte is padding
        bitBuffer_ = 0;
        bitCount_ = 0;
        if (in_.size() - pos_ < 4) return false;
        const auto byte = [&](std::size_t i) { return static_cast<unsigned>(static_cast<unsigned char>(in_[pos_ + i])); };
        const unsigned length = byte(0) | (byte(1) << 8);
        const unsigned check = byte(2) | (byte(3) << 8);
        pos_ += 4;
        if (length != (~check & 0xFFFFu)) return false;
        if (in_.size() - pos_ < length || out_.size() + length > limit_) return false;
        out_.append(in_.data() + pos_, length);
        pos_ += length;
        return true;
    }

    /// Next symbol of @p h; negative when the input ends or the code is not in @p h.
    int Decode(const Huffman& h) {
        int code = 0;   // bits read so far
        int first = 0;  // first code of the current length
        int index = 0;  // index of that code in symbol
        for (int len = 1; len <= kMaxBits; ++len) {
            code |= Bits(1);
            if (overrun_) return -1;
            const int count = h.count[len];
            if (code - count < first) return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return -2;
    }

    /**
     * @brief Builds a code from the length of each symbol's code.
     * @return 0 for a complete code, > 0 for an incomplete one, < 0 for an over-subscribed one.
     */
    static int Construct(Huffman& h, const std::uint16_t* length, int n) {
        h.count.fill(0);
        for (int s = 0; s < n; ++s) ++h.count[length[s]];
        if (h.count[0] == n) return 0;  // no codes: complete, but decoding fails

        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= h.count[len];
            if (left < 0) return left;
        }
        std::array<std::uint16_t, kMaxBits + 2> offset{};
        for (int len = 1; len <= kMaxBits; ++len)
            offset[len + 1] = static_cast<std::uint16_t>(offset[len] + h.count[len]);
        for (int s = 0; s < n; ++s)
            if (length[s] != 0) h.symbol[offset[length[s]]++] = static_cast<std::uint16_t>(s);
        return left;
    }

    bool Codes(const Huffman& lengthCode, const Huffman& distCode) {
        static constexpr std::uint16_t kLengthBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,
                                                          15, 17, 19, 23, 27, 31, 35, 43, 51,  59,
                                                          67, 83, 99, 115, 131, 163, 195, 227, 258};
        static constexpr std::uint8_t kLengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                          2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static constexpr std::uint16_t kDistBase[30] = {1,    2,    3,    4,    5,    7,     9,     13,
                                                        17,   25,   33,   49,   65,   97,    129,   193,
                                                        257,  385,  513,  769,  1025, 1537,  2049,  3073,
                                                        4097, 6145, 8193, 12289, 16385, 24577};
        static constexpr std::uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                                        6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        for (;;) {
            int symbol = Decode(lengthCode);
            if (symbol < 0) return false;
            if (symbol < 256) {
                if (out_.size() >= limit_) return false;
                out_.push_back(static_cast<char>(symbol));
                continue;
            }
            if (symbol == 256) return true;  // end of block

            symbol -= 257;
            if (symbol >= 29) return false;
            const std::size_t length = kLengthBase[symbol] + static_cast<std::size_t>(Bits(kLengthExtra[symbol]));
            const int d = Decode(distCode);
            if (d < 0 || d >= 30) return false;
            const std::size_t distance = kDistBase[d] + static_cast<std::size_t>(Bits(kDistExtra[d]));
            if (overrun_) return false;
            // Only back into this entry's own output (a fresh string: no preset dictionary)
            if (distance > out_.size() - start_ || out_.size() + length > limit_) return false;
            // Byte by byte: the source may overlap what is being written
            std::size_t from = out_.size() - distance;
            for (std::size_t i = 0; i < length; ++i) out_.push_back(out_[from + i]);
        }
    }

    bool Fixed() {
        static const auto codes = [] {
            std::pair<Huffman, Huffman> c;
            std::uint16_t lengths[kFixedLitLen];
            int s = 0;
            for (; s < 144; ++s) lengths[s] = 8;
            for (; s < 256; ++s) lengths[s] = 9;
            for (; s < 280; ++s) lengths[s] = 7;
            for (; s < kFixedLitLen; ++s) lengths[s] = 8;
            Construct(c.first, lengths, kFixedLitLen);
            for (s = 0; s < kMaxDist; ++s) lengths[s] = 5;
            Construct(c.second, lengths, kMaxDist);
            return c;
        }();
        return Codes(codes.first, codes.second);
    }

    bool Dynamic() {
        static constexpr std::uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        const int nlen = Bits(5) + 257;
        const int ndist = Bits(5) + 1;
        const int ncode = Bits(4) + 4;
        if (overrun_ || nlen > kMaxLitLen || ndist > kMaxDist) return false;

        std::uint16_t lengths[kMaxLitLen + kMaxDist]{};
        for (int i = 0; i < ncode; ++i) lengths[kOrder[i]] = static_cast<std::uint16_t>(Bits(3));
        if (overrun_) return false;

        Huffman lengthCode;
        Huffman distCode;
        if (Construct(lengthCode, lengths, 19) != 0) return false;  // must be complete

        int index = 0;
        while (index < nlen + ndist) {
            int symbol = Decode(lengthCode);
            if (symbol < 0) return false;
            if (symbol < 16) {
                lengths[index++] = static_cast<std::uint16_t>(symbol);
                continue;
            }
            std::uint16_t value = 0;
            int repeat = 0;
            if (symbol == 16) {
                if (index == 0) return false;  // nothing to repeat
                value = lengths[index - 1];
                repeat = 3 + Bits(2);
            } else if (symbol == 17) {
                repeat = 3 + Bits(3);
            } else {
                repeat = 11 + Bits(7);
            }
            if (overrun_ || index + repeat > nlen + ndist) return false;
            while (repeat-- > 0) lengths[index++] = value;
        }
        if (lengths[256] == 0) return false;  // no end-of-block code

        // An incomplete code is allowed only with a single code of length one
        int err = Construct(lengthCode, lengths, nlen);
        if (err < 0 || (err > 0 && nlen - lengthCode.count[0] != 1)) return false;
        err = Construct(distCode, lengths + nlen, ndist);
        if (err < 0 || (err > 0 && ndist - distCode.count[0] != 1)) return false;
        return Codes(lengthCode, distCode);
    }

    std::string_view in_;
    std::size_t      pos_ = 0;
    std::uint32_t    bitBuffer_ = 0;
    int              bitCount_ = 0;
    bool             overrun_ = false;
    std::string&     out_;
    std::size_t      start_ = out_.size();
    std::size_t      limit_;
};

// --- ZIP --------------------------------------------------------------------

constexpr std::uint32_t kLocalSignature = 0x04034b50;
constexpr std::uint32_t kCentralSignature = 0x02014b50;
constexpr std::uint32_t kEndSignature = 0x06054b50;
constexpr std::size_t kLocalHeaderSize = 30;
constexpr std::size_t kCentralHeaderSize = 46;
constexpr std::size_t kEndSize = 22;

std::uint16_t Read16(std::string_view d, std::size_t at) {
    return static_cast<std::uint16_t>(static_cast<unsigned char>(d[at]) |
                                      (static_cast<unsigned char>(d[at + 1]) << 8));
}

std::uint32_t Read32(std::string_view d, std::size_t at) {
    return static_cast<std::uint32_t>(Read16(d, at)) | (static_cast<std::uint32_t>(Read16(d, at + 2)) << 16);
}

char LowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

/// Path with '/' as separator; PowerShell's Compress-Archive wrote '\' up to version 5.1.
std::string NormalizedName(std::string_view name) {
    std::string n(name);
    for (char& c : n)
        if (c == '\\') c = '/';
    return n;
}

}  // namespace

std::uint32_t Crc32(std::string_view data) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t crc = 0xFFFFFFFFu;
    for (char ch : data) crc = table[(crc ^ static_cast<unsigned char>(ch)) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

bool Inflate(std::string_view in, std::string& out, std::size_t maxSize) {
    return Inflater(in, out, maxSize).Run();
}

bool Archive::Open(std::string_view data, std::wstring& error) {
    data_ = data;
    entries_.clear();

    // The end record is the last thing in the file, followed only by a comment of up to 64 KB
    if (data.size() < kEndSize) {
        error = L"The download is no ZIP archive (too short).";
        return false;
    }
    std::size_t end = std::string_view::npos;
    const std::size_t lowest = data.size() > kEndSize + 0xFFFF ? data.size() - kEndSize - 0xFFFF : 0;
    for (std::size_t at = data.size() - kEndSize + 1; at-- > lowest;) {
        if (Read32(data, at) == kEndSignature && at + kEndSize + Read16(data, at + 20) == data.size()) {
            end = at;
            break;
        }
    }
    if (end == std::string_view::npos) {
        error = L"The download is no ZIP archive (no end of central directory).";
        return false;
    }
    const std::uint16_t count = Read16(data, end + 10);
    const std::uint32_t directorySize = Read32(data, end + 12);
    const std::uint32_t directoryOffset = Read32(data, end + 16);
    if (Read16(data, end + 4) != 0 || Read16(data, end + 6) != 0 || count != Read16(data, end + 8)) {
        error = L"Archives split over several files are not supported.";
        return false;
    }
    if (count == 0xFFFF || directorySize == 0xFFFFFFFFu || directoryOffset == 0xFFFFFFFFu) {
        error = L"ZIP64 archives are not supported.";
        return false;
    }
    if (static_cast<std::uint64_t>(directoryOffset) + directorySize > end) {
        error = L"The ZIP archive is damaged (central directory out of range).";
        return false;
    }

    std::size_t at = directoryOffset;
    for (std::uint16_t i = 0; i < count; ++i) {
        if (at + kCentralHeaderSize > end || Read32(data, at) != kCentralSignature) {
            error = L"The ZIP archive is damaged (central directory).";
            return false;
        }
        const std::uint16_t flags = Read16(data, at + 8);
        const std::size_t nameLength = Read16(data, at + 28);
        const std::size_t extraLength = Read16(data, at + 30);
        const std::size_t commentLength = Read16(data, at + 32);
        if (at + kCentralHeaderSize + nameLength + extraLength + commentLength > end) {
            error = L"The ZIP archive is damaged (central directory).";
            return false;
        }
        Entry e;
        e.method = Read16(data, at + 10);
        e.crc = Read32(data, at + 16);
        e.packedSize = Read32(data, at + 20);
        e.size = Read32(data, at + 24);
        e.headerOffset = Read32(data, at + 42);
        e.name = NormalizedName(data.substr(at + kCentralHeaderSize, nameLength));
        if (flags & 0x0001) {
            error = L"Encrypted ZIP archives are not supported.";
            return false;
        }
        entries_.push_back(std::move(e));
        at += kCentralHeaderSize + nameLength + extraLength + commentLength;
    }
    return true;
}

const Entry* Archive::Find(std::string_view name) const {
    const std::string wanted = NormalizedName(name);
    for (const Entry& e : entries_) {
        if (e.name.size() != wanted.size()) continue;
        bool same = true;
        for (std::size_t i = 0; i < wanted.size() && same; ++i) same = LowerAscii(e.name[i]) == LowerAscii(wanted[i]);
        if (same) return &e;
    }
    return nullptr;
}

bool Archive::Extract(const Entry& entry, std::string& out, std::wstring& error) const {
    out.clear();
    const std::uint64_t at = entry.headerOffset;
    if (at + kLocalHeaderSize > data_.size() || Read32(data_, static_cast<std::size_t>(at)) != kLocalSignature) {
        error = L"The ZIP archive is damaged (local header).";
        return false;
    }
    // The local header has lengths of its own; name and extra field may differ from the central directory
    const std::size_t base = static_cast<std::size_t>(at);
    const std::uint64_t begin = at + kLocalHeaderSize + Read16(data_, base + 26) + Read16(data_, base + 28);
    if (begin + entry.packedSize > data_.size()) {
        error = L"The ZIP archive is damaged (entry out of range).";
        return false;
    }
    const std::string_view packed = data_.substr(static_cast<std::size_t>(begin), static_cast<std::size_t>(entry.packedSize));

    switch (entry.method) {
    case 0:
        out.assign(packed);
        break;
    case 8:
        out.reserve(static_cast<std::size_t>(entry.size));
        if (!Inflate(packed, out, static_cast<std::size_t>(entry.size))) {
            error = L"The ZIP archive is damaged (deflate data).";
            return false;
        }
        break;
    default:
        error = L"Compression method " + std::to_wstring(entry.method) + L" is not supported.";
        return false;
    }
    if (out.size() != entry.size || Crc32(out) != entry.crc) {
        error = L"The ZIP archive is damaged (size or CRC-32 does not match).";
        return false;
    }
    return true;
}

}  // namespace lv::zip
