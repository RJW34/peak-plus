// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// S3 tests: a sparse guest memory image (a few regions of MEM1/MEM2; everything else unmapped), the
// same memory to Brawl Online's extracted functions (through Memory::MemoryManager and Guest) and
// to ours (through BoMem). A region can be made read-only for our writes only (Dolphin's
// CopyToEmu writes anywhere mapped), to see a refused relink.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "bo_start.h"
}

struct TestImage
{
  struct Region
  {
    uint32_t base;
    std::vector<uint8_t> bytes;
    bool writable = true;
  };
  std::vector<Region> regions;

  void Add(uint32_t base, uint32_t size, bool writable = true)
  {
    regions.push_back({base, std::vector<uint8_t>(size), writable});
  }
  // [a, a+n) inside one region, else nullptr.
  uint8_t* Find(uint32_t a, uint32_t n, bool for_write = false) const
  {
    for (const Region& r : regions)
    {
      if (a >= r.base && a - r.base <= r.bytes.size() && n <= r.bytes.size() - (a - r.base))
      {
        if (for_write && !r.writable)
          return nullptr;
        return const_cast<uint8_t*>(r.bytes.data()) + (a - r.base);
      }
    }
    return nullptr;
  }
  uint8_t* At(uint32_t a)
  {
    uint8_t* p = Find(a, 1);
    if (!p)
    {
      std::printf("  test image: %08x is not mapped\n", a);
      std::abort();
    }
    return p;
  }
  void Be32(uint32_t a, uint32_t v)
  {
    uint8_t* p = At(a);
    p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v;
  }
  void Be16(uint32_t a, uint32_t v)
  {
    uint8_t* p = At(a);
    p[0] = (uint8_t)(v >> 8), p[1] = (uint8_t)v;
  }
  uint32_t Rd32(uint32_t a) const
  {
    const uint8_t* p = Find(a, 4);
    return p ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3] : 0;
  }
  void Str(uint32_t a, const std::string& s)
  {
    std::memcpy(At(a), s.c_str(), s.size() + 1);
  }
  void Clear()
  {
    for (Region& r : regions)
      std::fill(r.bytes.begin(), r.bytes.end(), 0);
  }
  void CopyFrom(const TestImage& o)
  {
    regions = o.regions;
  }
  // The first byte that differs, or "".
  std::string Diff(const TestImage& o) const
  {
    for (size_t i = 0; i < regions.size() && i < o.regions.size(); ++i)
    {
      const auto& a = regions[i].bytes;
      const auto& b = o.regions[i].bytes;
      for (size_t k = 0; k < a.size() && k < b.size(); ++k)
      {
        if (a[k] != b[k])
        {
          char buf[96];
          std::snprintf(buf, sizeof(buf), "%08x: %02x vs %02x", regions[i].base + (uint32_t)k, a[k], b[k]);
          return buf;
        }
      }
    }
    return "";
  }

  // The layout every S3 image has: the game's globals, the STEX, the stage pointer, g_GameFrame,
  // two arenas for game objects, and the last page of MEM1 and MEM2 (for pointers at the edge).
  static constexpr uint32_t ARENA1 = 0x80C00000, ARENA2 = 0x90800000, ARENA_SIZE = 0x400000;
  void GameLayout()
  {
    regions.clear();
    Add(0x8053E000, 0x2000);   // STEX
    Add(0x80590000, 0x30000);  // globals: RNGs, serial counter, scheduler, scenes, pads
    Add(0x80B8A000, 0x1000);   // the stage pointer
    Add(ARENA1, ARENA_SIZE);
    Add(0x817FF000, 0x1000);
    Add(0x90180000, 0x10000);  // g_GameFrame
    Add(ARENA2, ARENA_SIZE);
    Add(0x93FFF000, 0x1000);
  }
};

inline int TestIsMemAddr(uint32_t a, uint32_t n)
{
  const uint64_t end = (uint64_t)a + n;
  return (a >= 0x80000000u && end <= 0x81800000u) || (a >= 0x90000000u && end <= 0x94000000u);
}

inline const uint8_t* TestImageRead(void* ctx, uint32_t addr, uint32_t size)
{
  return TestIsMemAddr(addr, size) ? static_cast<TestImage*>(ctx)->Find(addr, size) : nullptr;
}

inline uint8_t* TestImageWrite(void* ctx, uint32_t addr, uint32_t size)
{
  return TestIsMemAddr(addr, size) ? static_cast<TestImage*>(ctx)->Find(addr, size, true) : nullptr;
}

inline BoMem MemOf(TestImage& img)
{
  BoMem m;
  m.r.ptr = TestImageRead;
  m.r.ctx = &img;
  m.r.session = 0;
  m.w = TestImageWrite;
  return m;
}
