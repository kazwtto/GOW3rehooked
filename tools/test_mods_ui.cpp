// SPDX-License-Identifier: GPL-2.0-or-later
// Link with src/ui/mods_ui.cpp. No game files, device, or writable settings required.
#include "input/mod_buttons.h"
#include "main/host.h"
#include "main/mods.h"
#include "ui/game_language.h"
#include "ui/mods_ui.h"
#include "ui/translation.h"
#include <cassert>
#include <string>

namespace Gow3 {
const std::filesystem::path& PortDirectory() {
    static const std::filesystem::path path = "test-mods-ui-no-settings";
    return path;
}
namespace UI {
GameLanguage language = GameLanguage::English;
GameLanguage TextLanguage() { return language; }
const char* Tr(const char* s) { return s; }
}
namespace Mods {
std::string_view NamePt(size_t index) { return index == 1 ? "Exemplo" : ""; }
void* SymbolAt(size_t, std::string_view) { return nullptr; }
std::span<const Option> Options(size_t index) {
    static const Option options[]{{"first_option", "First", "Primeira"},
                                  {"second_option", "Second", "Segunda"}};
    if (index != 1) return {};
    return options;
}
std::vector<Item> packages{{"Broken", false, false, true}, {"Sample", true, false, false}};
const std::vector<Item>& Items() { return packages; }
std::string_view IdAt(size_t n) { return n == 1 ? "sample-a" : ""; }
const char* Toggle(size_t n) {
    auto& item = packages.at(n);
    assert(item.valid || item.selected);
    item.selected = !item.selected;
    return nullptr;
}
bool writable{};
std::string saved;
bool WriteSettings(const std::filesystem::path& path, std::string_view data) {
    assert(path.filename() == "mod.sample-a.cfg");
    if (!writable) return false;
    saved = data;
    return true;
}
}
}

int main() {
    using namespace Gow3;
    using namespace Gow3::ModsUi;
    Open();
    assert(!RestartPending() && !Selectable(9));
    assert(Label(0).contains("Disable"));
    UI::language = UI::GameLanguage::BrazilianPortuguese;
    assert(Label(0).contains("Desativar"));
    assert(Label(1).contains("Exemplo"));
    Change(0, false, false);
    assert(!Mods::Items()[0].selected && !RestartPending());
    assert(!Label(0).contains("Desativar"));
    UI::language = UI::GameLanguage::English;

    Input::ModButtons history;
    constexpr unsigned start = 8, right = 32;
    unsigned directions{};
    const auto filter = [&](unsigned buttons, bool interrupted) {
        if (FilterStart((buttons & start) != 0, interrupted)) buttons &= ~start;
        if (!interrupted && (buttons & right)) ++directions;
        return buttons & ~right;
    };
    // Current press before focusing the configurable item, then replay its history.
    assert(history.Apply(3, start, false, filter) == start);
    Focus(1);
    assert(*ConfigureHint());
    history.Apply(1, 0, false, filter);
    history.Apply(2, start, false, filter);
    assert(!BeginConfiguration());
    history.Apply(4, 0, false, filter);
    assert(history.Apply(5, start | right, false, filter) == 0);
    assert(BeginConfiguration() && directions == 1);
    assert(!*ConfigureHint() && !Setting("sample-a", "first_option") && !Setting("sample-a", "second_option"));
    // A failed write must not publish the setting to the game.
    Change(FirstSetting, true);
    assert(!Setting("sample-a", "first_option") && !Label(8).empty());
    Mods::writable = true;
    Change(FirstSetting, true);
    assert(Setting("sample-a", "first_option") && Label(8).empty());
    assert(Focus(FirstSetting + 1));
    Change(FirstSetting + 1, true, false);
    Change(FirstSetting + 1, true, false);
    assert(Setting("sample-a", "second_option") && Mods::saved == "first_option=1\nsecond_option=1\n");
    assert(Back() && ReturnRow() == 1);
    history.Apply(6, 0, false, filter);
    assert(history.Apply(5, start | right, false, filter) == 0);
    assert(!BeginConfiguration() && directions == 1);
    // Overlay capture cancels a queued request and consumes the held button.
    history.Apply(7, start, false, filter);
    history.Apply(7, start, true, filter);
    assert(history.Apply(8, start, false, filter) == 0 && !BeginConfiguration());
    history.Apply(9, 0, false, filter);
    history.Apply(10, start, false, filter);
    assert(BeginConfiguration());
    Close();
}
