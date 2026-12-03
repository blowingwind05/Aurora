// SPDX-License-Identifier: GPL-3.0-only
/**
 * Self-contained NIST SP 800-38A (AES-128-CBC + PKCS#7) and NIST SP 800-38D (AES-128-GCM)
 * implementation satisfying moonlight-common-c's PlatformCrypto.h without requiring a
 * 15 MB OpenSSL / MbedTLS binary dependency on Android NDK or iOS SwiftPM.
 */
#include "PlatformCrypto.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#elif defined(__APPLE__)
#include <stdlib.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

struct evp_cipher_ctx_st {
    uint8_t round_keys[176];
    uint8_t gcm_h[16];
    uint8_t cbc_iv[16];
    bool    has_key;
};

static const uint8_t kAesSbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static const uint8_t kAesInvSbox[256] = {
    0x52,0x09,0x6a,0xd5,0x30,0x36,0xa5,0x38,0xbf,0x40,0xa3,0x9e,0x81,0xf3,0xd7,0xfb,
    0x7c,0xe3,0x39,0x82,0x9b,0x2f,0xff,0x87,0x34,0x8e,0x43,0x44,0xc4,0xde,0xe9,0xcb,
    0x54,0x7b,0x94,0x32,0xa6,0xc2,0x23,0x3d,0xee,0x4c,0x95,0x0b,0x42,0xfa,0xc3,0x4e,
    0x08,0x2e,0xa1,0x66,0x28,0xd9,0x24,0xb2,0x76,0x5b,0xa2,0x49,0x6d,0x8b,0xd1,0x25,
    0x72,0xf8,0xf6,0x64,0x86,0x68,0x98,0x16,0xd4,0xa4,0x5c,0xcc,0x5d,0x65,0xb6,0x92,
    0x6c,0x70,0x48,0x50,0xfd,0xed,0xb9,0xda,0x5e,0x15,0x46,0x57,0xa7,0x8d,0x9d,0x84,
    0x90,0xd8,0xab,0x00,0x8c,0xbc,0xd3,0x0a,0xf7,0xe4,0x58,0x05,0xb8,0xb3,0x45,0x06,
    0xd0,0x2c,0x1e,0x8f,0xca,0x3f,0x0f,0x02,0xc1,0xaf,0xbd,0x03,0x01,0x13,0x8a,0x6b,
    0x3a,0x91,0x11,0x41,0x4f,0x67,0xdc,0xea,0x97,0xf2,0xcf,0xce,0xf0,0xb4,0xe6,0x73,
    0x96,0xac,0x74,0x22,0xe7,0xad,0x35,0x85,0xe2,0xf9,0x37,0xe8,0x1c,0x75,0xdf,0x6e,
    0x47,0xf1,0x1a,0x71,0x1d,0x29,0xc5,0x89,0x6f,0xb7,0x62,0x0e,0xaa,0x18,0xbe,0x1b,
    0xfc,0x56,0x3e,0x4b,0xc6,0xd2,0x79,0x20,0x9a,0xdb,0xc0,0xfe,0x78,0xcd,0x5a,0xf4,
    0x1f,0xdd,0xa8,0x33,0x88,0x07,0xc7,0x31,0xb1,0x12,0x10,0x59,0x27,0x80,0xec,0x5f,
    0x60,0x51,0x7f,0xa9,0x19,0xb5,0x4a,0x0d,0x2d,0xe5,0x7a,0x9f,0x93,0xc9,0x9c,0xef,
    0xa0,0xe0,0x3b,0x4d,0xae,0x2a,0xf5,0xb0,0xc8,0xeb,0xbb,0x3c,0x83,0x53,0x99,0x61,
    0x17,0x2b,0x04,0x7e,0xba,0x77,0xd6,0x26,0xe1,0x69,0x14,0x63,0x55,0x21,0x0c,0x7d
};

static const uint8_t kRcon[11] = {
    0x00,0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36
};

static uint8_t gf_xtime(uint8_t x) {
    return (uint8_t)((x << 1) ^ (((x >> 7) & 1) * 0x1b));
}

