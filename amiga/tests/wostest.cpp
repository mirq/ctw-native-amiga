// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The first WarpOS program to run, on a PC (tools/wosrun) and on the machine: the toolchain, the converter, the C++
// runtime and warpos/wos_os.cpp, before any of the game can be blamed. Run it as  wostest a "b c"  from a drawer it
// may write to; "SetEnv CTW_WOSTEST yes" first for the variable check. It exits 0 when everything passed.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <time.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;
static int g_checks = 0, g_failed = 0;
static void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) { ++g_failed; printf("FAILED: %s\n", what); }
}
static double now() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

// before main: constructors in order, the clock and getenv already work (amiga_os.cpp reads the clock there)
static int g_order = 0;
struct Ctor {
    int at;
    double time;
    bool env;
    Ctor() : at(++g_order), time(now()), env(getenv("CTW_NOT_SET_ANYWHERE") == nullptr) {}
};
static Ctor g_first, g_second;
static std::map<std::string, int> g_map = {{"b", 2}, {"a", 1}};

struct Small { int a, b; };               // returned in memory (-maix-struct-return)
__attribute__((noinline)) static Small small(int x) { return {x, -x}; }
struct Base { virtual ~Base() {} virtual int f() const { return 1; } };
struct Derived : Base { int f() const override { return 2; } };
__attribute__((noinline)) static double mulAdd(double a, double b, double c) { return a * b + c; }

int main(int argc, char** argv) {
    printf("wostest: arguments");
    for (int i = 1; i < argc; ++i) printf(" [%s]", argv[i]);
    printf("\n");
    check(argc == 3 && !strcmp(argv[1], "a") && !strcmp(argv[2], "b c"), "arguments a \"b c\"");

    check(g_first.at + g_second.at == 3, "static constructors ran once each");
    check(g_first.env, "getenv in a static constructor");
    check(g_map.size() == 2 && g_map.begin()->second == 1, "a static std::map");
    const char* v = getenv("CTW_WOSTEST");
    check(v && !strcmp(v, "yes"), "getenv sees an AmigaDOS variable (SetEnv CTW_WOSTEST yes)");

    // the language and the library
    const Small s = small(7);
    check(s.a == 7 && s.b == -7, "a small struct returned");
    std::unique_ptr<Base> p(new Derived);
    check(p->f() == 2 && dynamic_cast<Derived*>(p.get()), "virtual call, dynamic_cast");
    std::unordered_map<std::string, int> um;   // rehashes: libstdc++ returns a pair<bool, size_t>
    for (int i = 0; i < 5000; ++i) um[std::to_string(i)] = i;
    check(um.size() == 5000 && um["4321"] == 4321, "unordered_map of 5000");
    std::vector<int> sorted(1000);
    for (int i = 0; i < 1000; ++i) sorted[(size_t)i] = (i * 7919) % 1000;
    std::sort(sorted.begin(), sorted.end());
    check(sorted[0] == 0 && sorted[999] == 999, "std::sort");
    std::function<int(int)> fn = [&](int x) { return x + s.a; };
    check(fn(1) == 8, "std::function");
    char b[64];
    snprintf(b, sizeof b, "%.3f %zu %s", 3.14159, sizeof(int), "x");   // (%lld reads 32 bits in this newlib: not used)
    check(!strcmp(b, "3.142 4 x"), "snprintf");
    check((char)-1 < 0, "char is signed");
    const uint8_t bytes[4] = {1, 2, 3, 4};
    uint32_t word;
    memcpy(&word, bytes, 4);
    check(word == 0x01020304u, "big-endian");
    // (1 + 2^-30)^2 - 1 rounds the product first: a fused multiply-add would keep the 2^-60
    const double e = 1.0 + 1.0 / 1073741824.0;
    check(mulAdd(e, e, -1.0) == 2.0 / 1073741824.0, "a*b+c rounds twice");
    check(std::sqrt(2.0f) == 1.41421356f && std::lround(2.5) == 3, "libm");

    // files, by the calls the game makes
    std::error_code ec;
    const std::string dir = "wostest.dir";
    fs::create_directories(dir + "/sub/deep", ec);
    check(fs::is_directory(dir + "/sub/deep", ec), "create_directories");
    std::vector<unsigned char> data(300000);
    for (size_t i = 0; i < data.size(); ++i) data[i] = (unsigned char)(i * 31 >> 3);
    FILE* f = fopen((dir + "/sub/data.bin").c_str(), "wb");
    check(f && fwrite(data.data(), 1, data.size(), f) == data.size(), "fwrite 300000");
    if (f) fclose(f);
    check(fs::is_regular_file(dir + "//sub/./data.bin", ec) && fs::file_size(dir + "/sub/data.bin", ec) == data.size(),
          "is_regular_file, file_size");
    check(!fs::exists(dir + "/none", ec), "exists says no");
    for (int round = 0; round < 2; ++round) {   // twice: the second into memory the PPC wrote in between
        std::vector<unsigned char> in(data.size());
        std::fill(in.begin(), in.end(), (unsigned char)0x55);
        f = fopen((dir + "/sub/data.bin").c_str(), "rb");
        bool ok = f != nullptr;
        if (f) {
            fseek(f, 0, SEEK_END);
            ok = ftell(f) == (long)data.size();
            fseek(f, 100000, SEEK_SET);
            ok = ok && fread(in.data() + 100000, 1, 200000, f) == 200000 && fread(b, 1, 1, f) == 0;
            fseek(f, 0, SEEK_SET);
            ok = ok && fread(in.data(), 1, 100000, f) == 100000;
            fclose(f);
        }
        check(ok && in == data, "fseek, ftell, fread");
    }
    f = fopen((dir + "/sub/data.bin").c_str(), "rb+");   // a save rewritten in place
    if (f) { fseek(f, 10, SEEK_SET); fputc('Z', f); fseek(f, 0, SEEK_SET); for (int i = 0; i < 10; ++i) fgetc(f); }
    check(f && fgetc(f) == 'Z', "fopen rb+");
    if (f) fclose(f);
    int seen = 0;
    for (auto& entry : fs::recursive_directory_iterator(dir, ec)) {
        const std::string name = entry.path().filename().string();
        if (name == "sub" || name == "deep" || name == "data.bin") ++seen;
    }
    check(seen == 3 && !ec, "recursive_directory_iterator");
    check(remove((dir + "/sub/data.bin").c_str()) == 0 && !fs::exists(dir + "/sub/data.bin", ec), "remove");
    fs::remove(dir + "/sub/deep", ec);
    fs::remove(dir + "/sub", ec);
    check(fs::remove(dir, ec) && !fs::exists(dir, ec), "fs::remove a drawer");
    f = fopen("PROGDIR:wostest.tmp", "w");
    check(f != nullptr, "fopen PROGDIR:");
    if (f) fclose(f);
    remove("PROGDIR:wostest.tmp");

    // memory: big blocks, as the texture and world loads take
    bool ok = true;
    for (int i = 0; i < 20; ++i) {
        std::vector<uint32_t> big(1 << 20, (uint32_t)i);
        ok = ok && big[0] == (uint32_t)i && big[(1 << 20) - 1] == (uint32_t)i;
    }
    check(ok, "4 MB blocks, 20 times");

    // the clock: past one calibration
    const double t0 = now();
    usleep(2500000);
    const double dt = now() - t0;
    printf("wostest: usleep(2.5 s) took %.4f s by the time base (compare with a watch)\n", dt);
    check(dt >= 2.5 && dt < 2.6 && g_first.time <= g_second.time && t0 > 0, "clock and usleep");

    printf("wostest: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 20 : 0;
}
