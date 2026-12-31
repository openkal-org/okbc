// The instructions for AES, SHA-1, SHA-2, SHA-3 and GHASH, used as a library uses them, on the
// known answers of the standards: FIPS 197 appendices B and C, the examples of FIPS 180-4 and FIPS
// 202, and test cases of the specification of GCM. Each value is also computed by the processor,
// natively.
#include <arm_neon.h>

typedef unsigned long u64;
void say(const char* text, u64 length);

static int put(char* line, int n, const unsigned char* bytes, int count) {
    line[n++] = ' ';
    for (int i = 0; i < count; ++i)
        line[n++] = "0123456789abcdef"[bytes[i] >> 4],
        line[n++] = "0123456789abcdef"[bytes[i] & 15];
    return n;
}
static void hex2(const char* name, const unsigned char* one, int count, const unsigned char* other,
                 int more) {
    char line[320];
    int n = 0;
    while (*name)
        line[n++] = *name++;
    n = put(line, n, one, count);
    if (more)
        n = put(line, n, other, more);
    line[n++] = '\n';
    say(line, (u64)n);
}
static void hex(const char* name, const unsigned char* bytes, int count) {
    hex2(name, bytes, count, 0, 0);
}

// ── AES ──

// AESE is AddRoundKey, SubBytes and ShiftRows; rows do not move in a vector of four equal columns,
// so SubWord comes of it.
static uint32_t sub_word(uint32_t word) {
    return vgetq_lane_u32(vreinterpretq_u32_u8(
                              vaeseq_u8(vreinterpretq_u8_u32(vdupq_n_u32(word)), vdupq_n_u8(0))),
                          0);
}

// The round keys of a key of 4, 6 or 8 words, and the number of rounds.
struct Keys {
    uint32_t words[60];
    int rounds;
};
static void expand(struct Keys* keys, const unsigned char* key, int length) {
    keys->rounds = length + 6;
    for (int i = 0; i < length; ++i)
        __builtin_memcpy(&keys->words[i], key + 4 * i, 4);
    uint32_t round_constant = 1;
    for (int i = length; i < 4 * (keys->rounds + 1); ++i) {
        uint32_t word = keys->words[i - 1];
        if (i % length == 0) {
            word = sub_word((word >> 8) | (word << 24)) ^ round_constant;
            round_constant = (round_constant << 1) ^ ((round_constant & 0x80) ? 0x11b : 0);
        } else if (length > 6 && i % length == 4) {
            word = sub_word(word);
        }
        keys->words[i] = keys->words[i - length] ^ word;
    }
}
static uint8x16_t round_key(const struct Keys* keys, int round) {
    return vreinterpretq_u8_u32(vld1q_u32(keys->words + 4 * round));
}

static uint8x16_t encrypt(const struct Keys* keys, uint8x16_t block) {
    for (int round = 0; round < keys->rounds - 1; ++round)
        block = vaesmcq_u8(vaeseq_u8(block, round_key(keys, round)));
    return veorq_u8(vaeseq_u8(block, round_key(keys, keys->rounds - 1)),
                    round_key(keys, keys->rounds));
}
// The equivalent inverse cipher: the inner round keys go through InvMixColumns.
static uint8x16_t decrypt(const struct Keys* keys, uint8x16_t block) {
    block = vaesimcq_u8(vaesdq_u8(block, round_key(keys, keys->rounds)));
    for (int round = keys->rounds - 1; round > 1; --round)
        block = vaesimcq_u8(vaesdq_u8(block, vaesimcq_u8(round_key(keys, round))));
    return veorq_u8(vaesdq_u8(block, vaesimcq_u8(round_key(keys, 1))), round_key(keys, 0));
}

static void aes(void) {
    static const unsigned char key_b[16] = {0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
                                            0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c};
    static const unsigned char plain_b[16] = {0x32, 0x43, 0xf6, 0xa8, 0x88, 0x5a, 0x30, 0x8d,
                                              0x31, 0x31, 0x98, 0xa2, 0xe0, 0x37, 0x07, 0x34};
    struct Keys keys;
    unsigned char out[16], back[16], key[32], plain[16];
    expand(&keys, key_b, 4);
    vst1q_u8(out, encrypt(&keys, vld1q_u8(plain_b)));
    hex("aes", out, 16);
    for (int i = 0; i < 32; ++i)
        key[i] = (unsigned char)i;
    for (int i = 0; i < 16; ++i)
        plain[i] = (unsigned char)(0x11 * i);
    for (int length = 4; length <= 8; length += 2) {
        expand(&keys, key, length);
        vst1q_u8(out, encrypt(&keys, vld1q_u8(plain)));
        vst1q_u8(back, decrypt(&keys, vld1q_u8(out)));
        hex2(length == 4 ? "aes128" : length == 6 ? "aes192" : "aes256", out, 16, back, 16);
    }
}

