// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone synthetic regression for the shared HUD texture. Requires C++23.
#include "../shared/meter_atlas.h"
#include <algorithm>
#include <stdexcept>

namespace {
using namespace Gow3::PromptModels;
using Bytes = std::vector<std::uint8_t>;

void Require(bool ok) {
    if (!ok) throw std::runtime_error("HUD atlas regression");
}

Bytes NativeMeter() {
    Bytes record(kMeterPixels + kMeterHalf);
    auto* dds = record.data() + 64 + 76;
    std::memcpy(dds, "DDS ", 4);
    std::memcpy(dds + 84, "DXT5", 4);
    const std::uint32_t height = 256, width = 512, mip = 1;
    std::memcpy(dds + 12, &height, 4);
    std::memcpy(dds + 16, &width, 4);
    std::memcpy(dds + 28, &mip, 4);
    std::fill_n(record.data() + kMeterPixels, kMeterHalf, 1);
    return record;
}

void Compose(bool prologue) {
    auto record = NativeMeter();
    ArsenalAtlas hud{};
    hud.height = 256;
    hud.mips = 1;
    const auto prepare = [&](std::span<const std::uint8_t> payload) {
        std::uint32_t height;
        std::memcpy(&height, payload.data() + 88, 4);
        Require(height == 256 && payload.size() == 204 + kMeterHalf);
        if (prologue) {
            hud.native.assign(payload.begin() + 204, payload.end());
            hud.intro.assign(kMeterHalf, 2);
            hud.drawn.assign(kMeterHalf, 3);
        }
        return true;
    };
    Require(ExpandMeterMap(record, prepare, [](auto* pixels) {
        std::fill_n(pixels + kMeterHalf, kMeterHalf, 4);
    }));
    std::uint32_t size, height;
    std::memcpy(&size, record.data() + 4, 4);
    std::memcpy(&height, record.data() + 64 + 88, 4);
    Require(height == 512 && size == 204 + 2 * kMeterHalf);
    const auto pixels = std::span(record).subspan(kMeterPixels);
    Require(std::ranges::count(pixels.first(kMeterHalf), 1) == kMeterHalf);
    if (!prologue) {
        Require(hud.native.empty());
        return;
    }
    const auto cells = pixels.subspan(kMeterHalf);
    Require(!hud.AppendSpellCells(cells.subspan(1)));
    Require(hud.AppendSpellCells(cells) && hud.height == 512);
    Require(!hud.AppendSpellCells(cells));
    int variant = 0;
    for (const auto* image : {&hud.native, &hud.intro, &hud.drawn}) {
        Require(image->size() == 2 * kMeterHalf);
        Require(std::ranges::count(std::span(*image).first(kMeterHalf), ++variant) == kMeterHalf);
        Require(std::ranges::count(std::span(*image).last(kMeterHalf), 4) == kMeterHalf);
    }
}
} // namespace

int main() {
    Compose(false);
    Compose(true);
    auto record = NativeMeter();
    const auto reject = [](auto) { return false; };
    const auto unexpected = [](auto) { throw std::runtime_error("Unexpected atlas expansion"); };
    Require(!ExpandMeterMap(record, reject, unexpected));
    Require(record == NativeMeter());
    record[64 + 88 + 1] = 2; // already expanded height with a native-sized payload
    Require(!ExpandMeterMap(record, [](auto) { return true; }, unexpected));
}
