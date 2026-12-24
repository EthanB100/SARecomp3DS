/* Where the play app's update check asks, and the keys it believes (update.c, update_core.c).
 *
 * The file is the signed text manifest-v1.txt on the branch update-manifest of the project's public repository:
 * first from raw.githubusercontent.com, then, only after an HTTP answer that was not 200, from github.com (which
 * redirects to the first). A redirect is followed only to one of the two hosts of UPD_HOST_1 and UPD_HOST_2.
 * UPD_DOWNLOAD_PREFIX is where a release's file lies (the manifest's paths are under it; read by the second step,
 * the download, not by the check).
 *
 * The keys: the Ed25519 public keys k1 (in use) and k2 (the reserve), 64 hex digits each: the project's release keys,
 * set on 2026-12-08 (their pairing is the host check update_keys, against tests/update/keycheck-k1.txt and -k2.txt).
 * All zero means "not set": a build whose keys are not set, or whose UPD_URL_1 is empty, has no update check (the
 * Settings line reads "This build does not check for updates."), and tools/packaging/build_cia.sh --release refuses to
 * package it.
 *
 * A fork that publishes its own builds empties UPD_URL_1 or puts its own addresses and keys here. */
#pragma once

#define UPD_URL_1 "https://raw.githubusercontent.com/EthanB100/SARecomp3DS/update-manifest/manifest-v1.txt"
#define UPD_URL_2 "https://github.com/EthanB100/SARecomp3DS/raw/update-manifest/manifest-v1.txt"
#define UPD_HOST_1 "https://raw.githubusercontent.com/"
#define UPD_HOST_2 "https://github.com/"
#define UPD_DOWNLOAD_PREFIX "https://github.com/EthanB100/SARecomp3DS/releases/download/"

#define UPD_KEY_K1 "f2417a0a00c16590bb1f8b3ea61d714f401624d1562fa3c24a7a2755bfbe1009"
#define UPD_KEY_K2 "97c426f7a476c6a2f797d8c20d3a2f516a10176f46eb3990a38814ea6dc82371"
