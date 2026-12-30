// SPDX-License-Identifier: GPL-2.0-or-later
// Test shim for Dolphin's network adapters (upstream's session headers name them since Brawl Online
// 0.2.78): the tests' sessions send as the system routes, never from a chosen adapter.
#pragma once
#include <cstdint>
#include <optional>
#include <string>

#include "Common/CommonTypes.h"

namespace Common::NetworkAdapter
{
using NativeSocket = std::uintptr_t;
struct Adapter
{
  std::string address;
  std::string name;
  u32 index = 0;
  u32 index6 = 0;
  bool operator==(const Adapter&) const = default;
};
inline bool SendFrom(NativeSocket, const Adapter&, bool = false) { return true; }
}  // namespace Common::NetworkAdapter
