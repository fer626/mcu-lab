#include "device_key.h"

#include <string.h>

#include "mbedtls/md.h"

/* Dominio opaco de derivacion (HKDF-SHA256, RFC 5869). */
static const char s_domain[] = "nk/1";

/*
 * HKDF-SHA256 (RFC 5869) con primitivas HMAC de mbedTLS.
 * Evita depender de CONFIG_MBEDTLS_HKDF_C en el enlace.
 */
void device_key_derive(const uint8_t seed[32], const uint8_t mac[6], uint8_t key[16])
{
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    uint8_t prk[32];
    uint8_t okm[32];
    uint8_t counter = 1;

    /* Extract: PRK = HMAC-SHA256(salt=mac, IKM=seed) */
    (void)mbedtls_md_hmac(md, mac, 6, seed, 32, prk);

    /* Expand (1 bloque, 16 bytes): T(1) = HMAC-SHA256(PRK, info || 0x01) */
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    (void)mbedtls_md_setup(&ctx, md, 1);
    (void)mbedtls_md_hmac_starts(&ctx, prk, sizeof(prk));
    (void)mbedtls_md_hmac_update(&ctx, (const unsigned char *)s_domain, sizeof(s_domain) - 1);
    (void)mbedtls_md_hmac_update(&ctx, &counter, 1);
    (void)mbedtls_md_hmac_finish(&ctx, okm);
    mbedtls_md_free(&ctx);

    memcpy(key, okm, 16);
}
