//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     ed25519.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ed25519_public_key(), ed25519_sign() and ed25519_verify() definitions.
 *
 * Field elements mod p = 2^255 - 19 are 16 signed limbs of 16 bits; products are folded with 2^256 = 38 (mod p).
 * Points are extended twisted Edwards coordinates (X, Y, Z, T) with x = X/Z, y = Y/Z, xy = T/Z, added with the
 * unified formulas of RFC 8032 section 5.1.4. Scalars mod L are reduced bit by bit with constant-time subtraction.
 * The constants d, sqrt(-1) and the base point are computed from their definitions, not typed in.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ed25519.h"
#include "sha512.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <initializer_list>
#include <optional>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

using Field = std::array<std::int64_t, 16>;
using Bytes32 = std::array<std::uint8_t, 32>;

/** A point in extended coordinates. */
struct Point
{
    Field x{};
    Field y{};
    Field z{};
    Field t{};
};

Field field_from(std::int64_t value)
{
    Field out{};
    out[0] = value;
    return out;
}

/** Moves the bits above 16 of every limb into the next one; the top limb's carry wraps to limb 0 times 38. */
void carry(Field& value)
{
    for (std::size_t i = 0; i < 16; ++i) {
        const std::int64_t high = value[i] >> 16; // floor(value / 2^16): >> is arithmetic for signed values (C++20)
        value[i] -= high * 65536;
        if (i < 15) {
            value[i + 1] += high;
        } else {
            value[0] += 38 * high;
        }
    }
}

Field add(const Field& a, const Field& b)
{
    Field out{};
    for (std::size_t i = 0; i < 16; ++i) {
        out[i] = a[i] + b[i];
    }
    return out;
}

Field subtract(const Field& a, const Field& b)
{
    Field out{};
    for (std::size_t i = 0; i < 16; ++i) {
        out[i] = a[i] - b[i];
    }
    return out;
}

Field multiply(const Field& a, const Field& b)
{
    std::array<std::int64_t, 31> product{};
    for (std::size_t i = 0; i < 16; ++i) {
        for (std::size_t j = 0; j < 16; ++j) {
            product[i + j] += a[i] * b[j];
        }
    }
    for (std::size_t i = 0; i < 15; ++i) {
        product[i] += 38 * product[i + 16];
    }
    Field out{};
    for (std::size_t i = 0; i < 16; ++i) {
        out[i] = product[i];
    }
    carry(out);
    carry(out);
    return out;
}

Field square(const Field& a)
{
    return multiply(a, a);
}

/** @return a^e for the exponent whose bits from @p top down are all set except the listed ones. */
Field power_all_ones_except(const Field& a, int top, std::initializer_list<int> zeros)
{
    Field out = a;
    for (int bit = top - 1; bit >= 0; --bit) {
        out = square(out);
        bool zero = false;
        for (const int z : zeros) {
            zero = zero || bit == z;
        }
        if (!zero) {
            out = multiply(out, a);
        }
    }
    return out;
}

/** @return 1/a = a^(p-2), p - 2 = 2^255 - 21. */
Field invert(const Field& a)
{
    return power_all_ones_except(a, 254, {4, 2});
}

/** @return a^((p-5)/8) = a^(2^252 - 3). */
Field power_2252_3(const Field& a)
{
    return power_all_ones_except(a, 251, {1});
}

/** Exchanges @p a and @p b if @p swap is 1, in constant time. */
void conditional_swap(Field& a, Field& b, std::int64_t swap)
{
    const std::int64_t mask = -swap;
    for (std::size_t i = 0; i < 16; ++i) {
        const std::int64_t t = mask & (a[i] ^ b[i]);
        a[i] ^= t;
        b[i] ^= t;
    }
}

/** @return The canonical little-endian encoding of @p value (reduced mod p). */
Bytes32 pack(const Field& value)
{
    Field t = value;
    carry(t);
    carry(t);
    carry(t);
    // One more pass without the wrap, so every limb but the top one is within [0, 2^16)
    for (std::size_t i = 0; i < 15; ++i) {
        const std::int64_t high = t[i] >> 16;
        t[i] -= high * 65536;
        t[i + 1] += high;
    }
    for (int pass = 0; pass < 2; ++pass) {
        Field m{};
        m[0] = t[0] - 0xffed;
        for (std::size_t i = 1; i < 15; ++i) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        const std::int64_t borrow = (m[15] >> 16) & 1;
        m[14] &= 0xffff;
        // No borrow: t >= p, so t - p is taken
        conditional_swap(t, m, 1 - borrow);
    }
    Bytes32 out{};
    for (std::size_t i = 0; i < 16; ++i) {
        out[2 * i] = static_cast<std::uint8_t>(t[i] & 0xff);
        out[(2 * i) + 1] = static_cast<std::uint8_t>((t[i] >> 8) & 0xff);
    }
    return out;
}

