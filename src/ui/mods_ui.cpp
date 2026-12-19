// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/mods_ui.h"
#include "main/host.h"
#include "main/mods.h"
#include "patches/mods_focus.h"
#include "ui/game_language.h"
#include "ui/translation.h"
#include <algorithm>
#include <atomic>
#include <format>
#include <fstream>
#include <memory>

namespace Gow3::ModsUi {
namespace {
// The native ten-slot list reserves one line for notices and one for paging.
constexpr unsigned noticeRow = 8;
size_t page{};
unsigned focused{}, returnRow{};
enum StartState { Disabled, Ready, Pending };
std::atomic<StartState> start{Disabled};
enum Press { Released, PassThrough, Consumed };
std::atomic<Press> press{Released};
bool active{}, configuring{};
const char* error{};
constexpr unsigned Rows() { return noticeRow; }
size_t Pages() { return std::max<size_t>(1, (Mods::Items().size()+Rows()-1)/Rows()); }

bool Portuguese() {
    const auto language = UI::TextLanguage();
    return language == UI::GameLanguage::Portuguese || language == UI::GameLanguage::BrazilianPortuguese;
}

const char* Text(const char* english, const char* portuguese) {
    return Portuguese() ? portuguese : english;
}

size_t ConfigIndex() { return page*Rows()+returnRow; }

auto SettingsFile(size_t index) {
    return PortDirectory() / PortDir::Settings / ("mod." + std::string(Mods::IdAt(index)) + ".cfg");
}

std::string LocalLabel(std::string_view en, std::string_view pt) {
    std::string label(Portuguese() && !pt.empty() ? pt : en);
    for (auto& ch : label) if (ch == '[' || ch == ']' || static_cast<unsigned char>(ch) < 32) ch = ' ';
    return label;
}

// The launch list and the order of its manifest keys are fixed until restart.
std::atomic<unsigned>& Settings(size_t index) {
    static const auto states = [] {
        auto values = std::make_unique<std::atomic<unsigned>[]>(Mods::Items().size());
        for (size_t n = 0; n < Mods::Items().size(); ++n) {
            const auto opts = Mods::Options(n);
            if (opts.empty()) continue;
            auto path = SettingsFile(n);
            // Earlier builds stored options without the mod prefix. Read only
            // when needed, and never write to the legacy name.
            std::error_code ec;
            const auto id = Mods::IdAt(n);
            if (!std::filesystem::exists(path, ec) && !ec && !id.starts_with("mod.") && id != "config")
                path = path.parent_path() / (std::string(id) + ".cfg");
            std::ifstream in(path);
            unsigned flags = 0;
            for (std::string line; std::getline(in, line);) {
                if (line.ends_with('\r')) line.pop_back();
                for (size_t i = 0; i < opts.size(); ++i)
                    if (line == opts[i].key + "=1") flags |= 1u << i;
            }
            values[n] = flags;
        }
        return values;
    }();
    return states[index];
}

bool ToggleSetting(unsigned bit) {
    const auto index = ConfigIndex();
    const auto opts = Mods::Options(index);
    const unsigned next = Settings(index).load() ^ bit;
    std::string data;
    for (size_t i = 0; i < opts.size(); ++i)
        data += std::format("{}={}\n", opts[i].key, (next >> i) & 1);
    if (!Mods::WriteSettings(SettingsFile(index), data)) return false;
    Settings(index).store(next);
    return true;
}
}

bool Setting(std::string_view id, std::string_view key) {
    for (size_t n = 0; n < Mods::Items().size(); ++n) {
        if (Mods::IdAt(n) != id) continue;
        const auto opts = Mods::Options(n);
        for (size_t i = 0; i < opts.size(); ++i)
            if (opts[i].key == key) return (Settings(n).load() & (1u << i)) != 0;
    }
    return false;
}

unsigned ReturnRow() { return configuring ? returnRow : focused; }

bool Focus(unsigned row) {
    if (!active || !Selectable(row)) return false;
    const bool changed = focused != row;
    if (changed) start.store(Disabled);
    focused = row;
    if (configuring) return changed;
    const bool configurable = row < Rows() && !Mods::Options(page*Rows()+row).empty();
    // Rechecking the same row on a frame tick must not clear a queued Start.
    if (configurable) {
        StartState expected = Disabled;
        start.compare_exchange_strong(expected, Ready);
    } else {
        start.store(Disabled);
    }
    return changed;
}

// The pad thread queues one request per press. Only the native menu thread
// changes the page, so a Start press cannot also toggle a package.
bool FilterStart(bool pressed, bool interrupted) {
    if (interrupted) {
        StartState expected = Pending;
        start.compare_exchange_strong(expected, Ready);
        press.store(pressed ? Consumed : Released);
        return pressed;
    }
    if (!pressed) {
        press.store(Released);
        return false;
    }
    const auto previous = press.load();
    if (previous != Released) return previous == Consumed;
    StartState expected = Ready;
    const bool captured = start.compare_exchange_strong(expected, Pending);
    press.store(captured ? Consumed : PassThrough);
    return captured;
}

bool BeginConfiguration() {
    StartState expected = Pending;
    if (!start.compare_exchange_strong(expected, Disabled)) return false;
    if (focused >= Rows() || Mods::Options(page*Rows()+focused).empty()) return false;
    returnRow = focused;
    configuring = true;
    Focus(FirstSetting);
    error = nullptr;
    return true;
}

void Open() {
    active = true;
    ModsFocus::SetActive(true);
    configuring = false;
    page = 0;
    Focus(0);
    error = nullptr;
}
void Close() {
    start.store(Disabled);
    ModsFocus::SetActive(false);
    active = configuring = false;
}
bool Back() {
    if (!active || !configuring) return false;
    configuring = false;
    Focus(returnRow);
    error = nullptr;
    return true;
}
bool Active() { return active; }
bool RestartPending() {
    return std::ranges::any_of(Mods::Items(), [](const auto& item) {
        return item.valid && item.enabled != item.selected;
    });
}

bool Selectable(unsigned row) {
    if (configuring) return row >= FirstSetting && row-FirstSetting < Mods::Options(ConfigIndex()).size();
    if (Mods::Items().empty()) return row == 0;
    return (row == noticeRow+1 && Pages() > 1) ||
           (row < Rows() && page*Rows()+row < Mods::Items().size());
}

const char* ConfigureHint() {
    if (!active || configuring || start.load() == Disabled) return "";
    return Text(" [StartButton] = Configure", " [StartButton] = Configurar");
}

std::string Label(unsigned row) {
    const auto& items = Mods::Items();
    if (row == noticeRow) {
        if (error) return UI::Tr(error);
        if (configuring || start.load() != Disabled) {
            const auto index = configuring ? ConfigIndex() : page*Rows()+focused;
            if (auto status = reinterpret_cast<const char*(*)()>(Mods::SymbolAt(index, "ModStatus")))
                if (const auto* text = status()) return UI::Tr(text);
        }
        return {};
    }
    if (configuring) {
        if (row == 0) return LocalLabel(items[ConfigIndex()].label, Mods::NamePt(ConfigIndex()));
        if (!Selectable(row)) return {};
        const auto& option = Mods::Options(ConfigIndex())[row-FirstSetting];
        const auto label = LocalLabel(option.label, option.label_pt);
        const bool on = (Settings(ConfigIndex()).load() & (1u << (row-FirstSetting))) != 0;
        return std::format("{}  [ArrowSelectionL] {} [ArrowSelectionR]", label,
                           on ? Text("On", "Sim") : Text("Off", "Não"));
    }
    if (row == noticeRow+1)
        return std::format("{}{} {}/{}{}", page ? "[ArrowSelectionL] " : "", UI::Tr("Mods"),
                           page+1, Pages(), page+1 < Pages() ? " [ArrowSelectionR]" : "");
    if (items.empty() && !row) return UI::Tr("Place .zip or .mod packages in the mods folder and restart the game.");
    if (!Selectable(row)) return {};
    const auto& item = items[page*Rows()+row];
    // A package name is literal text, never a game markup token.
    auto label = LocalLabel(item.label, Mods::NamePt(page*Rows()+row));
    if (label.size() > 48) {
        size_t end = 48;
        while (end && (static_cast<unsigned char>(label[end]) & 0xc0) == 0x80) --end;
        label.resize(end);
        label += "...";
    }
    if (!item.valid && item.selected)
        return std::format("{} ({})   [ArrowSelectionL] {}", label, UI::Tr("Unavailable"),
                           Text("Disable", "Desativar"));
    if (!item.valid) return std::format("{} ({})", label, UI::Tr("Unavailable"));
    return std::format("{}   [ArrowSelectionL] {} [ArrowSelectionR]{}", label,
                       UI::Tr(item.selected ? "On" : "Off"), item.selected != item.enabled ? " *" : "");
}

void Change(unsigned row, bool forward, bool confirm) {
    error = nullptr;
    if (configuring) {
        if (!Selectable(row) || row != focused) return;
        const unsigned bit = 1u << (row-FirstSetting);
        // Repeated D-pad events must not toggle the value back.
        if (!confirm && bool(Settings(ConfigIndex()).load() & bit) == forward) return;
        if (!ToggleSetting(bit)) error = "Could not complete the action. Try again.";
    } else if (row == noticeRow+1) {
        if (forward && page+1 < Pages()) ++page;
        else if (!forward && page) --page;
    } else if (row < Rows() && !Mods::Items().empty() && Selectable(row)) {
        const auto index = page*Rows()+row;
        if (confirm || Mods::Items()[index].selected != forward) error = Mods::Toggle(index);
    }
}
} // namespace Gow3::ModsUi
