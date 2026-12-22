/* SPDX-License-Identifier: GPL-2.0-or-later
 * Peak+ build configuration for the vendored BearSSL (forced into every BearSSL file and https.c:
 * clang -include, MSVC /FI; online/wii/build.sh, online/build_pc.cmd). The same on the PC as on the
 * Wii, so the PC test runs the code paths the Wii runs: 32-bit arithmetic, no CPU extensions, no
 * system random source or clock (online/https.c is given its seed and its time by the caller). */
#ifndef PPW_BEARSSL_CONFIG_H
#define PPW_BEARSSL_CONFIG_H
#define BR_USE_URANDOM 0
#define BR_USE_GETENTROPY 0
#define BR_USE_WIN32_RAND 0
#define BR_USE_UNIX_TIME 0
#define BR_USE_WIN32_TIME 0
#define BR_64 0
#define BR_INT128 0
#define BR_UMUL128 0
#define BR_RDRAND 0
#define BR_AES_X86NI 0
#define BR_SSE2 0
#define BR_POWER8 0
#define BR_LOMUL 0
#endif
