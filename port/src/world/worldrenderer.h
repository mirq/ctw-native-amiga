// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Kryo.to
// See LICENSE in the repository root.
// The city renderer shared by the showcase viewer and the game: streams world blocks around a focus point and draws
// them the way the game does - render lists and materials (cBucketManager::Render), time-of-day lighting
// (cRenderer + cTimeCycle), animated models, water (cWaterRenderBlock) and world lights (cLightManager::Render).
#pragma once
#include "buildingswaps.h"
#include "world/timecycle.h"
#include "world/worldmap.h"
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <string>

struct WorldCamera {
    float eye[3];
    float right[3], up[3], fwd[3];   // orthonormal view basis (fwd = viewing direction), world is z-up
    float fovY = 50.f, zNear = 1.f, zFar = 3000.f;
    // Builds the basis from yaw (degrees, 0 = looking along +y) and pitch (degrees, negative = looking down).
    void setYawPitch(float yawDeg, float pitchDeg);
    // Builds the basis looking from eye at target (up hint = +z).
    void lookAt(const float target[3]);
};

// Water tiles wholly outside the view are not sent (features/gpu-vertex-work): the same picture, a fraction of the
// per-vertex work. Off unless the host turns it on (the Amiga host does); the PC sends every tile as the game did.
void WorldRenderer_SetWaterCulling(bool on);
// The test: the 20 x 20 tile around (cx, cy) at z wholly outside one clip plane of mvp (column-major).
bool WorldRenderer_TileOutside(const float* mvp, float cx, float cy, float z);
// The world's draws: a draw whose box lies wholly outside one clip plane is skipped before its GL calls (the
// Amiga turns it on: the bridge would drop 14 of 15 after their state calls, features/render-perf). Off: unchanged.
void WorldRenderer_SetDrawCulling(bool on);
// True when the box [lo, hi] lies wholly outside one clip plane of mvp (column-major).
bool WorldRenderer_BoxOutside(const float* mvp, const float lo[3], const float hi[3]);
// The 6 clip planes of mvp, each scaled to a unit normal: {a, b, c, d}, inside where a x + b y + c z + d >= 0.
void WorldRenderer_ClipPlanes(const float* mvp, float planes[6][4]);
// True when the sphere (c, r) lies wholly outside one of the planes.
bool WorldRenderer_SphereOutside(const float planes[6][4], const float c[3], float r);

class WorldRenderer {
public:
    bool init(const std::string& dataDir);
    bool ok() const { return ok_; }

    // Streaming: blocks within `radius` of the block containing (x, y) are loaded, up to `budget` per call.
    bool stream(float x, float y, int budget);
    void loadAllNow(float x, float y) { while (ok_ && !stream(x, y, 64)) {} }
    void setRadius(int r) { radius_ = r; }
    int radius() const { return radius_; }

    void tick();                              // one 30 fps game frame: water UVs and model animations
    TimeCycle& timeCycle() { return tc_; }
    BuildingSwaps& swaps() { return swaps_; }   // gBuildingSwapManager

    void render(const WorldCamera& cam, int width, int height);

    // Debug / viewer options
    bool textured = true, wireframe = false;
    std::vector<WorldLight> propLights;   // lights of street furniture near the camera (drawn like world lights)
    std::function<void()> drawBeforeLights;   // more of the world (props), drawn after the blocks, before the lights
    struct Stats { size_t blocks, draws; int objects; };
    Stats stats() const;

    // PC additions (off by default): soft light on the ground, drawn additively with the light sprite (fx 13).
    // A glow is centred on pos, spans +-along on the horizontal unit axis ax and +-across perpendicular to it.
    struct GroundGlow { float pos[3], ax[2], along, across; uint32_t argb; };
    void drawGlows(const std::vector<GroundGlow>& glows);
    float lightPools = 0.f;   // 0..2: at night, street lights light the ground under them
    // The ground under (x, y) below z; false when unknown (lights there get no pool).
    std::function<bool(float x, float y, float z, float& ground)> groundBelow;
    bool lightsOn() const;    // cLight::Process: street lights are on (20:00 .. 07:00)
    // PC addition (off by default): the view is not the game's overhead camera (a mod's third-person or free
    // camera). cLightManager::Render sizes a light's glow and streak by how far the light is from the camera
    // across the ground. The overhead camera keeps that small; a low camera with a long view makes each distant
    // lamp a glow tens of units across, and the horizon a white band. With this set the growth stops at the reach
    // of the overhead view, a far lamp keeps a visible point and dims with distance.
    bool freeView = false;

private:
    BuildingSwaps swaps_;
    struct LoadedBlock { int c = 0, r = 0; unsigned vbo = 0; WorldBlockMesh mesh;
                         float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};   // all its vertices' box (the draw culling)
                         // its draws by render list (0..11), each list in draw order: render() visits each once
                         std::vector<uint32_t> byList; uint32_t listStart[13] = {}; };
    std::vector<uint8_t> blockOutside_;   // the draw culling, per block in blocks_ order this frame (kept: no allocation)
    struct WaterBlock { int16_t uvSize, counter; bool scrolls; int16_t uv[24]; };
    struct SpriteRect { uint16_t x, y, w, h; };

    static int keyOf(int c, int r) { return r * WorldMap::kCols + c; }
    void build(LoadedBlock& b);
    void upload(LoadedBlock& b);
    void unload(int key);
    static void processUVs(WaterBlock& w);
    void renderWater(const WaterBlock& w, bool sea, uint32_t colour);
    void loadFxSprites();
    void fxSprite(int sprite, uint32_t argb, const float pos[3], float sx, float sy, const float right[3], const float up[3]);
    bool fxSpriteLastUV(int sprite, float uv[2]) const;
    void renderLights(const WorldCamera& cam);
    void renderLightPools(const WorldCamera& cam);
    std::map<uint64_t, float> poolGround_;   // ground under each light, by position (NAN = unknown)
    unsigned glowTexture_ = 0;
    void debugPick(int x, int y, int height);

    WorldMap map_;
    TimeCycle tc_;
    bool ok_ = false;
    int radius_ = 2;
    std::map<int, std::unique_ptr<LoadedBlock>> blocks_;
    std::map<WorldObjectKey, int> owner_;
    WaterBlock sea_{0x800, 0, true, {}}, lake_{0x1000, 0, false, {}};
    std::vector<SpriteRect> fxSprites_;
    int fxTexture_ = -1;
};