static uint8_t gf_mul(uint8_t x, uint8_t y) {
    uint8_t r = 0;
    for (int i = 0; i < 8; ++i) {
        if (y & 1) r ^= x;
        x = gf_xtime(x);
        y >>= 1;
    }
    return r;
}

static void aes128_key_expand(const uint8_t key[16], uint8_t rk[176]) {
    memcpy(rk, key, 16);
    uint8_t temp[4];
    int bytes = 16;
    int rcon_idx = 1;
    while (bytes < 176) {
        for (int i = 0; i < 4; ++i) temp[i] = rk[bytes - 4 + i];
        if (bytes % 16 == 0) {
            uint8_t t = temp[0];
            temp[0] = kAesSbox[temp[1]] ^ kRcon[rcon_idx++];
            temp[1] = kAesSbox[temp[2]];
            temp[2] = kAesSbox[temp[3]];
            temp[3] = kAesSbox[t];
        }
        for (int i = 0; i < 4; ++i) {
            rk[bytes] = rk[bytes - 16] ^ temp[i];
            ++bytes;
        }
    }
}

static void aes128_encrypt_block(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    for (int i = 0; i < 16; ++i) s[i] = in[i] ^ rk[i];

    for (int round = 1; round <= 10; ++round) {
        for (int i = 0; i < 16; ++i) s[i] = kAesSbox[s[i]];

        uint8_t t;
        t = s[1]; s[1] = s[5]; s[5] = s[9]; s[9] = s[13]; s[13] = t;
        t = s[2]; s[2] = s[10]; s[10] = t; t = s[6]; s[6] = s[14]; s[14] = t;
        t = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = t;

        if (round < 10) {
            for (int c = 0; c < 4; ++c) {
                int idx = c * 4;
                uint8_t a0 = s[idx], a1 = s[idx + 1], a2 = s[idx + 2], a3 = s[idx + 3];
                uint8_t sum = a0 ^ a1 ^ a2 ^ a3;
                s[idx + 0] ^= sum ^ gf_xtime(a0 ^ a1);
                s[idx + 1] ^= sum ^ gf_xtime(a1 ^ a2);
                s[idx + 2] ^= sum ^ gf_xtime(a2 ^ a3);
                s[idx + 3] ^= sum ^ gf_xtime(a3 ^ a0);
            }
        }
        for (int i = 0; i < 16; ++i) s[i] ^= rk[round * 16 + i];
    }
    memcpy(out, s, 16);
}

static void aes128_decrypt_block(const uint8_t rk[176], const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    for (int i = 0; i < 16; ++i) s[i] = in[i] ^ rk[160 + i];

    for (int round = 9; round >= 0; --round) {
        uint8_t t;
        t = s[13]; s[13] = s[9]; s[9] = s[5]; s[5] = s[1]; s[1] = t;
        t = s[2]; s[2] = s[10]; s[10] = t; t = s[6]; s[6] = s[14]; s[14] = t;
        t = s[3]; s[3] = s[7]; s[7] = s[11]; s[11] = s[15]; s[15] = t;

        for (int i = 0; i < 16; ++i) s[i] = kAesInvSbox[s[i]];
        for (int i = 0; i < 16; ++i) s[i] ^= rk[round * 16 + i];

        if (round > 0) {
            for (int c = 0; c < 4; ++c) {
                int idx = c * 4;
                uint8_t a0 = s[idx], a1 = s[idx + 1], a2 = s[idx + 2], a3 = s[idx + 3];
                s[idx + 0] = gf_mul(a0, 0x0e) ^ gf_mul(a1, 0x0b) ^ gf_mul(a2, 0x0d) ^ gf_mul(a3, 0x09);
                s[idx + 1] = gf_mul(a0, 0x09) ^ gf_mul(a1, 0x0e) ^ gf_mul(a2, 0x0b) ^ gf_mul(a3, 0x0d);
                s[idx + 2] = gf_mul(a0, 0x0d) ^ gf_mul(a1, 0x09) ^ gf_mul(a2, 0x0e) ^ gf_mul(a3, 0x0b);
                s[idx + 3] = gf_mul(a0, 0x0b) ^ gf_mul(a1, 0x0d) ^ gf_mul(a2, 0x09) ^ gf_mul(a3, 0x0e);
            }
        }
    }
    memcpy(out, s, 16);
}

