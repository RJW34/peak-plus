// SPDX-License-Identifier: GPL-2.0-or-later
// Test shim (the Ranked setup test only; the other tests use ../shim): Dolphin's logging macros as
// nothing, and the test's clock and random engine (rs_test_hooks.h) for upstream's GameSetup.cpp,
// compiled whole and unedited. GameSetup.cpp includes this after <chrono> and <random> and before its own
//   using Clock = std::chrono::steady_clock;   std::mt19937 s_rng{std::random_device{}()};
// so the two names below turn those into the test's: a clock the test sets (milliseconds) and an
// engine whose numbers the test draws (test_ranked_setup.cpp), so its timers and its random stage
// on a step that ran out can be replayed exactly by our C. Every standard header the rest of the
// translation unit includes comes first, so the names change nothing inside the standard library.
#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define INFO_LOG_FMT(...) ((void)0)
#define WARN_LOG_FMT(...) ((void)0)
#define ERROR_LOG_FMT(...) ((void)0)
#define DEBUG_LOG_FMT(...) ((void)0)
#define NOTICE_LOG_FMT(...) ((void)0)

#include "rs_test_hooks.h"
#define steady_clock rs_test_clock
#define mt19937 rs_test_engine
