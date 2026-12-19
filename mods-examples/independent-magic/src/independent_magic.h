// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace Gow3::Magic {
struct PreviewState {
    unsigned position{};
    float last{}, tail{};
    unsigned fade{};
};
void MixPreview(float* out, unsigned frames, unsigned channels, PreviewState& state);
using Slot = std::uint8_t;
// Indexed by the native slot, not by the position in the menu.
constexpr std::array<std::uint32_t, 4> directions{0x40, 0x80, 0x10, 0x20}; // down, left, up, right
constexpr bool Normal(Slot slot) { return slot >= 0x10 && slot <= 0x13; }
constexpr bool Available(Slot slot, unsigned mask) {
    return Normal(slot) && (mask & (1u << (slot - 0x10)));
}

struct Gesture {
    std::uint32_t previous{}, consumed{};
    std::uint64_t latest{};

    // The pad API can alternate between a current report and older queued reports.
    // Never let a replay change the live choice or release a held chord.
    bool Accept(std::uint64_t time, std::uint32_t& buttons, bool selecting = true) {
        if (time < latest) {
            if (selecting) buttons &= ~((buttons & 0x400) ? 0xf0u : consumed);
            return false;
        }
        latest = time;
        return true;
    }

    // A direction released after L1 must not appear as a fresh weapon press.
    Slot Read(std::uint32_t& buttons, unsigned unlocked) {
        constexpr unsigned l1 = 0x400;
        const auto dpad = buttons & 0xf0;
        const auto pressed = dpad & ~previous;
        previous = dpad;
        consumed &= dpad;
        Slot result{};
        if ((buttons & l1) && unlocked) {
            consumed |= pressed;
            if (std::has_single_bit(dpad) && pressed) {
                for (unsigned i = 0; i < directions.size(); ++i)
                    if (pressed == directions[i] && (unlocked & (1u << i))) result = Slot(0x10 + i);
            }
        }
        buttons &= ~consumed;
        return result;
    }
};

// MOV identifiers from the hero catalog, including air and follow-up moves.
constexpr Slot CastingSlot(std::uint32_t move) {
    switch (move) {
    case 0x21622e34: case 0x21622a2b: case 0x216257da:
    case 0x94188d35: case 0x94188926: case 0x94189557:
    case 0x2ab4b7bf: case 0xfe622a1e: return 0x10; // Cestus
    case 0x11ea8304: case 0xbc24f525: return 0x11; // Electric
    case 0xa85151b6: case 0xa85155a1: case 0xa8512850:
    case 0x07888f26: case 0x07888319: case 0x07888708:
    case 0x91ab6714: case 0xc0e96a49: case 0xc262309f: case 0xd42d985b: return 0x12; // Exile
    case 0xe579c8d8: case 0xe579ccf7: case 0xe579c0c6:
    case 0xcb49870f: case 0xcb498b3c: case 0xcb498f2d: return 0x13; // Soul
    default: return 0;
    }
}

// Only these two script calls resolve the casting weapon instead of the equipped one.
inline constexpr std::uint32_t playFx = 0x112eb38, concussion = 0x114204c;
constexpr bool UsesSpellResource(std::uint32_t caller, std::uint32_t group, std::uint32_t index,
                                 bool fallback, bool resolved) {
    return group == 2 && (index == 0 || index == 0xff) && !resolved && !fallback &&
           (caller == playFx || caller == concussion);
}
constexpr const char* SpellWad(Slot slot) {
    if (slot == 0x10) return "WAD_R_W_Cestus";
    if (slot == 0x12) return "WAD_R_W_Explosive";
    return nullptr;
}

// SBP_general command lists. Keep the attack before the first loop (15..16).
// Match all three scripts before changing any count in the resident bank.
struct GuardCue {
    unsigned nameOffset, descriptor, commands, count, attack, hash;
    const char* name;
};
inline constexpr GuardCue guardCues[]{
    {0xc3c4, 0x167c4, 0x23a40, 23, 12, 0x090bf3d2, "SND_Nemesis_Blocking_Elec_Lp"},
    {0xe044, 0x17274, 0x25990, 24, 13, 0x3c506a2e, "SND_Nemesis_block_lp"},
    {0xe0a4, 0x17298, 0x25a50, 14, 7, 0x30c1ce18, "SND_Hades_block_lp"},
};
inline bool KnownGuardBank(std::span<const std::uint8_t> bank) {
    if (bank.size() != 0x7430de) return false;
    for (const auto& cue : guardCues) {
        std::uint32_t offset{};
        std::memcpy(&offset, bank.data()+cue.descriptor+12, sizeof(offset));
        if (offset != cue.commands-0x185b8 || bank[cue.descriptor+8] != cue.count ||
            std::memcmp(bank.data()+cue.nameOffset, cue.name, std::strlen(cue.name)+1)) return false;
        std::uint32_t hash = 2166136261u;
        for (auto b : bank.subspan(cue.commands, 8*cue.count)) hash = (hash ^ b)*16777619u;
        if (hash != cue.hash) return false;
    }
    return true;
}

// tBranch in R_HERO00..08. Restrict the alternate slot to the R2 entry tests,
// including air casts. Follow-up actions and normal attacks retain their own rules.
inline bool CastBranch(std::span<const std::uint8_t, 0x35> rule) {
    if (rule[0x2f] != 0 || rule[0x30] != 9) return false;
    std::uint32_t flags{};
    std::uint16_t requirements{};
    std::memcpy(&flags, rule.data() + 8, sizeof(flags));
    std::memcpy(&requirements, rule.data() + 0x10, sizeof(requirements));
    // The second family uses action mode 1 for both ground and air.
    if (rule[0x31] == 1)
        return (flags == 0x400001 || flags == 0x400002) &&
               (requirements == 0x66aa || requirements == 0x6a6a ||
                requirements == 0x69aa || requirements == 0x5aaa);
    if (rule[0x31] != 4) return false;
    if (flags == 0x20200003) return requirements == 0x5aaa; // Soul Summon
    if (flags != 0x200001 && flags != 0x200002) return false;
    return requirements == 0x66aa || requirements == 0x6a6a || requirements == 0x69aa;
}

// R_UI BladeMeter show/hide states.
void HudState(std::uint32_t root, std::uint32_t state);
unsigned HudIcon();
bool HudUnavailable();
void MarkHudUnavailable();
using Sprites = std::array<std::vector<std::uint8_t>, 5>;
Sprites HudSprites(std::span<const std::uint8_t> payload);
void Update(std::uintptr_t actor, std::uint32_t move);
void Interrupt();
std::uint32_t Filter(std::uint32_t buttons, std::uint64_t time);
} // namespace Gow3::Magic
