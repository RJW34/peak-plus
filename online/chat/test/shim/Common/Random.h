// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
// Stand-in for Dolphin's Common/Random.h (upstream's ChatCrypto.cpp takes nonces and group keys
// from it); test_chat.cpp defines Generate.
#pragma once
#include <cstddef>
namespace Common::Random
{
void Generate(void* buffer, std::size_t size);
}
