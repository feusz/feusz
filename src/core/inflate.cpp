// SPDX-License-Identifier: GPL-3.0-or-later
// A straightforward decoder of RFC 1951 (stored, fixed and dynamic
// Huffman blocks), decoding the canonical codes by counting as Mark
// Adler's puff.c does.
#include "core/inflate.h"

#include "core/error.h"

#include <array>

namespace feusz {

namespace {

[[noreturn]] void bad() {
    throw Error(QStringLiteral("The compressed data are not valid"));
}

struct Huffman {
    std::array<short, 16> count{};   // codes of each length
    std::array<short, 288> symbol{}; // symbols ordered by code
};

class Inflater {
public:
    Inflater(const QByteArray& in, qsizetype maxSize) : m_in(in), m_max(maxSize) {}

    QByteArray run() {
        bool last = false;
        while (!last) {
            last = bits(1) != 0;
            switch (bits(2)) {
            case 0:
                stored();
                break;
            case 1:
                fixed();
                break;
            case 2:
                dynamic();
                break;
            default:
                bad();
            }
        }
        return m_out;
    }

private:
    int bits(int need) {
        int val = m_bitbuf;
        while (m_bitcnt < need) {
            if (m_pos >= m_in.size())
                bad();
            val |= int(uchar(m_in[m_pos++])) << m_bitcnt;
            m_bitcnt += 8;
        }
        m_bitbuf = val >> need;
        m_bitcnt -= need;
        return val & ((1 << need) - 1);
    }

    void put(char c) {
        if (m_out.size() >= m_max)
            bad();
        m_out.append(c);
    }

    void stored() {
        m_bitbuf = 0;
        m_bitcnt = 0;
        if (m_pos + 4 > m_in.size())
            bad();
        const int len = uchar(m_in[m_pos]) | (uchar(m_in[m_pos + 1]) << 8);
        const int nlen = uchar(m_in[m_pos + 2]) | (uchar(m_in[m_pos + 3]) << 8);
        m_pos += 4;
        if (len != (~nlen & 0xffff) || m_pos + len > m_in.size())
            bad();
        for (int i = 0; i < len; ++i)
            put(m_in[m_pos++]);
    }

    int decode(const Huffman& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= 15; ++len) {
            code |= bits(1);
            const int count = h.count[size_t(len)];
            if (code - count < first)
                return h.symbol[size_t(index + (code - first))];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        bad();
    }

    // the code of `lengths` (an incomplete code is allowed only for a
    // single length code, as zlib does)
    static Huffman construct(const short* lengths, int n) {
        Huffman h;
        for (int s = 0; s < n; ++s)
            ++h.count[size_t(lengths[s])];
        if (h.count[0] == n)
            return h;
        int left = 1;
        for (int len = 1; len <= 15; ++len) {
            left <<= 1;
            left -= h.count[size_t(len)];
            if (left < 0)
                bad(); // over-subscribed
        }
        std::array<short, 16> offs{};
        for (int len = 1; len < 15; ++len)
            offs[size_t(len + 1)] = short(offs[size_t(len)] + h.count[size_t(len)]);
        for (int s = 0; s < n; ++s)
            if (lengths[s] != 0)
                h.symbol[size_t(offs[size_t(lengths[s])]++)] = short(s);
        return h;
    }

    void codes(const Huffman& lencode, const Huffman& distcode) {
        static const short lbase[29] = {3,  4,  5,  6,   7,   8,   9,   10,  11, 13,
                                        15, 17, 19, 23,  27,  31,  35,  43,  51, 59,
                                        67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const short lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                       2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const short dbase[30] = {
            1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
            193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
        static const short dext[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                       6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        for (;;) {
            int symbol = decode(lencode);
            if (symbol < 256) {
                put(char(symbol));
            } else if (symbol == 256) {
                return;
            } else {
                symbol -= 257;
                if (symbol >= 29)
                    bad();
                const int len = lbase[symbol] + bits(lext[symbol]);
                const int dsym = decode(distcode);
                if (dsym >= 30)
                    bad();
                const qsizetype dist = dbase[dsym] + bits(dext[dsym]);
                if (dist > m_out.size())
                    bad();
                for (int i = 0; i < len; ++i)
                    put(m_out[m_out.size() - dist]);
            }
        }
    }

    void fixed() {
        static const auto tables = [] {
            std::array<short, 288 + 30> lengths{};
            int s = 0;
            for (; s < 144; ++s)
                lengths[size_t(s)] = 8;
            for (; s < 256; ++s)
                lengths[size_t(s)] = 9;
            for (; s < 280; ++s)
                lengths[size_t(s)] = 7;
            for (; s < 288; ++s)
                lengths[size_t(s)] = 8;
            for (; s < 288 + 30; ++s)
                lengths[size_t(s)] = 5;
            return std::pair{construct(lengths.data(), 288), construct(lengths.data() + 288, 30)};
        }();
        codes(tables.first, tables.second);
    }

    void dynamic() {
        static const short order[19] = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                        11, 4,  12, 3, 13, 2, 14, 1, 15};
        const int nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
        if (nlen > 286 || ndist > 30)
            bad();
        std::array<short, 320> lengths{};
        for (int i = 0; i < ncode; ++i)
            lengths[size_t(order[i])] = short(bits(3));
        const Huffman lencode0 = construct(lengths.data(), 19);
        int index = 0;
        while (index < nlen + ndist) {
            int symbol = decode(lencode0);
            if (symbol < 16) {
                lengths[size_t(index++)] = short(symbol);
                continue;
            }
            short len = 0;
            if (symbol == 16) {
                if (index == 0)
                    bad();
                len = lengths[size_t(index - 1)];
                symbol = 3 + bits(2);
            } else if (symbol == 17) {
                symbol = 3 + bits(3);
            } else {
                symbol = 11 + bits(7);
            }
            if (index + symbol > nlen + ndist)
                bad();
            while (symbol--)
                lengths[size_t(index++)] = len;
        }
        if (lengths[256] == 0)
            bad(); // no end of block code
        codes(construct(lengths.data(), nlen), construct(lengths.data() + nlen, ndist));
    }

    const QByteArray& m_in;
    qsizetype m_max;
    qsizetype m_pos = 0;
    int m_bitbuf = 0, m_bitcnt = 0;
    QByteArray m_out;
};

} // namespace

QByteArray inflateRaw(const QByteArray& in, qsizetype maxSize) {
    return Inflater(in, maxSize).run();
}

std::uint32_t crc32(const QByteArray& data) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t n = 0; n < 256; ++n) {
            std::uint32_t c = n;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
            t[n] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xffffffffu;
    for (const char ch : data)
        c = table[(c ^ std::uint32_t(uchar(ch))) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

} // namespace feusz
