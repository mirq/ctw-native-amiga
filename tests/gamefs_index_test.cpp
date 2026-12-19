// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// GameFs::open (os/gamefs.cpp) builds the loose-file index of a data directory once per run and shares it: ~50
// subsystems open their own GameFs, and walking the data drawer each time took minutes on the Amiga
// (features/datadir-index-once). A file added after the first open is therefore not seen by later opens of the same
// directory; another directory gets its own index.
//   gamefsindextest [DIR]   DIR: an existing empty directory to fill (default: a new one under the temp directory)
#include "os/gamefs.h"
#include <cstdio>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

static bool writeFile(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fputs("x", f);
    return std::fclose(f) == 0;
}

static int fails = 0;
static void check(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAILED: %s\n", what); ++fails; }
}

int main(int argc, char** argv) {
    std::string root;
    std::error_code ec;
    if (argc > 1) {
        root = argv[1];
    } else {
        root = (fs::temp_directory_path(ec) / "ctw_gamefs_index_test").string();
        fs::remove_all(root, ec);
        fs::create_directories(root, ec);
    }
    const std::string a = root + "/a", b = root + "/b";
    fs::create_directories(fs::u8path(a), ec);
    fs::create_directories(fs::u8path(b), ec);
    for (const std::string& d : {a, b})   // an empty WAD: a 1-byte TOC holds no entry
        if (!writeFile(d + "/rom.toc") || !writeFile(d + "/rom.wad")) {
            std::fprintf(stderr, "FAILED: cannot create files in %s\n", d.c_str());
            return 1;
        }
    if (!writeFile(a + "/First.gxt")) return 1;

    GameFs first;
    check(first.open(a), "open a");
    check(first.exists("first.gxt"), "a: a loose .gxt is found (case-insensitive)");

    if (!writeFile(a + "/Second.gxt") || !writeFile(b + "/Second.gxt")) return 1;
    GameFs again;
    check(again.open(a), "open a again");
    check(again.exists("first.gxt"), "a again: the shared index still has First.gxt");
    check(!again.exists("second.gxt"), "a again: the index was not rebuilt (Second.gxt came later)");

    GameFs other;
    check(other.open(b), "open b");
    check(other.exists("second.gxt"), "b: its own index, built at its first open");
    check(!other.exists("first.gxt"), "b: does not see a's files");

    std::printf(fails ? "gamefs_index: %d failed\n" : "gamefs_index: ok\n", fails);
    return fails ? 1 : 0;
}