/* GF(2^128) multiplication for GHASH per NIST SP 800-38D */
static void ghash_mul_block(uint8_t x[16], const uint8_t h[16]) {
    uint8_t z[16] = {0};
    uint8_t v[16];
    memcpy(v, h, 16);

    for (int i = 0; i < 16; ++i) {
        uint8_t xi = x[i];
        for (int bit = 7; bit >= 0; --bit) {
            uint8_t mask = (uint8_t)-((xi >> bit) & 1);
            for (int j = 0; j < 16; ++j) z[j] ^= v[j] & mask;
            uint8_t lsb = v[15] & 1;
            for (int j = 15; j > 0; --j) v[j] = (uint8_t)((v[j] >> 1) | (v[j - 1] << 7));
            v[0] >>= 1;
            if (lsb) v[0] ^= 0xe1;
        }
    }
    memcpy(x, z, 16);
}

static void ghash_update(uint8_t y[16], const uint8_t h[16], const uint8_t* data, size_t len) {
    size_t offset = 0;
    while (offset + 16 <= len) {
        for (int i = 0; i < 16; ++i) y[i] ^= data[offset + i];
        ghash_mul_block(y, h);
        offset += 16;
    }
    if (offset < len) {
        size_t rem = len - offset;
        for (size_t i = 0; i < rem; ++i) y[i] ^= data[offset + i];
        ghash_mul_block(y, h);
    }
}

static void gcm_inc32(uint8_t ctr[16]) {
    uint32_t c = ((uint32_t)ctr[12] << 24) |
                 ((uint32_t)ctr[13] << 16) |
                 ((uint32_t)ctr[14] << 8)  |
                 ((uint32_t)ctr[15]);
    ++c;
    ctr[12] = (uint8_t)(c >> 24);
    ctr[13] = (uint8_t)(c >> 16);
    ctr[14] = (uint8_t)(c >> 8);
    ctr[15] = (uint8_t)(c);
}

static void gcm_compute_j0(const uint8_t h[16], const uint8_t* iv, size_t iv_len, uint8_t j0[16]) {
    if (iv_len == 12) {
        memcpy(j0, iv, 12);
        j0[12] = 0; j0[13] = 0; j0[14] = 0; j0[15] = 1;
    } else {
        memset(j0, 0, 16);
        ghash_update(j0, h, iv, iv_len);
        uint8_t len_block[16] = {0};
        uint64_t bit_len = (uint64_t)iv_len * 8ULL;
        for (int i = 0; i < 8; ++i) {
            len_block[15 - i] = (uint8_t)(bit_len >> (i * 8));
        }
        ghash_update(j0, h, len_block, 16);
    }
}

static void gcm_gctr(const uint8_t rk[176], const uint8_t icb[16],
                     const uint8_t* in, size_t len, uint8_t* out) {
    uint8_t cb[16];
    uint8_t ks[16];
    memcpy(cb, icb, 16);
    size_t offset = 0;
    while (offset < len) {
        aes128_encrypt_block(rk, cb, ks);
        size_t chunk = (len - offset < 16) ? (len - offset) : 16;
        for (size_t i = 0; i < chunk; ++i) {
            out[offset + i] = in[offset + i] ^ ks[i];
        }
        offset += chunk;
        gcm_inc32(cb);
    }
}

static void gcm_compute_tag(const uint8_t rk[176], const uint8_t h[16], const uint8_t j0[16],
                            const uint8_t* ciphertext, size_t ct_len, uint8_t tag16[16]) {
    uint8_t s[16] = {0};
    ghash_update(s, h, ciphertext, ct_len);
    uint8_t len_block[16] = {0};
    uint64_t ct_bits = (uint64_t)ct_len * 8ULL;
    for (int i = 0; i < 8; ++i) {
        len_block[15 - i] = (uint8_t)(ct_bits >> (i * 8));
    }
    ghash_update(s, h, len_block, 16);
    gcm_gctr(rk, j0, s, 16, tag16);
}