Field unpack(const Bytes32& bytes)
{
    Field out{};
    for (std::size_t i = 0; i < 16; ++i) {
        out[i] = static_cast<std::int64_t>(bytes[2 * i]) | (static_cast<std::int64_t>(bytes[(2 * i) + 1]) << 8);
    }
    out[15] &= 0x7fff;
    return out;
}

bool equal(const Field& a, const Field& b)
{
    return pack(a) == pack(b);
}

int parity(const Field& a)
{
    return pack(a)[0] & 1;
}

/** The constants of the curve, computed once from their definitions. */
struct Curve
{
    Field d{};          /**< -121665 / 121666. */
    Field d2{};         /**< 2 d. */
    Field sqrt_m1{};    /**< sqrt(-1) = 2^((p-1)/4). */
    Point base{};       /**< The base point B: y = 4/5, x even. */
    bool valid = false; /**< Whether the base point decoded. */
};

std::optional<Point> decode_point(const Bytes32& bytes, const Curve& curve);

Curve make_curve()
{
    Curve curve;
    curve.d = multiply(subtract(field_from(0), field_from(121665)), invert(field_from(121666)));
    curve.d2 = add(curve.d, curve.d);
    // (p-1)/4 = 2^253 - 5: every bit from 252 down set except bit 2
    curve.sqrt_m1 = power_all_ones_except(field_from(2), 252, {2});
    const Bytes32 baseY = pack(multiply(field_from(4), invert(field_from(5))));
    if (const std::optional<Point> base = decode_point(baseY, curve)) {
        curve.base = *base;
        curve.valid = true;
    }
    return curve;
}

const Curve& curve()
{
    static const Curve instance = make_curve();
    return instance;
}

Point add_points(const Point& p, const Point& q, const Curve& c)
{
    const Field a = multiply(subtract(p.y, p.x), subtract(q.y, q.x));
    const Field b = multiply(add(p.y, p.x), add(q.y, q.x));
    const Field cc = multiply(multiply(p.t, c.d2), q.t);
    const Field zz = multiply(p.z, q.z);
    const Field dd = add(zz, zz);
    const Field e = subtract(b, a);
    const Field f = subtract(dd, cc);
    const Field g = add(dd, cc);
    const Field h = add(b, a);
    return Point{.x = multiply(e, f), .y = multiply(g, h), .z = multiply(f, g), .t = multiply(e, h)};
}

void swap_points(Point& p, Point& q, std::int64_t swap)
{
    conditional_swap(p.x, q.x, swap);
    conditional_swap(p.y, q.y, swap);
    conditional_swap(p.z, q.z, swap);
    conditional_swap(p.t, q.t, swap);
}

/** @return [s]q, by a ladder with constant-time swaps. */
Point multiply_point(Point q, const Bytes32& s, const Curve& c)
{
    Point p{.x = field_from(0), .y = field_from(1), .z = field_from(1), .t = field_from(0)};
    for (int i = 255; i >= 0; --i) {
        const auto bit = static_cast<std::int64_t>((s[static_cast<std::size_t>(i / 8)] >> (i & 7)) & 1);
        swap_points(p, q, bit);
        q = add_points(q, p, c);
        p = add_points(p, p, c);
        swap_points(p, q, bit);
    }
    return p;
}

Bytes32 encode_point(const Point& p)
{
    const Field zInverse = invert(p.z);
    Bytes32 out = pack(multiply(p.y, zInverse));
    out[31] = static_cast<std::uint8_t>(out[31] ^ (parity(multiply(p.x, zInverse)) << 7));
    return out;
}

