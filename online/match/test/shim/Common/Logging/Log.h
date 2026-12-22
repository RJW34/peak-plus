// SPDX-License-Identifier: GPL-2.0-or-later
// Test shim for Dolphin's logging macros (GekkoLib's backend.cpp, the extracted session code):
// the S2 tests do not look at upstream's logs.
#pragma once
#define INFO_LOG_FMT(...) ((void)0)
#define WARN_LOG_FMT(...) ((void)0)
#define ERROR_LOG_FMT(...) ((void)0)
#define DEBUG_LOG_FMT(...) ((void)0)
#define NOTICE_LOG_FMT(...) ((void)0)
