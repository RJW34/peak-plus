// SPDX-License-Identifier: GPL-2.0-or-later
// Test shim (the Ranked setup test only): Dolphin's File::IOFile, which ReplayFile.h (included by
// GameplaySession.h) holds as a member. Nothing of it runs in the test.
#pragma once
namespace File
{
class IOFile
{
public:
  bool IsOpen() const { return false; }
};
}  // namespace File
