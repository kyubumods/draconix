// The dragon's den: a small hollow hood of rock on the ground with an
// opening in its side, its floor a funnel down into a hole; the hole, leaning 30 degrees, down to a small chamber; a cave winding
// down from the chamber to the room; the room, mostly an ellipsoid with its walls pushed in and out by noise and its floor dipping
// to the middle, a few thick round pillars at half its radius, a dark floor with heaps of gold; and the places of the den's lights,
// which have no model (main.cpp lights them on the client). Everything is a pure function of the den's anchor, so the server and
// every client build the same den and nothing is sent. No game access here: main.cpp turns a plan into the structure's fills, and
// where each zone is made runs shape_zone on it through the worldgen calls (the hood and the hole's top, then the recolours).
// draconix_tests checks it.
//
// The anchor's z is the game's terrain height (cube::World::terrainHeight), which is not the ground the zone gets: the game lays
// its vegetation hills, rocks and rivers on top (1 to 64 blocks higher on 45% of columns, up to 7
// lower on 5%). Every zone can work out the terrain height, so all the den under kNeck is placed from it and crosses zone borders
// freely. The hood and the hole's top over kNeck sit on the zone's real ground, which only the zone being made can tell: so they
// lie in the anchor's zone (hood_turn), and nothing outside the hood's footprint is changed (no blending).
//
// Local frame: u to the right of the hood's opening, v out through it, z up, in blocks from the anchor. The world frame is the
// local one turned by `rot` quarter turns counter-clockwise about z, as structgen turns pieces: (u, v) goes to (-v, u) per turn.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(__SSE2_MATH__)
#include <emmintrin.h>
#endif

namespace dragon::den {

// ---- tunables.
//
// The hole: 12 wide across its lean, 60 deep from the terrain height to the chamber's floor, leaning 30 degrees from vertical
// away from the hood's opening (its foot lies behind its top, at -v), so the wall on its +v side slopes back and a player can
// climb it out of the chamber. Its walls are rough, never stepped.
constexpr float kHoleRadius = 6.0f;
constexpr float kHoleLean = 0.57735027f;   // tan 30 degrees: blocks along -v per block down
constexpr float kHoleStretch = 1.1547005f; // 1 / cos 30 degrees: a level cut through the leaning hole is this much longer along v
constexpr float kHoleRough = 0.16f;        // its wall moves in or out by up to this share of its radius (about a block)
constexpr int kHoleDepth = 60;             // the chamber's floor lies this many blocks under the anchor
constexpr float kHoleV = -12.0f;           // the hole's middle at z 0 lies here along v: the anchor block is under the hood's floor
// The plan cuts the hole up to kNeck - 1. From kNeck up shape_zone cuts it in the anchor's zone, up to the real ground (which lies
// at most 7 under the terrain height and at most kNeckMost over it), and lays the hood there.
constexpr int kNeck = -11;
constexpr int kNeckMost = 64;
// The small chamber at the hole's foot: about 40 across and 18 high, its centre kChamberBack behind the foot. Its +v side is the
// hole's +v wall carried down to its floor, so the wall a player climbs out on runs unbroken from the floor to the hood.
constexpr float kChamberRMin = 18.0f, kChamberRMax = 22.0f;
constexpr float kChamberRZ = 14.0f;
constexpr float kChamberBack = 8.0f;
// The cave: from the chamber straight back (-v) kStraight blocks, then half round (radius kTurnRadius, to the left or the right)
// toward +v, then winding on as it goes down kCaveDrop blocks to the room's floor, kSlope a block on average (a gentle slope, so the
// cave is long: about 220 blocks); level for kTunnelLevel blocks before the room.
constexpr int kCaveDrop = 32;
constexpr int kStraight = 14;
constexpr float kTurnRadius = 30.0f;
constexpr int kSlopeIn = 16;            // its way down eases in over this many blocks from the chamber
constexpr float kSlope = 0.16f;         // blocks down per block along, on average
constexpr float kSlopeMin = 0.09f, kSlopeMax = 0.24f;
constexpr int kTunnelLevel = 16;        // level blocks at the bottom before the room
constexpr float kCaveHalfMin = 5.5f, kCaveHalfMax = 8.5f;    // the cave's half width
constexpr float kCaveHighMin = 13.0f, kCaveHighMax = 17.0f;  // its height over the floor, in the middle
constexpr float kCaveWall = 0.45f;      // its sides rise near straight this share of its height, then the roof rounds
constexpr float kCaveRough = 0.16f;     // its walls move in or out by up to this share of its half width
constexpr float kCaveBump = 1.5f;       // its roof up or down by up to this many blocks
constexpr float kBendMin = 0.35f, kBendMax = 0.6f;            // the way swings this far each side of straight (radians)
constexpr float kBendWaveMin = 120.0f, kBendWaveMax = 170.0f; // blocks along for one swing there and back
// The hood: a dome of rock over the hole's top, hollow, its opening facing +v. Its floor inside is a funnel from the opening's sill
// (the ground at the hole) down kFunnelDrop blocks to the hole's rim; the rock under the floor takes the den's colours (kLining).
// Each of its columns reaches down to its own ground, so it never floats.
constexpr float kHoodRMin = 15.0f, kHoodRMax = 19.0f;          // its outer radius
constexpr float kHoodHMin = 16.0f, kHoodHMax = 22.0f;          // its height over the ground at the hole
constexpr float kHoodShellMin = 3.0f, kHoodShellMax = 5.0f;    // its thickness
constexpr float kHoodNoise = 0.12f;                            // its surface moves in or out by up to this share
constexpr float kOpenHalfMin = 5.0f, kOpenHalfMax = 7.0f;      // the opening's half width
constexpr float kOpenHighMin = 9.0f, kOpenHighMax = 12.0f;     // its height over the sill
constexpr float kFunnelDrop = 4.0f;
constexpr int kLining = 3;
// The opening's passage runs out past the hood's wall this many blocks at most, its floor stepping down a block a block to the ground.
constexpr int kOpenSteps = 10;
constexpr float kHoodReach = std::max(kHoodRMax * (1.0f + kHoodNoise) + 3.0f, kHoodRMax + float(kOpenSteps) + 1.0f);   // from its middle
// The room.
constexpr float kRadiusXYMin = 78.0f;   // its half width and half length
constexpr float kRadiusXYMax = 100.0f;
constexpr float kRadiusZMin = 26.0f;    // its half height (22 to 26, 20% more)
constexpr float kRadiusZMax = 31.0f;
constexpr float kFloorCut = 0.3f;       // the floor cuts the ellipsoid this share of the z radius under its centre
constexpr float kFloorDip = 3.0f;       // the floor sinks this many blocks from its edge to the bed, evenly (Plan::floor_at)
constexpr float kFloorEdge = 0.95f;     // where the floor meets the wall, as a share of the radius
constexpr float kWallNoise = 0.15f;     // each wall point moves in or out by up to this share of the radius
constexpr int kPillars = 5;
constexpr float kPillarCore = 7.0f;     // a pillar is round: this radius from floor to roof
constexpr float kPillarFlare = 10.0f;   // and this radius at its foot and its top
constexpr int kPillarFoot = 7;          // the flare is this many blocks high next to the core, thinning outward
constexpr float kPillarAt = 0.5f;       // a pillar's distance from the centre, as a share of the room's radius that way
constexpr int kShell = 2;               // the rock round the cuts that takes the den's colours, blocks deep
constexpr float kBedRadius = 20.0f;     // no gold or pillar this near the centre: the dragon (24 blocks) sleeps there
constexpr int kHoards = 4;              // heaps of gold, one in each gap between two pillars but the way in
constexpr float kHoardAt = 0.74f;       // a heap's centre, as a share of the room's radius that way
constexpr float kHoardRadiusMin = 7.5f, kHoardRadiusMax = 11.0f;
constexpr float kHoardHeightMin = 3.0f, kHoardHeightMax = 5.0f;
constexpr float kGoldLumps = 1.2f, kGoldGrain = 1.2f;   // the gold surface's noise in blocks: broad lumps, and a finer grain on them
// The gold is one ridge round the room along kHoardAt of its radius, open only at the way in.
constexpr float kRidgeHalfMin = 6.5f, kRidgeHalfMax = 9.5f;   // the ridge's half width, varying along it
constexpr float kRidgeOpening = 20.0f;   // no gold within this many blocks of the line from the bed to the cave
constexpr float kRidgeEase = 16.0f;      // past the opening, the ridge rises to its full height over this many blocks
constexpr int kBlackOneIn = 10;         // one den in this many holds the black dragon
constexpr float kRoomClear = 10.0f;     // the room keeps this many blocks (past its shell) from the hole and the chamber
// Zones: 256 columns a side, made one by one.
constexpr int kZoneSide = 256;
// The den's lights (main.cpp): no model, a point light each, fading in and out. The cave's (and the chamber's) are lit while the
// player is near; the room's (over each gap between pillars) and the dragon's (over its bed) only while the player is inside the den
// (inside_den, for kGlowHold seconds after), since a light passes through the ground and theirs would light the land over the den.
// The game's shader takes 10 lights a draw and the render gives each patch of ground the lights whose square of side twice the
// radius holds it, so no place has more than kGlowOverlap of the den's (draconix_tests).
constexpr int kGlowStep = 56;           // one light every this many blocks along the cave
constexpr float kTunnelGlowRadius = 64.0f, kRoomGlowRadius = 20.0f;
constexpr float kDragonGlowRadius = 71.4f;   // smaller than the room's, so the middle is brightest and the walls fall off
constexpr float kGoldGlowRadius = 42.0f;     // a gold heap's light: brighter than the plain room lights
constexpr float kHoleGlowRadius = 48.0f;     // the light near the top of the hole, lit from outside like the cave's
constexpr int kHoleGlowZ = -16;
constexpr int kGlowLive = 16;           // the loader's 16 for all mods (KY_LIGHT_MAX): the den has no more than that
constexpr int kGlowWant = kGlowLive;
constexpr float kGlowFar = 160.0f;      // a cave light is lit while the player is within its radius and this many blocks of it
constexpr float kGlowFade = 0.7f;       // seconds to fade a light in or out
constexpr float kGlowHold = 2.0f;
constexpr int kGlowOverlap = 10;
// What the structure file must allow (draconix_tests compares them with assets/structures/den.structure.toml).
constexpr int kReach = 320;
constexpr int kArea = 330;   // placement.area: footprint() of 3,000 layouts is at most 324.8 blocks, so 330
constexpr int kHeightMin = -112, kHeightMax = 32;

// Block kinds (cube::Block's type, low five bits).
// Air is written with the interior bit: the game's setBlock stores a block with no kind and no interior bit as water at world z 0
// and below, so a plain air cut under sea level flooded the den.
constexpr uint8_t kInterior = 0x40, kAirBlock = kInterior;
constexpr uint8_t kKindAir = 0, kKindSolid = 1, kKindWater = 2, kKindStone = 6, kKindTree = 7, kKindLeaves = 8, kKindRock = 12;

struct Rgb {
    uint8_t r, g, b;
    bool operator==(const Rgb&) const = default;
};

// A near-black floor and lower walls, upper walls from a small palette, gold; the hood's bare rock.
constexpr Rgb kFloorPalette[] = {{26, 24, 28}, {32, 29, 33}, {22, 21, 25}, {38, 34, 36}};
constexpr Rgb kWallPalette[] = {{44, 39, 40}, {56, 48, 45}, {36, 33, 37}, {68, 56, 47}, {50, 45, 50}};
constexpr Rgb kPillarPalette[] = {{48, 44, 47}, {58, 53, 53}, {42, 39, 42}};
constexpr Rgb kGoldPalette[] = {{232, 178, 40}, {246, 198, 62}, {214, 158, 30}};
constexpr Rgb kHillPalette[] = {{86, 80, 76}, {98, 90, 82}, {78, 74, 72}, {108, 98, 86}, {92, 86, 84}};

// The greys (floor, walls, pillars, hood rock) are pulled this far toward their common average, so they mix more and look
// more uniform. Gold is not pulled. 0 is the palettes as written, 1 is one grey.
constexpr float kGreyMix = 0.6f;
constexpr Rgb grey_mean() {
    int r = 0, g = 0, b = 0, n = 0;
    auto add = [&](const Rgb& c) { r += c.r; g += c.g; b += c.b; ++n; };
    for (const Rgb& c : kFloorPalette) add(c);
    for (const Rgb& c : kWallPalette) add(c);
    for (const Rgb& c : kPillarPalette) add(c);
    for (const Rgb& c : kHillPalette) add(c);
    return {uint8_t(r / n), uint8_t(g / n), uint8_t(b / n)};
}
constexpr Rgb kGreyMean = grey_mean();

// What the den does with one cell.
enum Cell : uint8_t {
    Keep = 0,      // the den does not touch it
    Air,           // cut out (room, cave, chamber or hole)
    Floor,         // the room's and the chamber's floor: always written
    Pillar,        // a pillar: always written
    Gold,          // a gold block: always written
    Wall,          // the rock round the cuts: recoloured where the ground there is solid
    TunnelFloor,   // the cave's floor: the same, in the floor's colours
};

// The cells written whatever the ground holds (the others are only recoloured where it is solid).
inline bool written(uint8_t c) { return c == Air || c == Floor || c == Pillar || c == Gold; }

struct Fill {   // world blocks, min <= c < max
    int32_t min[3], max[3];
    Rgb color;
    uint8_t type;   // 0 carves
};

struct Recolor {   // a Wall or TunnelFloor cell, world blocks
    int32_t pos[3];
    Rgb color;
};

enum GlowKind : uint8_t { GlowTunnel, GlowRoom, GlowDragon };

struct Glow {   // one of the den's lights: world blocks (the middle of a block is .5; double: a world's blocks pass 2^23)
    double pos[3];
    float radius;     // blocks
    float color[3];   // KyubuLight's colour: the strength is in it
    GlowKind kind;
};

struct Spot {   // a pillar's centre, local blocks
    float u, v;
};

struct Hoard {   // a heap of gold
    float u, v;      // its centre, local
    float radius, height;
    int gap;         // the gap between pillars it lies in (0 to kPillars - 1)
    int blocks = 0;  // gold blocks laid for it, its loose ones included
};

struct PathPt {   // one block along the cave's middle
    float u, v;      // local
    int floor;       // local z of its floor block
    float half;      // half width
    float high;      // height over the floor in the middle
    float rough;     // how rough its walls are, 0 smooth to 1 the cave's
};

// ---- seeded noise (integer hashing: the same numbers on every build and side)
inline uint32_t mix32(uint32_t h) {
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}
inline uint32_t hash3(int32_t x, int32_t y, int32_t z, uint32_t seed) {
    const uint32_t h = mix32(seed + uint32_t(x) * 0x85EBCA6Bu);
    return mix32(h + uint32_t(y) * 0xC2B2AE35u + uint32_t(z) * 0x27D4EB2Fu);
}
inline float unit(uint32_t h) { return float(h & 0xFFFFFFu) / 16777215.0f; }   // 0 to 1
inline float lattice(int32_t x, int32_t y, int32_t z, uint32_t seed) { return unit(hash3(x, y, z, seed)) * 2.0f - 1.0f; }
inline float smooth(float t) { return t * t * (3.0f - 2.0f * t); }
inline float dist(float x, float y) { return std::sqrt(x * x + y * y); }   // std::hypot is slow in mingw's runtime

// std::floor without the runtime's call (SSE2 has no floor instruction): the same value for every float a den asks about. The mod
// builds SSE. An x87 build (the unit tests) keeps std::floor and the plain loops below: its extended precision rounds differently.
inline float fast_floor(float x) {
#if defined(__SSE2_MATH__)
    if (!(std::fabs(x) < 2147483000.0f)) return std::floor(x);
    const float t = float(int32_t(x));
    return t > x ? t - 1.0f : t;
#else
    return std::floor(x);
#endif
}

// Square roots of n floats, four at a time where the build has SSE2: the same results as std::sqrt.
inline void sqrt_each(const float* in, float* out, int n) {
    int i = 0;
#if defined(__SSE2_MATH__)
    for (; i + 4 <= n; i += 4) _mm_storeu_ps(out + i, _mm_sqrt_ps(_mm_loadu_ps(in + i)));
#endif
    for (; i < n; ++i) out[i] = std::sqrt(in[i]);
}

// Value noise, -1 to 1, smooth between whole-number points.
inline float noise3(float x, float y, float z, uint32_t seed) {
    const float fx = fast_floor(x), fy = fast_floor(y), fz = fast_floor(z);
    const int32_t ix = int32_t(fx), iy = int32_t(fy), iz = int32_t(fz);
    const float tx = smooth(x - fx), ty = smooth(y - fy), tz = smooth(z - fz);
    float c[2][2];
    for (int dz = 0; dz < 2; ++dz)
        for (int dy = 0; dy < 2; ++dy) {
            const float a = lattice(ix, iy + dy, iz + dz, seed), b = lattice(ix + 1, iy + dy, iz + dz, seed);
            c[dz][dy] = a + (b - a) * tx;
        }
    const float lo = c[0][0] + (c[0][1] - c[0][0]) * ty, hi = c[1][0] + (c[1][1] - c[1][0]) * ty;
    return lo + (hi - lo) * tz;
}

// noise3(x / sx, y / sy, z / sz, seed), near enough (it multiplies by 1 / s), with its lattice values computed once over a box of
// cells: no hashing on every call (a den asks for some 100,000 of them). Outside the box it hashes.
struct Field {
    uint32_t seed = 0;
    float sx = 1, sy = 1, sz = 1, ix_ = 1, iy_ = 1, iz_ = 1;   // the scales and their inverses
    int32_t x0 = 0, y0 = 0, z0 = 0, nx = 0, ny = 0, nz = 0;
    std::vector<float> v;

