#include "shell/ZipEntry.h"

#include <algorithm>
#include <array>

namespace bl::shell {

namespace {

// --- Deflate (RFC 1951), after the reference decoder of zlib's contrib/puff ----------------------

// Bits, least significant first (RFC 1951 3.1.1). Fewer than 8 are held between calls.
class Bits {
public:
    Bits(const std::uint8_t* data, std::size_t size) : m_data(data), m_size(size) {}

    // The next `count` bits (at most 16); false at the end of the data.
    bool take(int count, std::uint32_t& value) {
        while (m_held < count) {
            if (m_next == m_size) {
                return false;
            }
            m_buffer |= static_cast<std::uint32_t>(m_data[m_next++]) << m_held;
            m_held += 8;
        }
        value = m_buffer & ((1u << count) - 1u);
        m_buffer >>= count;
        m_held -= count;
        return true;
    }

    // `count` whole bytes from the next byte boundary on (stored blocks).
    bool bytes(std::size_t count, const std::uint8_t*& at) {
        m_buffer = 0;
        m_held = 0;
        if (count > m_size - m_next) {
            return false;
        }
        at = m_data + m_next;
        m_next += count;
        return true;
    }

private:
    const std::uint8_t* m_data;
    std::size_t m_size;
    std::size_t m_next = 0;
    std::uint32_t m_buffer = 0;
    int m_held = 0;
};

constexpr int kMaxBits = 15;

// A canonical Huffman code: how many codes of each length, and the symbols in code order.
struct Huffman {
    std::array<std::uint16_t, kMaxBits + 1> count{};
    std::array<std::uint16_t, 288> symbol{};
};

// From the code length of each of `n` symbols (at most 288, each at most 15). False when the
// lengths ask for more codes than there are; fewer is allowed (a code that is not there then
// fails when it is read).
bool build(Huffman& code, const std::uint8_t* lengths, int n) {
    code.count.fill(0);
    for (int s = 0; s < n; ++s) {
        ++code.count[lengths[s]];
    }
    int left = 1;
    for (int length = 1; length <= kMaxBits; ++length) {
        left = 2 * left - code.count[length];
        if (left < 0) {
            return false;
        }
    }
    std::array<std::uint16_t, kMaxBits + 1> offset{};
    for (int length = 1; length < kMaxBits; ++length) {
        offset[length + 1] = static_cast<std::uint16_t>(offset[length] + code.count[length]);
    }
    for (int s = 0; s < n; ++s) {
        if (lengths[s] != 0) {
            code.symbol[offset[lengths[s]]++] = static_cast<std::uint16_t>(s);
        }
    }
    return true;
}

// The next symbol; -1 at the end of the data or for a code that is not there.
int decode(Bits& bits, const Huffman& code) {
    int value = 0; // the bits so far
    int first = 0; // the first code of this length
    int index = 0; // where the symbols of this length start
    for (int length = 1; length <= kMaxBits; ++length) {
        std::uint32_t bit = 0;
        if (!bits.take(1, bit)) {
            return -1;
        }
        value |= static_cast<int>(bit);
        const int count = code.count[length];
        if (value - count < first) {
            return code.symbol[static_cast<std::size_t>(index + (value - first))];
        }
        index += count;
        first = (first + count) << 1;
        value <<= 1;
    }
    return -1;
}

constexpr std::array<std::uint16_t, 29> kLengthBase{3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                                    31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::array<std::uint8_t, 29> kLengthExtra{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                    2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr std::array<std::uint16_t, 30> kDistanceBase{1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                                      193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr std::array<std::uint8_t, 30> kDistanceExtra{0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                                      6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

// The literals and copies of one block, up to its end.
bool codes(Bits& bits, std::vector<std::uint8_t>& out, const Huffman& lengths, const Huffman& distances, std::size_t limit) {
    for (;;) {
        int symbol = decode(bits, lengths);
        if (symbol < 0) {
            return false;
        }
        if (symbol < 256) {
            if (out.size() >= limit) {
                return false;
            }
            out.push_back(static_cast<std::uint8_t>(symbol));
            continue;
        }
        if (symbol == 256) {
            return true;
        }
        symbol -= 257;
        if (symbol >= static_cast<int>(kLengthBase.size())) {
            return false;
        }
        std::uint32_t extra = 0;
        if (!bits.take(kLengthExtra[static_cast<std::size_t>(symbol)], extra)) {
            return false;
        }
        const std::size_t length = kLengthBase[static_cast<std::size_t>(symbol)] + extra;
        const int d = decode(bits, distances);
        if (d < 0 || d >= static_cast<int>(kDistanceBase.size()) || !bits.take(kDistanceExtra[static_cast<std::size_t>(d)], extra)) {
            return false;
        }
        const std::size_t distance = kDistanceBase[static_cast<std::size_t>(d)] + extra;
        if (distance > out.size() || length > limit - out.size()) {
            return false;
        }
        // Byte by byte: a copy may overlap what it is making (a run).
        const std::size_t from = out.size() - distance;
        out.reserve(out.size() + length);
        for (std::size_t i = 0; i < length; ++i) {
            const std::uint8_t byte = out[from + i];
            out.push_back(byte);
        }
    }
}

bool stored(Bits& bits, std::vector<std::uint8_t>& out, std::size_t limit) {
    const std::uint8_t* header = nullptr;
    if (!bits.bytes(4, header)) {
        return false;
    }
    const std::size_t length = header[0] | (header[1] << 8);
    const std::size_t check = header[2] | (header[3] << 8);
    const std::uint8_t* at = nullptr;
    if (length != (~check & 0xffffu) || length > limit - out.size() || !bits.bytes(length, at)) {
        return false;
    }
    out.insert(out.end(), at, at + length);
    return true;
}

struct Fixed {
    Huffman lengths;
    Huffman distances;
};

const Fixed& fixedCodes() {
    static const Fixed codes = [] {
        Fixed made;
        std::array<std::uint8_t, 288> lengths{};
        std::fill(lengths.begin(), lengths.begin() + 144, std::uint8_t{8});
        std::fill(lengths.begin() + 144, lengths.begin() + 256, std::uint8_t{9});
        std::fill(lengths.begin() + 256, lengths.begin() + 280, std::uint8_t{7});
        std::fill(lengths.begin() + 280, lengths.end(), std::uint8_t{8});
        build(made.lengths, lengths.data(), 288);
        lengths.fill(5);
        build(made.distances, lengths.data(), 30);
        return made;
    }();
    return codes;
}

bool dynamic(Bits& bits, std::vector<std::uint8_t>& out, std::size_t limit) {
    std::uint32_t value = 0;
    if (!bits.take(5, value)) {
        return false;
    }
    const int nLengths = static_cast<int>(value) + 257;
    if (!bits.take(5, value)) {
        return false;
    }
    const int nDistances = static_cast<int>(value) + 1;
    if (!bits.take(4, value)) {
        return false;
    }
    const int nCodes = static_cast<int>(value) + 4;
    if (nLengths > 286 || nDistances > 30) {
        return false;
    }

    // The code lengths are themselves coded.
    static constexpr std::array<std::uint8_t, 19> kOrder{16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    std::array<std::uint8_t, 286 + 30> lengths{};
    for (int i = 0; i < nCodes; ++i) {
        if (!bits.take(3, value)) {
            return false;
        }
        lengths[kOrder[static_cast<std::size_t>(i)]] = static_cast<std::uint8_t>(value);
    }
    Huffman lengthCode;
    if (!build(lengthCode, lengths.data(), 19)) {
        return false;
    }
    int index = 0;
    while (index < nLengths + nDistances) {
        const int symbol = decode(bits, lengthCode);
        if (symbol < 0) {
            return false;
        }
        if (symbol < 16) {
            lengths[static_cast<std::size_t>(index++)] = static_cast<std::uint8_t>(symbol);
            continue;
        }
        std::uint8_t repeated = 0;
        int times = 0;
        if (symbol == 16) { // the length before, 3 to 6 times
            if (index == 0 || !bits.take(2, value)) {
                return false;
            }
            repeated = lengths[static_cast<std::size_t>(index - 1)];
            times = 3 + static_cast<int>(value);
        } else if (symbol == 17) { // no code, 3 to 10 times
            if (!bits.take(3, value)) {
                return false;
            }
            times = 3 + static_cast<int>(value);
        } else { // no code, 11 to 138 times
            if (!bits.take(7, value)) {
                return false;
            }
            times = 11 + static_cast<int>(value);
        }
        if (index + times > nLengths + nDistances) {
            return false;
        }
        while (times-- > 0) {
            lengths[static_cast<std::size_t>(index++)] = repeated;
        }
    }
    if (lengths[256] == 0) { // no end of block
        return false;
    }
    Huffman literalCode;
    Huffman distanceCode;
    if (!build(literalCode, lengths.data(), nLengths) || !build(distanceCode, lengths.data() + nLengths, nDistances)) {
        return false;
    }
    return codes(bits, out, literalCode, distanceCode, limit);
}

// --- ZIP (APPNOTE.TXT 4.3) -----------------------------------------------------------------------

std::uint16_t u16(const std::uint8_t* at) { return static_cast<std::uint16_t>(at[0] | (at[1] << 8)); }

std::uint32_t u32(const std::uint8_t* at) {
    return static_cast<std::uint32_t>(at[0]) | (static_cast<std::uint32_t>(at[1]) << 8) | (static_cast<std::uint32_t>(at[2]) << 16) |
           (static_cast<std::uint32_t>(at[3]) << 24);
}

constexpr std::uint32_t kEndSignature = 0x06054b50;
constexpr std::uint32_t kEntrySignature = 0x02014b50;
constexpr std::uint32_t kLocalSignature = 0x04034b50;
constexpr std::size_t kEndSize = 22;            // the end record without its comment
constexpr std::size_t kEntrySize = 46;          // an entry of the central directory without its name
constexpr std::size_t kLocalSize = 30;          // a local header without its name
constexpr std::uint32_t kDirectoryLimit = 16u << 20; // far more than a native file has

} // namespace

bool inflate(const std::uint8_t* data, std::size_t size, std::vector<std::uint8_t>& out, std::size_t limit) {
    Bits bits(data, size);
    std::uint32_t last = 0;
    do {
        std::uint32_t type = 0;
        if (!bits.take(1, last) || !bits.take(2, type)) {
            return false;
        }
        bool read = false;
        switch (type) {
        case 0:
            read = stored(bits, out, limit);
            break;
        case 1:
            read = codes(bits, out, fixedCodes().lengths, fixedCodes().distances, limit);
            break;
        case 2:
            read = dynamic(bits, out, limit);
            break;
        default:
            return false;
        }
        if (!read) {
            return false;
        }
    } while (last == 0);
    return true;
}

std::uint32_t crc32(const std::uint8_t* data, std::size_t size) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> made{};
        for (std::uint32_t n = 0; n < 256; ++n) {
            std::uint32_t c = n;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? 0xedb88320u ^ (c >> 1) : c >> 1;
            }
            made[n] = c;
        }
        return made;
    }();
    std::uint32_t c = 0xffffffffu;
    for (std::size_t i = 0; i < size; ++i) {
        c = table[(c ^ data[i]) & 0xffu] ^ (c >> 8);
    }
    return c ^ 0xffffffffu;
}

std::optional<std::vector<std::uint8_t>> readZipEntry(std::uint64_t archiveSize, const ReadAt& read, std::string_view name,
                                                      std::size_t limit) {
    if (archiveSize < kEndSize) {
        return std::nullopt;
    }
    // The end record, searched for from the end: a comment of up to 64 KB may follow it.
    const auto tail = static_cast<std::size_t>(std::min<std::uint64_t>(archiveSize, kEndSize + 0xffff));
    std::vector<std::uint8_t> end(tail);
    if (!read(archiveSize - tail, end.data(), tail)) {
        return std::nullopt;
    }
    const std::uint8_t* record = nullptr;
    for (std::size_t at = tail - kEndSize + 1; at-- > 0;) {
        if (u32(&end[at]) == kEndSignature && at + kEndSize + u16(&end[at + 20]) <= tail) {
            record = &end[at];
            break;
        }
    }
    if (!record) {
        return std::nullopt;
    }
    const std::uint32_t directorySize = u32(record + 12);
    const std::uint32_t directoryOffset = u32(record + 16);
    if (directorySize > kDirectoryLimit || std::uint64_t{directoryOffset} + directorySize > archiveSize) {
        return std::nullopt; // also a ZIP64 archive, whose offset here is 0xffffffff: no native file is one
    }
    std::vector<std::uint8_t> directory(directorySize);
    if (directorySize > 0 && !read(directoryOffset, directory.data(), directorySize)) {
        return std::nullopt;
    }

    for (std::size_t at = 0; at + kEntrySize <= directory.size();) {
        const std::uint8_t* entry = &directory[at];
        if (u32(entry) != kEntrySignature) {
            return std::nullopt;
        }
        const std::size_t nameSize = u16(entry + 28);
        const std::size_t next = at + kEntrySize + nameSize + u16(entry + 30) + u16(entry + 32);
        if (next > directory.size()) {
            return std::nullopt;
        }
        if (std::string_view(reinterpret_cast<const char*>(entry + kEntrySize), nameSize) != name) {
            at = next;
            continue;
        }
        const std::uint16_t flags = u16(entry + 8);
        const std::uint16_t method = u16(entry + 10);
        const std::uint32_t crc = u32(entry + 16);
        const std::uint32_t packed = u32(entry + 20);
        const std::uint32_t size = u32(entry + 24);
        const std::uint32_t local = u32(entry + 42);
        if ((flags & 1u) != 0 || (method != 0 && method != 8) || size > limit || packed > limit + limit / 16 + 1024) {
            return std::nullopt; // encrypted, packed some other way, or too large
        }
        // The data follows the entry's local header, whose name and extra field have their own sizes.
        std::uint8_t header[kLocalSize];
        if (std::uint64_t{local} + kLocalSize > archiveSize || !read(local, header, kLocalSize) || u32(header) != kLocalSignature) {
            return std::nullopt;
        }
        const std::uint64_t start = std::uint64_t{local} + kLocalSize + u16(header + 26) + u16(header + 28);
        if (start + packed > archiveSize || (method == 0 && packed != size)) {
            return std::nullopt;
        }
        std::vector<std::uint8_t> data(packed);
        if (packed > 0 && !read(start, data.data(), packed)) {
            return std::nullopt;
        }
        std::vector<std::uint8_t> out;
        if (method == 0) {
            out = std::move(data);
        } else {
            out.reserve(size);
            if (!inflate(data.data(), data.size(), out, size)) {
                return std::nullopt;
            }
        }
        if (out.size() != size || crc32(out.data(), out.size()) != crc) {
            return std::nullopt;
        }
        return out;
    }
    return std::nullopt;
}

} // namespace bl::shell
