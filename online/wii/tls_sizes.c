/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * tls_sizes.c: PPWTLS_probe.rel only (online/wii/build.sh). The sizes, as the Wii's compiler lays
 * them out, of what one HTTPS connection (online/https.c) needs, for online/tools/tls_size.py. */
#include "../https.h"

const unsigned ppw_tls_sizes[] = {
	sizeof(PpwHttps),
	sizeof(br_ssl_client_context),
	sizeof(br_x509_minimal_context),
	PPW_HTTPS_IOBUF,
	PPW_HTTPS_REQ,
	PPW_HTTPS_RESP,
};
