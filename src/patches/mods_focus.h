// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <span>
#include <string_view>

namespace Gow3::ModsFocus {
// ANM_uivideossubmenuag also drives the title and settings lists. Keep the
// record alive independently of SHELL.WAD, whose buffers can be recycled.
constexpr std::size_t kSize = 0xa4a0;
alignas(128) inline std::array<std::uint8_t, kSize> resident{};
inline std::mutex mutex;
inline bool ready{};

constexpr std::size_t Clip(unsigned row) { return 0x890 + row * 0xe00; }
constexpr std::size_t Scale(unsigned row) { return Clip(row) + 0x380; }

// Packed 21/21/22-bit multipliers for the seven 15-bit XYZ samples.
// Preserve the unit bias and every key, including colour, timing and position.
// Native 0.30/32767 per step becomes 0.05/32767 (rounded to packed precision).
constexpr std::uint64_t kOriginal = 0x6e3339b8ccedc667ULL;
constexpr std::uint64_t kReduced = 0x6b999dae668d7334ULL;

inline bool Supported(std::span<const std::uint8_t> bytes) {
    if (bytes.size() != kSize || bytes[0] != 3) return false;
    for (unsigned i = 0; i < 10; ++i) {
        char name[] = "menuItem0Select";
        name[8] = char('0' + i);
        if (std::memcmp(bytes.data() + Clip(i) + 36, name, sizeof(name)) ||
            std::memcmp(bytes.data() + Scale(i), &kOriginal, sizeof(kOriginal)) ||
            std::memcmp(bytes.data() + Scale(i) + 8, "\x00\xf0\x07\x00\xfe\x00\x80\x3f\x0f\x0f\x1e\x0f", 12))
            return false;
    }
    return true;
}

inline const std::uint8_t* Capture(std::span<const std::uint8_t> bytes) {
    std::scoped_lock guard(mutex);
    ready = Supported(bytes);
    if (!ready) return bytes.data();
    std::memcpy(resident.data(), bytes.data(), bytes.size());
    return resident.data();
}

inline void SetActive(bool active) {
    std::scoped_lock guard(mutex);
    if (!ready) return;
    const auto scale = active ? kReduced : kOriginal;
    for (unsigned i = 0; i < 10; ++i)
        std::memcpy(resident.data() + Scale(i), &scale, sizeof(scale));
}
} // namespace Gow3::ModsFocus