/** Decodes a point (RFC 8032, 5.1.3); nothing for a y that is not canonical or not on the curve. */
std::optional<Point> decode_point(const Bytes32& bytes, const Curve& c)
{
    const int sign = bytes[31] >> 7;
    Bytes32 yBytes = bytes;
    yBytes[31] &= 0x7f;
    const Field y = unpack(yBytes);
    if (pack(y) != yBytes) {
        return std::nullopt;
    }
    const Field one = field_from(1);
    const Field y2 = square(y);
    const Field u = subtract(y2, one);
    const Field v = add(multiply(c.d, y2), one);
    const Field v3 = multiply(square(v), v);
    const Field v7 = multiply(square(v3), v);
    Field x = multiply(multiply(u, v3), power_2252_3(multiply(u, v7)));
    const Field vx2 = multiply(v, square(x));
    if (!equal(vx2, u)) {
        if (!equal(vx2, subtract(field_from(0), u))) {
            return std::nullopt;
        }
        x = multiply(x, c.sqrt_m1);
    }
    if (pack(x) == Bytes32{} && sign == 1) {
        return std::nullopt;
    }
    if (parity(x) != sign) {
        x = subtract(field_from(0), x);
    }
    return Point{.x = x, .y = y, .z = one, .t = multiply(x, y)};
}

//=============================================================================================================
// Scalars mod L = 2^252 + 27742317777372353535851937790883648493

using Limbs = std::array<std::uint32_t, 8>;

constexpr Limbs kOrder{0x5cf5d3ed, 0x5812631a, 0xa2f79cd6, 0x14def9de, 0, 0, 0, 0x10000000};

/** Subtracts L from @p r if r >= L, in constant time. */
void reduce_once(Limbs& r)
{
    Limbs difference{};
    std::uint64_t borrow = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        const std::uint64_t d = static_cast<std::uint64_t>(r[i]) - kOrder[i] - borrow;
        difference[i] = static_cast<std::uint32_t>(d);
        borrow = (d >> 32) & 1;
    }
    const std::uint32_t keep = static_cast<std::uint32_t>(0) - static_cast<std::uint32_t>(borrow); // all ones: r < L
    for (std::size_t i = 0; i < 8; ++i) {
        r[i] = (r[i] & keep) | (difference[i] & ~keep);
    }
}

/** @return The little-endian number @p bytes mod L. */
Limbs reduce(std::span<const std::uint8_t> bytes)
{
    Limbs r{};
    for (std::size_t bit = bytes.size() * 8; bit-- > 0;) {
        // r = 2 r + bit; r < L < 2^253, so 2 r + 1 fits
        std::uint32_t carried = (bytes[bit / 8] >> (bit % 8)) & 1U;
        for (std::size_t i = 0; i < 8; ++i) {
            const std::uint32_t next = r[i] >> 31;
            r[i] = (r[i] << 1) | carried;
            carried = next;
        }
        reduce_once(r);
    }
    return r;
}

Bytes32 bytes_of(const Limbs& limbs)
{
    Bytes32 out{};
    for (std::size_t i = 0; i < 8; ++i) {
        for (std::size_t k = 0; k < 4; ++k) {
            out[(4 * i) + k] = static_cast<std::uint8_t>(limbs[i] >> (8 * k));
        }
    }
    return out;
}

Limbs limbs_of(const Bytes32& bytes)
{
    Limbs out{};
    for (std::size_t i = 0; i < 8; ++i) {
        for (std::size_t k = 0; k < 4; ++k) {
            out[i] |= static_cast<std::uint32_t>(bytes[(4 * i) + k]) << (8 * k);
        }
    }
    return out;
}

/** @return (k a + r) mod L. */
Bytes32 multiply_add(const Bytes32& k, const Bytes32& a, const Bytes32& r)
{
    const Limbs kl = limbs_of(k);
    const Limbs al = limbs_of(a);
    const Limbs rl = limbs_of(r);
    std::array<std::uint64_t, 17> wide{};
    for (std::size_t i = 0; i < 8; ++i) {
        std::uint64_t carried = 0;
        for (std::size_t j = 0; j < 8; ++j) {
            const std::uint64_t sum = wide[i + j] + (static_cast<std::uint64_t>(kl[i]) * al[j]) + carried;
            wide[i + j] = sum & 0xffffffffULL;
            carried = sum >> 32;
        }
        wide[i + 8] += carried;
    }
    std::uint64_t carried = 0;
    for (std::size_t i = 0; i < 17; ++i) {
        const std::uint64_t sum = wide[i] + (i < 8 ? rl[i] : 0) + carried;
        wide[i] = sum & 0xffffffffULL;
        carried = sum >> 32;
    }
    std::array<std::uint8_t, 68> bytes{};
    for (std::size_t i = 0; i < 17; ++i) {
        for (std::size_t b = 0; b < 4; ++b) {
            bytes[(4 * i) + b] = static_cast<std::uint8_t>(wide[i] >> (8 * b));
        }
    }
    return bytes_of(reduce(bytes));
}

