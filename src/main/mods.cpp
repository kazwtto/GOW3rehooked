// SPDX-License-Identifier: GPL-2.0-or-later
#include "main/mods.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <format>
#include <fstream>
#include <map>
#include <set>
#include <span>
#include <stdexcept>
#include <stb_image.h>
#include <xxhash.h>
#include "main/host.h"
#include <memory>
#ifndef _WIN32
#include <dlfcn.h>
#endif
extern "C" {
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}

namespace Gow3::Mods {
namespace {
namespace fs = std::filesystem;
using Bytes = std::span<const unsigned char>;

struct Package {
    std::string id, fingerprint;
    std::set<std::string> paths;
    std::string name_pt, original;
    std::vector<Option> options;
    std::vector<std::string> previous;
    bool module{};
    fs::path root;
    void* handle{};
};

std::vector<Package> packages;
std::vector<Item> items;
std::vector<fs::path> overlays;
std::set<std::string> trusted;
#ifdef _WIN32
constexpr std::string_view library = "module.dll";
#else
constexpr std::string_view library = "module.so";
#endif
fs::path externalMods;
fs::path settings;
std::set<std::string> preferences;

void Require(bool ok) {
    if (!ok) throw std::runtime_error("Invalid mod package");
}

std::string Lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

bool Local(const fs::path& p) {
#ifdef _WIN32
    return !(GetFileAttributesW(p.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    return !fs::is_symlink(p);
#endif
}

std::string Digest(Bytes data) {
    std::unique_ptr<AVSHA, decltype(&av_free)> sha(av_sha_alloc(), av_free);
    Require(sha && av_sha_init(sha.get(), 256) == 0);
    av_sha_update(sha.get(), data.data(), data.size());
    std::array<std::uint8_t, 32> bytes{};
    av_sha_final(sha.get(), bytes.data());
    std::string out;
    for (const auto b : bytes) out += std::format("{:02x}", b);
    return out;
}

bool IsHash(std::string_view value, size_t size) {
    return value.size() == size && value.find_first_not_of("0123456789abcdef") == value.npos;
}

void CheckName(std::string_view path);

void Manifest(std::string_view text, Package& package, Item& item) {
    auto peek = [&] {
        const auto at = text.find_first_not_of(" \r\n\t");
        Require(at != text.npos);
        text.remove_prefix(at);
        return text.front();
    };
    auto expect = [&](char c) { Require(peek() == c); text.remove_prefix(1); };
    auto quoted = [&] {
        expect('"');
        const auto end = text.find_first_of("\"\\");
        Require(end != text.npos && end <= 128 && text[end] == '"');
        std::string s(text.substr(0, end));
        Require(std::ranges::none_of(s, [](unsigned char c) { return c < 32; }));
        text.remove_prefix(end + 1);
        return s;
    };
    std::map<std::string, std::string> fields;
    expect('{');
    for (;;) {
        auto key = quoted();
        expect(':');
        if (key == "schema") {
            expect('1');
            Require(fields.emplace(key, "1").second);
        } else {
            Require(fields.emplace(key, quoted()).second);
        }
        if (peek() == '}') break;
        expect(',');
    }
    expect('}');
    Require(text.find_first_not_of(" \t\r\n") == text.npos && fields.contains("schema"));
    package.id = fields.at("id");
    Require(!package.id.empty() && package.id.size() <= 64 &&
            package.id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_.") == std::string::npos);
    item.label = fields.at("name");
    Require(!item.label.empty());
    package.name_pt = fields["name_pt"];
    if (!fields.contains("module")) {
        if (!fields["version"].empty()) item.label += " · " + fields["version"];
        // Keep data packages in a separate namespace, even with identical display IDs.
        package.id = "data-" + package.fingerprint;
        return;
    }
    Require(fields["module"] == "v1" && !package.id.starts_with("data-"));
    // Never let a mod address the host's settings or reserved device names.
    Require(package.id != "config" && package.id.front() != '.');
    CheckName(package.id);
    package.module = true;
    package.original = fields["original"];
    if (!package.original.empty()) {
        Require(package.original.starts_with("EXEC/"));
        CheckName(package.original);
    }
    for (const auto key : {"previous", "previous2"}) {
        if (!fields.contains(key)) continue;
        Require(IsHash(fields[key], 16));
        package.previous.push_back(fields[key]);
    }
    std::set<std::string> keys;
    Require(!fields.contains("option7"));
    for (unsigned i = 1; i <= 6; ++i) {
        const auto prefix = std::format("option{}", i);
        if (!fields.contains(prefix)) break;
        const auto& key = fields[prefix];
        Require(!key.empty() && key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == key.npos &&
                keys.insert(key).second && !fields[prefix + "_en"].empty());
        const auto& label = fields[prefix + "_en"];
        const auto& pt = fields[prefix + "_pt"];
        Require(label.find_first_of("[]") == label.npos && pt.find_first_of("[]") == pt.npos);
        package.options.push_back({key, label, pt.empty() ? label : pt});
    }
}

uint32_t Checksum(Bytes bytes) {
    static constexpr auto table = [] {
        std::array<uint32_t, 256> entries{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t v = i;
            for (int bit = 0; bit < 8; ++bit) v = v & 1 ? 0xedb88320u ^ (v >> 1) : v >> 1;
            entries[i] = v;
        }
        return entries;
    }();
    uint32_t crc = ~0u;
    for (uint8_t byte : bytes) crc = table[(crc ^ byte) & 255] ^ (crc >> 8);
    return ~crc;
}

template<class T> T Read(Bytes bytes, size_t at) {
    Require(at <= bytes.size() && bytes.size() - at >= sizeof(T));
    T value;
    std::memcpy(&value, bytes.data() + at, sizeof(T));
    return value;
}

void CheckName(std::string_view path) {
    Require(!path.empty() && path.size() <= 220 &&
            path.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_. /") == path.npos);
    while (!path.empty()) {
        auto slash = path.find('/');
        auto part = path.substr(0, slash);
        Require(!part.empty() && part.back() != '.' && part.back() != ' ');
        const auto stem = Lower(std::string(part.substr(0, part.find('.'))));
        Require(stem != "con" && stem != "prn" && stem != "aux" && stem != "nul" &&
                !(stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) &&
                  stem.back() >= '0' && stem.back() <= '9'));
        if (slash == path.npos) break;
        path.remove_prefix(slash + 1);
    }
}

struct Entry {
    std::string name;
    uint32_t size, crc;
    uint16_t method;
    Bytes compressed;

    std::vector<unsigned char> Decode() const {
        std::vector<unsigned char> data(size);
        if (method == 0) {
            Require(compressed.size() == size);
            std::ranges::copy(compressed, data.begin());
        } else {
            Require(stbi_zlib_decode_noheader_buffer(reinterpret_cast<char*>(data.data()), int(size),
                    reinterpret_cast<const char*>(compressed.data()), int(compressed.size())) == int(size));
        }
        Require(Checksum(data) == crc);
        return data;
    }
};

// ZIP32, stored or raw DEFLATE. Bounded memory, one asset decoded at a time.
// Data overlays and native modules are mutually exclusive. Module resources
// remain private to the package and never participate in guest path resolution.
std::vector<Entry> Directory(Bytes zip, Package& package, Item& item) {
    Require(zip.size() >= 22);
    size_t end = zip.size() - 22;
    while (Read<uint32_t>(zip, end) != 0x06054b50) {
        Require(end > 0 && zip.size() - end < 65557);
        --end;
    }
    const auto count = Read<uint16_t>(zip, end + 10);
    size_t at = Read<uint32_t>(zip, end + 16);
    const size_t start = at;
    Require(count && count <= 8192 && at + Read<uint32_t>(zip, end + 12) == end &&
            !Read<uint32_t>(zip, end + 4) && count == Read<uint16_t>(zip, end + 8));
    std::vector<Entry> files;
    size_t total = 0;
    bool manifest = false, hasLibrary = false, resources = false;
    for (unsigned i = 0; i < count; ++i) {
        Require(Read<uint32_t>(zip, at) == 0x02014b50);
        const auto flags = Read<uint16_t>(zip, at + 8), method = Read<uint16_t>(zip, at + 10);
        const auto crc = Read<uint32_t>(zip, at + 16), packed = Read<uint32_t>(zip, at + 20), size = Read<uint32_t>(zip, at + 24);
        const auto len = Read<uint16_t>(zip, at + 28);
        const size_t local = Read<uint32_t>(zip, at + 42);
        Require(!(flags & 1) && (method == 0 || method == 8) && (Read<uint32_t>(zip, at + 38) >> 28) != 10);
        Require(at + 46 + len <= end);
        std::string name(reinterpret_cast<const char*>(zip.data() + at + 46), len);
        CheckName(name);
        at += 46 + len + Read<uint16_t>(zip, at + 30) + Read<uint16_t>(zip, at + 32);
        if (name.ends_with('/')) continue;
        total += size;
        Require(size && size <= (256u << 20) && total <= (1u << 30));
        Require(Read<uint32_t>(zip, local) == 0x04034b50 && Read<uint16_t>(zip, local + 8) == method &&
                Read<uint16_t>(zip, local + 26) == len);
        const size_t data = local + 30 + len + Read<uint16_t>(zip, local + 28);
        Require(data + packed <= start && std::memcmp(zip.data() + local + 30, name.data(), len) == 0);
        Entry e{name, size, crc, method, zip.subspan(data, packed)};
        if (name == "mod.json") {
            Require(!manifest && size <= 16384);
            manifest = true;
            auto bytes = e.Decode();
            Manifest({reinterpret_cast<const char*>(bytes.data()), bytes.size()}, package, item);
            continue;
        }
        if (e.name == library) {
            Require(!hasLibrary);
            hasLibrary = true;
            files.push_back(std::move(e));
            continue;
        }
        if (e.name.starts_with("textures/") && e.name.ends_with(".png")) {
            resources = true;
            files.push_back(std::move(e));
            continue;
        }
        if (e.name.starts_with("files/")) e.name.erase(0, 6);
        const auto key = Lower(e.name);
        Require(e.name.starts_with("EXEC/") && (key.ends_with(".wad") || key.ends_with(".xvag") ||
                key.ends_with(".bsf") || key.ends_with(".gnf") || key.ends_with(".png")));
        Require(package.paths.insert(key).second);
        files.push_back(std::move(e));
    }
    Require(at == end && !files.empty() && hasLibrary == package.module);
    if (package.module) Require(package.paths.empty());
    else Require(!resources);
    return files;
}

bool ReplacesOriginal(const Package& data, const Package& reader) {
    return !reader.original.empty() && data.paths.contains(Lower(reader.original));
}

// Match the host backend's case-insensitive lookup on case-sensitive filesystems too.
bool LooseReplacement(std::string_view asset) {
    std::error_code ec;
    if (fs::exists(externalMods / asset, ec) || ec) return true;
#ifndef _WIN32
    auto current = externalMods;
    if (!fs::exists(current, ec)) return bool(ec);
    for (const auto& component : fs::path(asset)) {
        const auto key = Lower(component.string());
        fs::directory_iterator it(current, ec);
        while (!ec && it != fs::directory_iterator{} && Lower(it->path().filename().string()) != key)
            it.increment(ec);
        if (ec) return true;
        if (it == fs::directory_iterator{}) return false;
        current = it->path();
    }
    return true;
#else
    return false;
#endif
}

bool Conflict(const Package& candidate) {
    if (!candidate.original.empty() && LooseReplacement(candidate.original)) return true;
    for (size_t i = 0; i < packages.size(); ++i) {
        if (!items[i].valid || !items[i].selected) continue;
        const auto& other = packages[i];
        if (ReplacesOriginal(candidate, other) || ReplacesOriginal(other, candidate)) return true;
        for (const auto& path : candidate.paths) if (other.paths.contains(path)) return true;
    }
    return false;
}

// An interrupted extraction or settings write may leave its temporary path behind.
// Create each new one exclusively beside its target so the final rename stays local.
fs::path TemporaryPath(fs::path target) {
    target += std::format(".{}-{}.tmp", ThreadId(), std::chrono::steady_clock::now().time_since_epoch().count());
    return target;
}

// Cache is private to this exact ZIP. Only publish a directory after all entries pass CRC.
fs::path Prepare(const fs::path& cache, const std::string& fingerprint, const std::vector<Entry>& files) {
    fs::create_directories(cache);
    Require(Local(cache));
    const auto root = cache / fingerprint;
    const bool rebuild = fs::exists(root);
    if (rebuild) {
        Require(Local(root) && fs::is_directory(root));
        size_t count = 0;
        for (const auto& f : fs::recursive_directory_iterator(root)) {
            Require(Local(f.path()));
            if (!f.is_directory()) ++count;
        }
        if (count == files.size() && std::ranges::all_of(files, [&](const Entry& e) {
            const auto path = root / e.name;
            if (!fs::is_regular_file(path) || fs::file_size(path) != e.size) return false;
            // A CRC is not an identity check for a cached executable. Match the
            // bytes in the trusted archive, including its private resources.
            const auto data = ReadFile(path);
            return fingerprint.size() == 64 ? data == e.Decode() : Checksum(data) == e.crc;
        })) return root;
    }
    const auto stage = TemporaryPath(root);
    Require(fs::create_directory(stage));
    try {
        for (const auto& e : files) {
            const auto dest = stage / e.name;
            fs::create_directories(dest.parent_path());
            auto data = e.Decode();
            std::ofstream out(dest, std::ios::binary);
            out.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
            out.close();
            Require(bool(out));
            if (e.name == library)
                Require(Local(dest) && fs::file_size(dest) == data.size() && ReadFile(dest) == data);
        }
        if (rebuild) {
            // Keep unexpected user files intact, even if the new cache cannot be published.
            const auto stale = TemporaryPath(root);
            fs::rename(root, stale);
            try {
                fs::rename(stage, root);
            } catch (...) {
                fs::rename(stale, root);
                throw;
            }
            Log("Mods: rebuilt cache, previous contents preserved in " + stale.filename().string());
        } else {
            fs::rename(stage, root);
        }
    } catch (...) {
        std::error_code ec;
        fs::remove_all(stage, ec);
        throw;
    }
    return root;
}

// Modules may install callbacks with process lifetime. Do not unload them while
// the host's threads could still reference those callbacks during shutdown.
void Load(Package& package, const fs::path& root) {
    package.root = fs::absolute(root);
    const auto path = package.root / library;
#ifdef _WIN32
    package.handle = LoadLibraryExW(path.c_str(), nullptr,
                                    LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!package.handle) throw std::runtime_error(std::format("Cannot load module ({})", GetLastError()));
#else
    package.handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!package.handle) throw std::runtime_error(dlerror());
#endif
}

void Add(const fs::path& path, const fs::path& cache) {
    auto& p = packages.emplace_back();
    auto& item = items.emplace_back();
    try {
        const auto name = path.filename().u8string();
        item.label.assign(name.begin(), name.end());
        Require(Local(path) && fs::is_regular_file(path) && fs::file_size(path) <= (256u << 20));
        const auto zip = ReadFile(path);
        p.fingerprint = std::format("{:016x}", XXH3_64bits(zip.data(), zip.size()));
        p.id = "data-" + p.fingerprint;
        const auto entries = Directory(zip, p, item);
        if (p.module) p.fingerprint = Digest(zip);
        // A byte-identical copy has one preference and must not offer a second toggle.
        for (size_t i = 0; i + 1 < packages.size(); ++i)
            Require(packages[i].fingerprint != p.fingerprint);
        // Remember even a failed mount so the player can clear its preference.
        item.selected = preferences.contains(p.fingerprint);
        if (p.module && !trusted.contains(p.fingerprint))
            throw std::runtime_error("Native package has no matching entry in trusted-modules.txt");
        for (size_t i = 0; i + 1 < packages.size(); ++i)
            Require(!items[i].valid || packages[i].id != p.id);
        for (const auto& hash : p.previous) {
            if (preferences.erase(hash)) {
                preferences.insert(p.fingerprint);
                item.selected = true;
            }
        }
        if (item.selected) {
            if (Conflict(p)) throw std::runtime_error("Conflicting mod or loose file replacement");
            const auto root = Prepare(cache, p.fingerprint, entries);
            if (p.module) Load(p, root);
            else overlays.push_back(root);
            Log("Mods: loaded " + p.id);
            item.enabled = true;
        }
        item.valid = true;
    } catch (const std::exception& e) {
        Log("Mods: " + item.label + " · " + e.what());
    }
}
} // namespace

void Initialize(const fs::path& game) {
    packages.clear();
    items.clear();
    trusted.clear();
    overlays.clear();
    preferences.clear();
    try {
        externalMods = game;
        externalMods += "-mods";
        const auto folder = game / "mods";
        fs::create_directories(folder);
        Require(Local(folder));
        settings = PortDirectory() / PortDir::Settings / "mods.txt";
        // Trust is provisioned separately from downloaded archives. Never
        // derive it from mod.json, the archive name or the user's selection.
        // Releases can update their list without overwriting user approvals.
        for (const auto& dir : {PortDirectory(), settings.parent_path()}) {
            const auto trust = dir / "trusted-modules.txt";
            if (!fs::exists(trust) || !Local(trust) || !fs::is_regular_file(trust)) continue;
            std::ifstream in(trust, std::ios::binary);
            for (std::string hash; in >> hash;)
                if (IsHash(hash, 64)) trusted.insert(hash);
        }
        // Do not expose writable toggles after a failed or partial preferences read.
        if (fs::exists(settings)) {
            Require(Local(settings) && fs::is_regular_file(settings));
            std::ifstream in(settings, std::ios::binary);
            if (!in) throw std::runtime_error("Cannot open mods.txt");
            for (std::string hash; in >> hash;) {
                if (!IsHash(hash, 16) && !IsHash(hash, 64))
                    throw std::runtime_error("Malformed mods.txt");
                preferences.insert(hash);
            }
            if (in.bad() || !in.eof()) throw std::runtime_error("Cannot read mods.txt");
        }
        std::vector<fs::path> paths;
        for (const auto& file : fs::directory_iterator(folder)) {
            const auto ext = Lower(file.path().extension().string());
            if (ext == ".mod" || ext == ".zip") paths.push_back(file.path());
        }
        std::sort(paths.begin(), paths.end());
        for (const auto& path : paths) Add(path, PortDirectory() / "mod_cache");
    } catch (const std::exception& e) {
        Log(std::string("Mods: ") + e.what());
    }
}

std::string_view IdAt(size_t index) {
    if (index >= items.size() || !items[index].valid) return {};
    return packages[index].id;
}
std::string_view NamePt(size_t index) {
    return index < items.size() && items[index].valid ? std::string_view(packages[index].name_pt) : std::string_view{};
}
std::span<const Option> Options(size_t index) {
    if (index >= items.size() || !items[index].valid) return {};
    return packages[index].options;
}
bool Enabled(std::string_view id) {
    return std::ranges::any_of(packages, [&](const Package& p) { return p.handle && p.id == id; });
}
fs::path ModuleRoot(std::string_view id) {
    for (const auto& p : packages) if (p.handle && p.id == id) return p.root;
    return {};
}
void* SymbolAt(size_t index, std::string_view name) {
    if (index >= packages.size() || !packages[index].handle || name.empty()) return nullptr;
    const auto handle = packages[index].handle;
#ifdef _WIN32
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(handle), std::string(name).c_str()));
#else
    return dlsym(handle, std::string(name).c_str());
#endif
}
void* Symbol(std::string_view name) {
    for (size_t i = 0; i < packages.size(); ++i)
        if (auto* fn = SymbolAt(i, name)) return fn;
    return nullptr;
}
std::vector<void*> Symbols(std::string_view name) {
    std::vector<void*> out;
    for (size_t i = 0; i < packages.size(); ++i)
        if (auto* fn = SymbolAt(i, name)) out.push_back(fn);
    return out;
}
const std::vector<fs::path>& Overlays() { return overlays; }
const std::vector<Item>& Items() { return items; }

bool WriteSettings(const fs::path& path, std::string_view data) {
    const auto temp = TemporaryPath(path);
#ifdef _WIN32
    auto* out = _wfopen(temp.c_str(), L"wbx");
#else
    auto* out = std::fopen(temp.c_str(), "wbx");
#endif
    if (!out) return false;
    const bool written = data.empty() || std::fwrite(data.data(), 1, data.size(), out) == data.size();
    const bool closed = std::fclose(out) == 0;
    if (written && closed && ReplaceFile(temp, path)) return true;
    std::error_code ec;
    fs::remove(temp, ec);
    return false;
}

const char* Toggle(size_t index) {
    if (index >= items.size() || (!items[index].valid && !items[index].selected)) return "Invalid mod package.";
    auto& item = items[index];
    if (!item.selected && Conflict(packages[index])) return "Another enabled mod replaces the same file.";
    // A missing package must keep its preference across changes to unrelated mods.
    auto next = preferences;
    if (item.selected) next.erase(packages[index].fingerprint);
    else next.insert(packages[index].fingerprint);
    std::string data;
    for (const auto& hash : next) data += hash + '\n';
    if (!WriteSettings(settings, data)) return "Could not complete the action. Try again.";
    preferences.swap(next);
    item.selected = !item.selected;
    return nullptr;
}
} // namespace Gow3::Mods
