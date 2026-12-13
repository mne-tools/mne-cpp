//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sha512.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    SHA-512 (FIPS 180-4) in standard C++, the hash of Ed25519 signatures.
 */

#ifndef BASE_SHA512_H
#define BASE_SHA512_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "base_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Computes SHA-512 digests in one call or incrementally, e.g. for Ed25519 (ed25519.h).
 *
 * Use to_hex() from string_utils.h for the hex text of a digest.
 *
 * @since 3.0.0
 */
class BASESHARED_EXPORT SHA512
{
public:
    /** The 64-byte digest. */
    using Digest = std::array<std::byte, 64>;

    //=========================================================================================================
    /**
     * Appends bytes to the hashed message.
     *
     * @param[in] data   The bytes to append.
     *
     * @return This hash, to chain calls.
     *
     * @since 3.0.0
     */
    SHA512& update(std::span<const std::byte> data);

    //=========================================================================================================
    /**
     * Appends text, as its bytes, to the hashed message.
     *
     * @param[in] text   The text to append.
     *
     * @return This hash, to chain calls.
     *
     * @since 3.0.0
     */
    SHA512& update(std::string_view text);

    //=========================================================================================================
    /**
     * @return The digest of everything appended so far; more data can still be appended.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Digest digest() const;

    //=========================================================================================================
    /**
     * @param[in] data   The message.
     *
     * @return The digest of @p data.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Digest hash(std::span<const std::byte> data);

private:
    void compress(const std::byte* block);

    std::array<std::uint64_t, 8> m_state{0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
                                         0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL};
    std::array<std::byte, 128> m_block{};
    std::size_t m_blockSize = 0;
    std::uint64_t m_length = 0;
};

} // namespace mne

#endif // BASE_SHA512_H
