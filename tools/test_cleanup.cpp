// SPDX-License-Identifier: GPL-2.0-or-later
// Uses only generated files in a new temporary directory.
#include "main/cleanup.cpp"
#include <cassert>
#include <iostream>

namespace Gow3 {
void TryLog(std::string_view) {}
bool ReplaceFile(const std::filesystem::path& from, const std::filesystem::path& to) {
#ifdef _WIN32
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
    return std::rename(from.c_str(), to.c_str()) == 0;
#endif
}
} // namespace Gow3

int main() {
    using namespace Gow3::Cleanup;
    const auto game = fs::temp_directory_path() / std::format("cleanup-{}-{}", Gow3::ThreadId(),
        std::chrono::steady_clock::now().time_since_epoch().count());
    if (!fs::create_directory(game)) return 1;
    const auto dir = game / "EXEC/CINEMATICS";
    fs::create_directories(dir);
    constexpr auto hash = "6896d9ea3f73a4434f5832bc65714e7d066f177373f36f34dc8a6f735daa41b1";
    constexpr Video catalog[]{{"A.BSF", 4096, hash}, {"B.BSF", 4096, hash}};
    const auto scan = [&] {
        std::vector<Candidate> items;
        return Collect(game, items, catalog);
    };
    const auto original = [](const fs::path& path, char fill = 'A') {
        std::ofstream(path, std::ios::binary) << std::string(4096, fill);
    };
    const auto black = [](const fs::path& path) {
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(placeholder), sizeof(placeholder));
    };
    assert(!BackupName(".rehooked.tmp.original"));
    assert(!BackupName(".rehooked.1-.tmp.original"));
    assert(!BackupName(".rehooked.1-2.tmp.original.extra"));
    assert(BackupName(".rehooked.1-2.tmp.original"));
    menu_ready = true;
    const auto a = dir / "A.BSF", b = dir / "B.BSF";
    const auto saved = dir / "A.BSF.rehooked.456-789.tmp.original";
    const auto other = dir / "A.BSF.personal.tmp.original";
    original(other);
    original(a);
    original(b);
    assert(scan().count == 2 && !scan().retained);
    fs::rename(a, saved);
    black(a);
    const auto partial = scan();
    assert(partial.count == 2 && partial.retained == 1);
    std::atomic_uint verified{};
    std::stop_source cancel;
    cancel.request_stop();
    assert(RemoveBatch(game, partial, cancel.get_token(), verified, catalog).error);
    assert(fs::exists(saved) && !IsPlaceholder(b));
    original(saved, 'X');
    assert(RemoveBatch(game, partial, {}, verified, catalog).error);
    assert(fs::exists(saved) && !IsPlaceholder(b));
    original(saved);
    auto result = RemoveBatch(game, partial, {}, verified, catalog);
    assert(!result.error && result.count == 2 && result.bytes == partial.bytes);
    assert(IsPlaceholder(a) && IsPlaceholder(b) && !fs::exists(saved));
    assert(!scan().error && scan().count == 0);
    // Interruption after the last replacement or failed deletion.
    original(saved);
    const auto last = scan();
    assert(last.retained == 1 && last.count == 1 && last.bytes == 4096);
    const auto duplicate = dir / "A.BSF.rehooked.456-790.tmp.original";
    original(duplicate);
    assert(scan().error);
    fs::remove(duplicate);
    original(a);
    assert(scan().error && RemoveBatch(game, last, {}, verified, catalog).error);
    black(a);
    assert(!RemoveBatch(game, last, {}, verified, catalog).error);
    assert(!fs::exists(saved) && fs::exists(other) && scan().count == 0);
    for (const auto& path : {a, b, other, dir, dir.parent_path(), game}) fs::remove(path);
    std::cout << "Passed cleanup recovery, cancellation and integrity tests\n";
}