    void make(uint32_t s, float bx, float by, float bz, int u0, int v0, int w0, int nu, int nv, int nw) {
        seed = s, sx = bx, sy = by, sz = bz, ix_ = 1.0f / bx, iy_ = 1.0f / by, iz_ = 1.0f / bz;
        x0 = int32_t(std::floor(float(u0) / sx)) - 1, nx = int32_t(std::floor(float(u0 + nu) / sx)) + 3 - x0;
        y0 = int32_t(std::floor(float(v0) / sy)) - 1, ny = int32_t(std::floor(float(v0 + nv) / sy)) + 3 - y0;
        z0 = int32_t(std::floor(float(w0) / sz)) - 1, nz = int32_t(std::floor(float(w0 + nw) / sz)) + 3 - z0;
        v.resize(size_t(nx) * size_t(ny) * size_t(nz));
        for (int32_t k = 0; k < nz; ++k)
            for (int32_t j = 0; j < ny; ++j)
                for (int32_t i = 0; i < nx; ++i) v[(size_t(k) * size_t(ny) + size_t(j)) * size_t(nx) + size_t(i)] = lattice(x0 + i, y0 + j, z0 + k, seed);
    }
    float lat(int32_t x, int32_t y, int32_t z) const {
        const int32_t i = x - x0, j = y - y0, k = z - z0;
        if (i < 0 || j < 0 || k < 0 || i >= nx || j >= ny || k >= nz) return lattice(x, y, z, seed);
        return v[(size_t(k) * size_t(ny) + size_t(j)) * size_t(nx) + size_t(i)];
    }
    float at(int u, int w, int z) const {
        const float x = float(u) * ix_, y = float(w) * iy_, zz = float(z) * iz_;
        const float fx = fast_floor(x), fy = fast_floor(y), fz = fast_floor(zz);
        const int32_t ix = int32_t(fx), iy = int32_t(fy), iz = int32_t(fz);
        const float tx = smooth(x - fx), ty = smooth(y - fy), tz = smooth(zz - fz);
        float c[2][2];
        for (int dz = 0; dz < 2; ++dz)
            for (int dy = 0; dy < 2; ++dy) {
                const float a = lat(ix, iy + dy, iz + dz), b = lat(ix + 1, iy + dy, iz + dz);
                c[dz][dy] = a + (b - a) * tx;
            }
        const float lo = c[0][0] + (c[0][1] - c[0][0]) * ty, hi = c[1][0] + (c[1][1] - c[1][0]) * ty;
        return lo + (hi - lo) * tz;
    }
    // The same numbers for a whole column (u, w): its blend across x and y is made once per lattice level, so each cell of the
    // column is one blend along z (the cuts and the colours walk columns).
    struct Column {
        int32_t lz0 = 0;
        float lv[64];
        int n = 0;
    };
    void column(int u, int w, int za, int zb, Column& c) const {   // cells za to zb (at most 63 lattice levels)
        const float x = float(u) * ix_, y = float(w) * iy_;
        const float fx = fast_floor(x), fy = fast_floor(y);
        const int32_t ix = int32_t(fx), iy = int32_t(fy);
        const float tx = smooth(x - fx), ty = smooth(y - fy);
        c.lz0 = int32_t(std::floor(float(za) * iz_));
        const int32_t lz1 = int32_t(std::floor(float(zb) * iz_)) + 1;
        c.n = std::min(64, int(lz1 - c.lz0 + 1));
        for (int k = 0; k < c.n; ++k) {
            const int32_t z = c.lz0 + k;
            const float a0 = lat(ix, iy, z), b0 = lat(ix + 1, iy, z), a1 = lat(ix, iy + 1, z), b1 = lat(ix + 1, iy + 1, z);
            const float c0 = a0 + (b0 - a0) * tx, c1 = a1 + (b1 - a1) * tx;
            c.lv[k] = c0 + (c1 - c0) * ty;
        }
    }
    float at(const Column& c, int z) const {
        const float zz = float(z) * iz_, fz = fast_floor(zz);
        const int k = int(int32_t(fz) - c.lz0);
        const float tz = smooth(zz - fz), lo = c.lv[k], hi = c.lv[k + 1];
        return lo + (hi - lo) * tz;
    }
};

// The den's seed: from its anchor column alone (anchors come from the world seed, so each world's dens differ).
inline uint32_t den_seed(int32_t ax, int32_t ay) { return hash3(ax, ay, 0x44454E, 0x64656E21u); }

// The den's dragon, fixed by its seed.
inline bool den_is_black(uint32_t seed) { return mix32(seed ^ 0xB1AC4u) % uint32_t(kBlackOneIn) == 0; }

// Local (u, v) to the world offset, turned by rot quarter turns counter-clockwise.
inline void turn(int rot, int u, int v, int32_t& x, int32_t& y) {
    switch (rot & 3) {
        case 1: x = -v, y = u; break;
        case 2: x = -u, y = -v; break;
        case 3: x = v, y = -u; break;
        default: x = u, y = v; break;
    }
}
// The other way: a world offset to local (u, v).
inline void unturn(int rot, int32_t x, int32_t y, int& u, int& v) {
    switch (rot & 3) {
        case 1: u = y, v = -x; break;
        case 2: u = -x, v = -y; break;
        case 3: u = -y, v = x; break;
        default: u = x, v = y; break;
    }
}

// The den's one piece (assets/structures/den/mouth.cub): one block at the anchor, under the hood's floor
// (structgen grows only from a piece with a connector; a bigger piece would carve its box to air).
constexpr int kMouthW = 1, kMouthD = 1, kMouthH = 1;
constexpr int kMouthU0 = 0, kMouthV0 = 0;

// The hole's middle along v at local height z (it leans: lower is further back).
inline float hole_axis_v(float z) { return kHoleV + z * kHoleLean; }

// The columns the hood and the hole's top may change, local: |u| <= kHoodSideU, kHoodBackV <= v <= kHoodFrontV, whatever the real
// ground (from 7 under the terrain height to kNeckMost over it). All of them must lie in the anchor's zone (hood_turn).
constexpr float kHoodSideU = kHoodReach;
constexpr float kHoodBackV = kHoleV + float(kNeck) * kHoleLean - kHoleRadius * kHoleStretch * (1.0f + kHoleRough) - float(kShell) - 2.0f;
constexpr float kHoodFrontV = kHoleV + float(kNeckMost) * kHoleLean + kHoodReach;

// ---- the plan
constexpr int16_t kNone = INT16_MIN;

struct Plan {
    int32_t anchor[3] = {0, 0, 0};
    uint32_t seed = 0;
    int rot = 0;                   // the hood's opening faces the turned +v
    bool refused = false;          // no turn keeps the hood in the anchor's zone (the anchor is near a zone's edge): no den
    bool black = false;
    float rx = 0, ry = 0, rz = 0;  // the room's radii (u, v, z)
    float cu = 0, cv = 0, cz = 0;  // its centre, local
    float way_in = 0;              // the angle from the room's centre toward the cave (radians, counter-clockwise from +u)
    int floor = -(kHoleDepth + kCaveDrop);   // local z of the room's floor blocks at its edge (floor_at: lower toward the middle)
    float ch_u = 0, ch_v = 0, ch_cz = 0;     // the small chamber's centre, local
    float ch_r = 0;                          // its radius across (u and v)
    float hood_r = 0, hood_h = 0, hood_shell = 0, open_half = 0, open_high = 0;   // the hood's size (shape_zone lays it)
    std::vector<PathPt> path;      // the cave's middle, one block apart from the chamber into the room
    int steps_end = 0;             // the path's index where it reaches the room's floor level
    int turn_end = 0;              // its index where its half turn ends
    int tunnel_end = 0;            // its last index (inside the room)
    float gap0 = 0;                // the angle of the first gap between pillars (radians, counter-clockwise from +u)
    std::vector<Spot> pillars;
    std::vector<Hoard> hoards;
    std::vector<Glow> glows;       // world blocks
    // the cells, local box [u0, u0 + nu) x [v0, v0 + nv) x [z0, z0 + nz) (make_plan only: make_layout leaves them empty)
    int u0 = 0, v0 = 0, z0 = 0, nu = 0, nv = 0, nz = 0;
    std::vector<uint8_t> cells;
    // per column of the box: the cave's cut (lowest and highest z, kNone where it cuts nothing)
    std::vector<int16_t> tun_lo, tun_hi;
    std::vector<int16_t> floor_tab;   // per column of the box: floor_at, worked out once (make_plan)
    // the noise of the walls' shape, the cave's walls and roof, the hole's wall, and the colours, over the box
    Field wall_big, wall_small, cave_wall, cave_roof, hole_n, floor_col, low_col, wall_col;
    // what main.cpp hands the game (world blocks)
    std::vector<Fill> fills;
    std::vector<Recolor> recolors;
    int32_t mouth_pos[3] = {0, 0, 0};   // the piece's lowest corner (structure_builder_place)

