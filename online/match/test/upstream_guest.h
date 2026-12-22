// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// The test's stand-in for Gprb::Guest (GameplayRollback.h): the same interface over a memory image
// (MEM1 and MEM2 as byte arrays, or S3's sparse TestImage), with Ptr / U32 / Ptr32 / CStr as
// GameplayRollback.cpp defines them. Lives inside namespace Gprb (included by the extracted files).
class Guest
{
public:
  Guest(const u8* mem1, const u8* mem2) : m_mem1(mem1), m_mem2(mem2) {}
  // S3: over a sparse image (what is not in it reads as unmapped).
  explicit Guest(const Memory::MemoryManager& memory) : m_memory(&memory) {}
  const u8* Ptr(u32 addr, u32 size) const
  {
    if (!IsMemAddr(addr, size))
      return nullptr;
    if (m_memory)
      return m_memory->Ptr(addr, size);
    return addr < 0x90000000u ? m_mem1 + (addr - 0x80000000u) : m_mem2 + (addr - 0x90000000u);
  }
  std::optional<u32> U32(u32 addr) const
  {
    const u8* p = Ptr(addr, 4);
    if (!p)
      return std::nullopt;
    return u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | p[3];
  }
  std::optional<u32> Ptr32(u32 addr) const
  {
    const auto v = U32(addr);
    if (!v || !IsMemAddr(*v))
      return std::nullopt;
    return v;
  }

  // GameplayRollback.cpp's Guest::CStr, verbatim.
  std::optional<std::string> CStr(u32 addr, u32 max_len = 64) const
  {
    std::string out;
    for (u32 i = 0; i < max_len; ++i)
    {
      const u8* p = Ptr(addr + i, 1);
      if (!p)
        return std::nullopt;
      if (*p == 0)
        return out;
      out.push_back(static_cast<char>(*p));
    }
    return std::nullopt;
  }

private:
  const u8* m_mem1 = nullptr;
  const u8* m_mem2 = nullptr;
  const Memory::MemoryManager* m_memory = nullptr;
};
