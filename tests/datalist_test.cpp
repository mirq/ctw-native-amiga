// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// Data_List (os/datafile.cpp) on a synthetic drawer: every file below the directory, as a path relative to it with
// '/' separators. GameFs indexes the loose game files with it, so an empty name hides a file from the game. Run here
// with a host path and in amiga/Makefile's `make test` under vamos with an AmigaOS volume path (vol:drawer), where
// canonicalising paths failed and every name came back empty.
//   datalisttest [DIR]   DIR: an existing empty directory to fill (default: a new one under the temp directory)
#include "os/datafile.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static bool writeFile(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fputs("x", f);
    return std::fclose(f) == 0;
}

int main(int argc, char** argv) {
    std::string dir;
    if (argc > 1) {
        dir = argv[1];
    } else {
        std::error_code ec;
        dir = (fs::temp_directory_path(ec) / "ctw_datalist_test").string();
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
    }
    std::error_code ec;
    fs::create_directories(fs::u8path(dir + "/Sub/Deeper"), ec);
    const char* files[] = {"rom.toc", "Sub/Font.bin", "Sub/Deeper/a.gxt"};
    for (const char* f : files)
        if (!writeFile(dir + "/" + f)) {
            std::fprintf(stderr, "FAILED: cannot create %s/%s\n", dir.c_str(), f);
            return 1;
        }
    std::vector<std::string> got = Data_List(dir);
    std::sort(got.begin(), got.end());
    const std::vector<std::string> want = {"Sub/Deeper/a.gxt", "Sub/Font.bin", "rom.toc"};
    if (got != want) {
        std::fprintf(stderr, "FAILED: Data_List(%s) gave %zu names:\n", dir.c_str(), got.size());
        for (const std::string& g : got) std::fprintf(stderr, "  '%s'\n", g.c_str());
        return 1;
    }
    std::printf("datalist: ok (%zu files)\n", got.size());
    return 0;
}
