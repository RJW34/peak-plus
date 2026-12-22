// SPDX-License-Identifier: GPL-2.0-or-later
// Test shim: fmt (not vendored in upstream's tree) as C++20 std::format, which takes the same
// format strings for what PeerData.cpp and the extracted session code use ("{}", "{:02x}", "{:#x}").
#pragma once
#include <format>
#include <string>
namespace fmt
{
using std::format;
}
