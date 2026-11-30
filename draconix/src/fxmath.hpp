// draconix: the pure parts of the effects (fx.hpp): a particle's way out of an emitter of the rig, as the Animator
// throws it; a pillar's voxels as a .cub model and its
// turn as EMTweaks' ghost takes it. No game access.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "effects.h"
#include "rig.h"

namespace dragon::fxmath {

constexpr float kPi = 3.14159265358979f;
constexpr int kMaxEmitters = 16;

// A particle's random numbers (splitmix64).
struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 1) {}
    float next() {   // 0 to 1, 1 left out
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        z ^= z >> 31;
        return float(z >> 40) / float(1ull << 24);
    }
};

inline float lerp(float a, float b, float u) { return a + (b - a) * u; }

inline void turned(const kanimator::Affine& f, const float local[3], const float fallback[3], float out[3]) {
    float len = 0;
    for (int i = 0; i < 3; ++i) {
        out[i] = f.r[i][0] * local[0] + f.r[i][1] * local[1] + f.r[i][2] * local[2];
        len += out[i] * out[i];
    }
    len = std::sqrt(len);
    for (int i = 0; i < 3; ++i) out[i] = len > 0 ? out[i] / len : fallback[i];
}

// The way of a particle (tools/animator/particles.cpp): the frame's +y turned by `cone_min` to `cone` degrees, evenly over that
// band of the sphere (u, v: two random numbers), as a unit vector; `across` is its lean across the frame's x-z plane.
inline void way(const kanimator::Affine& f, float cone_min, float cone, float u, float v, float out[3], float across[3]) {
    const float c0 = std::cos(cone_min * kPi / 180), c1 = std::cos(cone * kPi / 180);
    const float c = c0 - u * (c0 - c1), s = std::sqrt(std::fmax(0.0f, 1 - c * c)), phi = 2 * kPi * v;
    const float local[3] = {s * std::cos(phi), c, s * std::sin(phi)}, side[3] = {std::cos(phi), 0, std::sin(phi)};
    const float up[3] = {0, 1, 0}, x[3] = {1, 0, 0};
    turned(f, local, up, out);
    turned(f, side, x, across);
}

// A pillar grid (tools/animator/effects.h: x, up its axis, z) as the bytes of a .cub model: model x = the grid's x, model y = the
// grid's z mirrored, model z = the grid's up (so the model is right-handed like the grid). Each voxel takes its own small shade as
// the Animator gives it (`salt`: 2 x the pillar's number + 1 for its stack, + 2 for its rubble). Empty for an empty grid.
inline std::vector<char> grid_cub(const kanimator::PillarGrid& g, uint32_t salt) {
    std::vector<char> out;
    if (g.n[0] <= 0 || g.n[1] <= 0 || g.n[2] <= 0 || g.n[0] > 256 || g.n[1] > 256 || g.n[2] > 256) return out;
    const uint32_t size[3] = {uint32_t(g.n[0]), uint32_t(g.n[2]), uint32_t(g.n[1])};
    out.assign(12 + 3 * size_t(size[0]) * size[1] * size[2], 0);
    std::memcpy(out.data(), size, 12);
    bool any = false;
    for (int y = 0; y < g.n[1]; ++y)
        for (int z = 0; z < g.n[2]; ++z)
            for (int x = 0; x < g.n[0]; ++x) {
                const uint32_t c = g.c[(size_t(y) * size_t(g.n[2]) + size_t(z)) * size_t(g.n[0]) + size_t(x)];
                if (c == 0) continue;
                uint32_t h = (uint32_t(x) * 73856093u) ^ (uint32_t(y) * 19349663u) ^ (uint32_t(z) * 83492791u) ^ (salt * 2654435761u);
                h ^= h >> 13;
                h *= 0x5BD1E995u;
                h ^= h >> 15;
                const float own = 0.94f + 0.12f * float(h & 0xFFFF) / 65535.0f;
                const size_t at = 12 + 3 * ((size_t(y) * size[1] + size_t(g.n[2] - 1 - z)) * size[0] + size_t(x));
                for (int i = 0; i < 3; ++i) {
                    float v = float((c >> (16 - 8 * i)) & 0xFF) * own;
                    v = v < 1.0f ? 1.0f : (v > 255.0f ? 255.0f : v);   // (0, 0, 0) is an empty voxel
                    out[at + size_t(i)] = char(uint8_t(v + 0.5f));
                }
                any = true;
            }
    if (!any) out.clear();
    return out;
}

// The yaw, pitch and roll (degrees) EMTweaks' ghost turns such a model by, for a pillar whose grid axes (x, up, z; unit vectors in
// the world, x east, y north, z up) are `axes`: the ghost's matrix Rz(yaw) Rx(pitch) Ry(roll) then has the columns x, -z and up.
inline void ghost_angles(const float axes[3][3], float out[3]) {
    // m[row][column]: column 1 is -axes[2], column 2 is axes[1]; m[2][0] is axes[0][2]
    const float m01 = -axes[2][0], m11 = -axes[2][1], m21 = -axes[2][2], m20 = axes[0][2], m22 = axes[1][2];
    const float sp = m21 < -1.0f ? -1.0f : (m21 > 1.0f ? 1.0f : m21);
    out[1] = std::asin(sp) * 180 / kPi;
    out[0] = std::atan2(-m01, m11) * 180 / kPi;
    out[2] = std::atan2(-m20, m22) * 180 / kPi;
}

}  // namespace dragon::fxmath
