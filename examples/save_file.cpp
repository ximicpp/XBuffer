// Saved files: a player kept in a file (docs/USER_GUIDE.md section 4, "Saved
// files").
//
// A disk, a copy or a full volume can damage a file, and the program that
// reads it is often a newer build than the one that wrote it. So a save is
// read like input from outside, not like a message from our own server:
//   1. The program keeps a checksum of the saved bytes beside them and compares
//      it first. The library has none: its checks see the structure of an
//      image, not whether a number in it is still the one that was saved.
//   2. XBuffer<T>::try_load() then runs the full check, also in release
//      builds, so no file can make the program read or write out of bounds.
// Writing goes to a second file that replaces the save only when it is
// complete and on the disk: a crash in between leaves the old save.
//
// The checksum finds damage. It does not stop a player who edits the file on
// purpose and writes a new checksum: a save that must resist that belongs on a
// server, or needs a signature with a key the player does not have.
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#  define _CRT_SECURE_NO_WARNINGS  // (std::fopen is meant)
#endif
#include "../xbuffer.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

#if defined(_WIN32)
#  include <io.h>
#else
#  include <unistd.h>
#endif

using namespace xbuffer;

struct Item {
    std::uint32_t id{};
    XString note;
    XVector<std::int32_t> stats;
};
XBUFFER_RECORD(Item, id, note, stats)

struct SavedPlayer {
    std::uint64_t uid{};
    std::int64_t gold{};
    XString name;
    XVector<Item> bag;
    XMap<std::uint32_t, std::int32_t> quests;
};
XBUFFER_RECORD(SavedPlayer, uid, gold, name, bag, quests)
XBUFFER_REGISTER_SCHEMA_NAME(SavedPlayer, "example.save_file.SavedPlayer")

namespace {

constexpr std::size_t kPlayerLimit = std::size_t(1) << 20;

// CRC-32 (the one of zip and PNG). Any checksum of the whole file does: a
// program that has a faster one (CRC-32C in hardware, xxHash) uses that.
std::uint32_t crc32(std::string_view bytes) {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit) c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const char c : bytes) crc = table[(crc ^ static_cast<unsigned char>(c)) & 255u] ^ (crc >> 8);
    return ~crc;
}

// ---- the file: the checksum, 4 bytes, then the saved bytes ------------------

constexpr std::size_t kChecksumBytes = 4;

void put_checksum(std::string& file) {
    const std::uint32_t crc = crc32(std::string_view(file).substr(kChecksumBytes));
    for (std::size_t i = 0; i < kChecksumBytes; ++i) file[i] = static_cast<char>((crc >> (8 * i)) & 255u);
}
bool checksum_matches(std::string_view file) {
    if (file.size() < kChecksumBytes) return false;
    const std::uint32_t crc = crc32(file.substr(kChecksumBytes));
    for (std::size_t i = 0; i < kChecksumBytes; ++i)
        if (static_cast<unsigned char>(file[i]) != ((crc >> (8 * i)) & 255u)) return false;
    return true;
}

// The bytes are on the disk when this returns true.
bool flush_to_disk(std::FILE* out) {
    if (std::fflush(out) != 0) return false;
#if defined(_WIN32)
    return ::_commit(::_fileno(out)) == 0;
#else
    return ::fsync(::fileno(out)) == 0;
#endif
}

bool write_whole_file(const std::filesystem::path& path, std::string_view bytes) {
    std::FILE* const out = std::fopen(path.string().c_str(), "wb");
    if (!out) return false;
    const bool written = std::fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size() && flush_to_disk(out);
    return std::fclose(out) == 0 && written;
}

bool read_whole_file(const std::filesystem::path& path, std::string& bytes) {
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error || size > kPlayerLimit + kChecksumBytes) return false;
    std::FILE* const in = std::fopen(path.string().c_str(), "rb");
    if (!in) return false;
    bytes.resize(static_cast<std::size_t>(size));
    const bool read = std::fread(bytes.data(), 1, bytes.size(), in) == bytes.size();
    std::fclose(in);
    return read;
}

// ---- save and load --------------------------------------------------------

