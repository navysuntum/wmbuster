/* Host-side known-answer tests for the software AES-128 in
 * src/protocol/wmbus_aes.c.
 *
 *   - FIPS-197 Appendix C.1 (single block encrypt / decrypt)
 *   - NIST SP 800-38A F.2.2 (CBC-AES128 decrypt) and F.5.1 (CTR-AES128;
 *     the counter's last byte wraps 0xFF -> 0x00 between blocks, so the
 *     big-endian carry is exercised)
 *   - mode-5 and ELL IV layout on synthetic header values
 */

#include "../src/protocol/wmbus_aes.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

static int hex_n(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return 10 + c - 'a';
    if(c >= 'A' && c <= 'F') return 10 + c - 'A';
    return -1;
}

static size_t hex2bin(const char* h, uint8_t* out, size_t cap) {
    size_t n = 0;
    while(h[0] && h[1] && n < cap) {
        int hi = hex_n(h[0]), lo = hex_n(h[1]);
        if(hi < 0 || lo < 0) break;
        out[n++] = (uint8_t)((hi << 4) | lo);
        h += 2;
    }
    return n;
}

static void expect(const char* name, const uint8_t* got, const char* want_hex) {
    uint8_t want[64];
    size_t n = hex2bin(want_hex, want, sizeof(want));
    if(memcmp(got, want, n) != 0) {
        printf("FAIL %s\n  got  ", name);
        for(size_t i = 0; i < n; i++) printf("%02x", got[i]);
        printf("\n  want %s\n", want_hex);
        failures++;
    } else {
        printf("ok   %s\n", name);
    }
}

int main(void) {
    uint8_t key[16], in[64], out[64], iv[16];

    /* FIPS-197 C.1 */
    hex2bin("000102030405060708090a0b0c0d0e0f", key, 16);
    hex2bin("00112233445566778899aabbccddeeff", in, 16);
    wmbus_aes128_encrypt_block(key, in, out);
    expect("fips197 c.1 encrypt", out, "69c4e0d86a7b0430d8cdb78070b4c55a");
    wmbus_aes128_decrypt_block(key, out, out);
    expect("fips197 c.1 decrypt", out, "00112233445566778899aabbccddeeff");

    /* SP 800-38A F.2.2 CBC-AES128.Decrypt, first two blocks */
    hex2bin("2b7e151628aed2a6abf7158809cf4f3c", key, 16);
    hex2bin("000102030405060708090a0b0c0d0e0f", iv, 16);
    hex2bin("7649abac8119b246cee98e9b12e9197d"
            "5086cb9b507219ee95db113a917678b2", in, 32);
    if(!wmbus_aes_cbc_decrypt(key, iv, in, 32, out)) {
        printf("FAIL cbc returned false\n");
        failures++;
    }
    expect("sp800-38a f.2.2 cbc decrypt", out,
           "6bc1bee22e409f96e93d7e117393172a"
           "ae2d8a571e03ac9c9eb76fac45af8e51");
    if(wmbus_aes_cbc_decrypt(key, iv, in, 17, out)) {
        printf("FAIL cbc accepted a partial block\n");
        failures++;
    }

    /* SP 800-38A F.5.1 CTR-AES128.Encrypt, first two blocks, plus a
     * 5-byte tail to check the partial last block. */
    hex2bin("f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff", iv, 16);
    hex2bin("6bc1bee22e409f96e93d7e117393172a"
            "ae2d8a571e03ac9c9eb76fac45af8e51", in, 32);
    wmbus_aes_ctr_xor(key, iv, in, 32, out);
    expect("sp800-38a f.5.1 ctr", out,
           "874d6191b620e3261bef6864990db6ce"
           "9806f66b7970fdff8617187bb9fffdff");
    wmbus_aes_ctr_xor(key, iv, out, 32, out); /* in place, round trip */
    expect("ctr round trip in place", out,
           "6bc1bee22e409f96e93d7e117393172a"
           "ae2d8a571e03ac9c9eb76fac45af8e51");
    wmbus_aes_ctr_xor(key, iv, in, 21, out);
    expect("ctr partial tail", out,
           "874d6191b620e3261bef6864990db6ce"
           "9806f66b79");

    /* Mode-5 IV: M(2) A(6) AccessNo x 8 */
    WmbusCryptoIvCtx c5 = {.m_field = 0x2C2D, .access_no = 0xA5};
    hex2bin("7856341201070000", c5.a_field, 8);
    wmbus_aes_build_iv5(&c5, iv);
    expect("mode-5 iv layout", iv, "2d2c785634120107a5a5a5a5a5a5a5a5");

    /* ELL IV: M(2) A(6) CC&~0x12 SN(4) 00 00 00 */
    uint8_t a[6], sn[4];
    hex2bin("785634121b16", a, 6);
    hex2bin("11223344", sn, 4);
    wmbus_ell_build_iv(0x2C2D, a, 0x32, sn, iv);
    expect("ell iv layout", iv, "2d2c785634121b162011223344000000");

    if(failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("all AES tests passed\n");
    return 0;
}
