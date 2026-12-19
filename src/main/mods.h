// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Gow3::Mods {
struct Option {
    std::string key, label, label_pt;
};

struct Item {
    std::string label;
    // An invalid but selected package can still be deselected after a failed mount.
    bool valid{}, enabled{}, selected{};
};

// The mount stack and Enabled() reflect the immutable launch snapshot.
// Changes made from the title menu take effect at the next launch.
void Initialize(const std::filesystem::path& game);
std::string_view IdAt(size_t index);
// Manifest metadata can be read without activating the module.
std::string_view NamePt(size_t index);
std::span<const Option> Options(size_t index);
// Only selected, locally trusted modules have symbols. Handles remain valid until exit.
std::filesystem::path ModuleRoot(std::string_view id);
void* SymbolAt(size_t index, std::string_view name);
void* Symbol(std::string_view name);
std::vector<void*> Symbols(std::string_view name);
bool Enabled(std::string_view id);
const std::vector<std::filesystem::path>& Overlays();
const std::vector<Item>& Items();
const char* Toggle(size_t index);
bool WriteSettings(const std::filesystem::path& path, std::string_view data);
}
