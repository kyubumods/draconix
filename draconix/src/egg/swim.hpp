// draconix: the pet dragon swims. In water its walk is given a floor of its own: a float
// line a little under the surface, lower when what it goes to is under water, never under the bed. The same steering, routes and walk clips
// then work in water as on land. No game access.
#pragma once
#include <algorithm>
#include <cmath>

#include "../steer.hpp"

namespace dragon::pet {

constexpr float kSwimDraft = 0.5f;     // the part of its box's height that is under the surface while it floats
constexpr float kDiveSpeed = 4.0f;     // blocks a second down or up to what it goes to under water
constexpr float kSwimClimb = 1.5f;     // blocks over its draft it can rise in one step while swimming, to get out at a bank
constexpr float kSwimLevel = 1.0f;     // blocks off its target's depth past which it does not attack yet
constexpr float kAfloat = 1.0e9f;      // a wanted depth that keeps it at the float line

// Whether the water over `g` is deep enough to swim in: with less it stands on the bed and wades.
inline bool swimmable(const Ground& g, float draft) { return g.ok && g.water > draft; }

// The floor the pet's walk sees on a column: the solid ground, or in deep water the float line, lowered to `level` (feet, blocks).
inline Ground swim_floor(Ground g, float draft, float level) {
    if (swimmable(g, draft)) g.top = std::max(g.top, std::min(g.top + g.water - draft, level));
    g.water = 0.0f;
    return g;
}

// The depth for this tick: from the height it is at toward the one it wants, at kDiveSpeed.
inline float dive_step(float at, float want, float dt) { return std::max(at - kDiveSpeed * dt, std::min(want, at + kDiveSpeed * dt)); }

}  // namespace dragon::pet
