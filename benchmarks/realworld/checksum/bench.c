/* SHA-256 and CRC-32 over a generated buffer. See bench.agr. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static const uint32_t K[64] = {
    1116352408u, 1899447441u, 3049323471u, 3921009573u, 961987163u, 1508970993u, 2453635748u, 2870763221u,
    3624381080u, 310598401u, 607225278u, 1426881987u, 1925078388u, 2162078206u, 2614888103u, 3248222580u,
    3835390401u, 4022224774u, 264347078u, 604807628u, 770255983u, 1249150122u, 1555081692u, 1996064986u,
    2554220882u, 2821834349u, 2952996808u, 3210313671u, 3336571891u, 3584528711u, 113926993u, 338241895u,
    666307205u, 773529912u, 1294757372u, 1396182291u, 1695183700u, 1986661051u, 2177026350u, 2456956037u,
    2730485921u, 2820302411u, 3259730800u, 3345764771u, 3516065817u, 3600352804u, 4094571909u, 275423344u,
    430227734u, 506948616u, 659060556u, 883997877u, 958139571u, 1322822218u, 1537002063u, 1747873779u,
    1955562222u, 2024104815u, 2227730452u, 2361852424u, 2428436474u, 2756734187u, 3204031479u, 3329325298u};

static uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

static void sha_block(uint32_t st[8], uint32_t w[64])
{
    for (int i = 16; i < 64; i++) {
        uint32_t x = w[i - 15], y = w[i - 2];
        uint32_t s0 = rotr(x, 7) ^ rotr(x, 18) ^ (x >> 3);
        uint32_t s1 = rotr(y, 17) ^ rotr(y, 19) ^ (y >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
    uint32_t e = st[4], f = st[5], g = st[6], h = st[7];
    for (int i = 0; i < 64; i++) {
        uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + ch + K[i] + w[i];
        uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    st[0] += a;
    st[1] += b;
    st[2] += c;
    st[3] += d;
    st[4] += e;
    st[5] += f;
    st[6] += g;
    st[7] += h;
}

static uint32_t padded_byte(const uint8_t *data, size_t len, size_t total, size_t i)
{
    if (i < len)
        return data[i];
    if (i == len)
        return 128;
    if (i < total - 8)
        return 0;
    return (uint32_t)(((uint64_t)len * 8 >> ((total - 1 - i) * 8)) & 255);
}

static void sha256(const uint8_t *data, size_t len, uint32_t st[8])
{
    static const uint32_t init[8] = {1779033703u, 3144134277u, 1013904242u, 2773480762u,
                                     1359893119u, 2600822924u, 528734635u,  1541459225u};
    uint32_t w[64];
    for (int i = 0; i < 8; i++)
        st[i] = init[i];
    size_t whole = len / 64 * 64;
    for (size_t q = 0; q < whole; q += 64) {
        for (size_t i = 0; i < 16; i++) {
            const uint8_t *p = data + q + i * 4;
            w[i] = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
        }
        sha_block(st, w);
    }
    size_t total = ((len + 8) / 64 + 1) * 64;
    for (size_t q = whole; q < total; q += 64) {
        for (size_t i = 0; i < 16; i++) {
            uint32_t word = 0;
            for (size_t j = 0; j < 4; j++)
                word = word << 8 | padded_byte(data, len, total, q + i * 4 + j);
            w[i] = word;
        }
        sha_block(st, w);
    }
}

static uint32_t crc32(const uint32_t table[256], const uint8_t *data, size_t len)
{
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < len; i++)
        c = table[(c ^ data[i]) & 255] ^ (c >> 8);
    return ~c;
}

int main(int argc, char **argv)
{
    size_t records = argc > 1 ? (size_t)atoll(argv[1]) : 4;
    size_t n = records * 4096;
    uint64_t rng = 2024;
    uint8_t *data = malloc(n ? n : 1);
    if (!data)
        return 1;
    for (size_t i = 0; i < n; i++) {
        rng = rng * 6364136223846793005u + 1442695040888963407u;
        data[i] = (uint8_t)(rng >> 33);
    }
    uint32_t table[256];
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? (c >> 1) ^ 0xedb88320u : c >> 1;
        table[i] = c;
    }
    uint32_t digest[8];
    sha256(data, n, digest);
    for (int i = 0; i < 8; i++)
        printf("%08x", digest[i]);
    printf("\n%08x\n", crc32(table, data, n));
    uint32_t mix = 0;
    for (size_t p = 0; p < n; p += 4096) {
        sha256(data + p, 4096, digest);
        mix = (mix * 31) ^ digest[0] ^ crc32(table, data + p, 4096);
    }
    printf("%u\n", mix);
    free(data);
    return 0;
}
