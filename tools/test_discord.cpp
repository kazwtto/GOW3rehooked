// SPDX-License-Identifier: GPL-2.0-or-later
// Test the real activity builder and save event ordering without starting IPC.
#include "main/discord_rpc.cpp"
#include <cassert>
#include <iostream>

namespace Gow3 {
std::unique_ptr<std::istream> Zar::Open(const std::filesystem::path& path) {
    return std::make_unique<std::ifstream>(path, std::ios::binary);
}
std::filesystem::path port;
const std::filesystem::path& PortDirectory() { return port; }
char DebugArgument() { return 0; }
void Log(std::string_view) {}
void TryLog(std::string_view) {}
namespace UI {
GameLanguage TextLanguage() { return GameLanguage::English; }
const char* Tr(GameLanguage, const char* key) { return key; }
std::string_view LanguageWadCode(GameLanguage lang) {
    constexpr const char* code[]{"EN","BR","DE","ES","FR","IT","JA","KO","LA","NL","PL","PT","RU","TR","ZH"};
    return code[unsigned(lang)];
}
} // namespace UI
} // namespace Gow3

int main(int argc, char** argv) {
    using namespace Gow3::Discord;
    using Lang = Gow3::UI::GameLanguage;
    if (argc == 2) Gow3::port = std::filesystem::path(argv[1]) / "_rehooked_";
    constexpr auto menu = "/app0/EXEC/WAD/PS4_LE/SHELL.WAD";
    constexpr auto area = "/app0/EXEC/WAD/PS4_LE/OLY100.WAD";
    const auto read = [] {
        FileOpened("/savedata0/SAVEDATA");
        const auto id = TakeSaveAccess("/savedata0");
        assert(id && !TakeSaveAccess("/savedata0"));
        return id;
    };
    const auto activity = [] {
        const auto [s, data] = CurrentScene();
        return Activity(1, 1, s.name, Lang::English, s.point, data.Start(PlayTime()), data.level);
    };
    const auto hasState = [&] { return activity().contains("\"state\""); };
    SetSaveMetadata(read(), "1:20:00", "");
    assert(!hasState());
    FileOpened(area);
    const auto hasStart = [&](std::int64_t start) {
        return activity().contains(std::format(R"("timestamps":{{"start":{}}})", start));
    };
    const auto saved = CurrentScene().metadata.save_start;
    assert(saved >= session_start - 4800 && saved <= UnixSeconds() - 4800);
    assert(hasStart(saved) && !hasState() && !activity().contains("01:20:00"));
    SetDisplay(true, false, false);
    assert(hasStart(session_start));
    FileOpened("/app0/EXEC/WAD/PS4_LE/OLY125.WAD");
    assert(hasStart(session_start));
    SetDisplay(true, true, false);
    assert(hasStart(saved));
    const auto old = read();
    FileOpened("/savedata1/SAVEDATA");
    FileOpened(menu);
    assert(!TakeSaveAccess("/savedata1"));
    SetSaveMetadata(old, "2:00:00", "");
    assert(!hasState());
    FileOpened(area);
    assert(!hasState());
    SetSaveMetadata(read(), "1:60:00", "");
    assert(hasStart(session_start));
    assert(!hasState());
    FileOpened(menu);
    SetSaveMetadata(read(), "3:00:00", "");
    assert(!hasState());
    FileOpened(area);
    SetSaveMetadata(old, "2:00:00", "");
    const auto loaded = CurrentScene().metadata.save_start;
    assert(loaded >= session_start - 10800 && loaded <= UnixSeconds() - 10800);
    assert(hasStart(loaded) && !hasState());
    FileOpened("/app0/EXEC/ICONS/SAVEDATA/SAVEPT18.PNG");
    assert(activity().contains("savept18"));
    FileOpened("/hostapp/EXEC/SOUNDS/STREAMS_PS4/MUSIC/MENU_LOOP.XVAG");
    assert(!hasState() && !activity().contains("savept"));
    if (argc == 2) {
        constexpr std::pair<const char*, unsigned> locations[]{
            {"POS350", 1}, {"POS900", 25}, {"HDS100", 2}, {"HDS200", 26}, {"HDS350", 3},
            {"HDS500", 4}, {"HDS666", 5}, {"HDS675", 30}, {"BAS200", 6}, {"BAS510", 7},
            {"BAS800", 8}, {"OLY100", 9}, {"OLY350", 28}, {"OLY125", 22}, {"OLY500", 27},
            {"OLY700", 10}, {"CRN050", 24}, {"HDS525", 4}, {"OLY900", 11}, {"OLY905", 23},
            {"CAV300", 12}, {"LAB050", 13}, {"LAB300", 14}, {"SHELL", 0},
        };
        for (const auto& [code, expected] : locations) {
            FileOpened(std::format("/app0/EXEC/WAD/PS4_LE/{}.WAD", code));
            SetSaveMetadata(read(), "1:00:00", LevelNames(Lang::English)[1]);
            const auto [s, data] = CurrentScene();
            assert(s.point == expected);
            for (auto lang : {Lang::English, Lang::BrazilianPortuguese}) {
                const auto title = Localized(s, lang);
                assert(!title.empty());
                if (lang == Lang::BrazilianPortuguese && expected == 8) assert(title == "A Corrente do Equilíbrio");
                if (lang == Lang::BrazilianPortuguese && expected == 22) assert(title == "O Fórum");
                for (bool image : {false, true}) {
                    const auto body = Activity(1, 1, title, lang, image ? s.point : 0, data.Start(PlayTime()), data.level);
                    assert(body.contains("savept") == (image && expected));
                    assert(body.contains("icon0") && !body.contains("01:00:00") && body.contains("\"timestamps\""));
                    assert(body.contains("\"state\"") == (expected != 0));
                }
            }
        }
        for (unsigned i = 0; i < unsigned(Lang::Count); ++i)
            for (int j = 0; j < 4; ++j)
                assert(LevelIndex(LevelNames(Lang(i))[j]) == j);
        FileOpened(area);
        const auto previous = read();
        FileOpened(menu);
        SetSaveMetadata(previous, "1:20:00", LevelNames(Lang::English)[2]);
        assert(!hasState());
        FileOpened(area);
        assert(!hasState());
        SetSaveMetadata(read(), "", LevelNames(Lang::English)[2]);
        assert(activity().contains("Difficulty"));
        FileOpened(menu);
        assert(!hasState());
    }
    std::cout << "Passed Discord activity and session tests\n";
}
