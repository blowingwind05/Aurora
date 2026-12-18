// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "aurora_identity.h"
#include <array>
#include <cstddef>

namespace Aurora {
namespace ClientProof {

constexpr std::size_t DigestSize = AURORA_SHA256_SIZE;
constexpr std::size_t ChallengeSize = AURORA_CHALLENGE_SIZE;
constexpr std::size_t MaxCertificateBytes = AURORA_MAX_CERT_BYTES;
constexpr std::size_t MaxSignatureBytes = AURORA_MAX_SIG_BYTES;
constexpr char Domain[] = AURORA_CLIENT_PROOF_DOMAIN;
static_assert(sizeof(Domain) + ChallengeSize + DigestSize == AURORA_TRANSCRIPT_SIZE, "invalid transcript size");

using Challenge = std::array<unsigned char, ChallengeSize>;
using CertificateDigest = std::array<unsigned char, DigestSize>;
using Transcript = std::array<unsigned char, sizeof(Domain) + ChallengeSize + DigestSize>;

// Challenge bytes are the random nonce, host certificate SHA-256, and a
// digest of the Tailscale authorization scope, in that order.
inline Transcript transcript(const Challenge &challenge, const CertificateDigest &certificateDigest)
{
    Transcript result{};
    aurora_wire_client_proof(challenge.data(), certificateDigest.data(), result.data());
    return result;
}

} // namespace ClientProof
} // namespace Aurora