// ── padding ──

// A message of `length` bytes padded into `blocks` of `block` bytes, its length in bits in the last
// eight; returns the number of blocks. `out` holds two blocks.
static int pad(unsigned char* out, const char* message, u64 length, int block) {
    const int blocks = length + 1 + block / 8 <= (u64)block ? 1 : 2;
    for (int i = 0; i < blocks * block; ++i)
        out[i] = 0;
    for (u64 i = 0; i < length; ++i)
        out[i] = (unsigned char)message[i];
    out[length] = 0x80;
    for (int i = 0; i < 8; ++i)
        out[blocks * block - 1 - i] = (unsigned char)((length * 8) >> (8 * i));
    return blocks;
}
static u64 length_of(const char* text) {
    u64 n = 0;
    while (text[n])
        ++n;
    return n;
}

static const char* abc = "abc";
static const char* two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
static const char* long_two = "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijkl"
                              "mnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";

// ── SHA-1 and SHA-256 ──

static const uint32_t k256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static void sha1(const char* name, const char* message) {
    unsigned char data[128], out[20];
    const int blocks = pad(data, message, length_of(message), 64);
    const uint32_t start[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476},
                   k[4] = {0x5a827999, 0x6ed9eba1, 0x8f1bbcdc, 0xca62c1d6};
    uint32x4_t abcd = vld1q_u32(start);
    uint32_t e = 0xc3d2e1f0;
    for (int at = 0; at < blocks; ++at) {
        const uint32x4_t before = abcd;
        const uint32_t e_before = e;
        uint32x4_t words[4];
        for (int i = 0; i < 4; ++i)
            words[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 64 * at + 16 * i)));
        for (int i = 0; i < 20; ++i) {
            const uint32x4_t given = vaddq_u32(words[i % 4], vdupq_n_u32(k[i / 5]));
            const uint32_t next = vsha1h_u32(vgetq_lane_u32(abcd, 0));
            if (i < 16)
                words[i % 4] = vsha1su1q_u32(vsha1su0q_u32(words[i % 4], words[(i + 1) % 4],
                                                           words[(i + 2) % 4]),
                                             words[(i + 3) % 4]);
            abcd = i < 5                 ? vsha1cq_u32(abcd, e, given)
                   : (i >= 10 && i < 15) ? vsha1mq_u32(abcd, e, given)
                                         : vsha1pq_u32(abcd, e, given);
            e = next;
        }
        abcd = vaddq_u32(abcd, before), e += e_before;
    }
    vst1q_u8(out, vrev32q_u8(vreinterpretq_u8_u32(abcd)));
    for (int i = 0; i < 4; ++i)
        out[16 + i] = (unsigned char)(e >> (24 - 8 * i));
    hex(name, out, 20);
}

static void sha256(const char* name, const char* message) {
    unsigned char data[128], out[32];
    const int blocks = pad(data, message, length_of(message), 64);
    const uint32_t start[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                               0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint32x4_t abcd = vld1q_u32(start), efgh = vld1q_u32(start + 4);
    for (int at = 0; at < blocks; ++at) {
        const uint32x4_t first = abcd, second = efgh;
        uint32x4_t words[4];
        for (int i = 0; i < 4; ++i)
            words[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 64 * at + 16 * i)));
        for (int i = 0; i < 16; ++i) {
            const uint32x4_t given = vaddq_u32(words[i % 4], vld1q_u32(k256 + 4 * i)),
                             before = abcd;
            if (i < 12)
                words[i % 4] = vsha256su1q_u32(vsha256su0q_u32(words[i % 4], words[(i + 1) % 4]),
                                               words[(i + 2) % 4], words[(i + 3) % 4]);
            abcd = vsha256hq_u32(abcd, efgh, given);
            efgh = vsha256h2q_u32(efgh, before, given);
        }
        abcd = vaddq_u32(abcd, first), efgh = vaddq_u32(efgh, second);
    }
    vst1q_u8(out, vrev32q_u8(vreinterpretq_u8_u32(abcd)));
    vst1q_u8(out + 16, vrev32q_u8(vreinterpretq_u8_u32(efgh)));
    hex(name, out, 32);
}

