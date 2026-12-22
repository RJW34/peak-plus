// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// What the functions extract_upstream.py copies out of Brawl Online expect around them: the
// standard headers, picojson, PeerData (linked from upstream's PeerData.cpp) and XXH3.
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <picojson.h>
#include <fmt/format.h>
#include "Common/Logging/Log.h"
#include "BrawlOnline/CommonTypes.h"
#include "BrawlOnline/Rollback/PeerData.h"
namespace Gprb
{
bool IsMemAddr(u32 addr, u32 size = 1);
}
// S3: what the extracted functions that write guest memory take (Core::System, its
// MemoryManager, Common::swap32), over a sparse test image (test_image.h).
#include "test_image.h"
namespace Memory
{
class MemoryManager
{
public:
  explicit MemoryManager(TestImage* image) : m_image(image) {}
  // Dolphin's CopyToEmu: an invalid range writes nothing (Dolphin raises a panic alert).
  void CopyToEmu(u32 address, const void* data, size_t size)
  {
    if (u8* p = m_image->Find(address, static_cast<u32>(size)))
      std::memcpy(p, data, size);
  }
  const u8* Ptr(u32 addr, u32 size) const { return m_image->Find(addr, size); }

private:
  TestImage* m_image;
};
}  // namespace Memory
namespace Core
{
class System
{
public:
  explicit System(Memory::MemoryManager& memory) : m_memory(memory) {}
  Memory::MemoryManager& GetMemory() { return m_memory; }

private:
  Memory::MemoryManager& m_memory;
};
}  // namespace Core
namespace Common
{
inline u32 swap32(u32 v)
{
  return v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24;
}
// Dolphin's Common/Hash.cpp: zlib's crc32_z (table driven here; the test links no zlib).
inline u32 StartCRC32()
{
  return 0;
}
inline u32 UpdateCRC32(u32 crc, const u8* data, size_t len)
{
  static const auto table = [] {
    std::array<u32, 256> t{};
    for (u32 n = 0; n < 256; ++n)
    {
      u32 c = n;
      for (int k = 0; k < 8; ++k)
        c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t[n] = c;
    }
    return t;
  }();
  crc = ~crc;
  for (size_t i = 0; i < len; ++i)
    crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
  return ~crc;
}
}  // namespace Common
#define XXH_INLINE_ALL
#include "xxhash.h"
