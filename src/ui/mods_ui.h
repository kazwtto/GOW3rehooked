// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <string>
#include <string_view>

namespace Gow3::ModsUi {
void Open();
bool Focus(unsigned row);
unsigned ReturnRow();
bool FilterStart(bool pressed, bool interrupted = false);
bool BeginConfiguration();
void Close();
bool Back();
inline constexpr unsigned FirstSetting = 2;
bool Setting(std::string_view id, std::string_view key);
bool Active();
bool RestartPending();
bool Selectable(unsigned row);
std::string Label(unsigned row);
const char* ConfigureHint();
void Change(unsigned row, bool forward, bool confirm = true);
}
