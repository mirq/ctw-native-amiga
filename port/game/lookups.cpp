// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Kryo.to
// See LICENSE in the repository root.
#include "lookups.h"
#include <cstring>
#include "os/datafile.h"
#include "os/le.h"
#include <type_traits>
#include <sstream>

namespace {
bool read(std::istream& file, void* target, size_t size) {
    return !!file.read(static_cast<char*>(target), static_cast<std::streamsize>(size));
}
bool magic(std::istream& file, const char* expected) {
    char header[8];
    return read(file, header, sizeof header) && std::memcmp(header, expected, sizeof header) == 0;
}
bool end(std::istream& file) { return file.peek() == std::istream::traits_type::eof(); }
// Everything below is read raw from little-endian files; put it in host order right after the read.
using Station = RadioTables::Station;
using Point = RestartTables::Point;
void fixStruct(ZoneSetup& z) {
    le::fix(z.night); le::fix(z.profile); le::fix(z.pedMakeup); le::fix(z.vehMakeup);
    le::fix(z.pedDensity); le::fix(z.carDensity); le::fix(z.sex); le::fix(z.flag);
}
void fixStruct(EventInfo& e) { le::fix(e.bank); le::fix(e.mode); le::fix(e.sfx); }
void fixStruct(GearSound& g) {
    le::fix(g.horn); le::fix(g.horn2); le::fix(g.drive); le::fix(g.idle); le::fix(g.start); le::fix(g.pad);
    le::fix(g.bank); le::fix(g.thr); le::fix(g.pitch); le::fix(g.vol);
}
void fixStruct(SoundTables::PropSfx& p) { le::fix(p.sample); }
void fixStruct(SoundTables::HornStep& h) { le::fix(h.frames); }
void fixStruct(PedCommentTables::Range& r) { le::fix(r.first); le::fix(r.count); }
void fixStruct(PedCommentTables::Timing& t) {
    le::fix(t.ownGap); le::fix(t.randomGap); le::fix(t.repeatGap); le::fix(t.reserved);
    le::fix(t.peerGap); le::fix(t.reserved2); le::fix(t.nextAllowed);
}
void fixStruct(WantedTables::Level& l) { le::fix(l.threshold); }
void fixStruct(WeaponInfo& w) {
    le::fix(w.aimClass); le::fix(w.maxAmmo); le::fix(w.clip); le::fix(w.pickupAmmo); le::fix(w.damage);
    le::fix(w.fireDelay); le::fix(w.reloadTime); le::fix(w.range); le::fix(w.spread); le::fix(w.textId);
    le::fix(w.slot); le::fix(w.effect); le::fix(w.scale); le::fix(w.rank);
}
void fixStruct(Point& p) { le::fix(p.pos); le::fix(p.heading); }
void fixStruct(std::array<int32_t, 12>& a) { le::fixn(a.data(), a.size()); }
template <class T> void fixAny(T& v) {
    if constexpr (std::is_array<T>::value) for (auto& e : v) fixAny(e);
    else if constexpr (std::is_class<T>::value) fixStruct(v);
    else le::fix(v);
}
// A scalar, or an array of scalars or of the structs above, read whole.
template <class T> bool rd(std::istream& file, T& target) {
    if (!read(file, &target, sizeof target)) return false;
    fixAny(target);
    return true;
}
std::istringstream openTable(const std::string& path) {
    std::vector<uint8_t> bytes;
    Data_ReadAll(path, bytes);   // a missing file gives an empty stream, which fails the magic check
    return std::istringstream(std::string(bytes.begin(), bytes.end()), std::ios::binary);
}
}

// The supported host is little-endian x64. Assert the disk record layout used by setup.
static_assert(sizeof(ZoneSetup) == 40 && sizeof(EventInfo) == 16 && sizeof(GearSound) == 48 && sizeof(SoundTables::PropSfx) == 4);
static_assert(sizeof(DumpsterTables::stuffPalette) + sizeof(DumpsterTables::trashSprite) + sizeof(DumpsterTables::pickupX) +
              sizeof(DumpsterTables::itemX) + sizeof(DumpsterTables::itemY) == 492);