    // The local z of the room's floor block under column (u, v): kFloorDip blocks under `floor` over the bed, rising evenly to
    // `floor` where the floor meets the wall (and beyond it).
    int floor_at(int u, int v) const {
        if (!floor_tab.empty() && in_cols(u, v)) return floor_tab[col(u, v)];
        if (rx <= 0.0f || ry <= 0.0f) return floor;
        const float du = (float(u) - cu) / rx, dv = (float(v) - cv) / ry, d = std::sqrt(du * du + dv * dv);
        const float bed = (kBedRadius + 4.0f) / std::min(rx, ry);
        const float t = std::clamp((d - bed) / (kFloorEdge - bed), 0.0f, 1.0f);
        return floor - int(std::lround(kFloorDip * (1.0f - t)));
    }
    bool in(int u, int v, int z) const { return u >= u0 && u < u0 + nu && v >= v0 && v < v0 + nv && z >= z0 && z < z0 + nz; }
    bool in_cols(int u, int v) const { return u >= u0 && u < u0 + nu && v >= v0 && v < v0 + nv; }
    size_t col(int u, int v) const { return size_t(v - v0) * size_t(nu) + size_t(u - u0); }
    // z runs fastest: the plan walks columns
    size_t index(int u, int v, int z) const { return col(u, v) * size_t(nz) + size_t(z - z0); }
    uint8_t at(int u, int v, int z) const { return in(u, v, z) ? cells[index(u, v, z)] : uint8_t(Keep); }
    void set(int u, int v, int z, Cell c) {
        if (in(u, v, z)) cells[index(u, v, z)] = c;
    }
    // The world block of a local cell.
    void world(int u, int v, int z, int32_t out[3]) const {
        int32_t x, y;
        turn(rot, u, v, x, y);
        out[0] = anchor[0] + x, out[1] = anchor[1] + y, out[2] = anchor[2] + z;
    }
    // The world place of a local point (float blocks: a cell's middle is its number + 0.5).
    void world_f(float u, float v, float z, double out[3]) const {
        double x = u, y = v;
        switch (rot & 3) {
            case 1: x = -double(v), y = u; break;
            case 2: x = -double(u), y = -double(v); break;
            case 3: x = v, y = -double(u); break;
            default: break;
        }
        out[0] = double(anchor[0]) + x, out[1] = double(anchor[1]) + y, out[2] = double(anchor[2]) + z;
    }
    // The world yaw (degrees counter-clockwise from north, +y) of the local direction at angle a (radians, counter-clockwise from
    // +u). yaw_in: from the room's centre toward the cave, the way the sleeping dragon faces.
    float yaw_of(float a) const {
        double w[3], o[3];
        world_f(std::cos(a), std::sin(a), 0.0f, w);
        world_f(0.0f, 0.0f, 0.0f, o);
        float y = float(std::atan2(-(w[0] - o[0]), w[1] - o[1]) * 180.0 / 3.14159265358979);
        return y < 0.0f ? y + 360.0f : y;
    }
    float yaw_in() const { return yaw_of(way_in); }
    // The dragon's spot: the room's centre on its floor, where a sleeping dragon lies (world blocks).
    void dragon_spot(int32_t out[3]) const {
        const int u = int(std::lround(cu)), v = int(std::lround(cv));
        world(u, v, floor_at(u, v) + 1, out);
    }
    // Whether the dragon's spot lies in the zone whose first column is x0 and first row y0 (zone * 256). The zone that holds the
    // spot spawns the den's dragon (main.cpp den_built): a den is made zone by zone, and the dragon must be made once.
    bool spot_in_zone(int32_t x0, int32_t y0) const {
        int32_t s[3];
        dragon_spot(s);
        return s[0] >= x0 && s[0] < x0 + 256 && s[1] >= y0 && s[1] < y0 + 256;
    }
};

namespace detail {

// The room's shape, as a distance squared from its centre in units of its radii: 1 on its own surface. du2 is the horizontal share
// (u and v together, squared), dz the height share over its centre. Under the centre it is an ellipsoid (the floor cuts it there). Over the
// centre it is rounder-cornered like a cylinder with a domed lid: sqrt(du2^2 + dz^4) in place of du2 + dz^2, so the walls rise near
// straight and the roof stays high out to the edge. (An ellipsoid's roof was 17 blocks over the floor at 0.95 of the radius, too low for
// the dragon, about 27 now: a roof closing on the floor kept it from the room's edge.)
inline float room_d2(float du2, float dz) { return dz > 0.0f ? std::sqrt(du2 * du2 + dz * dz * dz * dz) : du2 + dz * dz; }

// Inside the room's (or the chamber's) noisy wall, for a cell in the band between the two ellipsoids (d2: its ellipsoid distance
// squared).
inline bool room_edge(float d2, float big, float small) {
    const float edge = 1.0f + kWallNoise * (big * 2.0f + small) / 3.0f;
    return d2 < edge * edge;
}

// Is the local cell inside the room's cut (not counting the cave)?
inline bool in_room(const Plan& p, int u, int v, int z) {
    if (z <= p.floor_at(u, v)) return false;
    const float du = (float(u) - p.cu) / p.rx, dv = (float(v) - p.cv) / p.ry, dz = (float(z) - p.cz) / p.rz;
    const float d2 = room_d2(du * du + dv * dv, dz);
    const float lo = 1.0f - kWallNoise, hi = 1.0f + kWallNoise;
    if (d2 < lo * lo) return true;
    if (d2 >= hi * hi) return false;
    return room_edge(d2, p.wall_big.at(u, v, z), p.wall_small.at(u, v, z));
}

// Is the local cell inside the cave's cut (make_plan only)?
inline bool in_tunnel(const Plan& p, int u, int v, int z) {
    if (!p.in_cols(u, v) || p.tun_lo.empty()) return false;
    const size_t c = p.col(u, v);
    return p.tun_lo[c] != kNone && z >= p.tun_lo[c] && z <= p.tun_hi[c];
}

// The hole's wall: how far the cell is from its middle at its height, 1 on the wall (its radius moved by noise). A level cut
// through the leaning hole is a long ellipse: kHoleRadius across, kHoleRadius * kHoleStretch along v.
inline float hole_e(const Plan& p, int u, int v, int z) {
    const float du = float(u) / kHoleRadius, dv = (float(v) - hole_axis_v(float(z))) / (kHoleRadius * kHoleStretch);
    return std::sqrt(du * du + dv * dv) / (1.0f + kHoleRough * p.hole_n.at(u, v, z));
}
// Its +v wall at height z along v (the wall a player climbs), with the same noise.
inline float hole_front_v(const Plan& p, int u, int v, int z) {
    return hole_axis_v(float(z)) + kHoleRadius * kHoleStretch * (1.0f + kHoleRough * p.hole_n.at(u, v, z));
}
// Is the local cell inside the hole (any height from the chamber's floor up; the plan cuts it up to kNeck - 1)?
inline bool in_hole(const Plan& p, int u, int v, int z) { return z > -kHoleDepth && hole_e(p, u, v, z) < 1.0f; }

// Is the local cell inside the small chamber's cut: its noisy ellipsoid over its floor, never past the hole's +v wall (so that wall
// runs down to the floor)?
inline bool in_chamber(const Plan& p, int u, int v, int z) {
    if (z <= -kHoleDepth || p.ch_r <= 0.0f) return false;
    const float du = (float(u) - p.ch_u) / p.ch_r, dv = (float(v) - p.ch_v) / p.ch_r, dz = (float(z) - p.ch_cz) / kChamberRZ;
    const float d2 = du * du + dv * dv + dz * dz, hi = 1.0f + kWallNoise, lo = 1.0f - kWallNoise;
    if (d2 >= hi * hi) return false;
    if (float(v) > hole_front_v(p, u, v, z)) return false;
    return d2 < lo * lo || room_edge(d2, p.wall_big.at(u, v, z), p.wall_small.at(u, v, z));
}

template <size_t N>
inline Rgb pick(const Rgb (&pal)[N], float n) {   // n -1 to 1
    const int i = std::clamp(int((n * 0.5f + 0.5f) * float(N)), 0, int(N) - 1);
    const Rgb c = pal[i];
    auto mix = [](uint8_t a, uint8_t m) { return uint8_t(int(float(a) + (float(m) - float(a)) * kGreyMix + 0.5f)); };
    return {mix(c.r, kGreyMean.r), mix(c.g, kGreyMean.g), mix(c.b, kGreyMean.b)};
}

inline Rgb hill_rock(const Plan& p, int u, int v, int z) { return pick(kHillPalette, noise3(float(u) / 5.0f, float(v) / 5.0f, float(z) / 4.0f, p.seed + 28u) * 1.4f); }

// ---- lava in the cracks (black stones split by glowing cracks). The den's rock is cut into
// stones by a 3D pattern, so a crack runs on from the floor up the walls and round the pillars. A block takes one colour: the
// crack's lava where it lies on a crack, its stone's otherwise. Only the rock facing the room is painted (room_rock), all alike.
constexpr float kLavaStone = 18.0f;    // the stones' size, blocks (one cell of a 3D Voronoi pattern)
constexpr float kLavaJitter = 0.85f;   // how far a stone's centre strays in its cell (share of a cell)
constexpr float kLavaWarp = 2.5f;      // the cracks wobble up to this many blocks off a flat face
constexpr float kLavaLine = 0.6f;      // a crack's half width along the surface, blocks: one block wide, two where it runs slant
constexpr float kLavaGlow = 0.85f;     // how hot the cracks are, 0 to 1 (1 is full)
constexpr float kLavaDim = 0.49f;      // the lava's colours are this bright (the ramp below at 1)
constexpr float kLavaSteps = 16.0f;    // the glow is cut into this many steps (and the stones' shade into 8), so runs still join

struct LavaRamp {
    float at;
    float r, g, b;
};
constexpr LavaRamp kLavaRamp[] = {{0.00f, 0, 0, 0}, {0.25f, 76, 8, 0}, {0.50f, 191, 41, 3}, {0.75f, 255, 107, 10}, {1.00f, 255, 204, 77}};

inline float ramp01(float e0, float e1, float x) { return smooth(std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f)); }

// The distance from (x, y, z) to the nearest face between two Voronoi cells (cells `cell` blocks wide, one jittered point in
// each), and the nearest cell's hash. The faces are the cracks. Exact over the 27 cells round the nearest point's.
// The distance is measured along the rock's surface (unit normal `ns`): a face meeting the surface at a slant is a crack that
// wide on it, so each 3D distance is divided by the sine of the angle between the face and the surface. A face lying almost
// flat on the surface (else a whole patch of floor turns to lava) is then far from every block, not over all of them.
struct Stone {
    float edge;
    uint32_t id;
};
inline Stone stone_at(float x, float y, float z, float cell, uint32_t seed, const float ns[3]) {
    const float ic = 1.0f / cell;
    auto point = [&](int32_t i, int32_t j, int32_t k, float out[3]) {
        const uint32_t h = hash3(i, j, k, seed);
        out[0] = (float(i) + 0.5f + (float(h & 0x3FFu) / 1023.0f - 0.5f) * kLavaJitter) * cell;
        out[1] = (float(j) + 0.5f + (float((h >> 10) & 0x3FFu) / 1023.0f - 0.5f) * kLavaJitter) * cell;
        out[2] = (float(k) + 0.5f + (float((h >> 20) & 0x3FFu) / 1023.0f - 0.5f) * kLavaJitter) * cell;
    };
    const int32_t ci = int32_t(fast_floor(x * ic)), cj = int32_t(fast_floor(y * ic)), ck = int32_t(fast_floor(z * ic));
#if !defined(__SSE2_MATH__)
    float best = 1e30f, bp[3] = {0, 0, 0};
    int32_t bi = ci, bj = cj, bk = ck;
    for (int32_t k = ck - 1; k <= ck + 1; ++k)
        for (int32_t j = cj - 1; j <= cj + 1; ++j)
            for (int32_t i = ci - 1; i <= ci + 1; ++i) {
                float q[3];
                point(i, j, k, q);
                const float dx = q[0] - x, dy = q[1] - y, dz = q[2] - z, d2 = dx * dx + dy * dy + dz * dz;
                if (d2 < best) best = d2, bi = i, bj = j, bk = k, bp[0] = q[0], bp[1] = q[1], bp[2] = q[2];
            }
    float edge = 1e30f;
    for (int32_t k = bk - 1; k <= bk + 1; ++k)
        for (int32_t j = bj - 1; j <= bj + 1; ++j)
            for (int32_t i = bi - 1; i <= bi + 1; ++i) {
                if (i == bi && j == bj && k == bk) continue;
                float q[3];
                point(i, j, k, q);
                const float nx = q[0] - bp[0], ny = q[1] - bp[1], nz = q[2] - bp[2];
                const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (len <= 0.0f) continue;
                const float mx = (q[0] + bp[0]) * 0.5f - x, my = (q[1] + bp[1]) * 0.5f - y, mz = (q[2] + bp[2]) * 0.5f - z;
                const float c = (nx * ns[0] + ny * ns[1] + nz * ns[2]) / len;   // cos of the face's normal to the surface's
                const float sine = std::sqrt(std::max(0.0f, 1.0f - c * c));
                edge = std::min(edge, (mx * nx + my * ny + mz * nz) / len / std::max(sine, 0.15f));
            }
    return {edge, hash3(bi, bj, bk, seed ^ 0x5701Eu)};
#else
    // the 27 points round the cell, in rows the compiler can work on four at a time (the block's stones are asked for some 100,000 times)
    float px[27], py[27], pz[27], d2[27];
    for (int32_t k = 0, m = 0; k < 3; ++k)
        for (int32_t j = 0; j < 3; ++j)
            for (int32_t i = 0; i < 3; ++i, ++m) {
                float q[3];
                point(ci + i - 1, cj + j - 1, ck + k - 1, q);
                px[m] = q[0], py[m] = q[1], pz[m] = q[2];
            }
    for (int m = 0; m < 27; ++m) {
        const float dx = px[m] - x, dy = py[m] - y, dz = pz[m] - z;
        d2[m] = dx * dx + dy * dy + dz * dz;
    }
    float best = 1e30f, bp[3] = {0, 0, 0};
    int32_t bi = ci, bj = cj, bk = ck;
    for (int m = 0; m < 27; ++m)
        if (d2[m] < best) {
            best = d2[m], bp[0] = px[m], bp[1] = py[m], bp[2] = pz[m];
            bi = ci + m % 3 - 1, bj = cj + (m / 3) % 3 - 1, bk = ck + m / 9 - 1;
        }
    // the 26 round the nearest one; those of the first 27 are not worked out again
    float qx[26], qy[26], qz[26], len2[26], len[26], sin2[26], sine[26], e[26];
    int n = 0;
    for (int32_t k = bk - 1; k <= bk + 1; ++k)
        for (int32_t j = bj - 1; j <= bj + 1; ++j)
            for (int32_t i = bi - 1; i <= bi + 1; ++i) {
                if (i == bi && j == bj && k == bk) continue;
                const int32_t oi = i - ci + 1, oj = j - cj + 1, ok = k - ck + 1;
                if (oi >= 0 && oi < 3 && oj >= 0 && oj < 3 && ok >= 0 && ok < 3) {
                    const int m = ok * 9 + oj * 3 + oi;
                    qx[n] = px[m], qy[n] = py[m], qz[n] = pz[m];
                } else {
                    float q[3];
                    point(i, j, k, q);
                    qx[n] = q[0], qy[n] = q[1], qz[n] = q[2];
                }
                ++n;
            }
    for (int m = 0; m < 26; ++m) {
        const float nx = qx[m] - bp[0], ny = qy[m] - bp[1], nz = qz[m] - bp[2];
        len2[m] = nx * nx + ny * ny + nz * nz;
    }
    sqrt_each(len2, len, 26);
    for (int m = 0; m < 26; ++m) {
        const float nx = qx[m] - bp[0], ny = qy[m] - bp[1], nz = qz[m] - bp[2];
        const float c = (nx * ns[0] + ny * ns[1] + nz * ns[2]) / len[m];   // cos of the face's normal to the surface's
        const float s = 1.0f - c * c;
        sin2[m] = s > 0.0f ? s : 0.0f;
    }
    sqrt_each(sin2, sine, 26);
    for (int m = 0; m < 26; ++m) {
        const float nx = qx[m] - bp[0], ny = qy[m] - bp[1], nz = qz[m] - bp[2];
        const float mx = (qx[m] + bp[0]) * 0.5f - x, my = (qy[m] + bp[1]) * 0.5f - y, mz = (qz[m] + bp[2]) * 0.5f - z;
        const float wide = sine[m] > 0.15f ? sine[m] : 0.15f;
        e[m] = (mx * nx + my * ny + mz * nz) / len[m] / wide;
    }
    float edge = 1e30f;
    for (int m = 0; m < 26; ++m)
        if (len[m] > 0.0f && e[m] < edge) edge = e[m];
    return {edge, hash3(bi, bj, bk, seed ^ 0x5701Eu)};
#endif
}

// The lava's heat at a local point (0 cold stone, 1 a hot crack's middle), and how far into its stone it lies (0 at the crack,
// 1 six blocks in) and the stone's hash, for the stone's shade. Every crack is kLavaLine wide (consistently
// thin); some stretches glow yellow, others red; faint hairline cracks (stones half as big) show on some stones.
struct LavaHeat {
    float heat, bevel;
    uint32_t id;
};
inline LavaHeat lava_heat(uint32_t seed, float u, float v, float z, const float ns[3]) {
    auto warp = [&](uint32_t s) { return kLavaWarp * (noise3(u / 16.0f, v / 16.0f, z / 16.0f, s) + 0.5f * noise3(u / 8.0f, v / 8.0f, z / 8.0f, s + 1u)) / 1.5f; };
    const float wu = u + warp(seed + 40u), wv = v + warp(seed + 42u), wz = z + warp(seed + 44u);
    const Stone s = stone_at(wu, wv, wz, kLavaStone, seed + 46u, ns);
    const float wn = std::clamp(0.5f + 0.5f * (noise3(u / 32.0f, v / 32.0f, z / 32.0f, seed + 47u) + 0.5f * noise3(u / 16.0f, v / 16.0f, z / 16.0f, seed + 48u)) / 1.5f * 1.6f, 0.0f, 1.0f);
    const float hot = 0.55f + 0.45f * ramp01(0.3f, 0.75f, wn);
    const float core = (1.0f - ramp01(kLavaLine - 0.15f, kLavaLine + 0.15f, s.edge)) * hot;
    const float halo = std::exp(-std::max(s.edge - kLavaLine, 0.0f) / 0.7f) * 0.22f * hot;
    float heat = std::max(core, halo);
    const float mask = ramp01(0.6f, 0.72f, 0.5f + 0.5f * noise3(u / 32.0f, v / 32.0f, z / 32.0f, seed + 49u) * 1.6f);
    if (mask > 0.0f) {
        const Stone h = stone_at(wu, wv, wz, kLavaStone * 0.5f, seed + 50u, ns);
        heat = std::max(heat, (1.0f - ramp01(0.2f, 0.45f, h.edge)) * mask * 0.42f);
    }
    return {std::clamp(heat, 0.0f, 1.0f), ramp01(0.5f, 6.0f, s.edge), s.id};
}

// Does a rock cell face the room (one of its 26 neighbours is the room's cut: not the cave's, the hole's or the chamber's)? If
// so, `out` is the rock's outward normal there: each open neighbour pulls it its way.
inline bool room_rock(const Plan& p, int u, int v, int z, float out[3]) {
#if defined(__SSE2_MATH__)
    static constexpr float kOneOver[4] = {0.0f, 1.0f, 0.70710677f, 0.57735026f};   // 1 / sqrt(n) as floats
#endif
    float n[3] = {0, 0, 0};
    bool room = false;
    for (int dz = -1; dz <= 1; ++dz)
        for (int dv = -1; dv <= 1; ++dv)
            for (int du = -1; du <= 1; ++du) {
                if ((du | dv | dz) == 0 || p.at(u + du, v + dv, z + dz) != Air) continue;
                room = room || in_room(p, u + du, v + dv, z + dz);
#if defined(__SSE2_MATH__)
                const float w = kOneOver[du * du + dv * dv + dz * dz];
#else
                const float w = 1.0f / std::sqrt(float(du * du + dv * dv + dz * dz));
#endif
                n[0] += float(du) * w, n[1] += float(dv) * w, n[2] += float(dz) * w;
            }
    const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (!room || len < 1e-3f) return false;
    out[0] = n[0] / len, out[1] = n[1] / len, out[2] = n[2] / len;
    return true;
}

// A rock block's colour with the lava painted on, in the room only (not the cave; the same
// everywhere in it, not by depth): `base` its grey (the palettes'), (u, v, z) where the pattern is read; a floor (`up`) is read
// flat, any other cell along the rock's surface there.
inline Rgb lava_paint(const Plan& p, Rgb base, int u, int v, int z, bool up = false) {
    float ns[3] = {0, 0, 1};
    if (up ? !in_room(p, u, v, z + 1) : !room_rock(p, u, v, z, ns)) return base;
    const float glow = kLavaGlow;
    const LavaHeat l = lava_heat(p.seed, float(u) + 0.5f, float(v) + 0.5f, float(z) + 0.5f, ns);
    // the stone: a little lighter in its middle, each its own shade, all darker than the rock outside the room (the picture's
    // near-black stones)
    const float shaded = (0.80f + 0.20f * l.bevel + (unit(l.id) - 0.5f) * 0.16f) * (1.0f - 0.35f * glow);
    const float shade = std::round(shaded * 8.0f) / 8.0f;
    const float sr = float(base.r) * shade, sg = float(base.g) * shade, sb = float(base.b) * shade;
    const float h = std::round(l.heat * glow * kLavaSteps) / kLavaSteps;
    if (h <= 0.0f) return {uint8_t(std::min(255.0f, sr + 0.5f)), uint8_t(std::min(255.0f, sg + 0.5f)), uint8_t(std::min(255.0f, sb + 0.5f))};
    float lr = 0, lg = 0, lb = 0;
    for (size_t i = 1; i < std::size(kLavaRamp); ++i)
        if (h <= kLavaRamp[i].at) {
            const LavaRamp &a = kLavaRamp[i - 1], &b = kLavaRamp[i];
            const float t = (h - a.at) / (b.at - a.at);
            lr = (a.r + (b.r - a.r) * t) * kLavaDim, lg = (a.g + (b.g - a.g) * t) * kLavaDim, lb = (a.b + (b.b - a.b) * t) * kLavaDim;
            break;
        }
    const float m = ramp01(0.0f, 0.55f, h);
    auto mix = [&](float s, float l) { return uint8_t(std::clamp(s + (std::max(l, s) - s) * m + 0.5f, 0.0f, 255.0f)); };
    return {mix(sr, lr), mix(sg, lg), mix(sb, lb)};
}

// Where a floor block reads the lava: both layers of a floor at its top, so they match (and join into one fill).
inline int floor_read_z(const Plan& p, int u, int v, int z) {
    const int fa = p.floor_at(u, v);
    if (z == fa || z == fa - 1) return fa;
    if (z == -kHoleDepth || z == -kHoleDepth - 1) return -kHoleDepth;   // the chamber's floor
    return z;
}

inline Rgb color_of(const Plan& p, Cell c, int u, int v, int z) {
    switch (c) {
        case Floor:
            return lava_paint(p, pick(kFloorPalette, p.floor_col.at(u, v, 0) * 1.4f), u, v, floor_read_z(p, u, v, z), true);
        case TunnelFloor:
            return lava_paint(p, pick(kFloorPalette, p.floor_col.at(u, v, 0) * 1.4f), u, v, z);
        case Pillar:
            return lava_paint(p, pick(kPillarPalette, p.low_col.at(u, v, z) * 1.4f), u, v, z);
        case Gold:
            return kGoldPalette[hash3(u, v, z, p.seed + 23u) % 3u];
        case Wall:
            if (z <= p.floor + 3 && z <= p.floor_at(u, v) + 3) return lava_paint(p, pick(kFloorPalette, p.low_col.at(u, v, z) * 1.4f), u, v, z);
            if (z <= -kHoleDepth + 3 && z >= -kHoleDepth - 2) return lava_paint(p, pick(kFloorPalette, p.low_col.at(u, v, z) * 1.4f), u, v, z);
            return lava_paint(p, pick(kWallPalette, p.wall_col.at(u, v, z) * 1.4f), u, v, z);
        default:
            return {0, 0, 0};
    }
}

// color_of for the cells of one column: a floor's colour (the same for both its layers) is worked out once.
struct Tints {
    const Plan& p;
    int u = 0, v = 0;
    int floor_z = 0;
    bool ready = false;
    Rgb floor_c = {0, 0, 0};
    explicit Tints(const Plan& plan) : p(plan) {}
    void reset(int cu, int cv) { u = cu, v = cv, ready = false; }
    Rgb operator()(Cell c, int z) {
        if (c != Floor) return color_of(p, c, u, v, z);
        const int fz = floor_read_z(p, u, v, z);
        if (!ready || fz != floor_z) floor_c = color_of(p, c, u, v, z), floor_z = fz, ready = true;
        return floor_c;
    }
};

inline uint8_t type_of(Cell c) {
    switch (c) {
        case Air: return kAirBlock;
        case Gold: return kKindSolid;
        default: return kKindRock;
    }
}

}  // namespace detail

