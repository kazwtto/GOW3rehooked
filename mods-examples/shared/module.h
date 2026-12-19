// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "main/mod_api.h"
#include "orbis/common/types.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

#ifdef _WIN32
#define MOD_EXPORT extern "C" __declspec(dllexport)
#else
#define MOD_EXPORT extern "C" __attribute__((visibility("default")))
#endif
namespace Gow3 {
inline const Mods::HostV1* host{};
inline std::filesystem::path root;
inline bool DebugEnabled() { return host->debug; }
inline void Log(std::string_view text) { host->log(text.data(), text.size()); }
namespace Hooks {
using Detours = std::vector<std::pair<u64, const void*>>;
template<class T> T Guest(u64 rva) { return reinterpret_cast<T>(host->base + rva); }
inline u32 Caller(void* address) { return u32(reinterpret_cast<uintptr_t>(address) - host->base + 0x1000000); }
inline void* PrepareTrampoline(u64 rva, std::span<const u8> code, u32 branch = 0) {
    return host->trampoline(rva, code.data(), code.size(), branch);
}
}
}
