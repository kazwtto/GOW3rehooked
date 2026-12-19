// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <vector>

namespace Gow3::PromptModels {
// R_UI meter records have a 64-byte WAD header, a 76-byte prefix, then a
// single 512x256 BC3 mip. A second row of cells doubles that mip's height.
inline constexpr std::size_t kMeterPixels = 64 + 76 + 128;
inline constexpr std::size_t kMeterHalf = 512 * 256;

struct ArsenalAtlas {
    std::string_view name;
    std::uint32_t height, mips;
    std::vector<std::uint8_t> native, intro, drawn;
    std::vector<std::uint64_t> objects;
    int shown = 0;

    bool AppendSpellCells(std::span<const std::uint8_t> cells) {
        if (height != 256 || mips != 1 || cells.size() != kMeterHalf ||
            native.size() != kMeterHalf || intro.size() != kMeterHalf || drawn.size() != kMeterHalf)
            return false;
        for (auto* image : {&native, &intro, &drawn})
            image->insert(image->end(), cells.begin(), cells.end());
        height = 512;
        return true;
    }
};

// Both icon sets must be derived from the native DDS. Resizing invalidates
// the source span and publishing the new height early breaks its validation.
inline bool ExpandMeterMap(std::vector<std::uint8_t>& record, auto prepare, auto encode) {
    if (record.size() != kMeterPixels + kMeterHalf) return false;
    const auto* payload = record.data() + 64;
    const auto read = [](const std::uint8_t* p) {
        std::uint32_t value;
        std::memcpy(&value, p, sizeof(value));
        return value;
    };
    if (std::memcmp(payload + 76, "DDS ", 4) || std::memcmp(payload + 160, "DXT5", 4) ||
        read(payload + 88) != 256 || read(payload + 92) != 512 || read(payload + 104) > 1)
        return false;
    if (!prepare(std::span<const std::uint8_t>(record).subspan(64))) return false;
    record.resize(kMeterPixels + 2 * kMeterHalf);
    encode(record.data() + kMeterPixels);
    const std::uint32_t height = 512, size = std::uint32_t(record.size() - 64);
    std::memcpy(record.data() + 64 + 88, &height, sizeof(height));
    std::memcpy(record.data() + 4, &size, sizeof(size));
    return true;
}
} // namespace Gow3::PromptModels
