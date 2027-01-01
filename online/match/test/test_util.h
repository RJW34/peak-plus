// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// The S2 tests' few helpers: CHECK counts and reports, hex prints bytes, Rng is a fixed-seed
// generator so every run feeds the same bytes.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

extern int g_checks, g_failures;

#define CHECK(c)                                                                                   \
  do                                                                                               \
  {                                                                                                \
    ++g_checks;                                                                                    \
    if (!(c))                                                                                      \
    {                                                                                              \
      ++g_failures;                                                                                \
      std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                   \
    }                                                                                              \
  } while (0)

// CHECK with a message (printf format) when it fails.
#define CHECKF(c, ...)                                                                             \
  do                                                                                               \
  {                                                                                                \
    ++g_checks;                                                                                    \
    if (!(c))                                                                                      \
    {                                                                                              \
      ++g_failures;                                                                                \
      std::printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #c);                                   \
      std::printf(__VA_ARGS__);                                                                    \
      std::printf("\n");                                                                           \
    }                                                                                              \
  } while (0)

inline std::string hex(const void* p, size_t n)
{
  static const char d[] = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; ++i)
  {
    const unsigned char c = static_cast<const unsigned char*>(p)[i];
    if (i)
      s += ' ';
    s += d[c >> 4];
    s += d[c & 15];
  }
  return s;
}
inline std::string hex(const std::vector<uint8_t>& v)
{
  return hex(v.data(), v.size());
}

struct Rng
{
  uint64_t x;
  explicit Rng(uint64_t seed) : x(seed * 0x9E3779B97F4A7C15ull + 1) {}
  uint32_t next()
  {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return static_cast<uint32_t>(x >> 16);
  }
  uint32_t below(uint32_t n) { return n ? next() % n : 0; }
};

void test_gekko();
void test_session();
void test_frame();
void test_control();
void test_setup_hash();
void test_start();
void test_running();
void test_bo_session();
void test_upstream_peer();
void test_lockstep();
void test_rollback();
void test_lobby();
void test_lobby_peer();
void test_update();
void test_card();
void SetTestSessionAddress(uint32_t addr);
