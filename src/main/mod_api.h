// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

// Versioned in-process native mod ABI. Memory stays owned by the side that
// allocated it. Install is synchronous, before the first guest instruction.
namespace Gow3::Mods {
struct HostV1 {
    std::uintptr_t base;
    bool debug;
    void (*log)(const char*, size_t);
    bool (*setting)(const char*, const char*);
    bool (*read)(const char*, std::uint64_t, void*, size_t);
    void* (*trampoline)(std::uint64_t, const std::uint8_t*, size_t, std::uint32_t);
    void (*write)(std::uint8_t*, const void*, size_t);
    void (*upload)(unsigned, unsigned, unsigned, std::uint64_t, const std::uint8_t*, size_t);
};
struct EventsV1 {
    unsigned priority{};
    void (*frame)(std::uintptr_t, std::uint32_t){};
    void (*file)(const char*, size_t){};
    unsigned (*buttons)(unsigned, std::uint64_t, bool){};
    void (*audio)(float*, unsigned, unsigned){};
    void (*hud)(unsigned, unsigned){};
    void (*ready)(const char*){};
    void (*resource)(const char*, size_t, const std::uint8_t**, const std::uint8_t**){};
    void (*created)(const char*, size_t, std::uint64_t){};
    void (*destroyed)(std::uint64_t){};
    void (*refresh)(){};
};
using Register = void (*)(void*, std::uint64_t, const void*);
using Install = bool (*)(const HostV1*, const char*, void*, Register, EventsV1*);
} // namespace Gow3::Mods