// The turn of a den at column (ax, ay): one that keeps the hood's columns (kHoodSideU, kHoodBackV, kHoodFrontV) inside the anchor's
// zone, picked by the seed among those that do. `*refused` true when none does (the anchor lies near a zone's edge).
inline int hood_turn(int32_t ax, int32_t ay, uint32_t seed, bool* refused) {
    const int32_t zx = int32_t(std::floor(double(ax) / kZoneSide)) * kZoneSide, zy = int32_t(std::floor(double(ay) / kZoneSide)) * kZoneSide;
    const int us[2] = {-int(std::ceil(kHoodSideU)), int(std::ceil(kHoodSideU))};
    const int vs[2] = {int(std::floor(kHoodBackV)), int(std::ceil(kHoodFrontV))};
    int fits[4], n = 0;
    for (int r = 0; r < 4; ++r) {
        bool ok = true;
        for (int i = 0; i < 2 && ok; ++i)
            for (int j = 0; j < 2 && ok; ++j) {
                int32_t x, y;
                turn(r, us[i], vs[j], x, y);
                x += ax, y += ay;
                ok = x >= zx && x < zx + kZoneSide && y >= zy && y < zy + kZoneSide;
            }
        if (ok) fits[n++] = r;
    }
    const uint32_t h = mix32(seed ^ 0x707u);
    *refused = n == 0;
    return n ? fits[h % uint32_t(n)] : int(h & 3u);
}

// The den's layout at an anchor block, without its cells: the turn, the chamber, the cave's path, the room's size and place, the
// pillars, the heaps of gold, the lights and the hood's size. Cheap (no cells), so the client can ask for it when it meets a den.
// Deterministic: the same anchor gives the same layout on every build and side.
inline Plan make_layout(int32_t ax, int32_t ay, int32_t az) {
    using namespace detail;
    constexpr float kPi = 3.14159265f;
    Plan p;
    p.anchor[0] = ax, p.anchor[1] = ay, p.anchor[2] = az;
    p.seed = den_seed(ax, ay);
    p.rot = hood_turn(ax, ay, p.seed, &p.refused);
    p.black = den_is_black(p.seed);
    auto roll = [&](uint32_t salt) { return unit(mix32(p.seed ^ (salt * 0x9E3779B9u))); };   // 0 to 1
    p.rx = kRadiusXYMin + (kRadiusXYMax - kRadiusXYMin) * roll(1);
    p.ry = kRadiusXYMin + (kRadiusXYMax - kRadiusXYMin) * roll(2);
    p.rz = kRadiusZMin + (kRadiusZMax - kRadiusZMin) * roll(3);
    p.floor = -(kHoleDepth + kCaveDrop);
    auto radius_at = [&](float a) {   // the room's ellipse radius toward angle a
        const float ca = std::cos(a), sa = std::sin(a);
        return 1.0f / std::sqrt(ca * ca / (p.rx * p.rx) + sa * sa / (p.ry * p.ry));
    };
    // the hood's size
    p.hood_r = kHoodRMin + (kHoodRMax - kHoodRMin) * roll(80);
    p.hood_h = kHoodHMin + (kHoodHMax - kHoodHMin) * roll(81);
    p.hood_shell = kHoodShellMin + (kHoodShellMax - kHoodShellMin) * roll(82);
    p.open_half = kOpenHalfMin + (kOpenHalfMax - kOpenHalfMin) * roll(83);
    p.open_high = kOpenHighMin + (kOpenHighMax - kOpenHighMin) * roll(84);
    // the chamber: behind the hole's foot
    p.ch_r = kChamberRMin + (kChamberRMax - kChamberRMin) * roll(85);
    p.ch_u = 0.0f;
    p.ch_v = hole_axis_v(float(-kHoleDepth)) - kChamberBack;
    p.ch_cz = float(-kHoleDepth) + kFloorCut * kChamberRZ;

    // the cave's path from the chamber: straight back, a half turn toward +v, then swinging side to side as it goes down
    {
        const float side = roll(9) < 0.5f ? -1.0f : 1.0f;   // which way it turns
        const float bend = (kBendMin + (kBendMax - kBendMin) * roll(6)) * (roll(4) < 0.5f ? -1.0f : 1.0f);
        const float wave = kBendWaveMin + (kBendWaveMax - kBendWaveMin) * roll(7), phase = roll(8) * 2.0f * kPi;
        const int turn_len = int(std::lround(kPi * kTurnRadius));
        p.turn_end = kStraight + turn_len;
        float u = p.ch_u, v = p.ch_v, down = 0, heading = -kPi / 2.0f;
        int level = -1;   // samples left at the bottom
        for (int s = 0; s < 4096; ++s) {
            if (s > 0) {
                if (s <= kStraight) {
                    heading = -kPi / 2.0f;
                } else if (s <= p.turn_end) {   // half round at an even rate, so its radius is kTurnRadius
                    heading = -kPi / 2.0f + side * kPi * float(s - kStraight) / float(turn_len);
                } else {
                    const float t = float(s - p.turn_end);
                    const float ramp = smooth(std::clamp(t / 24.0f, 0.0f, 1.0f));
                    heading = kPi / 2.0f + ramp * (bend * std::sin(2.0f * kPi * t / wave + phase) + 0.18f * noise3(float(s) / 28.0f, 0.5f, 0.5f, p.seed + 41u));
                }
                u += std::cos(heading), v += std::sin(heading);
            }
            PathPt q;
            q.u = u, q.v = v;
            const float half = 0.5f * (kCaveHalfMin + kCaveHalfMax) + 0.5f * (kCaveHalfMax - kCaveHalfMin) * 1.4f * noise3(float(s) / 30.0f, 1.5f, 0.5f, p.seed + 42u);
            const float high = 0.5f * (kCaveHighMin + kCaveHighMax) + 0.5f * (kCaveHighMax - kCaveHighMin) * 1.4f * noise3(float(s) / 34.0f, 2.5f, 0.5f, p.seed + 43u);
            q.half = std::clamp(half, kCaveHalfMin, kCaveHalfMax);
            q.high = std::clamp(high, kCaveHighMin, kCaveHighMax);
            q.rough = 1.0f;
            if (level < 0)
                down += std::clamp(kSlope * (1.0f + 0.6f * noise3(float(s) / 36.0f, 3.5f, 0.5f, p.seed + 44u)), kSlopeMin, kSlopeMax) *
                        smooth(std::clamp(float(s + 1) / float(kSlopeIn), 0.0f, 1.0f));
            q.floor = -kHoleDepth - std::min(kCaveDrop, int(down));
            p.path.push_back(q);
            if (level < 0 && q.floor == p.floor && s > p.turn_end) level = kTunnelLevel, p.steps_end = s;
            if (level >= 0 && level-- == 0) break;
        }
        // the room: its near wall at floor height lies past the path's end even where the noise pushes it out. Where the room would
        // come within kRoomClear of the hole or the chamber, the path goes on level until it does not.
        const float reach_in = std::sqrt(1.0f - kFloorCut * kFloorCut) * (1.0f + kWallNoise);
        const float ca = std::cos(heading), sa = std::sin(heading), r = radius_at(heading);
        p.cz = float(p.floor) + kFloorCut * p.rz;
        auto clashes = [&](float cu, float cv) {
            const float m = 1.0f + kWallNoise, gu = p.rx * m + float(kShell) + kRoomClear, gv = p.ry * m + float(kShell) + kRoomClear,
                        gz = p.rz * m + float(kShell) + kRoomClear;
            auto in_room_box = [&](float u, float v, float z, float pad) {
                const float du = (u - cu) / (gu + pad), dv = (v - cv) / (gv + pad), dz = (z - p.cz) / (gz + pad);
                return room_d2(du * du + dv * dv, dz) < 1.0f;   // the room's shape (room_d2); the hole's and the chamber's are ellipsoids too, kept clear of it
            };
            for (int z = -kHoleDepth; z <= 0; z += 3)
                if (in_room_box(0.0f, hole_axis_v(float(z)), float(z), kHoleRadius * kHoleStretch)) return true;
            return in_room_box(p.ch_u, p.ch_v, p.ch_cz, p.ch_r * (1.0f + kWallNoise));
        };
        for (int k = 0; k < 200; ++k) {
            if (!clashes(u + ca * (r * reach_in + 1.0f), v + sa * (r * reach_in + 1.0f))) break;
            PathPt q = p.path.back();
            u += ca, v += sa;
            q.u = u, q.v = v;
            p.path.push_back(q);
        }
        p.cu = u + ca * (r * reach_in + 1.0f);
        p.cv = v + sa * (r * reach_in + 1.0f);
        p.way_in = heading + kPi;
        // and the path goes on into the room, level, until well inside its wall
        const PathPt last = p.path.back();
        for (int k = 1; k <= int(r * 0.55f); ++k) {
            PathPt q = last;
            q.u = u + ca * float(k), q.v = v + sa * float(k);
            p.path.push_back(q);
        }
        p.tunnel_end = int(p.path.size()) - 1;
    }

    // pillars at half the radius, the first half a step off the way in so none stands in front of the cave
    const float step = 2.0f * kPi / float(kPillars);
    const float a0 = p.way_in + step * 0.5f + (roll(5) - 0.5f) * step * 0.3f;
    for (int i = 0; i < kPillars; ++i) {
        const float a = a0 + step * float(i);
        const float d = std::max(kBedRadius + kPillarFlare + 2.0f, kPillarAt * radius_at(a) * (1.0f + (roll(10 + uint32_t(i)) - 0.5f) * 0.16f));
        p.pillars.push_back({p.cu + d * std::cos(a), p.cv + d * std::sin(a)});
    }
    // gap i lies between pillars i and i + 1; gap kPillars - 1 is the way in
    p.gap0 = a0 + step * 0.5f;

    // the heaps of gold: kHoards of the other gaps, picked by the seed, near the wall
    {
        int order[kPillars - 1];
        for (int i = 0; i < kPillars - 1; ++i) order[i] = i;
        std::sort(order, order + kPillars - 1, [&](int a, int b) { return mix32(p.seed ^ (0x60D0u + uint32_t(a))) < mix32(p.seed ^ (0x60D0u + uint32_t(b))); });
        std::sort(order, order + kHoards);
        for (int k = 0; k < kHoards; ++k) {
            const int g = order[k];
            const float a = p.gap0 + step * float(g) + (roll(40 + uint32_t(g)) - 0.5f) * step * 0.25f;
            const float d = kHoardAt * radius_at(a) * (1.0f + (roll(50 + uint32_t(g)) - 0.5f) * 0.1f);
            Hoard h;
            h.u = p.cu + d * std::cos(a), h.v = p.cv + d * std::sin(a);
            h.radius = kHoardRadiusMin + (kHoardRadiusMax - kHoardRadiusMin) * roll(60 + uint32_t(g));
            h.height = kHoardHeightMin + (kHoardHeightMax - kHoardHeightMin) * roll(70 + uint32_t(g));
            h.gap = g;
            p.hoards.push_back(h);
        }
    }

    // the lights: one in the chamber, one near the top of the hole, then along the cave; over the bed, the dragon's; one in each gap between pillars, gold where a
    // heap is. With the room's radius each reaches the whole room, so the room needs no more (kGlowOverlap).
    auto glow = [&](float u, float v, float z, float radius, GlowKind kind, float r, float g, float b) {
        Glow l;
        p.world_f(u, v, z, l.pos);
        l.radius = radius, l.color[0] = r, l.color[1] = g, l.color[2] = b, l.kind = kind;
        p.glows.push_back(l);
    };
    auto cell_glow = [&](int u, int v, int z, float radius = kTunnelGlowRadius) {   // in the middle of a cell
        int32_t w[3];
        p.world(u, v, z, w);
        Glow l;
        for (int k = 0; k < 3; ++k) l.pos[k] = double(w[k]) + 0.5;
        l.radius = radius, l.color[0] = 0.8f, l.color[1] = 0.55f, l.color[2] = 0.34f, l.kind = GlowTunnel;
        p.glows.push_back(l);
    };
    cell_glow(int(std::lround(p.ch_u)), int(std::lround(p.ch_v)), -kHoleDepth + 9);
    cell_glow(0, int(std::lround(hole_axis_v(float(kHoleGlowZ)))), kHoleGlowZ, kHoleGlowRadius);   // the entrance hole
    for (int s = kGlowStep; s < p.steps_end + kTunnelLevel; s += kGlowStep) {   // over the path's middle
        const PathPt& q = p.path[size_t(s)];
        cell_glow(int(std::lround(q.u)), int(std::lround(q.v)), q.floor + int(q.high * 0.6f));
    }
    const int bed = p.floor_at(int(std::lround(p.cu)), int(std::lround(p.cv)));
    glow(p.cu, p.cv, float(bed + 18) + 0.5f, kDragonGlowRadius, GlowDragon, 1.32f, 0.9f, 0.576f);
    for (int g = 0; g < kPillars; ++g) {
        const float a = p.gap0 + step * float(g), d = 0.62f * radius_at(a);
        const float gu = p.cu + d * std::cos(a), gv = p.cv + d * std::sin(a);
        const float z = float(p.floor_at(int(std::lround(gu)), int(std::lround(gv))) + 14);
        const bool gold = std::any_of(p.hoards.begin(), p.hoards.end(), [&](const Hoard& h) { return h.gap == g; });
        if (gold) glow(gu, gv, z, kGoldGlowRadius, GlowRoom, 1.32f, 0.948f, 0.432f);   // as strong as the dragon's, gold-tinted
        else glow(gu, gv, z, kRoomGlowRadius, GlowRoom, 0.084f, 0.056f, 0.042f);   // dim: the walls stay dark
    }

    // the piece's lowest corner: the turned box's smallest corner
    int32_t a[3], b[3];
    p.world(kMouthU0, kMouthV0, 0, a);
    p.world(kMouthU0 + kMouthW - 1, kMouthV0 + kMouthD - 1, 0, b);
    for (int k = 0; k < 3; ++k) p.mouth_pos[k] = std::min(a[k], b[k]);
    return p;
}

// The whole den under kNeck at an anchor block: make_layout, then its cells, fills and recolours. Deterministic as make_layout is.
// The world blocks of a full plan's visible gold (make_plan: make_layout has no cells), x, y, z in turn. Gold with no air beside it is
// inside the ridge and never drawn, and a set of emtweaks:metal holds 16384 blocks.
inline std::vector<int32_t> gold_blocks(const Plan& p) {
    std::vector<int32_t> out;
    if (p.cells.empty()) return out;
    for (int v = p.v0; v < p.v0 + p.nv; ++v)
        for (int u = p.u0; u < p.u0 + p.nu; ++u)
            for (int z = p.z0; z < p.z0 + p.nz; ++z) {
                if (p.cells[p.index(u, v, z)] != Gold) continue;
                if (p.at(u + 1, v, z) != Air && p.at(u - 1, v, z) != Air && p.at(u, v + 1, z) != Air && p.at(u, v - 1, z) != Air &&
                    p.at(u, v, z + 1) != Air && p.at(u, v, z - 1) != Air)
                    continue;
                int32_t w[3];
                p.world(u, v, z, w);
                out.insert(out.end(), w, w + 3);
            }
    return out;
}

// A coin (a mesh pile) covers 2 x 2 blocks, on some of the places that can hold it. x and y are the
// place's lowest world block, so its middle is x + 1, y + 1; z is the height of the four tops it stands on.
// yaw is one of the four quarter turns about the vertical (radians), scale the pile's width in blocks.
struct Coin {
    int32_t x, y, z;
    float yaw;
    float scale;
};
constexpr float kCoinScaleMin = 1.87f, kCoinScaleMax = 2.2f;
constexpr uint32_t kCoinChance = 20;   // percent of the places on the gold that get a pile
constexpr uint32_t kCoinStoneChance = 20;   // percent of the places on the stone beside the gold that get a pile

// The five pile models (assets/models/den-coin-pile-a..e.cub, 20x20 voxels = one block) and the game's
// own skeleton head that pile e is drawn with. The head is not in the mod (a game file): its slot is looked up by the vanilla id.
// Pile e has a seat for it: the head turned half a turn about z, head voxel (x, y, z) at pile voxel (18 - x, 18 - y, 4 + z), 1 voxel = 1 voxel.
constexpr int kPileCount = 5;
constexpr const char* kPileFiles[kPileCount] = {"den-coin-pile-a.cub", "den-coin-pile-b.cub", "den-coin-pile-c.cub", "den-coin-pile-d.cub",
                                                "den-coin-pile-e.cub"};
