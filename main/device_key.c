#include "device_key.h"

#include "mbedtls/hkdf.h"
#include "mbedtls/md.h"

/* Dominio opaco de derivacion (HKDF-SHA256, RFC 5869). */
static const char s_domain[] = "nk/1";

void device_key_derive(const uint8_t seed[32], const uint8_t mac[6], uint8_t key[16])
{
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    (void)mbedtls_hkdf(md, mac, 6, seed, 32,
                       (const unsigned char *)s_domain, sizeof(s_domain) - 1,
                       key, 16);
}
