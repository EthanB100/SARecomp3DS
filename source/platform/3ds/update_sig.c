/* The update check's Ed25519 check (update_core.h upd_sig_check): Monocypher 4's crypto_ed25519_check (RFC 8032,
 * SHA-512; the plain crypto_eddsa_check would use BLAKE2b and not verify the signatures OpenSSL makes). The
 * vendored files (third_party/monocypher/, unchanged, their licence beside them; THIRD_PARTY_NOTICES.md) are
 * compiled here and in update_mono.c, so that the Makefile needs no folder of its own and the hardware test and
 * the benchmark builds get none of it (SETTINGS_ON, hw.h). The host test and the PC tool update_verify compile it
 * with -DUPD_NO_3DS. */
#ifndef UPD_NO_3DS
#include "hw.h"
#endif
#include "update_core.h"

#if defined(UPD_NO_3DS) || SETTINGS_ON

#include "third_party/monocypher/monocypher-ed25519.c"

int upd_sig_check(const uint8_t pub[32], const uint8_t sig[64], const uint8_t *msg, size_t len)
{
    if (upd_key_weak(pub)) /* a key left at zero must never be the one thing between a build and a forged file */
        return 0;
    return crypto_ed25519_check(sig, pub, msg, len) == 0;
}

#endif /* UPD_NO_3DS || SETTINGS_ON */
