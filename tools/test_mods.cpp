// SPDX-License-Identifier: GPL-2.0-or-later
// Run via tools/test_mods.py. No game installation is used.
#include "main/host.h"
#include "main/mods.h"
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#define STBI_ONLY_PNG
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define XXH_STATIC_LINKING_ONLY
#define XXH_IMPLEMENTATION
#include <xxhash.h>

namespace fs = std::filesystem;
namespace Gow3 {
std::vector<unsigned char> ReadFile(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    assert(file);
    return {std::istreambuf_iterator<char>(file), {}};
}
void Log(std::string_view text) { std::cerr << text << '\n'; }
bool ReplaceFile(const fs::path& from, const fs::path& to) {
#ifdef _WIN32
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING);
#else
    return std::rename(from.c_str(), to.c_str()) == 0;
#endif
}
const fs::path& PortDirectory() {
    static const auto port = fs::absolute("fixture/_rehooked_");
    return port;
}
}

int main() {
    using namespace Gow3::Mods;
    if (!fs::is_regular_file(".synthetic-loader-fixture")) return 1;
    const auto game = fs::absolute("fixture");
    const auto settings = Gow3::PortDirectory() / "settings/mods.txt";
    auto reload = [&] {
        Initialize(game);
        assert(Items().size() == 8);
    };
    reload();
    // Mixed data/native packages before and after the legitimate manifests are rejected.
    assert(!Items()[0].valid && Toggle(0) && !Items()[6].valid && Toggle(6));
    assert(IdAt(1) == "sample-a" && Items()[1].label == "Sample A");
    assert(IdAt(2) == "sample-b");
    assert(!Items()[7].valid && Toggle(7));
    assert(Options(1).size() == 2 && Options(1)[1].key == "second_option");
    assert(NamePt(1) == "Exemplo A");
    assert(!SymbolAt(1, "ModExample") && !Symbol("ModExample"));
    assert(!Toggle(1) && !Toggle(2) && Toggle(3));
    assert(!Toggle(4) && !Toggle(5));
    assert(Overlays().empty() && !Enabled("sample-a"));
    reload();
    assert(Enabled("sample-a") && Enabled("sample-b"));
    assert(IdAt(5).starts_with("data-") && Overlays().size() == 1);
    const auto functions = Symbols("ModExample");
    assert(functions.size() == 2 && Symbol("ModExample") == functions.front());
    assert(reinterpret_cast<int(*)()>(functions[0])() == 123);
    assert(reinterpret_cast<int(*)()>(functions[1])() == 456);
    assert(!SymbolAt(5, "ModExample") && !Symbol("NotAnExport"));
    assert(fs::exists(ModuleRoot("sample-a") / "textures/sample-a/pixel.png"));
    // Rebuild a modified cache while preserving the unexpected contents beside it.
    const auto cache = Overlays().front();
    std::ofstream(cache / "EXEC/valid.png") << "user change";
    // CRC failure leaves the setting removable, without removing valid preferences.
    assert(!Items()[4].valid && Items()[4].selected && !Items()[4].enabled);
    assert(!Toggle(4) && !Items()[4].selected && Toggle(4));
    reload();
    assert(!Items()[4].selected && Items()[5].enabled && Items()[1].enabled && Items()[2].enabled);
    assert(fs::file_size(cache / "EXEC/valid.png") == 6 * 64);
    bool preserved = false;
    for (const auto& entry : fs::directory_iterator(cache.parent_path()))
        if (entry.path().extension() == ".tmp" && fs::exists(entry.path() / "EXEC/valid.png") &&
            fs::file_size(entry.path() / "EXEC/valid.png") == 11)
            preserved = true;
    assert(preserved);
    // HUD readers can coexist, but the overlay must conflict in either order.
    assert(!Toggle(1) && !Toggle(2) && !Toggle(3));
    assert(Toggle(1) && Toggle(2));
    reload();
    assert(!Enabled("sample-a") && !Enabled("sample-b") && Overlays().size() == 2);
    assert(!Toggle(3) && !Toggle(1));
    const auto loose = fs::absolute("fixture-mods/exec/Wad/ps4_le/base.Wad");
    fs::create_directories(loose.parent_path());
    std::ofstream(loose) << "replacement";
    reload();
    assert(!Enabled("sample-a") && Items()[1].selected && !Items()[1].valid);
    assert(!Toggle(1) && Toggle(2));
    fs::remove(loose);
    // Preserve the old opt-in only on the known label-only update.
    assert(WriteSettings(settings, "abcdef0123456789\n"));
    reload();
    assert(Enabled("sample-a") && Items()[1].label == "Sample A");
    assert(!Toggle(5));
    std::ifstream saved(settings);
    const std::string text{std::istreambuf_iterator<char>(saved), {}};
    saved.close();
    std::string expected;
    std::ifstream("expected.txt") >> expected;
    assert(expected.size() == 64 && text.contains(expected) && !text.contains("abcdef0123456789"));
    assert(!Toggle(1));
    reload();
    assert(!Enabled("sample-a") && Items()[5].enabled);
    // A previously selected archive whose trust is revoked stays removable.
    assert(!Toggle(1));
    const auto releaseTrust = Gow3::PortDirectory() / "trusted-modules.txt";
    const auto userTrust = settings.parent_path() / "trusted-modules.txt";
    fs::rename(releaseTrust, userTrust);
    reload();
    assert(Enabled("sample-a"));
    assert(WriteSettings(userTrust, ""));
    reload();
    assert(!Items()[1].valid && Items()[1].selected && !Symbol("ModExample"));
    assert(!Toggle(1));
    assert(WriteSettings(settings, "0123456789abcdef\ntruncated"));
    const auto original = Gow3::ReadFile(settings);
    Initialize(game);
    assert(Items().empty() && Toggle(0) && Gow3::ReadFile(settings) == original);
    std::cout << "PASS: package separation, preference recovery, HUD conflicts and migration\n";
}