// ── SHA-384 and SHA-512 ──

static const uint64_t k512[80] = {
    0x428a2f98d728ae22, 0x7137449123ef65cd, 0xb5c0fbcfec4d3b2f, 0xe9b5dba58189dbbc,
    0x3956c25bf348b538, 0x59f111f1b605d019, 0x923f82a4af194f9b, 0xab1c5ed5da6d8118,
    0xd807aa98a3030242, 0x12835b0145706fbe, 0x243185be4ee4b28c, 0x550c7dc3d5ffb4e2,
    0x72be5d74f27b896f, 0x80deb1fe3b1696b1, 0x9bdc06a725c71235, 0xc19bf174cf692694,
    0xe49b69c19ef14ad2, 0xefbe4786384f25e3, 0x0fc19dc68b8cd5b5, 0x240ca1cc77ac9c65,
    0x2de92c6f592b0275, 0x4a7484aa6ea6e483, 0x5cb0a9dcbd41fbd4, 0x76f988da831153b5,
    0x983e5152ee66dfab, 0xa831c66d2db43210, 0xb00327c898fb213f, 0xbf597fc7beef0ee4,
    0xc6e00bf33da88fc2, 0xd5a79147930aa725, 0x06ca6351e003826f, 0x142929670a0e6e70,
    0x27b70a8546d22ffc, 0x2e1b21385c26c926, 0x4d2c6dfc5ac42aed, 0x53380d139d95b3df,
    0x650a73548baf63de, 0x766a0abb3c77b2a8, 0x81c2c92e47edaee6, 0x92722c851482353b,
    0xa2bfe8a14cf10364, 0xa81a664bbc423001, 0xc24b8b70d0f89791, 0xc76c51a30654be30,
    0xd192e819d6ef5218, 0xd69906245565a910, 0xf40e35855771202a, 0x106aa07032bbd1b8,
    0x19a4c116b8d2d0c8, 0x1e376c085141ab53, 0x2748774cdf8eeb99, 0x34b0bcb5e19b48a8,
    0x391c0cb3c5c95a63, 0x4ed8aa4ae3418acb, 0x5b9cca4f7763e373, 0x682e6ff3d6b2b8a3,
    0x748f82ee5defb2fc, 0x78a5636f43172f60, 0x84c87814a1f0ab72, 0x8cc702081a6439ec,
    0x90befffa23631e28, 0xa4506cebde82bde9, 0xbef9a3f7b2c67915, 0xc67178f2e372532b,
    0xca273eceea26619c, 0xd186b8c721c0c207, 0xeada7dd6cde0eb1e, 0xf57d4f7fee6ed178,
    0x06f067aa72176fba, 0x0a637dc5a2c898a6, 0x113f9804bef90dae, 0x1b710b35131c471b,
    0x28db77f523047d84, 0x32caab7b40c72493, 0x3c9ebe0a15c9bebc, 0x431d67c49c100d4c,
    0x4cc5d4becb3e42b6, 0x597f299cfc657e2a, 0x5fcb6fab3ad6faec, 0x6c44198c4a475817,
};
static const uint64_t start512[8] = {
    0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1,
    0x510e527fade682d1, 0x9b05688c2b3e6c1f, 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179,
};
static const uint64_t start384[8] = {
    0xcbbb9d5dc1059ed8, 0x629a292a367cd507, 0x9159015a3070dd17, 0x152fecd8f70e5939,
    0x67332667ffc00b31, 0x8eb44a8768581511, 0xdb0c2e0d64f98fa7, 0x47b5481dbefa4fa4,
};