/** @return Whether @p s < L. */
bool below_order(const Bytes32& s)
{
    const Limbs value = limbs_of(s);
    for (std::size_t i = 8; i-- > 0;) {
        if (value[i] != kOrder[i]) {
            return value[i] < kOrder[i];
        }
    }
    return false;
}

template<std::size_t N>
std::array<std::uint8_t, N> to_u8(const std::array<std::byte, N>& in)
{
    std::array<std::uint8_t, N> out{};
    for (std::size_t i = 0; i < N; ++i) {
        out[i] = std::to_integer<std::uint8_t>(in[i]);
    }
    return out;
}

template<std::size_t N>
std::array<std::byte, N> to_bytes(const std::array<std::uint8_t, N>& in)
{
    std::array<std::byte, N> out{};
    for (std::size_t i = 0; i < N; ++i) {
        out[i] = static_cast<std::byte>(in[i]);
    }
    return out;
}

/** @return SHA-512 of the concatenated parts, mod L. */
Bytes32 hash_mod_order(std::initializer_list<std::span<const std::byte>> parts)
{
    SHA512 hash;
    for (const std::span<const std::byte> part : parts) {
        hash.update(part);
    }
    const std::array<std::uint8_t, 64> digest = to_u8(hash.digest());
    return bytes_of(reduce(digest));
}

/** The clamped scalar a and the prefix of a seed (RFC 8032, 5.1.5). */
struct Expanded
{
    Bytes32 scalar{};
    std::array<std::byte, 32> prefix{};
};

Expanded expand(const Ed25519Seed& seed)
{
    const SHA512::Digest digest = SHA512::hash(seed);
    Expanded out;
    for (std::size_t i = 0; i < 32; ++i) {
        out.scalar[i] = std::to_integer<std::uint8_t>(digest[i]);
        out.prefix[i] = digest[32 + i];
    }
    out.scalar[0] &= 248;
    out.scalar[31] &= 127;
    out.scalar[31] |= 64;
    return out;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Ed25519PublicKey mne::ed25519_public_key(const Ed25519Seed& seed)
{
    const Curve& c = curve();
    return to_bytes(encode_point(multiply_point(c.base, expand(seed).scalar, c)));
}

//=============================================================================================================

Ed25519Signature mne::ed25519_sign(const Ed25519Seed& seed, std::span<const std::byte> message)
{
    const Curve& c = curve();
    const Expanded expanded = expand(seed);
    const std::array<std::byte, 32> publicKey = to_bytes(encode_point(multiply_point(c.base, expanded.scalar, c)));
    const Bytes32 r = hash_mod_order({expanded.prefix, message});
    const std::array<std::byte, 32> encodedR = to_bytes(encode_point(multiply_point(c.base, r, c)));
    const Bytes32 k = hash_mod_order({encodedR, publicKey, message});
    const std::array<std::byte, 32> s = to_bytes(multiply_add(k, expanded.scalar, r));
    Ed25519Signature signature{};
    for (std::size_t i = 0; i < 32; ++i) {
        signature[i] = encodedR[i];
        signature[32 + i] = s[i];
    }
    return signature;
}

//=============================================================================================================

bool mne::ed25519_verify(const Ed25519PublicKey& key, std::span<const std::byte> message, const Ed25519Signature& signature)
{
    const Curve& c = curve();
    if (!c.valid) {
        return false;
    }
    std::array<std::byte, 32> encodedR{};
    Bytes32 s{};
    for (std::size_t i = 0; i < 32; ++i) {
        encodedR[i] = signature[i];
        s[i] = std::to_integer<std::uint8_t>(signature[32 + i]);
    }
    if (!below_order(s)) {
        return false;
    }
    const std::optional<Point> a = decode_point(to_u8(key), c);
    if (!a) {
        return false;
    }
    const Bytes32 k = hash_mod_order({encodedR, key, message});
    // [S]B - [k]A must be R
    Point negated = *a;
    negated.x = subtract(field_from(0), negated.x);
    negated.t = subtract(field_from(0), negated.t);
    const Point check = add_points(multiply_point(c.base, s, c), multiply_point(negated, k, c), c);
    return to_bytes(encode_point(check)) == encodedR;
}
