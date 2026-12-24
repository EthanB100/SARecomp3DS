/* The play app's version number (the separate 3D game of 0.2.0-3d had its own tag, v0.2.0-3d; there is one game now).
 * The update check (update.c, update_core.c) compares it with the signed file the project publishes; the release
 * routine raises it before the first build of a release (CONTRIBUTING.md, "Releases"), and
 * tools/packaging/build_cia.sh --release refuses a version that is not the CHANGELOG's first heading, and an ELF
 * that does not carry SA_VERSION_MARKER for it (update.c keeps that text in the play apps).
 *
 * The three numbers are the only place the version is written: SA_VERSION, the text, is made from them, so the
 * number the app compares and the text the log, the CHANGELOG check and the release tool read cannot differ
 * (tests/update_check.c checks the text against the numbers). */
#pragma once

#define SA_VERSION_MAJOR 0
#define SA_VERSION_MINOR 5
#define SA_VERSION_PATCH 0

#define SA_VERSION_TEXT2_(a, b, c) #a "." #b "." #c
#define SA_VERSION_TEXT_(a, b, c) SA_VERSION_TEXT2_(a, b, c)
#define SA_VERSION SA_VERSION_TEXT_(SA_VERSION_MAJOR, SA_VERSION_MINOR, SA_VERSION_PATCH)
/* the text build_cia.sh --release looks for in the ELF (update.c's k_version_marker) */
#define SA_VERSION_MARKER "sarecomp3ds version " SA_VERSION
