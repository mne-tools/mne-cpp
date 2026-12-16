//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     aes128.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AES128 class definition, after FIPS 197 (the S-boxes are computed from their definition in GF(2^8)).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "aes128_p.h"

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The product in GF(2^8) modulo x^8 + x^4 + x^3 + x + 1 (FIPS 197, 4.2). */
constexpr std::uint8_t gf_mul(std::uint8_t a, std::uint8_t b)
{
    std::uint8_t product = 0;
    for (int bit = 0; bit < 8; ++bit) {
        if ((b & 1U) != 0) {
            product = static_cast<std::uint8_t>(product ^ a);
        }
        const bool carry = (a & 0x80U) != 0;
        a = static_cast<std::uint8_t>(a << 1U);
        if (carry) {
            a = static_cast<std::uint8_t>(a ^ 0x1BU);
        }
        b = static_cast<std::uint8_t>(b >> 1U);
    }
    return product;
}

/** The S-box (FIPS 197, 5.1.1): the multiplicative inverse (a^254, 0 for 0) followed by the affine transform. */
constexpr std::array<std::uint8_t, 256> make_sbox()
{
    std::array<std::uint8_t, 256> box{};
    for (int x = 0; x < 256; ++x) {
        std::uint8_t inverse = 1;
        auto base = static_cast<std::uint8_t>(x);
        for (int e = 254; e > 0; e >>= 1) {
            if ((e & 1) != 0) {
                inverse = gf_mul(inverse, base);
            }
            base = gf_mul(base, base);
        }
        if (x == 0) {
            inverse = 0;
        }
        auto rotl = [](std::uint8_t v, unsigned n) {
            return static_cast<std::uint8_t>((v << n) | (v >> (8U - n)));
        };
        box[static_cast<std::size_t>(x)] = static_cast<std::uint8_t>(inverse ^ rotl(inverse, 1) ^ rotl(inverse, 2) ^ rotl(inverse, 3) ^ rotl(inverse, 4) ^ 0x63U);
    }
    return box;
}

constexpr std::array<std::uint8_t, 256> kSBox = make_sbox();

constexpr std::array<std::uint8_t, 256> make_inverse_sbox()
{
    std::array<std::uint8_t, 256> box{};
    for (std::size_t x = 0; x < 256; ++x) {
        box[kSBox[x]] = static_cast<std::uint8_t>(x);
    }
    return box;
}

constexpr std::array<std::uint8_t, 256> kInverseSBox = make_inverse_sbox();

static_assert(kSBox[0x00] == 0x63 && kSBox[0x53] == 0xED, "FIPS 197, figure 7");

using State = std::array<std::uint8_t, 16>; // byte r of column c at r + 4c

void add_round_key(State& s, const std::array<std::uint8_t, 176>& keys, int round)
{
    for (std::size_t i = 0; i < 16; ++i) {
        s[i] = static_cast<std::uint8_t>(s[i] ^ keys[static_cast<std::size_t>(round) * 16 + i]);
    }
}

void shift_rows(State& s, bool inverse)
{
    const State in = s;
    for (std::size_t r = 1; r < 4; ++r) {
        for (std::size_t c = 0; c < 4; ++c) {
            const std::size_t from = inverse ? (c + 4 - r) % 4 : (c + r) % 4;
            s[r + 4 * c] = in[r + 4 * from];
        }
    }
}

void mix_columns(State& s, bool inverse)
{
    const std::array<std::uint8_t, 4> m = inverse ? std::array<std::uint8_t, 4>{14, 11, 13, 9} : std::array<std::uint8_t, 4>{2, 3, 1, 1};
    for (std::size_t c = 0; c < 4; ++c) {
        const std::array<std::uint8_t, 4> a{s[4 * c], s[4 * c + 1], s[4 * c + 2], s[4 * c + 3]};
        for (std::size_t r = 0; r < 4; ++r) {
            std::uint8_t v = 0;
            for (std::size_t k = 0; k < 4; ++k) {
                v = static_cast<std::uint8_t>(v ^ gf_mul(m[(k + 4 - r) % 4], a[k]));
            }
            s[4 * c + r] = v;
        }
    }
}

void substitute(State& s, const std::array<std::uint8_t, 256>& box)
{
    for (std::uint8_t& v : s) {
        v = box[v];
    }
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

AES128::AES128(const Block& key)
{
    // FIPS 197, 5.2: words of 4 bytes, w[i] = w[i-4] ^ (SubWord(RotWord(w[i-1])) ^ Rcon for i % 4 == 0)
    for (std::size_t i = 0; i < 16; ++i) {
        m_roundKeys[i] = std::to_integer<std::uint8_t>(key[i]);
    }
    std::uint8_t rcon = 1;
    for (std::size_t i = 4; i < 44; ++i) {
        std::array<std::uint8_t, 4> t{m_roundKeys[4 * i - 4], m_roundKeys[4 * i - 3], m_roundKeys[4 * i - 2], m_roundKeys[4 * i - 1]};
        if (i % 4 == 0) {
            t = {static_cast<std::uint8_t>(kSBox[t[1]] ^ rcon), kSBox[t[2]], kSBox[t[3]], kSBox[t[0]]};
            rcon = gf_mul(rcon, 2);
        }
        for (std::size_t b = 0; b < 4; ++b) {
            m_roundKeys[4 * i + b] = static_cast<std::uint8_t>(m_roundKeys[4 * i - 16 + b] ^ t[b]);
        }
    }
}

//=============================================================================================================

void AES128::encrypt(std::span<std::byte, 16> block) const
{
    State s{};
    for (std::size_t i = 0; i < 16; ++i) {
        s[i] = std::to_integer<std::uint8_t>(block[i]);
    }
    add_round_key(s, m_roundKeys, 0);
    for (int round = 1; round <= 10; ++round) {
        substitute(s, kSBox);
        shift_rows(s, false);
        if (round < 10) {
            mix_columns(s, false);
        }
        add_round_key(s, m_roundKeys, round);
    }
    for (std::size_t i = 0; i < 16; ++i) {
        block[i] = std::byte{s[i]};
    }
}

//=============================================================================================================

void AES128::decrypt(std::span<std::byte, 16> block) const
{
    State s{};
    for (std::size_t i = 0; i < 16; ++i) {
        s[i] = std::to_integer<std::uint8_t>(block[i]);
    }
    add_round_key(s, m_roundKeys, 10);
    for (int round = 9; round >= 0; --round) {
        shift_rows(s, true);
        substitute(s, kInverseSBox);
        add_round_key(s, m_roundKeys, round);
        if (round > 0) {
            mix_columns(s, true);
        }
    }
    for (std::size_t i = 0; i < 16; ++i) {
        block[i] = std::byte{s[i]};
    }
}
