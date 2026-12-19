// SPDX-License-Identifier: GPL-2.0-or-later
// No game assets. The private fixture supplies its own two-entry catalog.
#include "main/zar_tools.cpp"
#include <cassert>
#include <iostream>
#include <random>

namespace Gow3 {
void TryLog(std::string_view) {}
bool ReplaceFile(const std::filesystem::path& from, const std::filesystem::path& to) {
#ifdef _WIN32
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return std::rename(from.c_str(), to.c_str()) == 0;
#endif
}
}

int main() {
    using namespace Gow3;
    using namespace Gow3::Cleanup;
    const auto root = fs::temp_directory_path() / std::format("test-pack-{}-{}", ThreadId(),
        std::chrono::steady_clock::now().time_since_epoch().count());
    if (!fs::create_directory(root)) return 1;
    const auto movie = root / "EXEC/CINEMATICS";
    const auto archive = root / "game.zar";
    const auto loose = movie / "A.BSF";
    fs::create_directories(movie);
    fs::create_directory(root / "mods");
    std::ofstream(root / "mods/private.txt") << "private";
    std::ofstream(root / "eboot.bin") << "executable";
    std::mt19937 rnd(345);
    std::vector<char> data(2 * 1024 * 1024);
    for (auto& c : data) c = char(rnd() % 256);
    std::ofstream(loose, std::ios::binary).write(data.data(), data.size());
    std::ofstream(movie / "B.BSF", std::ios::binary).write(data.data(), data.size());
    Digest digest;
    digest.Add(data.data(), data.size());
    std::string hex;
    for (auto b : digest.Final()) hex += std::format("{:02x}", b);
    Video catalog[]{{"A.BSF", data.size(), hex}, {"B.BSF", data.size(), hex}};
    std::atomic_uint percent{};
    menu_ready = true;
    auto packed = Pack(root, archive, {}, percent);
    assert(percent == 100 && !packed.error && packed.count == 3 && fs::file_size(loose) == data.size());
    bool rejected = false;
    try { Pack(root, archive, {}, percent); } catch (const std::exception&) { rejected = true; }
    assert(rejected && Zar::Mount(archive));
    auto active = Zar::Reader(root);
    assert(active && active->LookUp("mods") == ZARCHIVE_INVALID_NODE);
    auto before = Inspect(*active, catalog);
    assert(before.count == 2 && before.archive);
    auto source = Zar::Open(loose);
    Job job{{}, percent};
    job.CheckArchive(archive, 0, 100);
    std::stop_source cancellation;
    cancellation.request_stop();
    Job stopped{cancellation.get_token(), percent};
    rejected = false;
    try { RewriteArchive(archive, before, stopped, catalog); } catch (const std::exception&) { rejected = true; }
    assert(rejected && fs::file_size(archive) == packed.bytes);
    catalog[1].sha256 = "bad";
    rejected = false;
    try { RewriteArchive(archive, before, job, catalog); } catch (const std::exception&) { rejected = true; }
    assert(rejected && fs::file_size(archive) == packed.bytes);
    catalog[1].sha256 = hex;
    auto result = RewriteArchive(archive, before, job, catalog);
    assert(result.bytes == packed.bytes - fs::file_size(archive) && result.bytes > 0 && result.count == 2);
    assert(Zar::Mount(archive));
    assert(Inspect(*Zar::Reader(root), catalog).count == 0);
    assert(Zar::Size(loose) == BlackVideo().size());
    assert(fs::file_size(loose) == data.size());
    assert(source->get() == static_cast<unsigned char>(data.front()));
    assert(Zar::Open(root / "eboot.bin")->get() == 'e');
    source.reset();
    active.reset();
    Zar::Unmount();
    for (const auto& p : {archive, root / "mods/private.txt", root / "mods", root / "eboot.bin",
                          loose, movie / "B.BSF", movie, root / "EXEC", root}) fs::remove(p);
    std::cout << "PASS ZAR pack, verified replacement, failed validation and live readers\n";
}