bool save_player(const std::filesystem::path& path, XBuffer<SavedPlayer>& player) {
    std::string image;
    if (const XStatus saved = player.try_save_verified_into(image); !saved) {
        std::printf("save: %s\n", to_string(saved.code()));
        return false;
    }
    std::string file(kChecksumBytes, '\0');
    file += image;
    put_checksum(file);

    std::filesystem::path next = path;
    next += ".new";
    if (!write_whole_file(next, file)) return false;
    // Replaces the old save in one step.
    std::error_code error;
    std::filesystem::rename(next, path, error);
    return !error;
}

XResult<XBuffer<SavedPlayer>> parse_player(std::string_view file) {
    if (!checksum_matches(file)) return XError(XErrc::digest_mismatch, "the save is damaged: wrong checksum");
    return XBuffer<SavedPlayer>::try_load(file.substr(kChecksumBytes), maximum_capacity(kPlayerLimit));
}

// ---- what the two checks find -----------------------------------------------

struct Damage {
    int files = 0;
    int full_check_alone = 0;  // damaged files the full check accepts
    int with_checksum = 0;     // and those that pass both
    void test(const std::string& damaged) {
        ++files;
        const std::string_view image = std::string_view(damaged).substr((std::min)(kChecksumBytes, damaged.size()));
        full_check_alone += XBuffer<SavedPlayer>::try_load(image, maximum_capacity(kPlayerLimit)).has_value();
        with_checksum += parse_player(damaged).has_value();
    }
};

Damage damage_test(const std::string& file) {
    Damage damage;
    std::string bad = file;
    // One bit changed, all over the file.
    for (std::size_t bit = 0; bit < file.size() * 8; bit += 37) {
        const char flip = static_cast<char>(1 << (bit % 8));
        bad[bit / 8] = static_cast<char>(bad[bit / 8] ^ flip);
        damage.test(bad);
        bad[bit / 8] = file[bit / 8];
    }
    // The end of the file missing, or zero as after a crash of the system.
    for (std::size_t kept = 0; kept < file.size(); kept += 61) {
        damage.test(file.substr(0, kept));
        std::string zeroed = file;
        zeroed.replace(kept, std::string::npos, file.size() - kept, '\0');
        if (zeroed != file) damage.test(zeroed);
    }
    return damage;
}

int fail(const char* what) {
    std::printf("FAILED: %s\n", what);
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    std::error_code error;
    std::filesystem::path path = std::filesystem::temp_directory_path(error);
    if (error) path = ".";
    // (A name of its own for each program that runs this test at the same time.)
    path /= "xbuffer_" + std::filesystem::path(argc > 0 ? argv[0] : "save_file").stem().string() + ".save";

    auto player = XBuffer<SavedPlayer>::create(4096, maximum_capacity(kPlayerLimit));
    const bool made = player.edit([](SavedPlayer& p) {
        p.uid = 1001;
        p.gold = 500;
        p.name = "a player with a long name";
        for (std::uint32_t i = 0; i < 100; ++i) {
            Item& item = p.bag.emplace_back();
            item.id = i;
            item.note = "found in the northern woods";
            for (std::int32_t k = 0; k < 6; ++k) item.stats.push_back(k);
            p.quests[i] = 1;
        }
    });
    if (!made) return fail(player.error_message());

    // Save, load, change, save again: the second save replaces the first.
    if (!save_player(path, player)) return fail("the first save");
    std::string file;
    if (!read_whole_file(path, file)) return fail("reading the save");
    auto loaded = parse_player(file);
    if (!loaded) return fail(loaded.error().message.c_str());
    loaded->root().gold() += 250;
    if (!save_player(path, *loaded) || !read_whole_file(path, file)) return fail("the second save");
    loaded = parse_player(file);
    if (!loaded || loaded->root().gold() != 750 || loaded->root().bag().size() != 100) return fail("the second load");
    std::printf("saved and loaded a player: %zu bytes\n", file.size());

    const Damage damage = damage_test(file);
    std::printf("%d damaged saves: the full check alone accepts %d, checksum and full check %d\n", damage.files,
                damage.full_check_alone, damage.with_checksum);
    std::filesystem::remove(path, error);
    if (damage.with_checksum != 0) return fail("a damaged save was loaded");
    if (damage.full_check_alone == 0) return fail("the full check does not see field values");
    std::printf("OK\n");
    return 0;
}
