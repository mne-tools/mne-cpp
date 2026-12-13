//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     ed25519.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Ed25519 signatures (RFC 8032) in standard C++: the public key of a seed, signing and verifying, e.g. the
 *           signed manifests of MNE Launcher.
 *
 * Pure Ed25519 as RFC 8032 section 5.1 defines it: a 32-byte seed (the private key), a 32-byte public key and a
 * 64-byte signature R || S over the message itself (no pre-hash, no context). Verification is the cofactorless check
 * [S]B = R + [k]A, refuses S >= L and a public key that is no point of the curve, and compares R with the encoding of
 * the computed point, so non-canonical encodings of R are refused. The scalar multiplications are a ladder with
 * constant-time swaps over field arithmetic without branches on secret data.
 */

#ifndef BASE_ED25519_H
#define BASE_ED25519_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "base_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstddef>
#include <span>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/** The private key of Ed25519: 32 random bytes. @since 3.0.0 */
using Ed25519Seed = std::array<std::byte, 32>;

/** The public key of Ed25519: the encoded point [a]B. @since 3.0.0 */
using Ed25519PublicKey = std::array<std::byte, 32>;

/** An Ed25519 signature: the encoded point R followed by the scalar S. @since 3.0.0 */
using Ed25519Signature = std::array<std::byte, 64>;

//=============================================================================================================
/**
 * @param[in] seed   The private key.
 *
 * @return Its public key (RFC 8032, 5.1.5).
 *
 * @since 3.0.0
 */
BASESHARED_EXPORT Ed25519PublicKey ed25519_public_key(const Ed25519Seed& seed);

//=============================================================================================================
/**
 * @param[in] seed      The private key.
 * @param[in] message   The message.
 *
 * @return The signature of @p message (RFC 8032, 5.1.6); deterministic.
 *
 * @since 3.0.0
 */
BASESHARED_EXPORT Ed25519Signature ed25519_sign(const Ed25519Seed& seed, std::span<const std::byte> message);

//=============================================================================================================
/**
 * @param[in] key         A public key.
 * @param[in] message     The message.
 * @param[in] signature   Its signature.
 *
 * @return Whether @p signature is a valid signature of @p message by @p key (RFC 8032, 5.1.7).
 *
 * @since 3.0.0
 */
BASESHARED_EXPORT bool ed25519_verify(const Ed25519PublicKey& key, std::span<const std::byte> message, const Ed25519Signature& signature);

} // namespace mne

#endif // BASE_ED25519_H
