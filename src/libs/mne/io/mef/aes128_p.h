//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     aes128_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Private: the AES-128 (FIPS 197) block cipher in standard C++, which MEF 3 uses for its encrypted data.
 *
 * Not installed; MEFReader decrypts with it and test_io_mef_python checks it against the known answer of FIPS 197.
 */

#ifndef IO_AES128_P_H
#define IO_AES128_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The 128-bit Advanced Encryption Standard (FIPS 197) on single 16-byte blocks (electronic codebook, no padding),
 * as MEF 3 encrypts its metadata sections, records and the statistics of its data blocks. It is not hardened
 * against timing attacks: it decrypts files with a known password, it does not protect secrets.
 *
 * @brief AES-128 encryption and decryption of 16-byte blocks.
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT AES128
{
public:
    /** A 16-byte block or key. */
    using Block = std::array<std::byte, 16>;

    //=========================================================================================================
    /**
     * Expands the key into the round keys.
     *
     * @param[in] key   The 16-byte key.
     */
    explicit AES128(const Block& key);

    //=========================================================================================================
    /**
     * Encrypts a block in place.
     *
     * @param[in, out] block   The plaintext, then the ciphertext.
     */
    void encrypt(std::span<std::byte, 16> block) const;

    //=========================================================================================================
    /**
     * Decrypts a block in place.
     *
     * @param[in, out] block   The ciphertext, then the plaintext.
     */
    void decrypt(std::span<std::byte, 16> block) const;

private:
    std::array<std::uint8_t, 176> m_roundKeys{}; /**< The 11 round keys of 16 bytes. */
};

} // namespace mne

#endif // IO_AES128_P_H