bool PopulationTables::load(const std::string& path) {
    zones.clear();
    profiles.clear();
    std::istringstream file = openTable(path);
    uint32_t zoneCount, profileCount;
    if (!magic(file, "CTWZONE1") || !rd(file, zoneCount) || !rd(file, profileCount) ||
            !zoneCount || zoneCount > 4096 || !profileCount || profileCount > 256) return false;
    PopulationTables next;
    next.zones.resize(zoneCount);
    next.profiles.resize(profileCount);
    if (!read(file, next.zones.data(), next.zones.size() * sizeof(ZoneSetup)) ||
            !read(file, next.profiles.data(), next.profiles.size() * sizeof(next.profiles[0])) || !end(file)) return false;
    for (ZoneSetup& zone : next.zones) fixStruct(zone);
    for (auto& profile : next.profiles) fixStruct(profile);
    for (const ZoneSetup& zone : next.zones)
        if (!zone.name[0] || zone.night < 0 || zone.night > 1 || zone.profile < 0 ||
                zone.profile >= static_cast<int32_t>(profileCount) || zone.pedMakeup < 0 || zone.vehMakeup < 0 ||
                zone.vehMakeup >= 8 || zone.pedDensity < 0 || zone.pedDensity > 255 ||
                zone.carDensity < 0 || zone.carDensity > 255) return false;
    for (const auto& profile : next.profiles)
        for (int32_t weight : profile)
            if (weight < 0 || weight > 255) return false;
    zones.swap(next.zones);
    profiles.swap(next.profiles);
    return true;
}

bool PedCommentTables::load(const std::string& path) {
    *this={};PedCommentTables next;auto file=openTable(path);char header[8];
    if(!read(file,header,8) || std::memcmp(header,"CTWPEDV1",8) ||
       !rd(file,next.samples) || !rd(file,next.timing) ||
       !rd(file,next.recentSmall) || !rd(file,next.recentLarge) || !end(file))return false;
    for(const auto& gender:next.samples)for(const auto& range:gender)
        if(range.first<0 || range.count<0 || range.first>65535 || range.count>65536-range.first)return false;
    next.loaded=true;*this=next;return true;
}

bool SoundTables::load(const std::string& path) {
    *this = SoundTables{};
    std::istringstream file = openTable(path);
    SoundTables next;
    char header[8];
    if (!read(file, header, sizeof header)) return false;
    const bool v4 = std::memcmp(header, "CTWSND4", 8) == 0;
    const bool v3 = v4 || std::memcmp(header, "CTWSND3", 8) == 0;
    if ((!v3 && std::memcmp(header, "CTWSND2", 8) != 0) || !rd(file, next.events) ||
            !rd(file, next.gears) || !rd(file, next.collisionLow) ||
            !rd(file, next.collisionMed) || !rd(file, next.collisionHigh) ||
            !rd(file, next.revAfterShift) ||
            !rd(file, next.propSfx)) return false;
    if (v3 && (!rd(file, next.hornPatterns) || !rd(file, next.hornFade)))
        return false;
    if (v4 && !rd(file, next.grunts)) return false;
    if (!end(file)) return false;
    next.horns = v3;
    next.hasGrunts = v4;
    for (const auto& prop : next.propSfx)
        if (prop.volume > 127) return false;
    for (const EventInfo& event : next.events)
        if (event.bank < 0 || event.bank > 3 || (event.mode != 1 && event.mode != 2) ||
                event.pan < -1 || event.pan > 127) return false;
    for (const GearSound& gear : next.gears)
        if (gear.bank < 0 || gear.bank > 24 || gear.gears > 6 || gear.volume > 127) return false;
    for (const int32_t* group : {next.collisionLow, next.collisionMed, next.collisionHigh})
        for (int i = 0; i < 3; ++i)
            if (group[i] < 0 || group[i] >= 156) return false;
    *this = next;
    return true;
}

bool GameplayTables::load(const std::string& path) {
    *this = GameplayTables{};
    std::istringstream file = openTable(path);
    GameplayTables next;
    if (!magic(file, "CTWGAME1") || !rd(file, next.gearRatio) ||
            !rd(file, next.topRatio) || !rd(file, next.laneRow) ||
            !rd(file, next.laneCol) || !rd(file, next.laneFlag5) ||
            !rd(file, next.lanePlain) || !rd(file, next.doorMax) ||
            !rd(file, next.spawnOffset) || !end(file)) return false;
    for (int64_t ratio : next.gearRatio)
        if (ratio < -(8LL << 32) || ratio > (8LL << 32)) return false;
    for (int32_t ratio : next.topRatio) if (ratio <= 0 || ratio > (8 << 12)) return false;
    for (uint16_t limit : next.doorMax) if (limit > 4096) return false;
    *this = next;
    return true;
}