constexpr int kPileWithHead = 4;                                  // index of pile e
constexpr uint32_t kPileShare[kPileCount] = {40, 10, 30, 10, 10};   // percent of the piles that are a, b, c, d, e
constexpr const char* kSkullModelId = "cubeworld:skeleton-head";  // the game's skeleton head (kyubu:models)
inline std::string pile_id(int i) {   // "draconix:den-coin-pile-a" (the file name without ".cub")
    const std::string f = kPileFiles[i];
    return "draconix:" + f.substr(0, f.size() - 4);
}
// Which pile stands at a place, by kPileShare: from the cell, so it is the same on every client.
inline int coin_kind(const Coin& c) {
    uint32_t h = uint32_t(c.x) * 0x9E3779B1u ^ uint32_t(c.y) * 0x85EBCA6Bu ^ uint32_t(c.z) * 0xC2B2AE35u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    uint32_t roll = (h ^ (h >> 13)) % 100u;
    for (int i = 0; i < kPileCount - 1; ++i) {
        if (roll < kPileShare[i]) return i;
        roll -= kPileShare[i];
    }
    return kPileCount - 1;
}

// A pile on the 2 x 2 columns from (u, v), standing on local height z.
inline Coin coin_at(const Plan& p, int u, int v, int z) {
    int32_t a[3], b[3];
    p.world(u, v, z, a);
    p.world(u + 1, v + 1, z, b);
    const uint32_t h = hash3(u, v, z, p.seed + 41u);
    Coin c;
    c.x = std::min(a[0], b[0]), c.y = std::min(a[1], b[1]), c.z = a[2];
    c.yaw = float((h >> 8) & 3u) * (6.2831853f / 4.0f);
    c.scale = kCoinScaleMin + (kCoinScaleMax - kCoinScaleMin) * float((h >> 16) & 0xFFFFu) / 65535.0f;
    return c;
}

// Every place a pile can stand on the gold: 2 x 2 columns that end in gold at one height, with air over all four. Taken in scan order at any
// position, and no two places share a column. A full plan only (make_layout has no cells). `local` (may be NULL) gets each place's u, v.
inline std::vector<Coin> coin_places(const Plan& p, std::vector<std::array<int, 2>>* local = nullptr) {
    std::vector<Coin> out;
    if (p.cells.empty()) return out;
    auto gold_top = [&](int u, int v) {   // the column's top gold block with air over it, or INT32_MIN
        const int fa = p.floor_at(u, v);
        int z = fa + 1;
        while (p.at(u, v, z) == Gold) ++z;
        return z > fa + 1 && p.at(u, v, z) == Air ? z - 1 : INT32_MIN;
    };
    const size_t nu = size_t(p.nu);
    std::vector<int> top(nu * size_t(p.nv));
    for (int v = 0; v < p.nv; ++v)
        for (int u = 0; u < p.nu; ++u) top[size_t(v) * nu + size_t(u)] = gold_top(p.u0 + u, p.v0 + v);
    std::vector<uint8_t> taken(top.size(), 0);
    for (int v = p.v0; v < p.v0 + p.nv - 1; ++v) {
        for (int u = p.u0; u < p.u0 + p.nu - 1; ++u) {
            const size_t i = size_t(v - p.v0) * nu + size_t(u - p.u0);
            const size_t cols[4] = {i, i + 1, i + nu, i + nu + 1};
            const int low = top[i];
            if (low == INT32_MIN || top[cols[1]] != low || top[cols[2]] != low || top[cols[3]] != low) continue;
            if (taken[cols[0]] || taken[cols[1]] || taken[cols[2]] || taken[cols[3]]) continue;
            for (size_t k : cols) taken[k] = 1;
            out.push_back(coin_at(p, u, v, low));
            if (local) local->push_back({u, v});
        }
    }
    return out;
}

// Every place a pile can stand on the stone beside the gold: 2 x 2 floor columns at one height with air over all four, one side touching a
// column of gold. Off the dragon's bed and out of the way in. Taken in scan order, no two sharing a column; `local` as in coin_places.
inline std::vector<Coin> coin_stone_places(const Plan& p, std::vector<std::array<int, 2>>* local = nullptr) {
    std::vector<Coin> out;
    if (p.cells.empty()) return out;
    const float in_u = std::cos(p.way_in), in_v = std::sin(p.way_in);
    auto stone_top = [&](int u, int v) {   // the column's floor block with air over it, where a pile may stand, or INT32_MIN
        const int fa = p.floor_at(u, v);
        if (p.at(u, v, fa) != Floor || p.at(u, v, fa + 1) != Air) return INT32_MIN;
        const float du = float(u) - p.cu, dv = float(v) - p.cv;
        if (du * du + dv * dv < (kBedRadius + 2.0f) * (kBedRadius + 2.0f)) return INT32_MIN;
        if (du * in_u + dv * in_v > 0.0f && std::fabs(du * in_v - dv * in_u) <= kRidgeOpening) return INT32_MIN;
        return fa;
    };
    auto has_gold = [&](int u, int v) { return p.at(u, v, p.floor_at(u, v) + 1) == Gold; };
    const size_t nu = size_t(p.nu);
    std::vector<int> top(nu * size_t(p.nv));
    for (int v = 0; v < p.nv; ++v)
        for (int u = 0; u < p.nu; ++u) top[size_t(v) * nu + size_t(u)] = stone_top(p.u0 + u, p.v0 + v);
    std::vector<uint8_t> taken(top.size(), 0);
    for (int v = p.v0; v < p.v0 + p.nv - 1; ++v) {
        for (int u = p.u0; u < p.u0 + p.nu - 1; ++u) {
            const size_t i = size_t(v - p.v0) * nu + size_t(u - p.u0);
            const size_t cols[4] = {i, i + 1, i + nu, i + nu + 1};
            const int low = top[i];
            if (low == INT32_MIN || top[cols[1]] != low || top[cols[2]] != low || top[cols[3]] != low) continue;
            if (taken[cols[0]] || taken[cols[1]] || taken[cols[2]] || taken[cols[3]]) continue;
            if (!has_gold(u - 1, v) && !has_gold(u - 1, v + 1) && !has_gold(u + 2, v) && !has_gold(u + 2, v + 1) && !has_gold(u, v - 1) &&
                !has_gold(u + 1, v - 1) && !has_gold(u, v + 2) && !has_gold(u + 1, v + 2))
                continue;
            for (size_t k : cols) taken[k] = 1;
            out.push_back(coin_at(p, u, v, low));
            if (local) local->push_back({u, v});
        }
    }
    return out;
}

// The coins of a full plan: kCoinChance percent of the places on the gold and kCoinStoneChance of those beside it, rolled per place. Pure in
// the plan, so the server and every client list the same coins from the seed; nothing is sent over the network.
inline std::vector<Coin> coin_list(const Plan& p) {
    std::vector<Coin> out;
    auto roll = [&](const std::vector<Coin>& places, const std::vector<std::array<int, 2>>& local, uint32_t salt, uint32_t chance) {
        for (size_t i = 0; i < places.size(); ++i)
            if (hash3(local[i][0], local[i][1], places[i].z, p.seed + salt) % 100u < chance) out.push_back(places[i]);
    };
    std::vector<std::array<int, 2>> on_gold, on_stone;
    const std::vector<Coin> gold = coin_places(p, &on_gold), stone = coin_stone_places(p, &on_stone);
    roll(gold, on_gold, 43u, kCoinChance);
    roll(stone, on_stone, 45u, kCoinStoneChance);
    return out;
}

// How many threads a plan's rows are coloured on: at most four, and one where the math is x87 (a new thread has its own precision).
inline int plan_parts(int rows) {
#if defined(__SSE2_MATH__)
    const int cores = int(std::thread::hardware_concurrency());
    return std::clamp(std::min(cores, rows), 1, 4);
#else
    (void)rows;
    return 1;
#endif
}

// f(0) to f(parts - 1), each on its own thread (f(0) on this one). A thread that cannot be started does its part here.
template <class F>
void run_parts(int parts, const F& f) {
    std::vector<std::thread> threads;
    threads.reserve(size_t(parts));
    std::vector<int> here;
    for (int k = 1; k < parts; ++k) {
        try {
            threads.emplace_back([&f, k] { f(k); });
        } catch (const std::system_error&) {
            here.push_back(k);
        }
    }
    f(0);
    for (int k : here) f(k);
    for (std::thread& t : threads) t.join();
}

// The den's footprint: a radius from the anchor column, in blocks, that holds every block the den writes. It is built from
// the parts of make_plan's box (the room, the cave round its path, the chamber, the hole from its foot to kNeck) and the hood (out to
// kHoodFrontV), each as the distance of its centre plus its widest radius, so it never falls short. kArea, the most of any den
// (draconix_tests), is placement.area of den.structure.toml: the loader widens the dungeon's area to it, so the quest shows over
// the whole den.
inline float footprint(const Plan& p) {
    using namespace detail;
    const float side = 1.0f + kWallNoise;
    auto out_to = [](float u, float v, float r) { return std::sqrt(u * u + v * v) + r; };
    float f = out_to(p.cu, p.cv, std::max(p.rx, p.ry) * side + float(kShell) + 2.0f);
    const float around = kCaveHalfMax * (1.0f + kCaveRough) + float(kShell) + 3.0f;
    for (const PathPt& q : p.path) f = std::max(f, out_to(q.u, q.v, around));
    f = std::max(f, out_to(p.ch_u, p.ch_v, p.ch_r * side + float(kShell) + 2.0f));
    const float hu = kHoleRadius * (1.0f + kHoleRough) + float(kShell) + 2.0f;
    for (const float z : {float(-kHoleDepth), float(kNeck)}) f = std::max(f, out_to(0.0f, hole_axis_v(z), hu * kHoleStretch));
    return std::max(f, out_to(0.0f, kHoodFrontV, p.hood_r + p.hood_shell));
}

