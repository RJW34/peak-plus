// SPDX-License-Identifier: GPL-2.0-or-later
// Test hooks (the Ranked setup test only): a clock the test sets and a random engine whose numbers
// the test draws, which upstream's GameSetup.cpp uses in place of std::chrono::steady_clock and
// std::mt19937 (Common/Logging/Log.h here renames them for that file). test_ranked_setup.cpp
// defines now() and operator().
#pragma once
#include <chrono>
#include <cstdint>
#include <ratio>

namespace std::chrono
{
struct rs_test_clock
{
  using rep = std::int64_t;
  using period = std::milli;
  using duration = std::chrono::milliseconds;
  using time_point = std::chrono::time_point<rs_test_clock>;
  static constexpr bool is_steady = true;
  static time_point now();
};
}  // namespace std::chrono
namespace std
{
struct rs_test_engine
{
  using result_type = std::uint32_t;
  explicit rs_test_engine(unsigned) {}
  static constexpr result_type min() { return 0; }
  static constexpr result_type max() { return 0xFFFFFFFFu; }
  result_type operator()();
};
}  // namespace std