namespace { GameplayTables g_gameplayTables; }
const GameplayTables& TheGameplayTables() { return g_gameplayTables; }
bool LoadGameplayTables(const std::string& dataDir) { return g_gameplayTables.load(dataDir + "/gameplay_tables.bin"); }

bool VehicleTables::load(const std::string& path) {
    *this = VehicleTables{};
    std::istringstream file = openTable(path);
    VehicleTables next;
    if (!magic(file, "CTWVEH01") || !rd(file, next.shrapnelVehicle) ||
            !rd(file, next.shrapnelColour) || !end(file)) return false;
    next.loaded = true;
    *this = next;
    return true;
}

bool ChainsawTables::load(const std::string& path) {
    *this = ChainsawTables{};
    std::istringstream file = openTable(path);
    ChainsawTables next;
    if (!magic(file, "CTWSAW01") || !rd(file, next.gibSamples) || !end(file)) return false;
    next.loaded = true;
    *this = next;
    return true;
}

namespace { ChainsawTables g_chainsawTables; }
const ChainsawTables& TheChainsawTables() { return g_chainsawTables; }
bool LoadChainsawTables(const std::string& dataDir) { return g_chainsawTables.load(dataDir + "/chainsaw_tables.bin"); }

bool DumpsterTables::load(const std::string& path) {
    *this = DumpsterTables{};
    std::istringstream file = openTable(path);
    DumpsterTables next;
    if (!magic(file, "CTWDUMP1") || !rd(file, next.stuffPalette) ||
            !rd(file, next.trashSprite) || !rd(file, next.pickupX) ||
            !rd(file, next.itemX) || !rd(file, next.itemY) ||
            !rd(file, next.pickupSprite) ||
            !rd(file, next.pickupPalette) ||
            !rd(file, next.outlineSprite) ||
            !rd(file, next.stuffType) ||
            !rd(file, next.stuffOutline) || !end(file)) return false;
    next.loaded = true;
    *this = next;
    return true;
}

namespace { DumpsterTables g_dumpsterTables; }
const DumpsterTables& TheDumpsterTables() { return g_dumpsterTables; }
bool LoadDumpsterTables(const std::string& dataDir) { return g_dumpsterTables.load(dataDir + "/dumpster_tables.bin"); }

namespace { VehicleTables g_vehicleTables; }
const VehicleTables& TheVehicleTables() { return g_vehicleTables; }
bool LoadVehicleTables(const std::string& dataDir) { return g_vehicleTables.load(dataDir + "/vehicle_tables.bin"); }

bool RadioTables::load(const std::string& path) {
    *this = RadioTables{};
    auto file = openTable(path);
    RadioTables next;
    uint32_t stationCount = 0, streamCount = 0;
    if (!magic(file, "CTWRAD3") || !rd(file, stationCount) || !rd(file, streamCount) ||
        !stationCount || stationCount > 16 || !streamCount || streamCount > 64 ||
        !read(file, next.volumeSprites, 10)) return false;
    next.stations.resize(stationCount);
    if (!read(file, next.stations.data(), stationCount * sizeof(Station))) return false;
    for (Station& station : next.stations) le::fix(station.icon), le::fix(station.stream), le::fix(station.label), le::fix(station.name);
    for (const auto& station : next.stations)
        if (station.icon < 0 || station.icon >= 32 || station.stream < 0 || station.stream >= (int)streamCount ||
            station.label < 0 || station.label > 4095 || station.name < 0 || station.name > 4095) return false;
    for (uint8_t sprite : next.volumeSprites) if (sprite >= 32) return false;
    for (uint32_t i = 0; i < streamCount; ++i) {
        char name[40];
        if (!read(file, name, sizeof name) || !std::memchr(name, 0, sizeof name)) return false;
        std::string value(name);
        if (value.find_first_of("/\\:") != std::string::npos || value == "..") return false;
        next.streams.push_back(value);
    }
    if (!rd(file, next.fadeUp) || !rd(file, next.fadeOut) || !end(file))
        return false;
    *this = std::move(next);
    return true;
}