static void sha512(const char* name, const char* message, const uint64_t* start, int digest) {
    unsigned char data[256], out[64];
    const int blocks = pad(data, message, length_of(message), 128);
    uint64x2_t ab = vld1q_u64(start), cd = vld1q_u64(start + 2), ef = vld1q_u64(start + 4),
               gh = vld1q_u64(start + 6);
    for (int at = 0; at < blocks; ++at) {
        const uint64x2_t first = ab, second = cd, third = ef, fourth = gh;
        uint64x2_t words[8];
        for (int i = 0; i < 8; ++i)
            words[i] = vreinterpretq_u64_u8(vrev64q_u8(vld1q_u8(data + 128 * at + 16 * i)));
        for (int i = 0; i < 40; ++i) {
            uint64x2_t sum = vaddq_u64(words[i % 8], vld1q_u64(k512 + 2 * i));
            sum = vaddq_u64(vextq_u64(sum, sum, 1), gh);
            const uint64x2_t middle =
                vsha512hq_u64(sum, vextq_u64(ef, gh, 1), vextq_u64(cd, ef, 1));
            if (i < 32)
                words[i % 8] =
                    vsha512su1q_u64(vsha512su0q_u64(words[i % 8], words[(i + 1) % 8]),
                                    words[(i + 7) % 8],
                                    vextq_u64(words[(i + 4) % 8], words[(i + 5) % 8], 1));
            const uint64x2_t next = vsha512h2q_u64(middle, cd, ab), upper = vaddq_u64(cd, middle);
            gh = ef, ef = upper, cd = ab, ab = next;
        }
        ab = vaddq_u64(ab, first), cd = vaddq_u64(cd, second), ef = vaddq_u64(ef, third),
        gh = vaddq_u64(gh, fourth);
    }
    vst1q_u8(out, vrev64q_u8(vreinterpretq_u8_u64(ab))),
        vst1q_u8(out + 16, vrev64q_u8(vreinterpretq_u8_u64(cd)));
    vst1q_u8(out + 32, vrev64q_u8(vreinterpretq_u8_u64(ef))),
        vst1q_u8(out + 48, vrev64q_u8(vreinterpretq_u8_u64(gh)));
    hex(name, out, digest);
}

// ── SHA-3 ──

static const uint64_t round_constants[24] = {
    0x0000000000000001, 0x0000000000008082, 0x800000000000808a, 0x8000000080008000,
    0x000000000000808b, 0x0000000080000001, 0x8000000080008081, 0x8000000000008009,
    0x000000000000008a, 0x0000000000000088, 0x0000000080008009, 0x000000008000000a,
    0x000000008000808b, 0x800000000000008b, 0x8000000000008089, 0x8000000000008003,
    0x8000000000008002, 0x8000000000000080, 0x000000000000800a, 0x800000008000000a,
    0x8000000080008081, 0x8000000000008080, 0x0000000080000001, 0x8000000080008008,
};

// Keccak-f[1600], a lane in both halves of a vector: theta with EOR3 and RAX1, rho and pi with XAR,
// chi with BCAX.
static void keccak(uint64x2_t state[25]) {
    for (int round = 0; round < 24; ++round) {
        uint64x2_t columns[5], mixed[5], moved[25];
        for (int x = 0; x < 5; ++x)
            columns[x] = veor3q_u64(veor3q_u64(state[x], state[x + 5], state[x + 10]),
                                    state[x + 15], state[x + 20]);
        for (int x = 0; x < 5; ++x)
            mixed[x] = vrax1q_u64(columns[(x + 4) % 5], columns[(x + 1) % 5]);
        // Lane (x, y) goes to (y, 2x + 3y), turned left by its own amount r: XAR turns right by 64
        // - r.
        moved[0] = vxarq_u64(state[0], mixed[0], 0);
        moved[10] = vxarq_u64(state[1], mixed[1], 63);
        moved[20] = vxarq_u64(state[2], mixed[2], 2);
        moved[5] = vxarq_u64(state[3], mixed[3], 36);
        moved[15] = vxarq_u64(state[4], mixed[4], 37);
        moved[16] = vxarq_u64(state[5], mixed[0], 28);
        moved[1] = vxarq_u64(state[6], mixed[1], 20);
        moved[11] = vxarq_u64(state[7], mixed[2], 58);
        moved[21] = vxarq_u64(state[8], mixed[3], 9);
        moved[6] = vxarq_u64(state[9], mixed[4], 44);
        moved[7] = vxarq_u64(state[10], mixed[0], 61);
        moved[17] = vxarq_u64(state[11], mixed[1], 54);
        moved[2] = vxarq_u64(state[12], mixed[2], 21);
        moved[12] = vxarq_u64(state[13], mixed[3], 39);
        moved[22] = vxarq_u64(state[14], mixed[4], 25);
        moved[23] = vxarq_u64(state[15], mixed[0], 23);
        moved[8] = vxarq_u64(state[16], mixed[1], 19);
        moved[18] = vxarq_u64(state[17], mixed[2], 49);
        moved[3] = vxarq_u64(state[18], mixed[3], 43);
        moved[13] = vxarq_u64(state[19], mixed[4], 56);
        moved[14] = vxarq_u64(state[20], mixed[0], 46);
        moved[24] = vxarq_u64(state[21], mixed[1], 62);
        moved[9] = vxarq_u64(state[22], mixed[2], 3);
        moved[19] = vxarq_u64(state[23], mixed[3], 8);
        moved[4] = vxarq_u64(state[24], mixed[4], 50);
        for (int y = 0; y < 25; y += 5)
            for (int x = 0; x < 5; ++x)
                state[x + y] =
                    vbcaxq_u64(moved[x + y], moved[(x + 2) % 5 + y], moved[(x + 1) % 5 + y]);
        state[0] = veorq_u64(state[0], vdupq_n_u64(round_constants[round]));
    }
}

