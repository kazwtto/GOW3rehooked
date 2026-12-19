// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone. Build from the repository root with a C++23 compiler.
// Optional argument: directory containing eboot.bin (read only, CUSA01623).
#include "../independent-magic/src/independent_magic.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string_view>
#include <stdexcept>
#include <string>

namespace {
using namespace Gow3::Magic;
using Rule = std::array<std::uint8_t, 0x35>;

void Require(bool condition) {
    if (!condition) throw std::runtime_error("Old Magic System regression");
}

void Effects() {
    for (auto caller : {0x112eb38u, 0x114204cu}) {
        for (auto index : {0u, 0xffu}) {
            Require(UsesSpellResource(caller, 2, index, false, false));
            Require(!UsesSpellResource(caller, 1, index, false, false));
            Require(!UsesSpellResource(caller, 2, index, true, false));
            Require(!UsesSpellResource(caller, 2, index, false, true));
        }
        Require(!UsesSpellResource(caller, 2, 1, false, false));
    }
    Require(!UsesSpellResource(0, 2, 0, false, false));
    Require(std::string_view(SpellWad(CastingSlot(0x21622e34))) == "WAD_R_W_Cestus");
    Require(std::string_view(SpellWad(CastingSlot(0xa85151b6))) == "WAD_R_W_Explosive");
    for (auto move : {0u, 0x11ea8304u, 0xe579c8d8u}) Require(!SpellWad(CastingSlot(move)));
}

void Inputs() {
    for (unsigned mask = 1; mask < 16; ++mask) {
        for (unsigned i = 0; i < directions.size(); ++i) {
            Gesture pad;
            const auto direction = directions[i];
            std::uint32_t buttons = 0x400 | direction;
            Require(pad.Accept(100, buttons));
            Require(pad.Read(buttons, mask) == ((mask & (1u << i)) ? i+16 : 0));
            Require(buttons == 0x400);
            for (unsigned j = 0; j < 1000; ++j) {
                buttons = 0x400 | direction;
                Require(pad.Accept(101+j, buttons));
                Require(!pad.Read(buttons, mask) && buttons == 0x400);
            }
            buttons = 0x400;
            Require(!pad.Accept(99, buttons));
            buttons = 0x400 | direction;
            Require(!pad.Accept(98, buttons) && buttons == 0x400);
            buttons = direction;
            Require(!pad.Accept(97, buttons, false) && buttons == direction);
            buttons = direction | 0x400;
            Require(!pad.Accept(96, buttons, false) && buttons == (direction | 0x400));
            buttons = direction;
            Require(!pad.Read(buttons, mask) && buttons == 0);
            pad.Read(buttons, mask);
            buttons = direction;
            Require(!pad.Read(buttons, mask) && buttons == direction);
            buttons = direction | 0x400;
            Require(!pad.Read(buttons, mask));
            buttons = 0;
            pad.Read(buttons, mask);
            buttons = 0x430;
            Require(!pad.Read(buttons, mask) && buttons == 0x400);
        }
    }
}

void Rules() {
    for (const unsigned requirement : {0x5aaa, 0x66aa, 0x69aa, 0x6a6a}) {
        for (const unsigned mode : {1, 4}) {
            for (const unsigned pose : {1, 2}) {
                Rule rule{};
                rule[0x30] = 9;
                rule[0x31] = std::uint8_t(mode);
                const std::uint32_t flags = mode == 1 ? 0x400000 | pose :
                    requirement == 0x5aaa ? 0x20200003 : 0x200000 | pose;
                std::memcpy(rule.data()+8, &flags, 4);
                std::memcpy(rule.data()+16, &requirement, 2);
                Require(CastBranch(rule));
                rule[0x30] = 12;
                Require(!CastBranch(rule));
                rule[0x30] = 9;
                rule[0x31] = 0;
                Require(!CastBranch(rule));
            }
        }
    }
}

std::int32_t Word(const std::vector<std::uint8_t>& bytes, std::size_t at) {
    std::int32_t result;
    std::memcpy(&result, bytes.data()+at, sizeof(result));
    return result;
}

void Hero(const std::filesystem::path& game) {
    // Identify targets by the MOV name catalog, independently of flags and input mode.
    std::vector<std::uint8_t> bytes(0x300000);
    const auto dir = game / "EXEC/WAD/PS4_LE";
    std::ifstream perm(dir / "R_PERM.WAD", std::ios::binary);
    std::vector<std::uint8_t> bank(0x7430de);
    Require(bool(perm.seekg(0xdc0).read(reinterpret_cast<char*>(bank.data()), bank.size())));
    Require(KnownGuardBank(bank));
    for (const auto& cue : guardCues) {
        Require(bank[cue.commands+8*cue.attack+3] == 0x15);
        bank[cue.commands] ^= 1;
        Require(!KnownGuardBank(bank));
        bank[cue.commands] ^= 1;
    }
    unsigned mapped = 0;
    std::map<std::int32_t, bool> targets;
    for (unsigned n = 0; n <= 8; ++n) {
        std::ifstream file(dir / ("R_HERO0"+std::to_string(n)+".WAD"), std::ios::binary);
        Require(bool(file.read(reinterpret_cast<char*>(bytes.data()), bytes.size())));
        if (n == 0) {
            constexpr int catalog = 0x1edf20;
            for (int i = catalog+12; i < 0x1f8c64; i += 8) {
                const auto at = std::int64_t(catalog)+Word(bytes, i+4);
                if (at < 0 || at >= std::int64_t(bytes.size())) continue;
                auto name = std::string_view(reinterpret_cast<const char*>(bytes.data()+at), bytes.size()-at);
                name = name.substr(0, name.find('\0'));
                if (!name.starts_with("MOV_")) continue;
                const auto id = Word(bytes, i);
                targets[id] = name.contains("Magic");
                const Slot expected = !targets[id] ? 0 : name.starts_with("MOV_Cestus") ? 0x10 :
                    name.starts_with("MOV_Electric") ? 0x11 : name.starts_with("MOV_Exile") ? 0x12 :
                    name.starts_with("MOV_Soul") ? 0x13 : 0;
                Require(CastingSlot(id) == expected);
                if (expected) ++mapped;
            }
        }
        Require(mapped == 26);
        unsigned count = 0, spells = 0;
        for (std::size_t i = 0; i+sizeof(Rule) <= bytes.size(); i += 4) {
            if (bytes[i+0x30] != 9) continue;
            const auto dest = std::int64_t(i)+Word(bytes, i);
            if (dest <= 0 || dest+16 >= std::int64_t(bytes.size())) continue;
            const auto entry = targets.find(Word(bytes, dest+12));
            if (entry == targets.end()) continue;
            Require(CastBranch(std::span<const std::uint8_t, 0x35>(bytes.data()+i, 0x35)) == entry->second);
            ++count;
            spells += entry->second;
        }
        Require(count == 4206 && spells == 4174);
    }
}
}

int main(int argc, char** argv) {
    Effects();
    Inputs();
    Rules();
    if (argc == 2) Hero(argv[1]);
    std::cout << "Passed effect, input and rule tests" << (argc == 2 ? " including nine hero WADs" : "") << '\n';
}