inline Plan make_plan(int32_t ax, int32_t ay, int32_t az) {
    using namespace detail;
    Plan p = make_layout(ax, ay, az);

    // the box of cells: the room, the cave, the chamber and the hole up to kNeck
    const float side = 1.0f + kWallNoise;
    float umin = p.cu - p.rx * side - float(kShell) - 2.0f, umax = p.cu + p.rx * side + float(kShell) + 2.0f;
    float vmin = p.cv - p.ry * side - float(kShell) - 2.0f, vmax = p.cv + p.ry * side + float(kShell) + 2.0f;
    const float around = kCaveHalfMax * (1.0f + kCaveRough) + float(kShell) + 3.0f;
    for (const PathPt& q : p.path)
        umin = std::min(umin, q.u - around), umax = std::max(umax, q.u + around), vmin = std::min(vmin, q.v - around), vmax = std::max(vmax, q.v + around);
    const float ch = p.ch_r * side + float(kShell) + 2.0f, hu = kHoleRadius * (1.0f + kHoleRough) + float(kShell) + 2.0f;
    umin = std::min({umin, p.ch_u - ch, -hu}), umax = std::max({umax, p.ch_u + ch, hu});
    vmin = std::min({vmin, p.ch_v - ch, hole_axis_v(float(-kHoleDepth)) - hu * kHoleStretch});
    vmax = std::max({vmax, p.ch_v + ch, hole_axis_v(float(kNeck)) + hu * kHoleStretch});
    p.u0 = int(std::floor(umin)), p.nu = int(std::ceil(umax)) - p.u0 + 1;
    p.v0 = int(std::floor(vmin)), p.nv = int(std::ceil(vmax)) - p.v0 + 1;
    p.z0 = p.floor - 2 - int(std::ceil(kFloorDip));
    const int top = std::max({int(std::ceil(p.cz + p.rz * side)) + kShell + 2, int(std::ceil(p.ch_cz + kChamberRZ * side)) + kShell + 2,
                              -kHoleDepth + int(std::ceil(kCaveHighMax + kCaveBump)) + kShell + 3, kNeck + kShell});
    p.nz = top - p.z0;
    p.cells.assign(size_t(p.nu) * size_t(p.nv) * size_t(p.nz), Keep);
    const size_t ncols = size_t(p.nu) * size_t(p.nv);
    p.tun_lo.assign(ncols, kNone), p.tun_hi.assign(ncols, kNone);
    {
        std::vector<int16_t> floors(ncols);
        for (int v = p.v0; v < p.v0 + p.nv; ++v)
            for (int u = p.u0; u < p.u0 + p.nu; ++u) floors[p.col(u, v)] = int16_t(p.floor_at(u, v));
        p.floor_tab = std::move(floors);
    }
    p.wall_big.make(p.seed + 11u, 18.0f, 18.0f, 14.0f, p.u0, p.v0, p.z0, p.nu, p.nv, p.nz);
    p.wall_small.make(p.seed + 12u, 7.0f, 7.0f, 7.0f, p.u0, p.v0, p.z0, p.nu, p.nv, p.nz);
    p.cave_wall.make(p.seed + 13u, 5.0f, 5.0f, 1.0f, p.u0, p.v0, 0, p.nu, p.nv, 1);
    p.cave_roof.make(p.seed + 14u, 4.0f, 4.0f, 1.0f, p.u0, p.v0, 0, p.nu, p.nv, 1);
    {   // the hole's wall noise: its own small box (it reaches over kNeck, where shape_zone asks for it)
        const int hu0 = -int(std::ceil(hu)), hv0 = int(std::floor(hole_axis_v(float(-kHoleDepth)) - hu * kHoleStretch));
        const int hv1 = int(std::ceil(hole_axis_v(float(kNeckMost)) + hu * kHoleStretch));
        p.hole_n.make(p.seed + 15u, 4.0f, 4.0f, 4.0f, hu0, hv0, -kHoleDepth - 2, 2 * int(std::ceil(hu)) + 1, hv1 - hv0 + 1, kHoleDepth + kNeckMost + 4);
    }
    p.floor_col.make(p.seed + 21u, 3.0f, 3.0f, 1.0f, p.u0, p.v0, 0, p.nu, p.nv, 1);
    p.low_col.make(p.seed + 24u, 3.0f, 3.0f, 3.0f, p.u0, p.v0, p.z0, p.nu, p.nv, p.nz);
    p.wall_col.make(p.seed + 25u, 5.0f, 5.0f, 4.0f, p.u0, p.v0, p.z0, p.nu, p.nv, p.nz);

    // 1. the cave's cut, column by column: each path block cuts a round stamp, from its floor up to a rounded roof
    auto widen = [&](int u, int v, int lo, int hi) {
        if (!p.in_cols(u, v) || hi < lo) return;
        const size_t c = p.col(u, v);
        p.tun_lo[c] = p.tun_lo[c] == kNone ? int16_t(lo) : std::min<int16_t>(p.tun_lo[c], int16_t(lo));
        p.tun_hi[c] = p.tun_hi[c] == kNone ? int16_t(hi) : std::max<int16_t>(p.tun_hi[c], int16_t(hi));
    };
    for (size_t s = 0; s < p.path.size(); ++s) {
        const PathPt& q = p.path[s];
        const float reach = q.half * (1.0f + kCaveRough) + 1.0f;
        for (int v = int(std::floor(q.v - reach)); v <= int(std::ceil(q.v + reach)); ++v)
            for (int u = int(std::floor(q.u - reach)); u <= int(std::ceil(q.u + reach)); ++u) {
                if (!p.in_cols(u, v)) continue;
                const float d = dist(float(u) - q.u, float(v) - q.v);
                const float h = q.half * (1.0f + kCaveRough * q.rough * p.cave_wall.at(u, v, 0));
                if (d > h) continue;
                const float x = d / h, wall = q.high * kCaveWall;
                const float roof = float(q.floor) + wall + (q.high - wall) * std::sqrt(std::max(0.0f, 1.0f - x * x)) + kCaveBump * q.rough * p.cave_roof.at(u, v, 0);
                widen(u, v, q.floor + 1, int(std::lround(roof)));
            }
    }
    for (int v = p.v0; v < p.v0 + p.nv; ++v)
        for (int u = p.u0; u < p.u0 + p.nu; ++u) {
            const size_t c = p.col(u, v);
            if (p.tun_lo[c] == kNone) continue;
            const int za = std::max(int(p.tun_lo[c]), p.z0), zb = std::min(int(p.tun_hi[c]), p.z0 + p.nz - 1);
            for (int z = za; z <= zb; ++z) p.cells[p.index(u, v, z)] = Air;
        }

    // 2. the room, tested only where a column's z can reach it, with its floor: two layers under every column it cuts just over
    // floor_at
    const float hi = 1.0f + kWallNoise;
    for (int v = p.v0; v < p.v0 + p.nv; ++v)
        for (int u = p.u0; u < p.u0 + p.nu; ++u) {
            const float du = (float(u) - p.cu) / p.rx, dv = (float(v) - p.cv) / p.ry, duv = du * du + dv * dv;
            if (duv >= hi * hi) continue;
            const float zr = p.rz * std::sqrt(hi * hi - duv);                          // under the centre: the ellipsoid's
            const float zu = p.rz * std::sqrt(std::sqrt(hi * hi * hi * hi - duv * duv));   // over it: room_d2's
            const int fa = p.floor_at(u, v);
            const int za = std::max(fa + 1, int(std::floor(p.cz - zr)) - 1);
            const int zb = std::min(p.z0 + p.nz - 1, int(std::ceil(p.cz + zu)) + 1);
            bool floor_cut = false, blended = false;
            Field::Column big, small;
            const float lo = 1.0f - kWallNoise;
            for (int z = za; z <= zb; ++z) {   // in_room, with the wall noise blended once for the column
                const float dz = (float(z) - p.cz) / p.rz, d2 = room_d2(duv, dz);
                if (d2 >= hi * hi) continue;
                if (d2 >= lo * lo) {
                    if (!blended) {
                        p.wall_big.column(u, v, za, zb, big);
                        p.wall_small.column(u, v, za, zb, small);
                        blended = true;
                    }
                    if (!room_edge(d2, p.wall_big.at(big, z), p.wall_small.at(small, z))) continue;
                }
                p.cells[p.index(u, v, z)] = Air;
                floor_cut = floor_cut || z == fa + 1;
            }
            if (floor_cut) {
                p.set(u, v, fa, Floor);
                p.set(u, v, fa - 1, Floor);
            }
        }

    // 3. the hole up to kNeck and the chamber at its foot, with the chamber's floor (two layers) under every column either cuts
    // just over it
    {
        const int ua = std::max(p.u0, int(std::floor(std::min(-hu, p.ch_u - ch)))), ub = std::min(p.u0 + p.nu - 1, int(std::ceil(std::max(hu, p.ch_u + ch))));
        const int va = std::max(p.v0, int(std::floor(std::min(p.ch_v - ch, hole_axis_v(float(-kHoleDepth)) - hu * kHoleStretch))));
        const int vb = std::min(p.v0 + p.nv - 1, int(std::ceil(hole_axis_v(float(kNeck)) + hu * kHoleStretch)));
        for (int v = va; v <= vb; ++v)
            for (int u = ua; u <= ub; ++u) {
                bool floor_cut = false;
                for (int z = -kHoleDepth + 1; z < kNeck; ++z) {
                    if (!in_hole(p, u, v, z) && !in_chamber(p, u, v, z)) continue;
                    p.cells[p.index(u, v, z)] = Air;
                    floor_cut = floor_cut || z == -kHoleDepth + 1;
                }
                for (int z = -kHoleDepth - 1; floor_cut && z <= -kHoleDepth; ++z)   // not where the cave dips under the floor
                    if (p.at(u, v, z) == Keep) p.set(u, v, z, Floor);
            }
    }

    // 4. thick round pillars, flared at the foot and the top, from the floor to the roof
    for (const Spot& pl : p.pillars) {
        const int pu = int(std::lround(pl.u)), pv = int(std::lround(pl.v)), r = int(std::ceil(kPillarFlare));
        for (int v = pv - r; v <= pv + r; ++v)
            for (int u = pu - r; u <= pu + r; ++u) {
                const float d = dist(float(u) - pl.u, float(v) - pl.v);
                if (d > kPillarFlare) continue;
                const int fa = p.floor_at(u, v);
                int high = fa;   // the column's highest cut cell
                for (int z = fa + 1; z < p.z0 + p.nz; ++z)
                    if (p.at(u, v, z) == Air) high = z;
                const bool core = d <= kPillarCore;
                const int foot = core ? 0 : 1 + int(float(kPillarFoot - 1) * (kPillarFlare - d) / (kPillarFlare - kPillarCore) + 0.5f);
                for (int z = fa + 1; z <= high; ++z) {
                    if (p.at(u, v, z) != Air) continue;
                    if (core || z <= fa + foot || z > high - foot) p.set(u, v, z, Pillar);
                }
            }
    }

    // 5. gold: one ridge round the room, highest along its crest and open at the way in, all in one piece; never on a pillar's foot
    auto near_pillar = [&](int bu, int bv) {
        for (const Spot& pl : p.pillars)
            if (dist(float(bu) - pl.u, float(bv) - pl.v) <= kPillarFlare + 5.0f) return true;   // room to stand behind a pillar
        return false;
    };
    auto off_bed = [&](int bu, int bv) {
        const float du = float(bu) - p.cu, dv = float(bv) - p.cv;
        return du * du + dv * dv >= (kBedRadius + 1.0f) * (kBedRadius + 1.0f);
    };
    const float in_u = std::cos(p.way_in), in_v = std::sin(p.way_in);
    auto opening_off = [&](float du, float dv) {   // blocks past the way in's opening; negative inside it. Behind the bed there is no opening.
        if (du * in_u + dv * in_v <= 0.0f) return kRidgeEase;
        return std::fabs(du * in_v - dv * in_u) - kRidgeOpening;
    };
    auto nearest_hoard = [&](int u, int v) -> Hoard& {
        Hoard* best = &p.hoards[0];
        float most = 1e9f;
        for (Hoard& h : p.hoards) {
            const float d = dist(float(u) - h.u, float(v) - h.v);
            if (d < most) most = d, best = &h;
        }
        return *best;
    };
    std::vector<std::array<int, 3>> laid;   // every gold block of the ridge
    for (int v = p.v0; v < p.v0 + p.nv; ++v)
        for (int u = p.u0; u < p.u0 + p.nu; ++u) {
            const float du = float(u) - p.cu, dv = float(v) - p.cv, d = dist(du, dv);
            if (d < kBedRadius || d > std::max(p.rx, p.ry)) continue;
            const float off = opening_off(du, dv);
            if (off <= 0.0f) continue;
            const float ca = du / d, sa = dv / d;
            const float ridge = kHoardAt / std::sqrt(ca * ca / (p.rx * p.rx) + sa * sa / (p.ry * p.ry));
            // the noise is read on a circle, so the ridge's width and height meet themselves all the way round
            const float wn = 0.5f + 0.5f * std::clamp(1.4f * noise3(ca * 2.5f + 3.0f, sa * 2.5f + 3.0f, 0.5f, p.seed + 34u), -1.0f, 1.0f);
            const float hn = 0.5f + 0.5f * std::clamp(1.4f * noise3(ca * 3.5f + 7.0f, sa * 3.5f + 7.0f, 0.5f, p.seed + 35u), -1.0f, 1.0f);
            const float t = std::clamp(off / kRidgeEase, 0.0f, 1.0f), ease = t * t * (3.0f - 2.0f * t);
            const float half = (kRidgeHalfMin + (kRidgeHalfMax - kRidgeHalfMin) * wn) * (0.35f + 0.65f * ease);   // its ends come to a round tip
            const float s = (d - ridge) / half;
            if (std::fabs(s) >= 1.0f) continue;
            const int fa = p.floor_at(u, v);
            if (p.at(u, v, fa) != Floor || near_pillar(u, v) || !off_bed(u, v)) continue;
            const float height = (kHoardHeightMin + (kHoardHeightMax - kHoardHeightMin) * hn) * ease;
            const float rough = kGoldLumps * noise3(float(u) / 3.0f, float(v) / 3.0f, 0.5f, p.seed + 31u) +
                                kGoldGrain * noise3(float(u) / 1.4f, float(v) / 1.4f, 0.5f, p.seed + 36u);
            const float profile = height * (1.0f - s * s);
            // the noise fades where the gold is thin, so it cannot raise clumps apart from the ridge
            const int high = int(std::lround(profile + rough * std::clamp(profile / 1.5f, 0.0f, 1.0f)));
            if (high < 1) continue;
            // the ridge's heights stand on the floor under its crest (the floor's rings are a block apart)
            const int base = std::max(fa, p.floor_at(int(std::lround(p.cu + ca * ridge)), int(std::lround(p.cv + sa * ridge))));
            Hoard& h = nearest_hoard(u, v);
            for (int z = fa + 1; z <= base + high; ++z) {
                if (p.at(u, v, z) != Air) break;
                p.set(u, v, z, Gold);
                laid.push_back({u, v, z});
                ++h.blocks;
            }
        }
    {   // only the largest face-connected piece of gold stays, so no block stands apart from the ridge
        std::vector<uint8_t> seen(p.cells.size(), 0);
        std::vector<std::array<int, 3>> best, piece;
        auto clear = [&](const std::vector<std::array<int, 3>>& cells) {
            for (const auto& c : cells) {
                p.set(c[0], c[1], c[2], Air);
                --nearest_hoard(c[0], c[1]).blocks;
            }
        };
        for (const auto& start : laid) {
            if (seen[p.index(start[0], start[1], start[2])]) continue;
            seen[p.index(start[0], start[1], start[2])] = 1;
            piece.assign(1, start);
            for (size_t i = 0; i < piece.size(); ++i) {
                static const int d6[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
                for (const auto& d : d6) {
                    const std::array<int, 3> n = {piece[i][0] + d[0], piece[i][1] + d[1], piece[i][2] + d[2]};
                    if (p.at(n[0], n[1], n[2]) != Gold || seen[p.index(n[0], n[1], n[2])]) continue;
                    seen[p.index(n[0], n[1], n[2])] = 1;
                    piece.push_back(n);
                }
            }
            if (piece.size() > best.size()) {
                clear(best);
                best.swap(piece);
            } else {
                clear(piece);
            }
        }
    }

    // 6. the shell: rock within kShell blocks of a cut takes the den's colours (where solid; main.cpp). Grown out from the cut cells
    // one face-neighbour layer at a time. The hole's cells at the box's top grow none upward: shape_zone lines the hole from kNeck.
    {
        const ptrdiff_t sz = 1, su = p.nz, sv = ptrdiff_t(p.nu) * p.nz;
        std::vector<size_t> front, grown;
        for (size_t i = 0; i < p.cells.size(); ++i)
            if (p.cells[i] == Air) front.push_back(i);
        for (int pass = 1; pass <= kShell; ++pass) {
            grown.clear();
            for (size_t i : front) {
                const int z = int(i % size_t(p.nz)), u = int((i / size_t(p.nz)) % size_t(p.nu)), v = int(i / size_t(sv));
                const bool can[6] = {u + 1 < p.nu, u > 0, v + 1 < p.nv, v > 0, z + 1 < p.nz && p.z0 + z + 1 < kNeck, z > 0};
                const ptrdiff_t step[6] = {su, -su, sv, -sv, sz, -sz};
                for (int k = 0; k < 6; ++k) {
                    if (!can[k]) continue;
                    const size_t j = size_t(ptrdiff_t(i) + step[k]);
                    if (p.cells[j] != Keep) continue;
                    p.cells[j] = Wall;
                    grown.push_back(j);
                }
            }
            front.swap(grown);
        }
    }
    // the cave's floor: the rock under its air, in the floor's colours
    for (int v = p.v0; v < p.v0 + p.nv; ++v)
        for (int u = p.u0; u < p.u0 + p.nu; ++u) {
            const size_t c = p.col(u, v);
            if (p.tun_lo[c] == kNone) continue;
            for (int z = std::max(int(p.tun_lo[c]), p.z0 + 1); z <= std::min(int(p.tun_hi[c]) + 1, p.z0 + p.nz - 1); ++z)
                if (p.at(u, v, z) == Air && p.at(u, v, z - 1) == Wall) p.set(u, v, z - 1, TunnelFloor);
        }

    // 7. what the game gets: fills (runs along z, joined along u when equal) and recolours, in world blocks
    struct Run {
        int z0, z1, u0, u1;
        uint8_t cell;
        Rgb color;
    };
    auto empty = [&](int u, int v) {   // a column the den leaves alone
        const uint8_t* c = p.cells.data() + p.index(u, v, p.z0);
        return std::all_of(c, c + p.nz, [](uint8_t x) { return x == Keep; });
    };
    // The rows (v) depend on nothing but the cells, and colouring them is most of a plan's time: each part of them is worked out on
    // its own thread into its own lists, joined in the order of the rows, so the result is the same with any number of threads.
    struct RowsOut {
        std::vector<Fill> fills;
        std::vector<Recolor> recolors;
    };
    const int parts = plan_parts(p.nv);
    std::vector<RowsOut> rows(static_cast<size_t>(parts));
    run_parts(parts, [&](int part) {
        RowsOut& out = rows[size_t(part)];
        const int va = p.v0 + int(int64_t(p.nv) * part / parts), vb = p.v0 + int(int64_t(p.nv) * (part + 1) / parts);
        auto emit = [&](const Run& r, int v) {
            int32_t a[3], b[3];
            p.world(r.u0, v, r.z0, a);
            p.world(r.u1 - 1, v, r.z1 - 1, b);
            Fill f;
            for (int k = 0; k < 3; ++k) f.min[k] = std::min(a[k], b[k]), f.max[k] = std::max(a[k], b[k]) + 1;
            f.color = r.color;
            f.type = type_of(Cell(r.cell));
            out.fills.push_back(f);
        };
        std::vector<Run> open, col, next;
        Tints tint(p);
        for (int v = va; v < vb; ++v) {
            open.clear();
            for (int u = p.u0; u <= p.u0 + p.nu; ++u) {
                col.clear();
                tint.reset(u, v);
                if (u < p.u0 + p.nu && !empty(u, v))
                    for (int z = p.z0; z < p.z0 + p.nz;) {
                        const uint8_t c = p.cells[p.index(u, v, z)];
                        if (!written(c)) {
                            ++z;
                            continue;
                        }
                        const Rgb col_c = tint(Cell(c), z);
                        int z1 = z + 1;
                        while (z1 < p.z0 + p.nz && p.cells[p.index(u, v, z1)] == c && tint(Cell(c), z1) == col_c) ++z1;
                        col.push_back({z, z1, u, u + 1, c, col_c});
                        z = z1;
                    }
                next.clear();
                for (Run& r : col) {
                    auto it = std::find_if(open.begin(), open.end(), [&](const Run& o) {
                        return o.u1 == u && o.z0 == r.z0 && o.z1 == r.z1 && o.cell == r.cell && o.color == r.color;
                    });
                    if (it != open.end()) {
                        Run joined = *it;
                        joined.u1 = u + 1;
                        open.erase(it);
                        next.push_back(joined);
                    } else {
                        next.push_back(r);
                    }
                }
                for (const Run& o : open) emit(o, v);
                open.swap(next);
            }
        }
        for (int v = va; v < vb; ++v)
            for (int u = p.u0; u < p.u0 + p.nu; ++u) {
                if (empty(u, v)) continue;
                tint.reset(u, v);
                for (int z = p.z0; z < p.z0 + p.nz; ++z) {
                    const uint8_t c = p.cells[p.index(u, v, z)];
                    if (c != Wall && c != TunnelFloor) continue;
                    Recolor r;
                    p.world(u, v, z, r.pos);
                    r.color = tint(Cell(c), z);
                    out.recolors.push_back(r);
                }
            }
    });
    size_t fill_count = 0, recolor_count = 0;
    for (const RowsOut& r : rows) fill_count += r.fills.size(), recolor_count += r.recolors.size();
    p.fills.reserve(fill_count), p.recolors.reserve(recolor_count);
    for (const RowsOut& r : rows) {
        p.fills.insert(p.fills.end(), r.fills.begin(), r.fills.end());
        p.recolors.insert(p.recolors.end(), r.recolors.begin(), r.recolors.end());
    }
    return p;
}

// The room's floor cell nearest a world column inside it that is free to stand on (floor under it, three blocks of air), or
// false. For `den go` and the dragon's spot.
inline bool stand_cell(const Plan& p, int u, int v, int& out_u, int& out_v) {
    for (int r = 0; r < 12; ++r)
        for (int dv = -r; dv <= r; ++dv)
            for (int du = -r; du <= r; ++du) {
                if (std::max(std::abs(du), std::abs(dv)) != r) continue;
                const int cu = u + du, cv = v + dv;
                const int fa = p.floor_at(cu, cv);
                if (p.at(cu, cv, fa) == Floor && p.at(cu, cv, fa + 1) == Air && p.at(cu, cv, fa + 2) == Air && p.at(cu, cv, fa + 3) == Air) {
                    out_u = cu, out_v = cv;
                    return true;
                }
            }
    return false;
}

// Is the local point (u, v, z) inside the den: in the room, the cave, the chamber or the hole's lower half? A layout is enough. For
// the room's lights (main.cpp), which would light the land over the den from outside.
inline bool inside_den(const Plan& p, double u, double v, double z) {
    const double du = (u - double(p.cu)) / double(p.rx), dv = (v - double(p.cv)) / double(p.ry);
    if (du * du + dv * dv <= 1.3 * 1.3 && z >= double(p.floor) - 8.0 && z <= double(p.cz + p.rz) + 6.0) return true;
    const double cu = u - double(p.ch_u), cv = v - double(p.ch_v), cr = double(p.ch_r) + 6.0;
    if (cu * cu + cv * cv <= cr * cr && z >= -double(kHoleDepth) - 3.0 && z <= double(p.ch_cz + kChamberRZ) + 4.0) return true;
    if (z >= -double(kHoleDepth) && z <= -double(kHoleDepth) / 2.0) {
        const double hv = v - double(hole_axis_v(float(z)));
        if (u * u + hv * hv <= double(kHoleRadius + 4.0f) * double(kHoleRadius + 4.0f)) return true;
    }
    for (size_t s = 0; s < p.path.size(); s += 2) {
        const PathPt& q = p.path[s];
        const double ex = u - double(q.u), ey = v - double(q.v), r = double(q.half) + 6.0;
        if (ex * ex + ey * ey <= r * r && z >= double(q.floor) - 3.0 && z <= double(q.floor) + double(q.high) + 6.0) return true;
    }
    return false;
}

// The room as an ellipse in world blocks, for the dragon's fight (brain.hpp Params::room): its centre cx, cy and its half axes ax, ay
// along world x and y (a quarter turn of the den swaps rx and ry). z plays no part.
// The room's height band in world blocks, the same as room_hearing's: a player under z0 or over z1 is not in the room.
inline void room_band(const Plan& p, double& z0, double& z1) {
    z0 = double(p.anchor[2]) + double(p.floor) - 8.0;
    z1 = double(p.anchor[2]) + double(p.cz + p.rz) + 6.0;
}
inline void room_bounds(const Plan& p, double& cx, double& cy, float& ax, float& ay) {
    double w[3];
    p.world_f(p.cu, p.cv, 0.0f, w);
    cx = w[0], cy = w[1];
    const bool swap = (p.rot & 1) != 0;
    ax = swap ? p.ry : p.rx;
    ay = swap ? p.rx : p.ry;
}

// How much of the dragon's sound reaches a listener at the local place u, v, z (its sounds stay in its room):
// 1 in the room, out to kHearFull of its ellipse, falling evenly to 0 at kHearNone, and 0 above its roof or under its floor (the
// ground over the room, the cave above it).
constexpr double kHearFull = 1.05, kHearNone = 1.3;
// The local place of a world place (blocks): world_f undone.
inline void local_f(const Plan& p, double wx, double wy, double wz, double& u, double& v, double& z) {
    const double ox = wx - double(p.anchor[0]), oy = wy - double(p.anchor[1]);
    u = ox, v = oy;
    switch (p.rot & 3) {
        case 1: u = oy, v = -ox; break;
        case 2: u = -ox, v = -oy; break;
        case 3: u = -oy, v = ox; break;
        default: break;
    }
    z = wz - double(p.anchor[2]);
}
inline float room_hearing(const Plan& p, double u, double v, double z) {
    if (p.rx <= 0.0f || p.ry <= 0.0f) return 1.0f;
    if (z < double(p.floor) - 8.0 || z > double(p.cz + p.rz) + 6.0) return 0.0f;
    const double du = (u - double(p.cu)) / double(p.rx), dv = (v - double(p.cv)) / double(p.ry), e = std::sqrt(du * du + dv * dv);
    if (e <= kHearFull) return 1.0f;
    if (e >= kHearNone) return 0.0f;
    return float((kHearNone - e) / (kHearNone - kHearFull));
}

// ---- the hood and the hole's top, on the real ground of the anchor's zone (main.cpp's structure.built)
//
// The zone's blocks are reached through `Zone`, which has
//   bool get(int32_t x, int32_t y, int32_t z, ZoneBlock& out);   the block (false outside the zone)
//   bool set(int32_t x, int32_t y, int32_t z, const ZoneBlock& b);
//   bool top(int32_t x, int32_t y, int32_t& z);                  the z of the column's highest block that is not air or water
// in world blocks, as the worldgen calls give them.

struct ZoneBlock {   // KyubuBlock's layout
    uint8_t color[3];
    uint8_t type;
};
constexpr uint8_t kKindMask = 0x1F;
struct ZoneCell {   // KyubuWorldgenCell's layout
    int32_t x, y, z;
    ZoneBlock block;
};

inline bool ground_kind(const ZoneBlock& b) {   // ground to stand on: not air, water or a tree's trunk and leaves
    const unsigned kind = b.type & kKindMask;
    return kind != kKindAir && kind != kKindWater && kind != kKindTree && kind != kKindLeaves;
}

// The ground of a column of the zone being made: its top block's z (trees aside), the z of its highest block of any kind (the
// trees' tops), and its surface: the ground, or the top of the water over it. False outside the zone.
struct ColumnGround {
    int32_t g = 0, top = 0, surface = 0;
};
template <class Zone>
bool column_ground(Zone& zone, int32_t x, int32_t y, ColumnGround& out) {
    int32_t z = 0;
    if (!zone.top(x, y, z)) return false;
    out.top = z;
    ZoneBlock b = {};
    for (int i = 0; i < 96; ++i, --z) {
        if (!zone.get(x, y, z, b)) return false;
        if (ground_kind(b)) break;
    }
    out.g = out.surface = z;
    for (int i = 0; i < 64 && zone.get(x, y, out.surface + 1, b) && (b.type & kKindMask) == kKindWater; ++i) ++out.surface;
    return true;
}

// The hood of a den whose opening's sill lies at local z `base`: its middle is the hole's at that height, its opening faces the
// local angle `open_a` (radians, counter-clockwise from +u; kOpenAngles).
constexpr int kStepsMax = 48;   // > kHoodRMax + kOpenSteps
struct Hood {
    int base = 0;        // local z of the opening's sill
    float cu = 0, cv = 0;
    float open_a = 1.5707964f, ca = 0.0f, sa = 1.0f;
    // the opening passage's floor, a block apart out from the hood's middle (place_hood: it follows the ground in front down, never
    // falling more than a block a block); the sill all along until it is set
    int16_t step[kStepsMax];
};
inline Hood make_hood(int base, float open_a = 1.5707964f) {
    Hood h;
    h.base = std::clamp(base, kNeck + 2, kNeckMost);
    h.cu = 0.0f, h.cv = hole_axis_v(float(h.base));
    h.open_a = open_a, h.ca = std::cos(open_a), h.sa = std::sin(open_a);
    for (int16_t& s : h.step) s = int16_t(h.base);
    return h;
}
// The ways the opening may face: +v, the two diagonals toward +v, +u and -u. Never back over the hole's lean (-v), so the opening's
// passage stays in the box hood_turn keeps in the anchor's zone.
constexpr float kOpenAngles[5] = {1.5707964f, 0.7853982f, 2.3561945f, 0.0f, 3.1415927f};
// How far out in front of the opening the ground must lie no higher than the sill (blocks past the hood's outer radius).
constexpr int kOpenClear = 12;

namespace detail {

// What the hood does with one block.
enum class HoodCell : uint8_t {
    Keep,    // leave it
    Air,     // the hollow, the opening, the hole's top
    Shell,   // the hood's rock (kHillPalette), its skirt down to the ground, the opening's sill
    Lining,  // the rock under the hood's floor and round the hole's top: the den's colours, only where the ground is solid
    Floor,   // the hood's floor (the funnel's top block): the den's floor colours
};

// The hood's floor under column (u, v): the sill's height at the hood's wall, falling kFunnelDrop blocks toward the hole's rim.
inline int funnel_floor(const Plan& p, const Hood& h, int u, int v) {
    const float inner = p.hood_r - p.hood_shell;
    const float du = float(u) - h.cu, dv = (float(v) - h.cv) / kHoleStretch, d = dist(du, dv);
    const float t = std::clamp((d - kHoleRadius) / std::max(1.0f, inner - kHoleRadius), 0.0f, 1.0f);
    return h.base - int(std::lround(kFunnelDrop * (1.0f - smooth(t))));
}

// The hood's dome: the cell's distance from its middle as a share of its radius (shrunk by `in` blocks), noise included.
inline float hood_d(const Plan& p, const Hood& h, int u, int v, int z, float in) {
    const float n = 1.0f + kHoodNoise * noise3(float(u) / 6.0f, float(v) / 6.0f, float(z) / 5.0f, p.seed + 86u);
    const float du = (float(u) - h.cu) / (p.hood_r - in), dv = (float(v) - h.cv) / (p.hood_r - in), dz = float(z - h.base) / (p.hood_h - in);
    return std::sqrt(du * du + dv * dv + dz * dz) / n;
}

// The opening's passage, from the hood's middle out past its wall toward open_a, kOpenHalf wide: its columns, and how far out along
// it a column lies (`*along`).
inline bool opening_column(const Plan& p, const Hood& h, int u, int v, float* along = nullptr) {
    const float du = float(u) - h.cu, dv = float(v) - h.cv;
    const float a = du * h.ca + dv * h.sa, x = -du * h.sa + dv * h.ca;
    if (a < 0.0f || a > p.hood_r + float(kOpenSteps) || std::abs(x) >= p.open_half * 1.12f) return false;
    if (along) *along = a;
    return true;
}
// The passage's floor over a column whose ground is at g: the sill inside the hood's wall, then a block lower each block further
// out (steps down toward the ground in front), never under the ground.
inline int opening_floor(const Plan&, const Hood& h, float along, int) {
    return h.step[std::clamp(int(std::floor(along)), 0, kStepsMax - 1)];
}
// Is the cell in the opening's passage, over its floor and under its arched roof (the column's ground at g)?
inline bool in_opening(const Plan& p, const Hood& h, int u, int v, int z, int g) {
    float along = 0;
    if (!opening_column(p, h, u, v, &along)) return false;
    const int f = opening_floor(p, h, along, g);
    if (z <= f) return false;
    const float n = noise3(float(u) / 3.0f, float(v) / 3.0f, float(z) / 3.0f, p.seed + 87u);
    const float du = float(u) - h.cu, dv = float(v) - h.cv, x = std::abs(-du * h.sa + dv * h.ca) / (p.open_half * (1.0f + 0.12f * n));
    if (x >= 1.0f) return false;
    const float roof = float(f) + p.open_high * (0.55f + 0.45f * std::sqrt(1.0f - x * x)) + n;
    return float(z) <= roof;
}

// Is column (u, v) under the hood (its outer wall at the sill's height, or the opening's passage)?
inline bool under_hood(const Plan& p, const Hood& h, int u, int v) {
    return hood_d(p, h, u, v, h.base, 0.0f) < 1.0f || opening_column(p, h, u, v);
}

// The hood's block z of column (u, v), whose ground (trees aside) is at local z g.
inline HoodCell hood_cell(const Plan& p, const Hood& h, int u, int v, int z, int g) {
    if (z >= kNeck && z <= h.base && in_hole(p, u, v, z)) return HoodCell::Air;
    const bool inside = hood_d(p, h, u, v, z, p.hood_shell) < 1.0f;
    const int f = funnel_floor(p, h, u, v);
    if (inside && z > f) return HoodCell::Air;
    if (in_opening(p, h, u, v, z, g)) return HoodCell::Air;
    float along = 0;
    const bool passage = opening_column(p, h, u, v, &along);
    const bool walled = hood_d(p, h, u, v, h.base, 0.0f) < 1.0f;
    if ((passage || walled) && hood_d(p, h, u, v, h.base, p.hood_shell) < 1.0f) {   // under the hollow: floor, lining, rock to the ground
        if (z == f) return HoodCell::Floor;
        if (z < f && z >= f - kLining) return HoodCell::Lining;
        if (z < f && z > g) return HoodCell::Shell;
    } else if (passage && !walled) {   // the passage out past the wall: its steps, rock down to the ground
        if (z <= opening_floor(p, h, along, g) && z > g) return HoodCell::Shell;
    } else if (walled) {   // under the shell: rock from the ground up to the sill
        if (z <= h.base && z > g) return HoodCell::Shell;
    }
    if (z > h.base && walled && hood_d(p, h, u, v, z, 0.0f) < 1.0f) return HoodCell::Shell;   // the dome, never past its foot
    if (z >= kNeck && z <= h.base && hole_e(p, u, v, z) < 1.0f + float(kShell) / kHoleRadius) return HoodCell::Lining;
    return HoodCell::Keep;
}

}  // namespace detail

// The columns the hood and the hole's top change (local), for the zone whose ground puts the hood at h.
inline bool hood_touches(const Plan& p, const Hood& h, int u, int v) {
    const float r = p.hood_r * (1.0f + kHoodNoise) + 1.0f;
    if (dist(float(u) - h.cu, float(v) - h.cv) <= r) return true;
    if (detail::opening_column(p, h, u, v)) return true;
    const float hr = kHoleRadius * (1.0f + kHoleRough) + float(kShell) + 1.0f;
    return std::abs(float(u)) <= hr && float(v) >= hole_axis_v(float(kNeck)) - hr * kHoleStretch && float(v) <= h.cv + hr * kHoleStretch;
}

// The real ground at the hole, local z, in the zone whose first block is (x0, y0), or kNone where the zone does not hold it: the
// ground over the hole's middle at the terrain height, then over the hole's middle at that ground's height.
template <class Zone>
int hood_ground(const Plan& p, Zone& zone, int32_t x0, int32_t y0) {
    auto ground = [&](float v) {
        int32_t w[3];
        p.world(0, int(std::lround(v)), 0, w);
        ColumnGround gr;
        if (w[0] < x0 || w[0] >= x0 + kZoneSide || w[1] < y0 || w[1] >= y0 + kZoneSide || !column_ground(zone, w[0], w[1], gr)) return int(kNone);
        return int(gr.g - p.anchor[2]);
    };
    const int g0 = ground(hole_axis_v(0.0f));
    if (g0 == kNone) return kNone;
    const int g1 = ground(hole_axis_v(float(std::clamp(g0, kNeck + 2, kNeckMost))));
    return g1 == kNone ? g0 : g1;
}

// Where the hood goes in the zone whose first block is (x0, y0), whose ground over the hole is g_hole (surfaces: trees aside, the
// water's top included).
// - Its sill (the opening's floor) is the highest of: the ground at the hole, the surface in front of the opening (kOpenClear
//   blocks past its wall, the opening's width), so no terrain stands over the way in, and the highest surface under the hood
//   less kBury of the dome's height (the hollow cuts away what stands inside the dome; this keeps the dome at least half out of a
//   hill). Only the entrance must stand over all terrain: tying the sill to all of it lifts the hood along the hole's lean onto
//   a hill beside it, then further (a made-up hill in draconix_tests left its steps 10 blocks over the ground).
// - Its opening's passage runs kOpenSteps past the wall; its floor (Hood::step) follows the ground in front down, never more than
//   a block a block. It faces the kOpenAngles way whose last step meets the ground (at most a block over it), and of those the
//   one with the lowest sill; where none does, the one that falls least short. The seed breaks ties.
// The sill's height moves the hood along the hole, so each way takes the lowest sill that holds where the hood then stands.
constexpr float kBury = 0.5f;
struct HoodPlace {
    Hood hood;
    int ground_hole = 0;   // local z: the ground over the hole
    int under = 0;         // the highest surface under the hood
    int front = 0;         // the highest and lowest surface in front of the opening (kNone where the zone does not hold it)
    int front_low = 0;
    int short_by = 0;      // how far the steps stop over the ground in front (0: they meet it)
};
template <class Zone>
HoodPlace place_hood(const Plan& p, Zone& zone, int32_t x0, int32_t y0, int g_hole) {
    // the surfaces read, once each (the hood's box round the hole, local)
    constexpr int kU0 = -40, kU1 = 40, kV0 = -50, kV1 = 80;
    std::vector<int> seen(size_t(kU1 - kU0 + 1) * size_t(kV1 - kV0 + 1), INT32_MIN);
    auto ground = [&](int u, int v) {
        int* c = nullptr;
        if (u >= kU0 && u <= kU1 && v >= kV0 && v <= kV1) {
            c = &seen[size_t(v - kV0) * size_t(kU1 - kU0 + 1) + size_t(u - kU0)];
            if (*c != INT32_MIN) return *c;
        }
        int32_t w[3];
        p.world(u, v, 0, w);
        ColumnGround gr;
        int g = int(kNone);
        if (w[0] >= x0 && w[0] < x0 + kZoneSide && w[1] >= y0 && w[1] < y0 + kZoneSide && column_ground(zone, w[0], w[1], gr))
            g = int(gr.surface - p.anchor[2]);
        if (c) *c = g;
        return g;
    };
    auto under_max = [&](const Hood& h) {
        int m = g_hole;
        const int r = int(std::ceil(p.hood_r));
        for (int v = int(h.cv) - r - 1; v <= int(h.cv) + r + 1; ++v)
            for (int u = -r - 1; u <= r + 1; ++u)
                if (dist(float(u) - h.cu, float(v) - h.cv) <= p.hood_r) {
                    const int g = ground(u, v);
                    if (g != kNone) m = std::max(m, g);
                }
        return m;
    };
    auto front = [&](const Hood& h, float a, int* low) {
        const float ca = std::cos(a), sa = std::sin(a);
        int m = kNone, l = INT32_MAX;
        const int half = int(std::ceil(p.open_half));
        for (int k = 1; k <= kOpenClear; ++k)
            for (int x = -half; x <= half; ++x) {
                const float al = p.hood_r + float(k);
                const int g = ground(int(std::lround(h.cu + al * ca - float(x) * sa)), int(std::lround(h.cv + al * sa + float(x) * ca)));
                if (g == kNone) continue;
                m = std::max(m, g), l = std::min(l, g);
            }
        *low = l == INT32_MAX ? int(kNone) : l;
        return m;
    };
    // one way, settled: the sill only rises, a few passes at most (the hood moves 0.58 along v for each block it rises)
    auto settle = [&](float a) {
        HoodPlace o;
        o.ground_hole = g_hole;
        // the lowest sill, from the ground at the hole up, at which the hood (moved along the hole to that height) has nothing in
        // front of its opening over the sill and stands at least half out of what is under it (a sill that only rose would keep the
        // height of a mound the hood then moved away from, and a den would stand high over its ground for nothing)
        Hood h = make_hood(g_hole, a);
        for (int b = make_hood(g_hole).base; b <= kNeckMost; ++b) {
            h = make_hood(b, a);
            const int under = under_max(h);
            int low = kNone;
            const int m = front(h, a, &low);
            o.under = under, o.front = m, o.front_low = low;
            if ((m == kNone || m <= b) && under - int(p.hood_h * kBury) <= b) break;
        }
        // the steps: the sill inside the wall, then out along the middle of the passage the ground's height, but never more than a
        // block under the step before (so a steep fall in front is stepped down), nor over the sill
        auto centre = [&](int k) {
            return ground(int(std::lround(h.cu + float(k) * h.ca)), int(std::lround(h.cv + float(k) * h.sa)));
        };
        const int wall = int(std::ceil(p.hood_r)), last = std::min(kStepsMax - 1, int(std::floor(p.hood_r)) + kOpenSteps);
        for (int k = wall; k <= last; ++k) {
            const int g = centre(k);
            h.step[k] = int16_t(std::min(h.base, std::max(int(h.step[k - 1]) - 1, g == kNone ? int(h.step[k - 1]) - 1 : g)));
        }
        for (int k = last + 1; k < kStepsMax; ++k) h.step[k] = h.step[last];
        o.hood = h;
        // how far the last step stands over the ground just past it, less the block a step may be
        const int beyond = centre(last + 1);
        o.short_by = beyond == kNone ? 0 : std::max(0, int(h.step[last]) - beyond - 1);
        return o;
    };
    HoodPlace out;
    long best = 0x7FFFFFFFL;
    const uint32_t first = mix32(p.seed ^ 0x0A9Eu) % 5u;
    for (uint32_t i = 0; i < 5; ++i) {
        const HoodPlace o = settle(kOpenAngles[(first + i) % 5u]);
        if (o.front == kNone) continue;   // its front lies outside the zone
        const long key = long(o.short_by) * 100000L + long(o.hood.base - g_hole);
        if (key < best) best = key, out = o;
    }
    if (best == 0x7FFFFFFFL) out = settle(kOpenAngles[0]);
    return out;
}

// ---- whole trees
//
// A tree the hood touches goes whole. The blocks of the hood's footprint that are trunk or leaves are the seeds; the trees' blocks
// connected to them (a block's 26 neighbours) are gathered, within kTreeMargin blocks of the seeds and kTreeFloodMax blocks in all.
// A trunk is a connected run of trunk blocks; each leaf belongs to the trunk nearest to it, so crowns that touch stay apart. Every
// tree with a seed (a trunk or one of its leaves in the footprint) is cleared with all its leaves; a neighbour's crown stays whole.
// A leaf with no trunk among the gathered blocks (its trunk lies outside the zone or the margin) is cleared on its own if seeded.
constexpr int kTreeMargin = 24;
constexpr size_t kTreeFloodMax = 60000;

namespace detail {
inline uint64_t tree_key(int32_t x, int32_t y, int32_t z) {
    return (uint64_t(uint32_t(x) & 0xFFFFFFu) << 40) | (uint64_t(uint32_t(y) & 0xFFFFFFu) << 16) | uint64_t(uint32_t(z) & 0xFFFFu);
}
}  // namespace detail

// Clears the trees the blocks `seeds` (world x, y, z of trunk or leaf blocks) belong to; returns the blocks it cleared.
template <class Zone>
uint32_t clear_trees(Zone& zone, const std::vector<std::array<int32_t, 3>>& seeds) {
    if (seeds.empty()) return 0;
    struct Blk {
        int32_t x, y, z;
        bool trunk;
        bool seeded;
        int comp;
    };
    std::vector<Blk> blk;
    std::unordered_map<uint64_t, int> index;   // block -> its index in blk, or -1 for a block already looked at that is no tree
    int32_t lo[2] = {INT32_MAX, INT32_MAX}, hi[2] = {INT32_MIN, INT32_MIN};
    for (const auto& s : seeds) {
        lo[0] = std::min(lo[0], s[0]), hi[0] = std::max(hi[0], s[0]);
        lo[1] = std::min(lo[1], s[1]), hi[1] = std::max(hi[1], s[1]);
    }
    auto take = [&](int32_t x, int32_t y, int32_t z, bool seeded) {
        const uint64_t k = detail::tree_key(x, y, z);
        const auto it = index.find(k);
        if (it != index.end()) {
            if (it->second >= 0 && seeded) blk[size_t(it->second)].seeded = true;
            return;
        }
        ZoneBlock b = {};
        const unsigned kind = zone.get(x, y, z, b) ? (b.type & kKindMask) : unsigned(kKindAir);
        if (kind != kKindTree && kind != kKindLeaves) {
            index.emplace(k, -1);
            return;
        }
        index.emplace(k, int(blk.size()));
        blk.push_back({x, y, z, kind == kKindTree, seeded, -1});
    };
    for (const auto& s : seeds) take(s[0], s[1], s[2], true);
    for (size_t i = 0; i < blk.size() && blk.size() < kTreeFloodMax; ++i) {
        const Blk c = blk[i];   // (a copy: take() grows blk)
        for (int dz = -1; dz <= 1; ++dz)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    if (!dx && !dy && !dz) continue;
                    const int32_t x = c.x + dx, y = c.y + dy;
                    if (x < lo[0] - kTreeMargin || x > hi[0] + kTreeMargin || y < lo[1] - kTreeMargin || y > hi[1] + kTreeMargin) continue;
                    take(x, y, c.z + dz, false);
                }
    }
    // the trunks, each a run of connected trunk blocks
    std::vector<size_t> trunks;
    for (size_t i = 0; i < blk.size(); ++i)
        if (blk[i].trunk) trunks.push_back(i);
    int ncomp = 0;
    std::vector<size_t> stack;
    for (size_t i : trunks) {
        if (blk[i].comp >= 0) continue;
        blk[i].comp = ncomp;
        stack.assign(1, i);
        while (!stack.empty()) {
            const Blk c = blk[stack.back()];
            stack.pop_back();
            for (int dz = -1; dz <= 1; ++dz)
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const auto it = index.find(detail::tree_key(c.x + dx, c.y + dy, c.z + dz));
                        if (it == index.end() || it->second < 0 || !blk[size_t(it->second)].trunk || blk[size_t(it->second)].comp >= 0) continue;
                        blk[size_t(it->second)].comp = ncomp;
                        stack.push_back(size_t(it->second));
                    }
        }
        ++ncomp;
    }
    // each leaf to the nearest trunk
    for (Blk& b : blk) {
        if (b.trunk) continue;
        int64_t best = INT64_MAX;
        for (size_t t : trunks) {
            const int64_t dx = b.x - blk[t].x, dy = b.y - blk[t].y, dz = b.z - blk[t].z;
            const int64_t d = dx * dx + dy * dy + dz * dz;
            if (d < best) best = d, b.comp = blk[t].comp;
        }
    }
    std::vector<char> doomed(size_t(ncomp), 0);
    for (const Blk& b : blk)
        if (b.seeded && b.comp >= 0) doomed[size_t(b.comp)] = 1;
    uint32_t n = 0;
    for (const Blk& b : blk) {
        if (b.comp >= 0 ? !doomed[size_t(b.comp)] : !b.seeded) continue;
        if (zone.set(b.x, b.y, b.z, ZoneBlock{{0, 0, 0}, kAirBlock})) ++n;
    }
    return n;
}

