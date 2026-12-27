// SPDX-License-Identifier: MIT
// XeCrypt*: the plain ciphers and SHA-1. The console's own keys and what needs them (online only) do not exist here.
#include "binding.h"
#include <CommonCrypto/CommonCryptor.h>
#include <algorithm>

using namespace kernel;

namespace
{
struct ShaState { be32 count, state[5]; uint8_t buffer[64]; };

void sha_block(ShaState &s, const uint8_t *data)
{
    uint32_t w[80], v[5];
    for (int i = 0; i < 16; i++) w[i] = ((const be32 *)data)[i];
    for (int i = 16; i < 80; i++) w[i] = __builtin_rotateleft32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    for (int i = 0; i < 5; i++) v[i] = s.state[i];
    for (int i = 0; i < 80; i++)
    {
        const uint32_t f = i < 20   ? ((v[1] & v[2]) | (~v[1] & v[3])) + 0x5A827999
                           : i < 40 ? (v[1] ^ v[2] ^ v[3]) + 0x6ED9EBA1
                           : i < 60 ? ((v[1] & v[2]) | (v[1] & v[3]) | (v[2] & v[3])) + 0x8F1BBCDC
                                    : (v[1] ^ v[2] ^ v[3]) + 0xCA62C1D6;
        const uint32_t t = __builtin_rotateleft32(v[0], 5) + f + v[4] + w[i];
        v[4] = v[3]; v[3] = v[2]; v[2] = __builtin_rotateleft32(v[1], 30); v[1] = v[0]; v[0] = t;
    }
    for (int i = 0; i < 5; i++) s.state[i] = s.state[i] + v[i];
}
void sha_update(ShaState &s, const uint8_t *data, uint32_t size)
{
    while (size)
    {
        const uint32_t at = s.count & 63, n = std::min(size, 64 - at);
        memcpy(s.buffer + at, data, n);
        s.count = s.count + n;
        data += n;
        size -= n;
        if (at + n == 64) sha_block(s, s.buffer);
    }
}
} // namespace

EXPORT(void, XeCryptShaInit, ShaState *s)
{
    s->count = 0;
    int i = 0;
    for (uint32_t v : {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u}) s->state[i++] = v;
}
EXPORT(void, XeCryptShaUpdate, ShaState *s, const uint8_t *data, uint32_t size) { sha_update(*s, data, size); }
EXPORT(void, XeCryptShaFinal, ShaState *s, uint8_t *digest, uint32_t size)
{
    be64 bits;
    bits = (uint64_t)s->count * 8;
    static constexpr uint8_t padding[64] = {0x80};
    sha_update(*s, padding, 1 + (119 - s->count % 64) % 64);
    sha_update(*s, (const uint8_t *)&bits, 8);
    memcpy(digest, s->state, std::min(size, 20u));
}

EXPORT(void, XeCryptSha, const uint8_t *a, uint32_t a_size, const uint8_t *b, uint32_t b_size, const uint8_t *c, uint32_t c_size, uint8_t *digest, uint32_t size)
{
    ShaState s;
    XeCryptShaInit_export(&s);
    if (a) sha_update(s, a, a_size);
    if (b) sha_update(s, b, b_size);
    if (c) sha_update(s, c, c_size);
    XeCryptShaFinal_export(&s, digest, size);
}
EXPORT_ANSWER(XeCryptMd5Init, 0)                                 // online only
EXPORT_ANSWER(XeCryptMd5Update, 0)
EXPORT_ANSWER(XeCryptMd5Final, 0)

struct Rc4State { uint8_t s[256], i, j; };
EXPORT(void, XeCryptRc4Key, Rc4State *state, const uint8_t *key, uint32_t size)
{
    for (int i = 0; i < 256; i++) state->s[i] = (uint8_t)i;
    for (uint32_t i = 0, j = 0; i < 256 && size; i++) { j = (j + state->s[i] + key[i % size]) & 255; std::swap(state->s[i], state->s[j]); }
    state->i = state->j = 0;
}
EXPORT(void, XeCryptRc4Ecb, Rc4State *state, uint8_t *data, uint32_t size)
{
    for (uint32_t n = 0; n < size; n++)
    {
        state->j += state->s[++state->i];
        std::swap(state->s[state->i], state->s[state->j]);
        data[n] ^= state->s[(uint8_t)(state->s[state->i] + state->s[state->j])];
    }
}

// The guest's key schedule is opaque to it: only the key itself is kept there.
EXPORT(void, XeCryptAesKey, uint8_t *state, const uint8_t *key) { memcpy(state, key, 16); }
EXPORT(void, XeCryptAesEcb, const uint8_t *state, const uint8_t *in, uint8_t *out, uint32_t encrypt)
{
    size_t done;
    CCCrypt(encrypt ? kCCEncrypt : kCCDecrypt, kCCAlgorithmAES, kCCOptionECBMode, state, 16, nullptr, in, 16, out, 16, &done);
}
EXPORT(void, XeCryptRandom, uint8_t *out, uint32_t size) { arc4random_buf(out, size); }
EXPORT(void, XeCryptBnQw_SwapDwQwLeBe, const be32 *in, be32 *out, uint32_t quads)
{
    for (uint32_t i = 0; i < quads; i++) { const uint32_t a = in[2 * i], b = in[2 * i + 1]; out[2 * i] = b; out[2 * i + 1] = a; }
}

EXPORT_ANSWER(XeCryptBnQwNeRsaPubCrypt, 0)
EXPORT_ANSWER(XeCryptBnQwNeRsaPrvCrypt, 0)
EXPORT_ANSWER(XeCryptBnQwNeRsaKeyGen, 0)
EXPORT_ANSWER(XeKeysQwNeRsaPrvCrypt, 0)
EXPORT_ANSWER(XeKeysGetKey, STATUS_NOT_IMPLEMENTED)
EXPORT_ANSWER(XeKeysGetKeyProperties, 0)

// A console's signature under 20 bytes, for saved games. Ours holds those bytes and proves nothing more: the console's key is not here.
constexpr uint32_t SIGNATURE = 0x228, SIGNED = 0x1A8;            // the size; where the signature proper begins, behind the certificate
EXPORT(uint32_t, XeKeysConsolePrivateKeySign, const uint8_t *digest, uint8_t *signature)
{
    memset(signature, 0, SIGNATURE);
    memcpy(signature + SIGNED, digest, 20);
    return 1;
}
EXPORT(uint32_t, XeKeysConsoleSignatureVerification, const uint8_t *digest, const uint8_t *signature, be32 *this_console)
{
    const bool right = !memcmp(signature + SIGNED, digest, 20);
    if (this_console) *this_console = right;
    return right;
}
