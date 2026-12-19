// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "main/mod_api.h"
#include <span>
namespace Gow3::Mods {
std::span<const EventsV1> Events();
void WriteResource(std::uint8_t*, const void*, size_t);
void UploadResource(unsigned, unsigned, unsigned, std::uint64_t, const std::uint8_t*, size_t);
} // namespace Gow3::Mods