static void ensure_key_initialized(PPLT_CRYPTO_CONTEXT ctx, const unsigned char* key) {
    if (!ctx->initialized || !ctx->ctx->has_key) {
        aes128_key_expand(key, ctx->ctx->round_keys);
        uint8_t zero[16] = {0};
        aes128_encrypt_block(ctx->ctx->round_keys, zero, ctx->ctx->gcm_h);
        ctx->ctx->has_key = true;
    }
}

PPLT_CRYPTO_CONTEXT PltCreateCryptoContext(void) {
    PPLT_CRYPTO_CONTEXT ctx = (PPLT_CRYPTO_CONTEXT)calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;
    ctx->ctx = (EVP_CIPHER_CTX*)calloc(1, sizeof(struct evp_cipher_ctx_st));
    if (!ctx->ctx) {
        free(ctx);
        return NULL;
    }
    ctx->initialized = false;
    return ctx;
}

void PltDestroyCryptoContext(PPLT_CRYPTO_CONTEXT ctx) {
    if (!ctx) return;
    if (ctx->ctx) {
        memset(ctx->ctx, 0, sizeof(*ctx->ctx));
        free(ctx->ctx);
    }
    free(ctx);
}

bool PltEncryptMessage(PPLT_CRYPTO_CONTEXT ctx, int algorithm, int flags,
                       unsigned char* key, int keyLength,
                       unsigned char* iv, int ivLength,
                       unsigned char* tag, int tagLength,
                       unsigned char* inputData, int inputDataLength,
                       unsigned char* outputData, int* outputDataLength) {
    if (!ctx || !ctx->ctx || !key || keyLength != 16 || inputDataLength < 0 || !outputDataLength) {
        return false;
    }
    ensure_key_initialized(ctx, key);

    if (algorithm == ALGORITHM_AES_GCM) {
        if (!iv || ivLength <= 0 || !tag || tagLength <= 0 || tagLength > 16) {
            return false;
        }
        ctx->initialized = true;
        uint8_t j0[16];
        gcm_compute_j0(ctx->ctx->gcm_h, iv, (size_t)ivLength, j0);
        uint8_t icb[16];
        memcpy(icb, j0, 16);
        gcm_inc32(icb);

        if (inputDataLength > 0) {
            gcm_gctr(ctx->ctx->round_keys, icb, inputData, (size_t)inputDataLength, outputData);
        }
        uint8_t full_tag[16];
        gcm_compute_tag(ctx->ctx->round_keys, ctx->ctx->gcm_h, j0, outputData, (size_t)inputDataLength, full_tag);
        memcpy(tag, full_tag, (size_t)tagLength);
        *outputDataLength = inputDataLength;
        return true;
    }

    if (algorithm == ALGORITHM_AES_CBC) {
        if (!ctx->initialized || (flags & CIPHER_FLAG_RESET_IV)) {
            if (!iv || ivLength != 16) return false;
            memcpy(ctx->ctx->cbc_iv, iv, 16);
            ctx->initialized = true;
        }

        int total_len = inputDataLength;
        if (flags & CIPHER_FLAG_PAD_TO_BLOCK_SIZE) {
            int pad = 16 - (inputDataLength % 16);
            memset(&inputData[inputDataLength], (uint8_t)pad, (size_t)pad);
            total_len += pad;
        }

        int full_blocks_len = (total_len / 16) * 16;
        uint8_t block[16];
        for (int off = 0; off < full_blocks_len; off += 16) {
            for (int i = 0; i < 16; ++i) block[i] = inputData[off + i] ^ ctx->ctx->cbc_iv[i];
            aes128_encrypt_block(ctx->ctx->round_keys, block, &outputData[off]);
            memcpy(ctx->ctx->cbc_iv, &outputData[off], 16);
        }
        int written = full_blocks_len;

        if ((flags & CIPHER_FLAG_FINISH) && !(flags & CIPHER_FLAG_PAD_TO_BLOCK_SIZE)) {
            int rem = total_len - full_blocks_len;
            uint8_t pad = (uint8_t)(16 - rem);
            for (int i = 0; i < rem; ++i) block[i] = inputData[full_blocks_len + i];
            for (int i = rem; i < 16; ++i) block[i] = pad;
            for (int i = 0; i < 16; ++i) block[i] ^= ctx->ctx->cbc_iv[i];
            aes128_encrypt_block(ctx->ctx->round_keys, block, &outputData[written]);
            memcpy(ctx->ctx->cbc_iv, &outputData[written], 16);
            written += 16;
        } else if (total_len != full_blocks_len) {
            return false;
        }

        *outputDataLength = written;
        return true;
    }

    return false;
}