struct ZoneShaped {
    uint32_t hood = 0;          // blocks of the hood and the hole's top written
    uint32_t recoloured = 0;    // rock blocks round the cuts given the den's colours
    uint32_t plants = 0;        // grass and flowers taken away where the hood changed what the ground is
    uint32_t trees = 0;         // blocks of trunks and leaves cleared (whole trees: clear_trees)
    int base = kNone;           // local z of the hood's sill, kNone in other zones
    HoodPlace place;            // where the hood went (where base is not kNone)
};

// One zone's part of the den, whose first block is (x0, y0): the rock round the den's cuts takes the den's colours where it is
// solid (no block is added in the air, so a den near the surface shows natural ground); in the anchor's zone, the hole from kNeck
// up to the real ground and the hood on it. Trees the hood touches go whole (clear_trees), and so do the plants (grass, flowers:
// entries of the zone's plant list, not blocks) of a column where the hood cut ground away or laid rock where there was none: they
// would hang in the opening or lie buried in the shell. Zone::remove_plants(x, y, z0, z1) removes the plants of column x, y whose
// base lies in z0 to z1 (a plant on the ground block at z has its base at z + 1); it returns how many went.
template <class Zone>
ZoneShaped shape_zone(const Plan& p, int32_t x0, int32_t y0, Zone& zone) {
    using detail::HoodCell;
    ZoneShaped out;
    auto in_zone = [&](const int32_t w[3]) { return w[0] >= x0 && w[0] < x0 + kZoneSide && w[1] >= y0 && w[1] < y0 + kZoneSide; };
    bool recoloured = false;
    if constexpr (requires(ZoneCell* c, uint32_t n, uint32_t* w) { zone.get_many(c, n); zone.set_many(c, n, w); }) {
        // the zone's cells are read in one call and written in another: a cell does not depend on any other's write
        std::vector<ZoneCell> cells;
        std::vector<Rgb> colors;
        for (const Recolor& r : p.recolors) {
            if (!in_zone(r.pos)) continue;
            cells.push_back({r.pos[0], r.pos[1], r.pos[2], {}});
            colors.push_back(r.color);
        }
        if (cells.empty() || zone.get_many(cells.data(), uint32_t(cells.size()))) {
            size_t kept = 0;
            for (size_t i = 0; i < cells.size(); ++i) {
                ZoneCell c = cells[i];
                if (!ground_kind(c.block)) continue;
                c.block.color[0] = colors[i].r, c.block.color[1] = colors[i].g, c.block.color[2] = colors[i].b;
                c.block.type = uint8_t((c.block.type & ~kKindMask) | kKindRock);
                cells[kept++] = c;
            }
            uint32_t written = 0;
            if (kept == 0 || zone.set_many(cells.data(), uint32_t(kept), &written)) {
                out.recoloured += written;
                recoloured = true;
            }
        }
    }
    if (!recoloured)
        for (const Recolor& r : p.recolors) {
            if (!in_zone(r.pos)) continue;
            ZoneBlock b = {};
            if (!zone.get(r.pos[0], r.pos[1], r.pos[2], b) || !ground_kind(b)) continue;
            b.color[0] = r.color.r, b.color[1] = r.color.g, b.color[2] = r.color.b;
            b.type = uint8_t((b.type & ~kKindMask) | kKindRock);
            if (zone.set(r.pos[0], r.pos[1], r.pos[2], b)) ++out.recoloured;
        }
    if (!in_zone(p.anchor) || p.refused) return out;
    const int g_hole = hood_ground(p, zone, x0, y0);
    if (g_hole == kNone) return out;
    out.place = place_hood(p, zone, x0, y0, g_hole);
    const Hood h = out.place.hood;
    out.base = h.base;
    const int32_t az = p.anchor[2];
    const int ua = -int(std::ceil(kHoodSideU)) - 1, ub = int(std::ceil(kHoodSideU)) + 1;
    const int va = int(std::floor(kHoodBackV)) - 1, vb = int(std::ceil(kHoodFrontV)) + 1;
    const int ztop = h.base + int(std::ceil(p.hood_h * (1.0f + kHoodNoise))) + 2;
    // the trees the hood touches go whole, before anything is laid: a tree in a footprint column, or one in a column the hood
    // writes over (its dome, its walls), is a seed
    {
        std::vector<std::array<int32_t, 3>> seeds;
        for (int v = va; v <= vb; ++v)
            for (int u = ua; u <= ub; ++u) {
                if (!hood_touches(p, h, u, v)) continue;
                int32_t w[3];
                p.world(u, v, 0, w);
                ColumnGround gr;
                if (!in_zone(w) || !column_ground(zone, w[0], w[1], gr)) continue;
                const int g = gr.g - az;
                const bool footprint = detail::under_hood(p, h, u, v);
                for (int z = std::max(g + 1, kNeck); z <= int(gr.top - az); ++z) {
                    ZoneBlock b = {};
                    if (!zone.get(w[0], w[1], az + z, b)) break;
                    const unsigned k = b.type & kKindMask;
                    if ((k == kKindTree || k == kKindLeaves) && (footprint || detail::hood_cell(p, h, u, v, z, g) != HoodCell::Keep))
                        seeds.push_back({w[0], w[1], az + z});
                }
            }
        out.trees = clear_trees(zone, seeds);
    }
    std::vector<int> air, changed;
    for (int v = va; v <= vb; ++v)
        for (int u = ua; u <= ub; ++u) {
            if (!hood_touches(p, h, u, v)) continue;
            int32_t w[3];
            p.world(u, v, 0, w);
            ColumnGround gr;
            if (!in_zone(w) || !column_ground(zone, w[0], w[1], gr)) continue;
            const int g = gr.g - az;
            const int hi = std::max({ztop, int(gr.top - az)});
            air.clear();
            changed.clear();   // the z of the blocks that stopped or started being ground in this column
            for (int z = kNeck; z <= hi; ++z) {
                const HoodCell c = detail::hood_cell(p, h, u, v, z, g);
                ZoneBlock here = {};
                switch (c) {
                    case HoodCell::Keep: continue;   // (the trees over the footprint are gone already: clear_trees)
                    case HoodCell::Air: air.push_back(z); continue;
                    case HoodCell::Lining:   // over the ground it holds the floor up and walls the hole's top; in the ground only recoloured
                        if (z <= g && (!zone.get(w[0], w[1], az + z, here) || !ground_kind(here))) continue;
                        {
                            const Rgb col = detail::color_of(p, Wall, u, v, z);
                            here = {{col.r, col.g, col.b}, kKindRock};
                        }
                        break;
                    case HoodCell::Floor: {
                        const Rgb col = detail::pick(kFloorPalette, noise3(float(u) / 3.0f, float(v) / 3.0f, 0.5f, p.seed + 21u) * 1.4f);
                        here = {{col.r, col.g, col.b}, kKindRock};
                        break;
                    }
                    case HoodCell::Shell: {
                        const Rgb col = detail::hill_rock(p, u, v, z);
                        here = {{col.r, col.g, col.b}, kKindRock};
                        break;
                    }
                }
                ZoneBlock before = {};
                const bool was_ground = zone.get(w[0], w[1], az + z, before) && ground_kind(before);
                if (zone.set(w[0], w[1], az + z, here)) {
                    ++out.hood;
                    if (!was_ground) changed.push_back(z);   // rock where there was none: a plant there is buried
                }
            }
            // the air after the solid blocks: a column grows up to hold what is written
            for (int z : air) {
                ZoneBlock here = {};
                if (zone.get(w[0], w[1], az + z, here) && (here.type & kKindMask) == kKindAir) continue;
                const bool was_ground = ground_kind(here);   // (here is empty when the read failed: not ground)
                if (zone.set(w[0], w[1], az + z, ZoneBlock{{0, 0, 0}, kAirBlock})) {
                    ++out.hood;
                    if (was_ground) changed.push_back(z);   // ground cut away: the plant on it would hang
                }
            }
            // a plant is lost with the block under it (base z + 1) or the one it stands in (base z): each run of changed blocks takes
            // the plants from its first block to the base over its last. Runs deep in the rock hold none.
            std::sort(changed.begin(), changed.end());
            for (size_t i = 0; i < changed.size();) {
                size_t j = i;
                while (j + 1 < changed.size() && changed[j + 1] == changed[j] + 1) ++j;
                if (changed[j] + 1 >= g) out.plants += zone.remove_plants(w[0], w[1], az + changed[i], az + changed[j] + 1);
                i = j + 1;
            }
        }
    // the piece's block (the anchor, at the terrain height: before the opening, or buried): where the hood left it, it takes the
    // block beside it, so it does not show
    if (detail::hood_cell(p, h, kMouthU0, kMouthV0, 0, 0) == HoodCell::Keep) {
        static const int d4[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        for (const auto& d : d4) {
            int32_t w[3];
            p.world(kMouthU0 + d[0], kMouthV0 + d[1], 0, w);
            ZoneBlock b = {};
            if (!in_zone(w) || !zone.get(w[0], w[1], w[2], b)) continue;
            int32_t a[3];
            p.world(kMouthU0, kMouthV0, 0, a);
            if (zone.set(a[0], a[1], a[2], b)) ++out.hood;
            break;
        }
    }
    return out;
}

}  // namespace dragon::den
