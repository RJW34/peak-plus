/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * update_key.h: the Ed25519 public key the Wii checks every update manifest with
 * (docs/AUTO_UPDATE_PLAN.md 3.3). The one place it is defined: online/wii/update.cpp compiles it into
 * PPWNET_main.rel, and tools/sign_manifest.py refuses to sign with a private key that does not match
 * it (it reads the hex below).
 *
 * The RELEASE key, made on the development PC on 2026-12-22. Its private half is kept offline by the
 * owner and as the secret UPDATE_SIGNING_KEY in this repository's GitHub Environments beta and stable
 * (never in git). Builds before this one carried a development key; a Wii running one of those takes
 * only manifests signed with it, so it moves to this key by a manual install.
 */
#ifndef PPW_UPDATE_KEY_H
#define PPW_UPDATE_KEY_H

#define UPDATE_KEY_NAME "release key"
/* UPDATE_KEY_HEX 75e83e419d0b2f912778999544977161b59290699592952709d6a230281e362a */
static const unsigned char UPDATE_PUBLIC_KEY[32] = {
	0x75, 0xe8, 0x3e, 0x41, 0x9d, 0x0b, 0x2f, 0x91, 0x27, 0x78, 0x99, 0x95, 0x44, 0x97, 0x71, 0x61,
	0xb5, 0x92, 0x90, 0x69, 0x95, 0x92, 0x95, 0x27, 0x09, 0xd6, 0xa2, 0x30, 0x28, 0x1e, 0x36, 0x2a,
};

#endif