bool PltDecryptMessage(PPLT_CRYPTO_CONTEXT ctx, int algorithm, int flags,
                       unsigned char* key, int keyLength,
                       unsigned char* iv, int ivLength,
                       unsigned char* tag, int tagLength,
                       unsigned char* inputData, int inputDataLength,
                       unsigned char* outputData, int* outputDataLength) {
    if (!ctx || !ctx->ctx || !key || keyLength != 16 || inputDataLength < 0 || !outputDataLength) {
        return false;
    }
    ensure_key_initialized(ctx, key);

    if (algorithm == ALGORITHM_AES_GCM) {
        if (!iv || ivLength <= 0 || !tag || tagLength <= 0 || tagLength > 16) {
            return false;
        }
        ctx->initialized = true;
        uint8_t j0[16];
        gcm_compute_j0(ctx->ctx->gcm_h, iv, (size_t)ivLength, j0);

        uint8_t expected_tag[16];
        gcm_compute_tag(ctx->ctx->round_keys, ctx->ctx->gcm_h, j0, inputData, (size_t)inputDataLength, expected_tag);

        uint8_t diff = 0;
        for (int i = 0; i < tagLength; ++i) {
            diff |= (uint8_t)(expected_tag[i] ^ tag[i]);
        }
        if (diff != 0) {
            return false;
        }

        uint8_t icb[16];
        memcpy(icb, j0, 16);
        gcm_inc32(icb);
        if (inputDataLength > 0) {
            gcm_gctr(ctx->ctx->round_keys, icb, inputData, (size_t)inputDataLength, outputData);
        }
        *outputDataLength = inputDataLength;
        return true;
    }

    if (algorithm == ALGORITHM_AES_CBC) {
        if ((inputDataLength % 16) != 0) {
            return false;
        }
        if (!ctx->initialized || (flags & CIPHER_FLAG_RESET_IV)) {
            if (!iv || ivLength != 16) return false;
            memcpy(ctx->ctx->cbc_iv, iv, 16);
            ctx->initialized = true;
        }

        uint8_t next_iv[16];
        uint8_t dec[16];
        for (int off = 0; off < inputDataLength; off += 16) {
            memcpy(next_iv, &inputData[off], 16);
            aes128_decrypt_block(ctx->ctx->round_keys, next_iv, dec);
            for (int i = 0; i < 16; ++i) {
                outputData[off + i] = dec[i] ^ ctx->ctx->cbc_iv[i];
            }
            memcpy(ctx->ctx->cbc_iv, next_iv, 16);
        }

        int plain_len = inputDataLength;
        if (flags & CIPHER_FLAG_FINISH) {
            if (plain_len < 16) return false;
            uint8_t pad = outputData[plain_len - 1];
            if (pad == 0 || pad > 16) return false;
            uint8_t bad = 0;
            for (uint8_t i = 0; i < pad; ++i) {
                bad |= (uint8_t)(outputData[plain_len - 1 - i] ^ pad);
            }
            if (bad != 0) return false;
            plain_len -= (int)pad;
        }

        *outputDataLength = plain_len;
        return true;
    }

    return false;
}

void PltGenerateRandomData(unsigned char* data, int length) {
    if (!data || length <= 0) return;
#if defined(_WIN32)
    (void)BCryptGenRandom(NULL, data, (ULONG)length, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
#elif defined(__APPLE__)
    arc4random_buf(data, (size_t)length);
#else
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        int off = 0;
        while (off < length) {
            ssize_t r = read(fd, data + off, (size_t)(length - off));
            if (r <= 0) break;
            off += (int)r;
        }
        close(fd);
    }
#endif
}