bool WantedTables::load(const std::string& path) {
    auto file = openTable(path);
    WantedTables next;
    if (!magic(file, "CTWWANT1") || !rd(file, next.levels) ||
        !rd(file, next.crimes) || !rd(file, next.copCarCrimes))
        return false;
    for (int32_t* table : {next.takeDownsPerCopCar, next.ratingToSubtractOnReachingMaxLevel, next.takeDownHealth,
                           next.copMaxCarsInCar, next.copMaxCarsOnFoot, next.copMultiplierInCar,
                           next.copMultiplierOnFoot, next.ramBlockPercent, next.flipPercent, next.targetSpeedMult,
                           next.probationaryHidePercent, next.arrivalOffsetMultiplier})
        if (!(read(file, table, 7 * sizeof(int32_t)) && (le::fixn(table, 7), true))) return false;
    if (!rd(file, next.failedProbationFramesPerMinusTakedown) || !end(file)) return false;
    for (int l = 1; l < 8; ++l) if (next.levels[l].threshold <= next.levels[l - 1].threshold) return false;
    for (int32_t c : next.copCarCrimes) if (c < 0 || c >= 26) return false;
    for (int32_t t : next.takeDownsPerCopCar) if (t < 0 || t > 50) return false;
    *this = next;
    return true;
}

bool ShardTables::load(const std::string& path) {
    auto file = openTable(path);
    ShardTables next;
    if (!magic(file, "CTWSHRD1")) return false;
    for (std::vector<Shard>& set : next.sets) {
        uint32_t count = 0;
        if (!rd(file, count) || count == 0 || count > 64) return false;
        set.resize(count);
        for (Shard& s : set) {
            uint32_t vertices = 0;
            if (!rd(file, vertices) || vertices == 0 || vertices > 16 ||
                !read(file, s.start, vertices * 8) || !read(file, s.end, vertices * 8))
                return false;
            for (uint32_t v = 0; v < vertices; ++v) { le::fix(s.start[v]); le::fix(s.end[v]); }
            s.count = (int)vertices;
        }
    }
    if (!end(file)) return false;
    next.loaded = true;
    *this = next;
    return true;
}

bool WeatherTables::load(const std::string& path) {
    auto file = openTable(path);
    WeatherTables next;
    if (!magic(file, "CTWWTHR1") || !rd(file, next.chance) ||
        !rd(file, next.thunder) || !end(file)) return false;
    for (const auto& row : next.chance) {
        int total = 0;
        for (uint8_t c : row) total += c;
        if (total > 100) return false;
    }
    for (uint32_t s : next.thunder) if (s > 0xFFFF) return false;
    *this = next;
    return true;
}

bool WeaponTables::load(const std::string& path) {
    auto file = openTable(path);
    WeaponTables next;
    if (!magic(file, "CTWWPN01") || !rd(file, next.info) ||
        !rd(file, next.defaultAmmo) || !rd(file, next.traceLife) ||
        !end(file)) return false;
    for (int32_t life : next.traceLife) if (life < 1 || life > 127) return false;
    for (const WeaponInfo& w : next.info)
        if (w.slot < 0 || w.slot > 10 || w.clip < 0 || w.clip > 255 || w.fireDelay < 0 || w.reloadTime < 0) return false;
    *this = next;
    return true;
}

bool RestartTables::load(const std::string& path) {
    hospitals.clear();
    police.clear();
    auto file = openTable(path);
    uint32_t count = 0, policeCount = 0;
    char header[8];
    RestartTables next;
    if (!read(file, header, 8) || (std::memcmp(header, "CTWRESP1", 8) && std::memcmp(header, "CTWRESP2", 8)) ||
        !rd(file, count) || !count || count > 64) return false;
    if (!std::memcmp(header, "CTWRESP2", 8) && (!rd(file, policeCount) || !policeCount || policeCount > 64)) return false;
    next.hospitals.resize(count);
    next.police.resize(policeCount);
    if (!read(file, next.hospitals.data(), count * sizeof(Point)) ||
        (policeCount && !read(file, next.police.data(), policeCount * sizeof(Point))) || !end(file)) return false;
    for (Point& p : next.hospitals) fixStruct(p);
    for (Point& p : next.police) fixStruct(p);
    auto valid = [](const Point& p) {
        for (int32_t coordinate : p.pos) if (coordinate < -10000 * 4096 || coordinate > 10000 * 4096) return false;
        if (p.heading < -360 || p.heading > 360) return false;
        return true;
    };
    for (const auto& p : next.hospitals) if (!valid(p)) return false;
    for (const auto& p : next.police) if (!valid(p)) return false;
    hospitals.swap(next.hospitals);
    police.swap(next.police);
    return true;
}
