// SPDX-License-Identifier: GPL-2.0-or-later
#include "independent_magic.h"
#include "module.h"

#include "meter_atlas.h"
#define STBI_ONLY_PNG
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
namespace Gow3::PromptModels {
namespace {
using Bytes = std::vector<u8>;
template<class T> T Read(const u8* p) { T val; std::memcpy(&val, p, sizeof(T)); return val; }
#include "patches/block_codec.inc"
namespace {
#include "patches/atlas_codec.inc"
}
// TX82AD8AC1, native 512x256 BC3. Keep only the round bezel and four arrowheads.
// The original texture and its GPU resources remain owned by the weapon HUD.
Bytes SelectorFrame(std::span<const u8> payload) {
    constexpr size_t dds = 0x4c, pixels = dds + 128;
    if (payload.size() != pixels + 512*256 || std::memcmp(payload.data()+dds, "DDS ", 4) ||
        std::memcmp(payload.data()+dds+84, "DXT5", 4)) return {};
    u32 dimensions[2];
    std::memcpy(dimensions, payload.data()+dds+12, sizeof(dimensions));
    if (dimensions[0] != 256 || dimensions[1] != 512) return {};
    auto frame = DecodeAtlasCrop(payload.subspan(pixels), 512, true, 70, 8, 210, 148);
    // Trace the inner and outer bezel edges and the four tapered tabs in
    // texture space. Subpixel coverage avoids hard stair steps and blade scraps.
    for (int y = 0; y < 140; ++y) for (int x = 0; x < 140; ++x) {
        unsigned covered = 0;
        for (int sy = 0; sy < 4; ++sy) for (int sx = 0; sx < 4; ++sx) {
            const float dx = std::abs(x + (sx+.5f)*.25f - 70.25f);
            const float dy = std::abs(y + (sy+.5f)*.25f - 69.5f);
            const float r2 = dx*dx + dy*dy;
            const float along = std::max(dx,dy), across = std::min(dx,dy);
            const bool rim = r2 >= 44.5f*44.5f && r2 <= 50.6f*50.6f;
            const bool tab = along >= 48.f && along < 66.5f &&
                across < std::min(10.2f, (67.f-along)*1.19f);
            covered += rim || tab;
        }
        auto& alpha = frame[(y*140+x)*4+3];
        alpha = u8((unsigned(alpha)*covered+8)/16);
    }
    // The reference layout places the blade at (54,46), and the new frame at
    // (52,146). Retain the overlapping blade alpha separately for compositing.
    const auto blade = DecodeAtlasCrop(payload.subspan(pixels), 512, true, 0, 100, 138, 165);
    frame.resize(140*140*5);
    for (int y = 0; y < 65; ++y) for (int x = 2; x < 140; ++x)
        frame[140*140*4+y*140+x] = blade[(y*138+x-2)*4+3];

    // Sample the native Cestus pigment once for all five 70x70 glyphs.
    // Ignore the dark border and extend red across holes by inverse-distance weighting.
    const auto source = DecodeAtlasCrop(payload.subspan(pixels), 512, true, 273, 166, 363, 256);
    struct Sample { int x, y, red; };
    std::vector<Sample> samples;
    for (int y = 1; y < 89; ++y) for (int x = 1; x < 89; ++x) {
        const auto* p = source.data() + 4*(90*y+x);
        if (p[0] >= 154 && p[-4] >= 116 && p[4] >= 116 && p[-360] >= 116 && p[360] >= 116)
            samples.push_back({x, y, p[0]});
    }
    frame.reserve(frame.size() + 70*70);
    for (int y = 0; y < 70; ++y) for (int x = 0; x < 70; ++x) {
        const double sx = 44 + (x-35)*0.98, sy = 45 + (y-35)*1.03;
        double sum = 0, total = 0;
        for (const auto& sample : samples) {
            const double dx = sx-sample.x, dy = sy-sample.y;
            const double d = dx*dx + dy*dy + 0.84;
            const double weight = 1.0/(d*d);
            sum += sample.red*weight;
            total += weight;
        }
        frame.push_back(total ? u8(std::clamp(int(239 + 1.32*(sum/total-244)), 155, 239)) : 239);
    }
    return frame;
}

} // namespace Gow3::PromptModels

#include <libatrac9.h>
#include <algorithm>
#include <atomic>
#include <format>
#include <fstream>
#include <memory>
#include <cmath>
#include <mutex>

namespace Gow3::Magic {
namespace {
using namespace Hooks;

std::atomic_bool enabled{}, hudFailed{};
std::atomic_uint available{};
std::atomic<Slot> choice{};
Slot pendingSound{}; // input_mutex
std::atomic<Slot> preview{};
using Cue = std::array<float, 11520>; // 240 ms at 48 kHz
std::array<Cue, 4> cues{};

// Read the attack of each mono layer from SBP_general.
// Fingerprint the entire input to avoid decoding unrelated data on other builds.
bool LoadCue(unsigned offset, u32 expected, Cue& cue) {
    std::array<u8, 100 + 18 * 256> bytes;
    if (!host->read("EXEC/WAD/PS4_LE/R_PERM.WAD", offset, bytes.data(), bytes.size())) return false;
    u32 hash = 2166136261u;
    for (auto b : bytes) hash = (hash ^ b) * 16777619u;
    if (hash != expected) return false;
    std::unique_ptr<void, decltype(&Atrac9ReleaseHandle)> decoder(Atrac9GetHandle(), Atrac9ReleaseHandle);
    Atrac9CodecInfo info{};
    if (!decoder || Atrac9InitDecoder(decoder.get(), bytes.data()+64) ||
        Atrac9GetCodecInfo(decoder.get(), &info) || info.channels != 1 ||
        info.samplingRate != 48000 || info.frameSamples != 256) return false;
    std::array<float, 46 * 256> pcm;
    int pos = 100;
    for (unsigned i = 0; i < pcm.size(); i += 256) {
        int used = 0;
        const int left = int(bytes.size()) - pos;
        if (left <= 0 || Atrac9DecodeF32(decoder.get(), bytes.data()+pos, left, pcm.data()+i, &used, 0)
            || used <= 0 || used > left) return false;
        pos += used;
    }
    // Skip the encoder delay and soften both ends of the excerpt.
    float peak = 0, energy = 0;
    for (unsigned i = 0; i < cue.size(); ++i) {
        cue[i] = pcm[i+256] * std::min({1.f, i/192.f, (cue.size()-1-i)/4320.f});
        peak = std::max(peak, std::abs(cue[i]));
        energy += cue[i]*cue[i];
    }
    if (!peak || !std::isfinite(energy)) return false;
    const float gain = std::min(.16f / peak, .035f / std::sqrt(energy / cue.size()));
    for (auto& sample : cue) sample *= gain;
    return true;
}

void LoadCues() {
    struct Layer { unsigned offset; u32 hash; };
    constexpr Layer layers[][2]{
        {{0x486c20, 0x72921ed0}, {0x6d53a0, 0x05f106be}}, // Nemean Roar
        {{0x6880a0, 0x59e90650}, {0x2866a0, 0x7da6f8bb}}, // Nemesis Rage
        {{0x654a20, 0xc2bf31f9}, {0x493b20, 0x1a7eff3c}}, // Army of Sparta
        {{0x359ce0, 0x674356f5}, {0x1b56e0, 0x7318008d}}, // Soul Summon
    };
    for (unsigned i = 0; i < cues.size(); ++i) {
        const auto [a, b] = layers[i];
        Cue attack{}, detail{};
        if (!LoadCue(a.offset, a.hash, attack) || !LoadCue(b.offset, b.hash, detail)) {
            Log(std::format("Old Magic System: unavailable preview for slot {}", i+16));
            continue;
        }
        for (unsigned j = 0; j < attack.size(); ++j)
            cues[i][j] = .65f * attack[j] + .35f * detail[j];
    }
}
std::atomic_bool l1Down{}, meterVisible{}, upgrading{}, paused{};

bool CombatHudVisible() {
    return meterVisible.load() && !upgrading.load() && !paused.load();
}
constexpr unsigned athenaIcon = 4;
constexpr unsigned noIcon = 5;

bool Alternate() {
    return !host->setting("independent-magic", "require_l1") || l1Down.load();
}

unsigned DisplayIcon(bool athena, unsigned mask, Slot equipped, Slot selected) {
    if (host->setting("independent-magic", "require_two_weapons") && (athena || std::popcount(mask) < 2)) return noIcon;
    if (athena) return athenaIcon;
    const auto slot = Alternate() && Available(selected, mask) ? selected : equipped;
    return Available(slot, mask) ? slot - 0x10 : noIcon;
}
std::atomic<std::uintptr_t> player{}, equipmentOwner{};
std::mutex input_mutex;
Gesture gesture;
bool openingGear{}; // input_mutex
// Snapshot the modifier and selection together on the rising edge of R2.
// A buffered command is rechecked after weapon changes, even after release.
std::atomic<Slot> command{};
unsigned serial{}; // input_mutex
bool r2Down{}; // input_mutex
bool interrupted{};
constexpr Slot nativeCast = 0xff;

using CheckFn = int(PS4_SYSV_ABI*)(uintptr_t, const u8*);
using CurrentFn = u32(PS4_SYSV_ABI*)(uintptr_t);
using PermittedFn = int(PS4_SYSV_ABI*)(u32, u32);
CheckFn check_original;
CurrentFn current_original;

using RequirementsFn = int(PS4_SYSV_ABI*)(uintptr_t, const u8*, u32);
RequirementsFn requirements_original;

// The intro shares the Blades slot with Exile, but has its own R2 action.
// During that loadout and special weapon transitions the native evaluator owns R2.
unsigned OwnedSlots(uintptr_t component, Slot& equipped) {
    if (!component || *reinterpret_cast<const u8*>(component + 0x20c) ||
        (*reinterpret_cast<const u32*>(component + 0x168) & 0x508) ||
        *reinterpret_cast<const u8*>(component + 0x206) == 5) return 0;
    // Native Current resolves 0x20a vs 0x20b and aliases temporary equipment.
    equipped = Slot(current_original(component));
    const auto owned = (*reinterpret_cast<const u32*>(component + 0x1c4) >> 15) & 15u;
    return Available(equipped, owned) ? owned : 0;
}

// Recheck ownership at evaluation time. A queued R2 can outlive the input
// frame, a weapon change or a temporary loadout.
Slot SpellFor(uintptr_t component, const u8* rule) {
    if (!CastBranch(std::span<const u8, 0x35>(rule, 0x35))) return 0;
    const auto queued = command.load();
    const auto slot = queued ? queued : (Alternate() ? choice.load() : Slot{});
    if (!Available(slot, available.load()) || paused || upgrading) return 0;
    const auto actor = player.load();
    if (!actor || !component || equipmentOwner.load() != component) return 0;
    Slot equipped{};
    if (!Available(slot, OwnedSlots(component, equipped)) ||
        !Guest<PermittedFn>(0x104840)(slot, *reinterpret_cast<const u32*>(component + 0x160))) return 0;
    return slot;
}

// Native cost reads the equipped byte directly. Only pass a copy to the
// read-only requirements routine, never write into the player's inventory.
using EquipmentView = u8[0x20d];
void SetSpell(EquipmentView& view, uintptr_t component, Slot slot) {
    std::memcpy(view, reinterpret_cast<const void*>(component), sizeof(view));
    view[0x20a] = view[0x20b] = slot;
}

using InfoFn = uintptr_t(PS4_SYSV_ABI*)(uintptr_t);
InfoFn info_original;

// Script events query the magic table again after entry. Use the actual
// move, never the next queued input. The result points into the global table.
Slot ActiveSpell(uintptr_t component) {
    if (!component || component != equipmentOwner.load() || paused || upgrading)
        return 0;
    const auto table = *Guest<const uintptr_t*>(0x44c098);
    const auto actor = table ? *reinterpret_cast<const uintptr_t*>(table + 0x18) : 0;
    if (!actor || actor != player.load() || *reinterpret_cast<const uintptr_t*>(actor+0x238) != component)
        return 0;
    const auto mc = *reinterpret_cast<const uintptr_t*>(actor+0x250);
    const auto move = mc ? *reinterpret_cast<const uintptr_t*>(mc+0xd8) : 0;
    const auto data = move ? *reinterpret_cast<const uintptr_t*>(move+0xa8) : 0;
    const Slot slot = data ? CastingSlot(*reinterpret_cast<const u32*>(data+0xc)) : 0;
    if (!Available(slot, available.load()) || slot == *reinterpret_cast<const u8*>(component+0x20b) ||
        *reinterpret_cast<const u8*>(component+0x206) == 5 || *reinterpret_cast<const u8*>(component+0x20c))
        return 0;
    return slot;
}

// Both effect scripts request group 2, which normally resolves the equipped
// weapon. Look up the casting weapon's resident WAD by its native group name.
// Never replace the shared equipment getter or retain a handle across loads.
using ResourceFn = uintptr_t(PS4_SYSV_ABI*)(u32, u32, uintptr_t, u32*);
using FindWadFn = uintptr_t(PS4_SYSV_ABI*)(uintptr_t, const char*);
ResourceFn resource_original;

uintptr_t PS4_SYSV_ABI SpellResource(u32 group, u32 index, uintptr_t fallback, u32* resolved) {
    const u32 caller = Caller(__builtin_return_address(0));
    if (UsesSpellResource(caller, group, index, fallback != 0, resolved != nullptr)) {
        if (const auto* name = SpellWad(ActiveSpell(equipmentOwner.load()))) {
            const auto factory = Guest<const uintptr_t*>(0x15c47e0)[20];
            const auto wad = factory ? Guest<FindWadFn>(0x1f7320)(factory, name) : 0;
            if (DebugEnabled())
                Log(std::format("Old Magic System: resource={} group={} found={}",
                                caller == playFx ? "PlayFX" : "WeaponConcussion", name, wad != 0));
            if (wad) return wad;
        }
    }
    return resource_original(group, index, fallback, resolved);
}

// Only the move event's minimum-level test follows the cast. Other callers
// (including new attack branches) must still see the equipped weapon.
u32 PS4_SYSV_ABI EventWeapon(uintptr_t component) {
    if (Caller(__builtin_return_address(0)) == 0x10e1de6) {
        if (const auto slot = ActiveSpell(component)) return slot;
    }
    return current_original(component);
}

uintptr_t PS4_SYSV_ABI SpellInfo(uintptr_t component) {
    const auto slot = ActiveSpell(component);
    if (!slot) return info_original(component);
    alignas(16) EquipmentView view;
    SetSpell(view, component, slot);
    const auto result = info_original(reinterpret_cast<uintptr_t>(view));
    return result ? result : info_original(component);
}

int SpellRequirements(uintptr_t component, const u8* rule, Slot slot) {
    alignas(16) EquipmentView view;
    SetSpell(view, component, slot);
    return requirements_original(reinterpret_cast<uintptr_t>(view), rule, slot);
}

int PS4_SYSV_ABI Check(uintptr_t controller, const u8* rule) {
    const auto actor = *reinterpret_cast<const uintptr_t*>(controller + 0x20);
    if (!actor || actor != player.load() || !(*reinterpret_cast<const u8*>(actor+0x1c7) & 0x10))
        return check_original(controller, rule);
    const auto component = *reinterpret_cast<const uintptr_t*>(actor + 0x238);
    const auto slot = SpellFor(component, rule);
    if (!slot) return check_original(controller, rule);

    // Only the recognized R2 rules reach this path. All have the unconditional
    // 0x20 flag at +0x10. Mirror the native level and scalar range checks.
    using LevelFn = int(PS4_SYSV_ABI*)(uintptr_t, u32);
    const int level = Guest<LevelFn>(0x6b100)(component, slot);
    if (level < static_cast<int8_t>(rule[0x33]) || level > static_cast<int8_t>(rule[0x34])) return 0;
    int16_t low, high;
    std::memcpy(&low, rule+0x22, sizeof(low));
    std::memcpy(&high, rule+0x24, sizeof(high));
    const float scalar = *reinterpret_cast<const float*>(component + 0x30);
    if (!std::isfinite(scalar)) return 0;
    const float value = std::min(32767.f, std::trunc(scalar));
    if (value < low || value > high) return 0;
    return SpellRequirements(component, rule, slot);
}

int PS4_SYSV_ABI Requirements(uintptr_t component, const u8* rule, u32 weapon) {
    const auto slot = SpellFor(component, rule);
    return slot ? SpellRequirements(component, rule, slot) : requirements_original(component, rule, weapon);
}

std::atomic_uint displayed{noIcon};

// Projected arrowhl1 in the four BLWepIcon meshes from R_UI.WAD.
// Local X runs across the tab; Y runs from its base towards its tip.
int ArrowCoverage(unsigned slot, int x, int y) {
    if (slot >= 4) return 0;
    const float across[]{x-1.3f, y+2.8f, x-1.8f, y+2.8f};
    const int outward[]{y,-x,-y,x};
    const float d = float(outward[slot]);
    const float w = std::abs(across[slot]);
    const float edge = std::min({d-54.6f, 67.8f-d-w, 10.6f+(d-54.6f)*1.27f-w});
    return int(255.f*std::clamp(edge+.5f,0.f,1.f));
}

using Pixels = std::unique_ptr<u8, decltype(&stbi_image_free)>;
Pixels LoadGlyphs(const char* name, int width, int height) {
    const auto path = root / "textures" / "independent-magic" / name;
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (input && input.tellg() > 0 && input.tellg() <= 1024*1024) {
        std::vector<u8> bytes(static_cast<size_t>(input.tellg()));
        int w{}, h{}, channels{};
        if (input.seekg(0).read(reinterpret_cast<char*>(bytes.data()), bytes.size()) &&
            stbi_info_from_memory(bytes.data(), int(bytes.size()), &w, &h, &channels) &&
            w == width && h == height && channels == 4) {
            Pixels glyphs(stbi_load_from_memory(bytes.data(), int(bytes.size()), &w, &h, &channels, 4), stbi_image_free);
            if (glyphs) return glyphs;
        }
    }
    Log(std::format("Old Magic System: missing or invalid {} (expected {}x{} RGBA)", name, width, height));
    return Pixels(nullptr, stbi_image_free);
}
} // namespace

bool HudUnavailable() { return hudFailed.load(); }
void MarkHudUnavailable() { hudFailed = true; }

unsigned HudIcon() {
    return enabled.load() ? displayed.load() : noIcon;
}

Sprites HudSprites(std::span<const u8> payload) {
    Sprites sprites;
    const auto frame_data = PromptModels::SelectorFrame(payload);
    if (frame_data.size() != 140*140*5+70*70) return {};
    const auto atlas = LoadGlyphs("spells.png", 360, 90);
    const auto athenaGlyph = LoadGlyphs("atena.png", 180, 180);
    if (!atlas || !athenaGlyph) return {};
    constexpr int columns[]{2,3,0,1};
    for (unsigned i = 0; i < sprites.size(); ++i) {
        auto& rgba = sprites[i];
        rgba.resize(140*140*4);
        for (int y = 0; y < 140; ++y) for (int x = 0; x < 140; ++x) {
            const int n = y*140+x, a = x-70, b = y-70;
            auto* out = rgba.data()+4*n;
            const auto blend = [&](int r, int g, int blue, int alpha) {
                if (!alpha) return;
                const int old = out[3]*(255-alpha)/255;
                const int color[]{r,g,blue};
                for (int k = 0; k < 3; ++k)
                    out[k] = u8((color[k]*alpha+out[k]*old)/(alpha+old));
                out[3] = u8(alpha+old);
            };
            if (a*a+b*b <= 46*46) blend(20,7,2,255);
            const auto* src = frame_data.data()+4*n;
            blend(src[0],src[1],src[2],src[3]);
            const int arrow = ArrowCoverage(i,a,b);
            if (arrow) blend(255, 191 + (src[0] >> 2), 60 + (src[1] >> 1), arrow);
            if (x >= 35 && x < 105 && y >= 35 && y < 105) {
                const int side = i == athenaIcon ? 180 : 90;
                const int stride = i == athenaIcon ? 180 : 360;
                const auto* glyph = i == athenaIcon ? athenaGlyph.get() : atlas.get()+4*columns[i]*side;
                int coverage = 0;
                for (int v = 0; v < 4; ++v) for (int u = 0; u < 4; ++u) {
                    const int sx = ((x-35)*8+2*u+1)*side/560;
                    const int sy = ((y-35)*8+2*v+1)*side/560;
                    coverage += glyph[4*(sy*stride+sx)+3];
                }
                // The pigment map follows the frame RGBA and blade occlusion mask.
                const int red = frame_data[140*140*5+(y-35)*70+x-35];
                blend(red, 8*red/239, 0, (coverage+8)/16);
            }
            out[3] = u8(out[3]*(255-frame_data[140*140*4+n])/255);
        }
    }
    return sprites;
}

void HudState(std::uint32_t root, std::uint32_t state) {
    // SMI_R_UI: BladeMeter returns to Idle after both transitions. Only On
    // and Off change the latch. Menus stay blocked through their exit animation.
    if (root == 0xa88 && (state == 0xab8 || state == 0xac8))
        meterVisible = state == 0xab8;
    if (root == 0x138) upgrading = state != 0x150;
    if (root == 0x1234) paused = state != 0x124c;
}

// Consume each cue once. Smooth a rapid switch from the previous sample
// without queuing an unbounded tail of obsolete selections.
void MixPreview(float* out, unsigned frames, unsigned channels, PreviewState& state) {
    const auto slot = preview.load(std::memory_order_relaxed) ? preview.exchange(0) : Slot{};
    if (Normal(slot) || (state.position && (paused || upgrading || !available))) {
        state.tail = state.last;
        state.fade = state.tail != 0.f ? 192 : 0;
        state.position = Normal(slot) && available && !paused && !upgrading ? 1 + (slot-0x10)*cues[0].size() : 0;
    }
    if (!state.position && !state.fade) return;
    constexpr unsigned size = std::tuple_size_v<Cue>;
    const unsigned offset = state.position ? state.position-1 : 0;
    const auto* samples = &cues[offset/size][offset%size];
    const unsigned count = std::min(frames, state.position ? size-offset%size : state.fade);
    const auto mix = [&](float sample) {
        for (unsigned ch = 0; ch < std::min(2u, channels); ++ch)
            out[ch] = std::clamp(out[ch]+sample, -1.f, 1.f);
        out += channels;
    };
    const unsigned transition = std::min(state.fade, count);
    float last = state.last;
    for (unsigned i = 0; i < transition; ++i) {
        last = (state.position ? samples[i] : 0.f) + state.tail * (state.fade-- / 192.f);
        mix(last);
    }
    for (unsigned i = transition; i < count; ++i) mix(samples[i]);
    state.last = count > transition ? samples[count-1] : last;
    if (state.position) state.position = (offset%size + count == size) ? 0 : state.position + count;
}

void Update(uintptr_t actor, u32 move) {
    if (!enabled.load(std::memory_order_acquire)) return;
    // Run on the gameplay thread, never dereference guest objects on the input or UI threads.
    unsigned mask = 0, owned = 0;
    bool athena = false;
    Slot equipped{};
    if (actor && (*reinterpret_cast<const u8*>(actor + 0x1c7) & 0x10) && !*Guest<const u32*>(0x4203d0)) {
        const auto component = *reinterpret_cast<const uintptr_t*>(actor + 0x238);
        athena = component && *reinterpret_cast<const u8*>(component + 0x206) == 5 &&
            (*reinterpret_cast<const u32*>(component + 0x1c4) & 0x20000) &&
            !*reinterpret_cast<const u8*>(component + 0x20c) && current_original(component) == 0x12;
        owned = OwnedSlots(component, equipped);
        if (owned) {
            const auto profile = *reinterpret_cast<const u32*>(component + 0x160);
            const auto allowed = Guest<PermittedFn>(0x104840);
            for (unsigned i = 0; i < 4; ++i)
                if ((owned & (1u << i)) && allowed(0x10+i, profile)) mask |= 1u << i;
            if (!Available(equipped, mask)) mask = 0;
        }
    }
    std::unique_lock lock(input_mutex);
    if (!mask || actor != player.load() || paused || upgrading) {
        command.store(0, std::memory_order_release);
        pendingSound = 0;
    }
    openingGear = athena;
    if (athena) choice = 0;
    else if (mask && !Available(choice.load(), owned)) choice = equipped;

    const auto sound = pendingSound;
    pendingSound = 0;
    const bool visible = CombatHudVisible();
    if (sound && visible && Available(sound, mask) && sound == choice.load())
        preview = sound;
    else if (!visible && preview.load())
        preview = 0;
    equipmentOwner.store(mask ? *reinterpret_cast<const uintptr_t*>(actor + 0x238) : 0, std::memory_order_release);
    player.store(actor, std::memory_order_release);
    available.store(mask, std::memory_order_release);
    const auto selected = choice.load();
    // BLMainMeter owns visibility. Preserve its mesh through pause/upgrade
    // transitions, where the gameplay loop temporarily supplies no actor.
    if (actor && !paused && !upgrading && !*Guest<const u32*>(0x4203d0))
        displayed.store(DisplayIcon(athena, mask, equipped, selected), std::memory_order_release);

    // Keep formatting and log I/O off the controller critical section.
    const unsigned sequence = serial;
    const auto queued = command.load();
    lock.unlock();
    static unsigned lastSerial{}, traceFrames{};
    static u32 lastMove{};
    if (sound)
        Log(std::format("Old Magic System: selection={:#x}, visible={}", sound, visible));
    if (lastSerial != sequence) {
        lastSerial = sequence;
        traceFrames = 45;
        Log(std::format("Old Magic System: R2 #{} selected={:#x}, command={:#x}, equipped={:#x}, available={:#x}",
                        sequence, selected, queued, equipped, mask));
    }
    if (traceFrames && actor) {
        --traceFrames;
        if (move && lastMove != move)
            Log(std::format("Old Magic System: R2 #{} move={:#x}", sequence, move));
    }
    lastMove = move;
}

void Interrupt() {
    if (!enabled.load()) return;
    std::scoped_lock lock(input_mutex);
    interrupted = true;
    l1Down = false;
    r2Down = false;
    pendingSound = 0;
    command = 0;
    preview = 0;
}

std::uint32_t Filter(std::uint32_t buttons, std::uint64_t time) {
    if (!enabled.load()) return buttons;
    std::scoped_lock lock(input_mutex);
    const auto mask = available.load();
    const bool menu = paused || upgrading;
    if (!gesture.Accept(time, buttons, !menu && (openingGear || mask))) return buttons;
    l1Down.store((buttons & 0x400) != 0, std::memory_order_release);
    const bool r2 = (buttons & 0x200) != 0;
    if (interrupted) {
        gesture.previous = buttons & 0xf0;
        gesture.consumed &= gesture.previous;
        if (!menu && l1Down && (openingGear || mask)) gesture.consumed |= gesture.previous;
        interrupted = false;
        r2Down = r2;
    }
    if (menu || !mask) {
        gesture.Read(buttons, openingGear && !menu ? 0xf : 0);
        pendingSound = 0;
        command = 0;
    } else {
        const auto requested = gesture.Read(buttons, mask);
        if (requested && choice.exchange(requested) != requested) pendingSound = requested;
        if (r2 && !r2Down) {
            command = Alternate() ? choice.load() : nativeCast;
            ++serial;
        }
    }
    r2Down = r2;
    return buttons;
}
} // namespace Gow3::Magic

namespace Gow3::Hooks {
void AddMagicHooks(Detours& detours) {
    constexpr u8 check[]{0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x53,0x50,0x49,0x89,0xf6,0x48,0x8b,0x47,0x20};
    constexpr u8 current[]{0x53,0x48,0x8b,0x87,0x68,1,0,0,0x48,0x8d,0x8f,0x0a,2,0,0};
    constexpr u8 resource[]{0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,0x48,0x83,0xec,0x28};
    constexpr u8 findWad[]{0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x53,0x50,0x49,0x89,0xf6,0x48,0x89,0xfb};
    constexpr u8 fxCall[]{0xe8,0x78,0x8d,0xef,0xff};
    constexpr u8 impactCall[]{0xe8,0x64,0x58,0xee,0xff};
    constexpr u8 eventLevel[]{0xe8,0x6a,0xe1,0xf8,0xff,0x48,0x89,0xdf,0x44,0x89,0xe3,0x89,0xc6};
    constexpr u8 level[]{0xe8,6,0x3f,0xf8,0xff,0x48,0x89,0xdf,0x89,0xc6,0xe8,0xac,0xf0};
    constexpr u8 requirements[]{0xe8,0xdf,0x3e,0xf8,0xff,0x48,0x89,0xdf,0x4c,0x89,0xf6,0x89,0xc2,0xe8,0x32,0xf5,0xff,0xff};
    constexpr u8 maskCheck[]{0x55,0x48,0x89,0xe5,0x41,0x56,0x53,0x48,0x83,0xec,0x10,0x49,0x89,0xf6};
    constexpr u8 queued[]{0x0f,0xb6,0x97,0x0a,0x02,0,0,0xe8,0x7e,0xef,0xff,0xff};
    constexpr u8 cost[]{0x0f,0xb6,0xb7,0x0b,2,0,0,0x45,0x31,0xc0,0x31,0xc0,0x8d,0x4e,0xff,0x83,0xf9,0x12};
    constexpr u8 levelQuery[]{0x31,0xc0,0xff,0xce,0x83,0xfe,0x12};
    constexpr u8 permission[]{0xb8,1,0,0,0,0x83,0xff,0x13,0x0f,0x87,0x8c,0,0,0};
    const auto matches = [](u64 rva, std::span<const u8> bytes) {
        return !std::memcmp(Guest<const u8*>(rva), bytes.data(), bytes.size());
    };
    if (!matches(0xec000, check) || !matches(0x6ff50, current) || !matches(0xe1de1, eventLevel) ||
        !matches(0x278b0, resource) || !matches(0x1f7320, findWad) ||
        !matches(0x12eb33, fxCall) || !matches(0x142047, impactCall) ||
        !matches(0xec045, level) ||
        !matches(0xec06c, requirements) || !matches(0x104840, permission) ||
        !matches(0xeb5b0, maskCheck) || !matches(0xec626, queued) || !matches(0x70670, cost) || !matches(0x6b100, levelQuery)) {
        Log("Old Magic System: unsupported game layout, leaving native controls intact");
        return;
    }
    Magic::resource_original = reinterpret_cast<Magic::ResourceFn>(PrepareTrampoline(0x278b0, resource));
    detours.emplace_back(0x278b0, reinterpret_cast<const void*>(Magic::SpellResource));
    Magic::check_original = reinterpret_cast<Magic::CheckFn>(PrepareTrampoline(0xec000, check));
    Magic::info_original = reinterpret_cast<Magic::InfoFn>(PrepareTrampoline(0x70670, cost));
    detours.emplace_back(0x70670, reinterpret_cast<const void*>(Magic::SpellInfo));
    Magic::current_original = reinterpret_cast<Magic::CurrentFn>(PrepareTrampoline(0x6ff50, current));
    detours.emplace_back(0x6ff50, reinterpret_cast<const void*>(Magic::EventWeapon));
    Magic::requirements_original = reinterpret_cast<Magic::RequirementsFn>(PrepareTrampoline(0xeb5b0, maskCheck));
    detours.emplace_back(0xec000, reinterpret_cast<const void*>(Magic::Check));
    detours.emplace_back(0xeb5b0, reinterpret_cast<const void*>(Magic::Requirements));
    Magic::LoadCues();
    Magic::enabled = true;
    Log("Old Magic System: installed R2 branch selector");
}
} // namespace Gow3::Hooks

namespace Gow3::PromptModels {
// BLMainMeter owns the selector. Keep the WAD offsets used by widescreen
// patches intact by substituting only the resource factory inputs.
enum class MeterPart { Color, Emission, Normal, Specular, Blade, Weapon, Fill, Background };
struct MeterRecord {
    std::string_view name;
    size_t offset;
    MeterPart part;
    std::vector<u8> bytes;
};
MeterRecord meterRecords[]{
    {"TX82AD8AC1.5D8037EA.dds", 0x1255dc0, MeterPart::Color},
    {"TX3A07D9E8.A2235964.dds", 0x12b60f0, MeterPart::Emission},
    {"TX594409FF.11F615C2.dds", 0x1275ed0, MeterPart::Normal},
    {"TX43CF6156.27873CBB.dds", 0x1295fe0, MeterPart::Specular},
    {"MG_7672793a_0", 0x1927010, MeterPart::Blade},
    {"MG_eda68449_0", 0x193f170, MeterPart::Weapon},
    {"MG_8bea1dde_0", 0x1940830, MeterPart::Weapon},
    {"MG_ef74c39b_0", 0x1941f50, MeterPart::Weapon},
    {"MG_3a6f79c6_0", 0x19439d0, MeterPart::Weapon},
    {"MG_9bad6fae_0", 0x1932090, MeterPart::Fill},
    {"MG_accbffcf_0", 0x1938a10, MeterPart::Fill},
    {"MG_d4872e83_0", 0x193d550, MeterPart::Fill},
    {"MG_be472a52_0", 0x1596810, MeterPart::Background},
};

// A fan follows the rim and tabs. The native blade shader can write depth
// even for a transparent texel, so a rectangular billboard is unsuitable.
constexpr int quarterRim[][2]{{68,0}, {50,10}, {46,23}, {40,32}, {32,40}, {23,46}, {10,50}};
constexpr u32 rim = 4*std::size(quarterRim), fan = rim+1;
constexpr u32 meterCpu = 0x1cd0, bladeIndices = 0x12d4, indexBytes = 386*6;
constexpr u32 listStride = (indexBytes + rim*6 + 15) & ~15u;
constexpr u32 MeterOffset(unsigned icon) {
    return (icon < 5 ? meterCpu + icon*listStride : bladeIndices) - 0xf0;
}
u8* meterMesh{};
std::atomic_bool nativeMeter{};
std::atomic<unsigned> lastSpell{5};

// bladeubershader and bladegrime sample all four maps with the same UV.
// DXT5nm stores normal X in alpha. Other maps share the icon's coverage.
void EncodeMeterCells(u8* pixels, MeterPart part, const Magic::Sprites& sprites) {
    for (unsigned i=0; i<sprites.size(); ++i) {
        for (int y=0; y<128; y+=4) for (int x=0; x<140; x+=4) {
            u8 block[16][4];
            for (int k=0; k<16; ++k) {
                const int sy = ((y+k/4)*140+70)/128;
                const auto* src = sprites[i].data()+4*(sy*140+x+k%4);
                auto& dst = block[k];
                std::memcpy(dst, src, 4);
                if (part == MeterPart::Normal) {
                    dst[0] = 255; dst[1] = 128; dst[2] = 0; dst[3] = 127;
                } else if (part == MeterPart::Specular) {
                    dst[0] = dst[1] = dst[2] = src[3] ? 144 : 0;
                } else if (part == MeterPart::Emission) {
                    const bool glyph = src[0] > 100 && src[1] < 20 && src[2] < 10;
                    dst[0] = glyph ? u8(src[0]*9/10) : 0;
                    dst[1] = dst[2] = 0;
                }
                if (!src[3] && part != MeterPart::Normal) dst[0] = dst[1] = dst[2] = 0;
            }
            EncodeBc3Block(block, pixels+(256+128*(i/3)+y)*512+(16+164*(i%3)+x)*4);
        }
    }
}

// The fills share the emission map, the background also shares the normal.
// Adjust only V of UV0, leaving interleaved vertex data and other UVs alone.
bool ScaleMeterUV(std::span<u8> m, u32 entry, u32 stride) {
    if (entry+12 > m.size()) return false;
    const u64 start = entry + u64(Read<u32>(m.data()+entry));
    const u32 bytes = Read<u32>(m.data()+entry+8);
    if (start < Read<u32>(m.data()+4) || start+bytes > m.size() || !bytes || bytes%stride ||
        Read<u32>(m.data()+entry+4) != ((stride/4)<<24 | 0x020ff1)) return false;
    for (u32 i=4; i<bytes; i+=stride) {
        const float v = Read<float>(m.data()+start+i)*.5f;
        std::memcpy(m.data()+start+i, &v, sizeof(v));
    }
    return true;
}

bool PrepareMeter(const std::filesystem::path& path) {
    const auto Write = [](u8* at, auto value) { std::memcpy(at, &value, sizeof(value)); };
    std::ifstream file(path, std::ios::binary);
    Magic::Sprites sprites;
    for (auto& r : meterRecords) {
        auto& data = r.bytes;
        data.resize(64);
        if (!file.seekg(r.offset) || !file.read(reinterpret_cast<char*>(data.data()), 64) ||
            std::memcmp(data.data()+8, r.name.data(), r.name.size()+1)) return false;
        const u32 size = Read<u32>(data.data()+4);
        if (size < 256 || size > 132000) return false;
        data.resize(64+size);
        if (!file.read(reinterpret_cast<char*>(data.data()+64), size)) return false;
        if (r.name.starts_with("TX")) {
            const auto prepare = [&](std::span<const u8> source) {
                if (r.part != MeterPart::Color) return true;
                sprites = Magic::HudSprites(source);
                for (const auto& sprite : sprites) if (sprite.size() != 140*140*4) return false;
                return true;
            };
            if (!ExpandMeterMap(data, prepare, [&](u8* pixels) { EncodeMeterCells(pixels, r.part, sprites); }))
                return false;
            continue;
        }

        auto* m = data.data()+64;
        if (Read<u32>(m) != 0x1000d) return false;
        const bool fill = r.part == MeterPart::Fill, background = r.part == MeterPart::Background;
        if ((fill && size != 0x280) || (background && size != 0xcb0) ||
            !ScaleMeterUV({m,size}, fill || background ? 0xd0 : 0xcc, fill ? 16 : 8)) return false;
        if (background && !ScaleMeterUV({m,size}, 0x1e4, 8)) return false;
        if (r.part != MeterPart::Blade) continue;
        if (size != 0x98d8 || Read<u32>(m+4) != meterCpu || Read<u32>(m+0xe8) != 366 ||
            Read<u32>(m+0xec) != 0x18216 || !ScaleMeterUV({m,size}, 0x1c6c, 8)) return false;

        // Second segment uses local indices. Put the clockwise selector
        // triangles first, behind the blade, in its own animated coordinates.
        constexpr u32 cpu = meterCpu, oldIndices = bladeIndices;
        constexpr u32 positions = 0x1d60, uv = 0x7d68, vertices = 878;
        if (Read<u32>(m+0xa8)+0xa8 != positions || Read<u32>(m+0xcc)+0xcc != uv ||
            Read<u32>(m+0xf0)+0xf0 != oldIndices || uv+vertices*8 != size) return false;
        constexpr u32 extra = 5*listStride, added = 5*fan;
        std::vector<u8> out(64+size+extra+added*36);
        std::memcpy(out.data(), data.data(), 64+cpu);
        auto* dst = out.data()+64;
        for (unsigned icon=0; icon<5; ++icon) {
            auto* indices = dst+cpu+icon*listStride;
            const u16 center = u16(366+icon*fan);
            for (u32 j=0; j<rim; ++j) {
                Write(indices+6*j, center);
                Write(indices+6*j+2, u16(center+1+j));
                Write(indices+6*j+4, u16(center+1+(j+1)%rim));
            }
            std::memcpy(indices+rim*6, m+oldIndices, indexBytes);
        }
        std::memcpy(dst+cpu+extra, m+cpu, uv-cpu);
        std::memcpy(dst+uv+extra+added*28, m+uv, vertices*8);
        Write(out.data()+4, u32(out.size()-64));
        Write(dst+4, u32(cpu+extra));
        Write(dst+0xe8, u32(366+added));
        // The native command and offset initially show only the original blade.
        for (u32 entry : {0xa8u,0xb4u,0xc0u,0xccu,0x1c48u,0x1c54u,0x1c60u,0x1c6cu}) {
            Write(dst+entry, u32(Read<u32>(m+entry)+extra+(entry==0xcc ? added*28 : 0)));
            if (entry <= 0xcc) Write(dst+entry+8, u32((vertices+added)*(entry==0xcc ? 8 : 28)));
        }
        constexpr float unit = .639f/44.5f;
        for (u32 vtx=0; vtx<added; ++vtx) {
            const auto i = vtx%fan, icon = vtx/fan;
            float x = 0, y = 0;
            if (i) {
                const auto& pt = quarterRim[(i-1)%std::size(quarterRim)];
                x = float(pt[0]);
                y = float(pt[1]);
                for (u32 turn=0; turn<(i-1)/std::size(quarterRim); ++turn) {
                    std::swap(x, y);
                    x = -x;
                }
            }
            const float xyz[]{(-72+x)*unit, (-92-y)*unit, -.2f};
            const float tex[]{(86.f+164*(icon%3)+x)/512, (320.f+128*(icon/3)+y*128/140)/512};
            auto* v = dst+uv+extra+28*vtx;
            std::memcpy(v, xyz, sizeof(xyz));
            std::memcpy(v+12, m+0x1cdc, 16); // planar tangent basis
            std::memcpy(dst+size+extra+added*28+8*vtx, tex, sizeof(tex));
        }
        data.swap(out);
    }
    return true;
}

void Ready(const char* path) {
    nativeMeter = path && PrepareMeter(std::filesystem::path(reinterpret_cast<const char8_t*>(path)));
    if (!nativeMeter) Magic::MarkHudUnavailable();
    Log(nativeMeter ? "Old Magic System: native BLMainMeter ready" : "Old Magic System: unsupported meter layout");
}
void Resource(const char* key, size_t len, const u8** header, const u8** bytes) {
    const std::string_view name(key, len);
    const u32 size = Read<u32>(*header + 4);
    const auto* payload = *bytes;
    if (name == "SBP_general") {
        if (Magic::KnownGuardBank({payload, size})) {
            for (const auto& cue : Magic::guardCues) {
                const auto count = static_cast<u8>(cue.attack);
                host->write(const_cast<u8*>(payload)+cue.descriptor+8, &count, sizeof(count));
            }
            Log("Old Magic System: using one-shot guard cues");
        } else {
            Log("Old Magic System: unknown sound bank, keeping native guard cues");
        }
    }
    if (nativeMeter && (name.starts_with("MG_") || name.starts_with("TX"))) {
        for (auto& r : meterRecords) if (name == r.name)
            { *header = r.bytes.data(); *bytes = r.bytes.data()+64; return; }
    }

}
void Created(const char* key, size_t len, u64 resource) {
    const std::string_view name(key, len);
    auto* mesh = reinterpret_cast<u8*>(resource);
        if (nativeMeter && name == "MG_7672793a_0") {
            if (Read<u32>(mesh+4) == meterCpu+5*listStride && Read<u32>(mesh+0xe8) == 366+5*fan &&
                Read<u32>(mesh+0xec) == 0x18216 && Read<u32>(mesh+0xf0) == MeterOffset(5)) {
                meterMesh = mesh;
                lastSpell = 5;
                Log("Old Magic System: resident blade mesh verified");
            } else {
                Magic::MarkHudUnavailable();
                Log("Old Magic System: unsupported resident blade, selector skipped");
            }
            return;
        }

}
void Refresh() {
    const auto spell = Magic::HudIcon();
    if (lastSpell.exchange(spell) != spell && meterMesh) {
        const u32 segment[]{0x18216u + (spell < 5 ? rim*256 : 0), MeterOffset(spell)};
        host->write(meterMesh+0xec, segment, sizeof(segment));
        if (DebugEnabled()) Log(std::format("Old Magic System: native selector index {}", spell));
    }

}
} // namespace Gow3::PromptModels

MOD_EXPORT const char* ModStatus() {
    return Gow3::Magic::HudUnavailable() ? "HUD unavailable. See gow3.log" : nullptr;
}

static thread_local Gow3::Magic::PreviewState audioState{};
MOD_EXPORT bool Gow3InstallV1(const Gow3::Mods::HostV1* api, const char* path, void* ctx,
                              Gow3::Mods::Register add, Gow3::Mods::EventsV1* events) {
    using namespace Gow3;
    host = api;
    root = std::filesystem::path(reinterpret_cast<const char8_t*>(path));
    Hooks::Detours detours;
    Hooks::AddMagicHooks(detours);
    if (detours.empty()) return false;
    for (auto [rva, target] : detours) add(ctx, rva, target);
    events->priority = 20;
    events->frame = Magic::Update;
    events->hud = Magic::HudState;
    events->buttons = [](unsigned buttons, u64 time, bool interrupted) {
        if (!interrupted) return Magic::Filter(buttons, time);
        Magic::Interrupt();
        return buttons;
    };
    events->audio = [](float* out, unsigned count, unsigned channels) {

        Magic::MixPreview(out, count, channels, audioState);
    };
    events->ready = PromptModels::Ready;
    events->resource = PromptModels::Resource;
    events->created = PromptModels::Created;
    events->destroyed = [](u64 obj) {
        if (reinterpret_cast<u64>(PromptModels::meterMesh) == obj) PromptModels::meterMesh = nullptr;
    };
    events->refresh = PromptModels::Refresh;
    return true;
}