// SHA-3 of a message shorter than the rate, which is 200 bytes less two digests.
static void sha3(const char* name, const char* message, int digest) {
    const int rate = 200 - 2 * digest;
    unsigned char block[200], out[64];
    const u64 length = length_of(message);
    for (int i = 0; i < 200; ++i)
        block[i] = 0;
    for (u64 i = 0; i < length; ++i)
        block[i] = (unsigned char)message[i];
    block[length] ^= 0x06, block[rate - 1] ^= 0x80;
    uint64x2_t state[25];
    for (int i = 0; i < 25; ++i)
        state[i] =
            vreinterpretq_u64_u8(vcombine_u8(vld1_u8(block + 8 * i), vld1_u8(block + 8 * i)));
    keccak(state);
    for (int i = 0; 8 * i < digest; ++i)
        vst1_u8(out + 8 * i, vreinterpret_u8_u64(vget_low_u64(state[i])));
    hex(name, out, digest);
}

// ── GCM ──

// A product in GF(2^128) of GHASH, on the bits reflected: there the polynomial is x^128 + x^7 + x^2
// + x + 1.
static uint8x16_t product(uint8x16_t a, uint8x16_t b) {
    const poly64x2_t x = vreinterpretq_p64_u8(vrbitq_u8(a)), y = vreinterpretq_p64_u8(vrbitq_u8(b));
    const uint64x2_t low =
        vreinterpretq_u64_p128(vmull_p64(vgetq_lane_p64(x, 0), vgetq_lane_p64(y, 0)));
    const uint64x2_t high = vreinterpretq_u64_p128(vmull_high_p64(x, y));
    const uint64x2_t middle =
        veorq_u64(vreinterpretq_u64_p128(vmull_p64(vgetq_lane_p64(x, 0), vgetq_lane_p64(y, 1))),
                  vreinterpretq_u64_p128(vmull_p64(vgetq_lane_p64(x, 1), vgetq_lane_p64(y, 0))));
    u64 words[4] = {vgetq_lane_u64(low, 0), vgetq_lane_u64(low, 1) ^ vgetq_lane_u64(middle, 0),
                    vgetq_lane_u64(high, 0) ^ vgetq_lane_u64(middle, 1), vgetq_lane_u64(high, 1)};
    const uint64x2_t upper = vreinterpretq_u64_p128(vmull_p64((poly64_t)words[3], (poly64_t)0x87));
    words[1] ^= vgetq_lane_u64(upper, 0), words[2] ^= vgetq_lane_u64(upper, 1);
    const uint64x2_t lower = vreinterpretq_u64_p128(vmull_p64((poly64_t)words[2], (poly64_t)0x87));
    words[0] ^= vgetq_lane_u64(lower, 0), words[1] ^= vgetq_lane_u64(lower, 1);
    return vrbitq_u8(vreinterpretq_u8_u64(vld1q_u64(words)));
}

static uint8x16_t hash(uint8x16_t so_far, const unsigned char* data, int length, uint8x16_t key) {
    for (int at = 0; at < length; at += 16) {
        unsigned char block[16];
        for (int i = 0; i < 16; ++i)
            block[i] = at + i < length ? data[at + i] : 0;
        so_far = product(veorq_u8(so_far, vld1q_u8(block)), key);
    }
    return so_far;
}
// GCM with an IV of 96 bits: the counter is the IV and a number of four bytes, 1 for the tag, from
// 2 for the text.
static void gcm(const char* name, const unsigned char* key, int words, const unsigned char* iv,
                const unsigned char* plain, int length, const unsigned char* more,
                int more_length) {
    struct Keys keys;
    expand(&keys, key, words);
    const uint8x16_t hash_key = encrypt(&keys, vdupq_n_u8(0));
    unsigned char counter[16], sealed[64], stream[16], lengths[16], tag[16];
    for (int i = 0; i < 12; ++i)
        counter[i] = iv[i];
    for (int at = 0; at < length; at += 16) {
        const uint32_t number = 2 + at / 16;
        for (int i = 0; i < 4; ++i)
            counter[12 + i] = (unsigned char)(number >> (24 - 8 * i));
        vst1q_u8(stream, encrypt(&keys, vld1q_u8(counter)));
        for (int i = at; i < at + 16 && i < length; ++i)
            sealed[i] = plain[i] ^ stream[i - at];
    }
    for (int i = 0; i < 8; ++i)
        lengths[i] = (unsigned char)(((u64)more_length * 8) >> (56 - 8 * i)),
        lengths[8 + i] = (unsigned char)(((u64)length * 8) >> (56 - 8 * i));
    uint8x16_t sum = hash(vdupq_n_u8(0), more, more_length, hash_key);
    sum = hash(sum, sealed, length, hash_key);
    sum = hash(sum, lengths, 16, hash_key);
    for (int i = 0; i < 4; ++i)
        counter[12 + i] = i == 3;
    vst1q_u8(tag, veorq_u8(sum, encrypt(&keys, vld1q_u8(counter))));
    if (length)
        hex2(name, sealed, length, tag, 16);
    else
        hex(name, tag, 16);
}

// Test cases 1 to 4 (a key of 128 bits), 13 and 16 (of 256).
static void gcm_cases(void) {
    static const unsigned char zeros[32] = {0};
    static const unsigned char key[32] = {0xfe, 0xff, 0xe9, 0x92, 0x86, 0x65, 0x73, 0x1c,
                                          0x6d, 0x6a, 0x8f, 0x94, 0x67, 0x30, 0x83, 0x08,
                                          0xfe, 0xff, 0xe9, 0x92, 0x86, 0x65, 0x73, 0x1c,
                                          0x6d, 0x6a, 0x8f, 0x94, 0x67, 0x30, 0x83, 0x08};
    static const unsigned char iv[12] = {0xca, 0xfe, 0xba, 0xbe, 0xfa, 0xce,
                                         0xdb, 0xad, 0xde, 0xca, 0xf8, 0x88};
    static const unsigned char plain[64] = {
        0xd9, 0x31, 0x32, 0x25, 0xf8, 0x84, 0x06, 0xe5, 0xa5, 0x59, 0x09, 0xc5, 0xaf,
        0xf5, 0x26, 0x9a, 0x86, 0xa7, 0xa9, 0x53, 0x15, 0x34, 0xf7, 0xda, 0x2e, 0x4c,
        0x30, 0x3d, 0x8a, 0x31, 0x8a, 0x72, 0x1c, 0x3c, 0x0c, 0x95, 0x95, 0x68, 0x09,
        0x53, 0x2f, 0xcf, 0x0e, 0x24, 0x49, 0xa6, 0xb5, 0x25, 0xb1, 0x6a, 0xed, 0xf5,
        0xaa, 0x0d, 0xe6, 0x57, 0xba, 0x63, 0x7b, 0x39, 0x1a, 0xaf, 0xd2, 0x55,
    };
    static const unsigned char more[20] = {0xfe, 0xed, 0xfa, 0xce, 0xde, 0xad, 0xbe,
                                           0xef, 0xfe, 0xed, 0xfa, 0xce, 0xde, 0xad,
                                           0xbe, 0xef, 0xab, 0xad, 0xda, 0xd2};
    gcm("gcm1", zeros, 4, zeros, zeros, 0, 0, 0);
    gcm("gcm2", zeros, 4, zeros, zeros, 16, 0, 0);
    gcm("gcm3", key, 4, iv, plain, 64, 0, 0);
    gcm("gcm4", key, 4, iv, plain, 60, more, 20);
    gcm("gcm13", zeros, 8, zeros, zeros, 0, 0, 0);
    gcm("gcm16", key, 8, iv, plain, 60, more, 20);
}

void cases(void) {
    aes();
    sha1("sha1", abc);
    sha1("sha1-2", two);
    sha256("sha256", abc);
    sha256("sha256-2", two);
    sha512("sha384", abc, start384, 48);
    sha512("sha512", abc, start512, 64);
    sha512("sha512-2", long_two, start512, 64);
    sha3("sha3-256", abc, 32);
    sha3("sha3-512", abc, 64);
    gcm_cases();
}
