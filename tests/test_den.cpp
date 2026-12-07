// draconix: the den's plan (src/den/den.hpp). No game.
#include "doctest.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "den/den.hpp"

using namespace dragon::den;

namespace {

// Anchors of a few dens: a spread of seeds, so every turn and both turn sides come up. None lies near a zone's edge.
const std::vector<std::array<int32_t, 3>>& anchors() {
    static const std::vector<std::array<int32_t, 3>> a = {
        {8398464, 8396160, 195}, {8399488, 8395904, 189}, {8400256, 8396160, 158}, {8400768, 8395136, 160},
        {128, -128, 160},        {-4992, 7040, 190},      {123520, 654464, 300},  {8388736, 8388736, 140},
    };
    return a;
}

bool solid(uint8_t c) { return c == Floor || c == Pillar || c == Gold || c == Wall || c == TunnelFloor; }

std::string slurp_text(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

// a cell of the den's cuts other than the room's (the cave's, the chamber's, the hole's)
bool way_in_cell(const Plan& p, int u, int v, int z) {
    return detail::in_tunnel(p, u, v, z) || detail::in_chamber(p, u, v, z) || (z < kNeck && detail::in_hole(p, u, v, z));
}

}  // namespace

TEST_CASE("den: the same anchor gives the same den") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]), q = make_plan(a[0], a[1], a[2]);
        CHECK(!p.refused);
        CHECK(p.rot == q.rot);
        CHECK(p.black == q.black);
        CHECK(p.cells == q.cells);
        REQUIRE(p.fills.size() == q.fills.size());
        for (size_t i = 0; i < p.fills.size(); ++i) {
            const Fill &f = p.fills[i], &g = q.fills[i];
            CHECK((f.min[0] == g.min[0] && f.min[1] == g.min[1] && f.min[2] == g.min[2] && f.max[0] == g.max[0] && f.max[1] == g.max[1] &&
                   f.max[2] == g.max[2] && f.color == g.color && f.type == g.type));
        }
        CHECK(p.recolors.size() == q.recolors.size());
        CHECK(p.glows.size() == q.glows.size());
        // make_layout (the client's lights) is make_plan's layout
        const Plan l = make_layout(a[0], a[1], a[2]);
        CHECK(l.cells.empty());
        REQUIRE(l.glows.size() == p.glows.size());
        for (size_t i = 0; i < l.glows.size(); ++i)
            CHECK((l.glows[i].pos[0] == p.glows[i].pos[0] && l.glows[i].pos[1] == p.glows[i].pos[1] && l.glows[i].pos[2] == p.glows[i].pos[2]));
        CHECK(l.hoards.size() == p.hoards.size());
        CHECK(l.tunnel_end == p.tunnel_end);
        CHECK(l.hood_r == p.hood_r);
        REQUIRE(l.path.size() == p.path.size());
        CHECK((l.path.back().u == p.path.back().u && l.path.back().v == p.path.back().v));
    }
    // another anchor gives another den
    const Plan a = make_plan(1000, 2000, 100), b = make_plan(1001, 2000, 100);
    CHECK(a.seed != b.seed);
}

TEST_CASE("den: the room lies within its bounds and its walls are not a perfect ellipsoid") {
    const float lo = 1.0f - kWallNoise, hi = 1.0f + kWallNoise;
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        CAPTURE(a[0]);
        CHECK(p.rx >= kRadiusXYMin);
        CHECK(p.rx <= kRadiusXYMax);
        CHECK(p.ry >= kRadiusXYMin);
        CHECK(p.ry <= kRadiusXYMax);
        CHECK(p.rz >= kRadiusZMin);
        CHECK(p.rz <= kRadiusZMax);
        // the room's cut, in the room's own frame: its extent across and along its axes, and over its centre
        float umax = 0, vmax = 0, zmax = -1000;
        for (int z = p.z0; z < p.z0 + p.nz; ++z)
            for (int v = p.v0; v < p.v0 + p.nv; ++v)
                for (int u = p.u0; u < p.u0 + p.nu; ++u) {
                    if (p.at(u, v, z) != Air && p.at(u, v, z) != Pillar && p.at(u, v, z) != Gold) continue;
                    if (p.tun_lo[p.col(u, v)] != kNone || way_in_cell(p, u, v, z)) continue;   // the way in
                    if (std::abs(float(v) - p.cv) < 2.0f) umax = std::max(umax, std::abs(float(u) - p.cu));
                    if (std::abs(float(u) - p.cu) < 2.0f) vmax = std::max(vmax, std::abs(float(v) - p.cv));
                    zmax = std::max(zmax, float(z) - p.cz);
                }
        CHECK(umax >= p.rx * lo * std::sqrt(1.0f - kFloorCut * kFloorCut) - 2.0f);
        CHECK(umax <= p.rx * hi + 1.0f);
        CHECK(vmax >= p.ry * lo * std::sqrt(1.0f - kFloorCut * kFloorCut) - 2.0f);
        CHECK(vmax <= p.ry * hi + 1.0f);
        CHECK(zmax >= p.rz * lo - 1.0f);
        CHECK(zmax <= p.rz * hi + 1.0f);
        // the wall's distance from the centre along 16 directions at the centre's height, as a share of the ellipse's: not all equal
        float least = 10, most = 0;
        const int zc = int(std::lround(p.cz));
        for (int k = 0; k < 16; ++k) {
            const float t = 2.0f * 3.14159265f * float(k) / 16.0f, ct = std::cos(t), st = std::sin(t);
            if (std::cos(t - p.way_in) > 0.9f) continue;   // toward the cave
            const float re = 1.0f / std::sqrt(ct * ct / (p.rx * p.rx) + st * st / (p.ry * p.ry));
            float d = 0;
            for (float s = re * 0.7f; s < re * 1.3f; s += 0.25f) {
                const int u = int(std::lround(p.cu + s * ct)), v = int(std::lround(p.cv + s * st));
                if (p.at(u, v, zc) == Air || p.at(u, v, zc) == Pillar) d = s;
            }
            least = std::min(least, d / re);
            most = std::max(most, d / re);
        }
        CHECK(least >= lo - 0.1f);
        CHECK(most <= hi + 0.1f);
        CHECK(most - least > 0.04f);
    }
}

TEST_CASE("den: the room's cut is in_room's, cell by cell") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        size_t wrong = 0;
        for (int z = p.z0; z < p.z0 + p.nz; ++z)
            for (int v = p.v0; v < p.v0 + p.nv; ++v)
                for (int u = p.u0; u < p.u0 + p.nu; ++u) {
                    if (way_in_cell(p, u, v, z)) continue;
                    const uint8_t c = p.at(u, v, z);
                    wrong += (c == Air || c == Pillar || c == Gold) != detail::in_room(p, u, v, z);
                }
        CHECK(wrong == 0);
    }
}

TEST_CASE("den: the room's roof stays high toward its walls (more a cylinder than an ellipsoid)") {
    // At 0.8 of the radius the wall's noise (it starts at 1 - kWallNoise = 0.85 of the shape's distance) cuts nothing short up to the
    // height where room_d2 reaches 0.85: (0.85^4 - 0.8^4)^(1/4) = 0.58 rz over the centre, 0.88 rz over the floor. (An ellipsoid:
    // 0.29 rz over the centre, 0.59 rz over the floor.)
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        CAPTURE(a[0]);
        int tested = 0;
        for (int k = 0; k < 16; ++k) {
            const float t = 2.0f * 3.14159265f * float(k) / 16.0f, ct = std::cos(t), st = std::sin(t);
            const int u = int(std::lround(p.cu + 0.8f * p.rx * ct)), v = int(std::lround(p.cv + 0.8f * p.ry * st));
            if (p.tun_lo[p.col(u, v)] != kNone) continue;   // the cave
            const int fa = p.floor_at(u, v);
            int top = fa;
            for (int z = fa + 1; z < p.z0 + p.nz; ++z)
                if (detail::in_room(p, u, v, z)) top = z;
            CHECK(float(top - fa) >= 0.85f * p.rz);
            ++tested;
        }
        CHECK(tested >= 8);
    }
}

TEST_CASE("den: pillars stand at about half the radius, round, solid to the roof, with room to stand behind them") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        CAPTURE(a[0]);
        REQUIRE(int(p.pillars.size()) == kPillars);
        const int half = int(std::ceil(kPillarFlare));
        for (const Spot& s : p.pillars) {
            const float du = s.u - p.cu, dv = s.v - p.cv, d = std::sqrt(du * du + dv * dv);
            const float ca = du / d, sa = dv / d, re = 1.0f / std::sqrt(ca * ca / (p.rx * p.rx) + sa * sa / (p.ry * p.ry));
            CHECK(d / re >= kPillarAt - 0.1f);
            CHECK(d / re <= kPillarAt + 0.1f);
            CHECK(d >= kBedRadius + kPillarFlare);
            // round: as wide across as along, about twice the core's radius at mid height
            const int pu = int(std::lround(s.u)), pv = int(std::lround(s.v)), fa = p.floor_at(pu, pv);
            const int zm = fa + kPillarFoot + 4;
            int across = 0, along = 0;
            for (int k = -half - 1; k <= half + 1; ++k) {
                across += p.at(int(std::lround(s.u)) + k, int(std::lround(s.v)), zm) == Pillar;
                along += p.at(int(std::lround(s.u)), int(std::lround(s.v)) + k, zm) == Pillar;
            }
            CHECK(std::abs(across - along) <= 1);
            CHECK(across >= int(2.0f * kPillarCore) - 1);
            CHECK(across <= int(2.0f * kPillarCore) + 2);
            // the core column: floor under it, then pillar to the top of the cut, no air in between
            CHECK(p.at(pu, pv, fa) == Floor);
            int top = fa, gaps = 0;
            for (int z = fa + 1; z < p.z0 + p.nz; ++z)
                if (p.at(pu, pv, z) == Pillar) top = z;
            for (int z = fa + 1; z <= top; ++z) gaps += p.at(pu, pv, z) != Pillar;
            CHECK(gaps == 0);
            CHECK(top >= fa + 8);
            CHECK(p.at(pu, pv, top + 1) != Air);   // it meets the roof
            // behind it, away from the centre, past its base: two blocks of air on the floor
            const int bu = int(std::lround(s.u + ca * float(half + 3))), bv = int(std::lround(s.v + sa * float(half + 3)));
            CHECK(p.at(bu, bv, p.floor_at(bu, bv) + 1) == Air);
            CHECK(p.at(bu, bv, p.floor_at(bu, bv) + 2) == Air);
        }
    }
}

TEST_CASE("den: the dragon's bed at the centre is bare, level floor, the lowest of the room's") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        CAPTURE(a[0]);
        int bad = 0, cells = 0;
        const int r = int(kBedRadius);
        for (int dv = -r; dv <= r; ++dv)
            for (int du = -r; du <= r; ++du) {
                if (float(du * du + dv * dv) > kBedRadius * kBedRadius) continue;
                const int u = int(std::lround(p.cu)) + du, v = int(std::lround(p.cv)) + dv;
                ++cells;
                const int fa = p.floor_at(u, v);
                if (fa != p.floor - int(kFloorDip)) ++bad;
                if (p.at(u, v, fa) != Floor) ++bad;
                for (int z = fa + 1; z <= fa + 8; ++z)
                    if (p.at(u, v, z) != Air) ++bad;
            }
        CHECK(cells > 400);
        CHECK(bad == 0);
        int su = 0, sv = 0;
        REQUIRE(stand_cell(p, int(std::lround(p.cu)), int(std::lround(p.cv)), su, sv));
        CHECK(su == int(std::lround(p.cu)));
        CHECK(sv == int(std::lround(p.cv)));
    }
}

TEST_CASE("den: the way on can be walked from the chamber's floor to the bed") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        CAPTURE(a[0]);
        // a place to stand: two blocks of air over something solid (Keep is the ground's own rock down here)
        auto stand = [&](int u, int v, int z) {
            const uint8_t below = p.at(u, v, z - 1);
            return p.at(u, v, z) == Air && p.at(u, v, z + 1) == Air && (solid(below) || below == Keep);
        };
        const std::array<int, 3> start = {int(std::lround(p.ch_u)), int(std::lround(p.ch_v)), -kHoleDepth + 1};
        REQUIRE(stand(start[0], start[1], start[2]));
        std::set<std::array<int, 3>> seen;
        std::deque<std::array<int, 3>> q;
        q.push_back(start);
        seen.insert(start);
        bool reached = false;
        while (!q.empty() && !reached) {
            const auto c = q.front();
            q.pop_front();
            const float du = float(c[0]) - p.cu, dv = float(c[1]) - p.cv;
            if (c[2] == p.floor_at(c[0], c[1]) + 1 && du * du + dv * dv <= (kBedRadius + 1.0f) * (kBedRadius + 1.0f)) reached = true;
            static const int d4[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (const auto& d : d4)
                for (int dz = 1; dz >= -3; --dz) {   // a block up, or a drop of up to three
                    const std::array<int, 3> n = {c[0] + d[0], c[1] + d[1], c[2] + dz};
                    if (!stand(n[0], n[1], n[2]) || seen.count(n)) continue;
                    // a step up needs head room over the block it leaves
                    if (dz == 1 && p.at(c[0], c[1], c[2] + 2) != Air) continue;
                    seen.insert(n);
                    q.push_back(n);
                }
        }
        CHECK(reached);
    }
}

TEST_CASE("den: the hole is 12 wide, 60 deep, leans 30 degrees, and its +v wall runs unbroken from the chamber's floor") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        CAPTURE(a[0]);
        // width across (u) and along (v) at a few heights, through the hole's middle
        for (int z : {-38, -30, -20, kNeck - 1}) {   // over the chamber
            CAPTURE(z);
            const int mv = int(std::lround(hole_axis_v(float(z))));
            int across = 0, along = 0;
            for (int k = -12; k <= 12; ++k) {
                across += p.at(k, mv, z) == Air;
                along += p.at(0, mv + k, z) == Air;
            }
            CHECK(across >= 10);
            CHECK(across <= 15);
            CHECK(along >= 11);
            CHECK(along <= 17);
            CHECK(detail::in_hole(p, 0, mv, z));
        }
        // its lean: the middle 60 blocks down lies about 35 behind its top
        CHECK(std::abs((hole_axis_v(0.0f) - hole_axis_v(float(-kHoleDepth))) - 34.64f) < 0.1f);
        // the +v wall along u 0, from the chamber's floor up to the plan's top: always rock past the air, moving back as it rises
        // (never more than a block of overhang), the floor under its foot
        int last = INT32_MIN, first = 0, overhang = 0;
        for (int z = -kHoleDepth + 1; z < kNeck; ++z) {
            int front = INT32_MIN;
            for (int v = int(hole_axis_v(float(z))) + 14; v >= int(hole_axis_v(float(z))) - 2; --v)
                if (p.at(0, v, z) == Air) {
                    front = v;
                    break;
                }
            REQUIRE(front != INT32_MIN);
            CHECK(p.at(0, front + 1, z) != Air);
            if (last == INT32_MIN) {
                first = front;
                CHECK(p.at(0, front, z - 1) == Floor);
            } else {
                CHECK(front - last >= -1);
                CHECK(front - last <= 3);
                overhang += front < last;
            }
            last = front;
        }
        const float slope = float(last - first) / float(kNeck - 1 + kHoleDepth - 1);
        CHECK(slope > 0.45f);
        CHECK(slope < 0.7f);
        MESSAGE("den " << a[0] << ": the climbing wall leans " << slope << " a block, " << overhang << " one-block overhangs");
    }
}

TEST_CASE("den: the chamber is about 40 across and 18 high at the hole's foot, lit") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        CAPTURE(a[0]);
        const int cu = int(std::lround(p.ch_u)), cv = int(std::lround(p.ch_v));
        int across = 0, high = 0;
        for (int k = -30; k <= 30; ++k) across += detail::in_chamber(p, cu + k, cv, -kHoleDepth + 2);
        for (int z = -kHoleDepth + 1; z < -kHoleDepth + 30; ++z) high += p.at(cu, cv, z) == Air;
        CHECK(across >= int(2.0f * kChamberRMin * (1.0f - kWallNoise)) - 2);
        CHECK(across <= int(2.0f * kChamberRMax * (1.0f + kWallNoise)) + 2);
        CHECK(high >= 15);
        CHECK(high <= 24);
        // its floor is flat
        size_t floor = 0, wrong = 0;
        for (int v = cv - 15; v <= cv + 15; ++v)
            for (int u = cu - 15; u <= cu + 15; ++u) {
                if (!detail::in_chamber(p, u, v, -kHoleDepth + 1) || detail::in_tunnel(p, u, v, -kHoleDepth)) continue;
                ++floor;
                wrong += p.at(u, v, -kHoleDepth) != Floor;
            }
        CHECK(floor > 300);
        CHECK(wrong == 0);
        // the hole's foot opens into it
        CHECK(p.at(0, int(std::lround(hole_axis_v(float(-kHoleDepth + 2)))), -kHoleDepth + 2) == Air);
    }
}

TEST_CASE("den: the cave goes back from the chamber, turns half round, winds down to the room, and keeps clear of the hole") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        CAPTURE(a[0]);
        // about one block down in four along the way, never steeper than kSlopeMax over a stretch
        CHECK(p.steps_end >= int(float(kCaveDrop) / kSlopeMax));
        CHECK(p.path.front().floor == -kHoleDepth);
        CHECK(p.path[size_t(kSlopeIn) + 4].floor < -kHoleDepth);   // it goes down from the chamber on
        for (size_t s = 20; s < p.path.size(); ++s) CHECK(p.path[s - 20].floor - p.path[s].floor <= int(20.0f * kSlopeMax) + 1);
        CHECK(p.path[size_t(p.steps_end)].floor == p.floor);
        // back (-v) first, then turned round: at the turn's end it heads +v, about two turn radii to the side
        CHECK(p.path[size_t(kStraight)].v < p.ch_v - float(kStraight) + 1.0f);
        const PathPt &t0 = p.path[size_t(p.turn_end) - 1], &t1 = p.path[size_t(p.turn_end)];
        CHECK(t1.v - t0.v > 0.95f);
        CHECK(std::abs(t1.u - p.ch_u) > 1.8f * kTurnRadius);
        // it winds after the turn: the middle wanders off the straight line from there to the room's level
        const PathPt &b = p.path[size_t(p.turn_end)], &e = p.path[size_t(p.steps_end)];
        float off = 0;
        for (int s = p.turn_end; s <= p.steps_end; ++s) {
            const PathPt& q = p.path[size_t(s)];
            const float ex = e.u - b.u, ey = e.v - b.v, len = std::hypot(ex, ey);
            off = std::max(off, std::abs((q.u - b.u) * ey - (q.v - b.v) * ex) / len);
        }
        CHECK(off >= 3.0f);
        // its width changes along the way
        std::set<int> widths;
        for (int s = 30; s < p.steps_end; s += 6) {
            const PathPt& q = p.path[size_t(s)];
            const int cu = int(std::lround(q.u)), cv = int(std::lround(q.v));
            int across = 0;
            for (int du = -12; du <= 12; ++du) across += detail::in_tunnel(p, cu + du, cv, q.floor + 3);
            widths.insert(across);
        }
        CHECK(widths.size() >= 4);
        // from halfway round its turn, it cuts nothing near the hole or the chamber (its shell from theirs: two shells apart)
        size_t near = 0;
        for (size_t s = size_t(kStraight + (p.turn_end - kStraight) / 2); s < p.path.size(); ++s) {
            const PathPt& q = p.path[s];
            const float reach = q.half * (1.0f + kCaveRough) + float(2 * kShell);
            if (dist(q.u - p.ch_u, q.v - p.ch_v) < p.ch_r * (1.0f + kWallNoise) + reach && q.floor < p.ch_cz + kChamberRZ + 2.0f) ++near;
            for (int z = std::max(q.floor, -kHoleDepth); z <= q.floor + int(q.high) + 2 && z < kNeck; ++z)
                if (dist(q.u, (q.v - hole_axis_v(float(z))) / kHoleStretch) < kHoleRadius * (1.0f + kHoleRough) + reach) ++near;
        }
        CHECK(near == 0);
    }
}

TEST_CASE("den: the lights hang in the air of the cave, the chamber and the room, enough to light them, never more than a draw takes") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        CAPTURE(a[0]);
        size_t tunnel = 0, room = 0, dragon = 0;
        std::vector<std::array<double, 3>> local;
        for (const Glow& g : p.glows) {
            const int32_t x = int32_t(std::floor(g.pos[0])) - a[0], y = int32_t(std::floor(g.pos[1])) - a[1];
            const int z = int(std::floor(g.pos[2])) - a[2];
            int u = 0, v = 0;
            unturn(p.rot, x, y, u, v);
            CHECK(p.at(u, v, z) == Air);
            CHECK(g.radius > 0.0f);
            CHECK(g.radius <= 256.0f);   // KY_LIGHT_RADIUS_MAX
            for (float c : g.color) CHECK((c > 0.0f && c <= 2.0f));
            if (g.kind == GlowTunnel) {
                ++tunnel;
                CHECK(((detail::in_tunnel(p, u, v, z) || detail::in_chamber(p, u, v, z) || detail::in_hole(p, u, v, z)) &&
                       !detail::in_room(p, u, v, z)));
                if (z != kHoleGlowZ) CHECK(inside_den(p, double(u), double(v), double(z)));
            } else {
                (g.kind == GlowDragon ? dragon : room) += 1;
                CHECK(detail::in_room(p, u, v, z));
                CHECK(inside_den(p, double(u), double(v), double(z)));
            }
            local.push_back({double(u), double(v), double(z)});
        }
        CHECK(tunnel >= 2 + size_t((p.steps_end + kTunnelLevel - 1) / kGlowStep));   // the chamber's, the hole's, then one every kGlowStep
        CHECK(room == size_t(kPillars));
        CHECK(dragon == 1);
        CHECK(p.glows.size() <= size_t(kGlowLive));   // all of them lit at once, none swapped
        const Glow& d = *std::find_if(p.glows.begin(), p.glows.end(), [](const Glow& g) { return g.kind == GlowDragon; });
        CHECK(d.radius == kDragonGlowRadius);   // smaller than the room's on purpose (den.hpp), so the middle is brightest
        // no place in the den is in the square of more than kGlowOverlap of them (how the render hands lights to the ground)
        int most = 0;
        for (int z = p.z0; z < p.z0 + p.nz; z += 3)
            for (int v = p.v0; v < p.v0 + p.nv; v += 3)
                for (int u = p.u0; u < p.u0 + p.nu; u += 3) {
                    if (p.at(u, v, z) != Air) continue;
                    int n = 0;
                    for (size_t i = 0; i < local.size(); ++i) {
                        const double r = double(p.glows[i].radius) + 32.0;   // a ground patch is up to 32 blocks across
                        n += std::abs(local[i][0] - u) <= r && std::abs(local[i][1] - v) <= r;
                    }
                    most = std::max(most, n);
                }
        CHECK(most <= kGlowOverlap);
        MESSAGE("den " << a[0] << ": " << p.glows.size() << " lights, at most " << most << " over one place");
        // inside: the room, the cave, the chamber; not the ground over them or the land round the hood
        CHECK(inside_den(p, p.cu, p.cv, double(p.floor) + 5.0));
        CHECK(inside_den(p, p.path[40].u, p.path[40].v, double(p.path[40].floor) + 2.0));
        CHECK(inside_den(p, p.ch_u, p.ch_v, -double(kHoleDepth) + 3.0));
        CHECK(!inside_den(p, 0.0, 30.0, 2.0));
        CHECK(!inside_den(p, 0.0, double(kHoleV), 2.0));
        CHECK(!inside_den(p, p.cu, p.cv, double(p.cz + p.rz) + 40.0));
    }
}

TEST_CASE("den: the room's floor dips evenly from its edge to the bed") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        CAPTURE(a[0]);
        const int cu = int(std::lround(p.cu)), cv = int(std::lround(p.cv));
        CHECK(p.floor_at(cu, cv) == p.floor - int(kFloorDip));
        // out from the bed every way: never up, the edge at the floor's own level, no step over one block
        for (int k = 0; k < 16; ++k) {
            const float t = 2.0f * 3.14159265f * float(k) / 16.0f, ct = std::cos(t), st = std::sin(t);
            const float re = 1.0f / std::sqrt(ct * ct / (p.rx * p.rx) + st * st / (p.ry * p.ry));
            int last = p.floor_at(cu, cv);
            for (float s = 0; s <= re; s += 1.0f) {
                const int f = p.floor_at(int(std::lround(p.cu + s * ct)), int(std::lround(p.cv + s * st)));
                CHECK(f >= last);
                CHECK(f - last <= 1);
                last = f;
            }
            CHECK(last == p.floor);
        }
        // where the room is cut the floor block is at floor_at
        size_t wrong = 0, cut = 0;
        for (int v = p.v0; v < p.v0 + p.nv; v += 2)
            for (int u = p.u0; u < p.u0 + p.nu; u += 2) {
                const int fa = p.floor_at(u, v);
                if (!detail::in_room(p, u, v, fa + 1) || detail::in_tunnel(p, u, v, fa + 1)) continue;
                ++cut;
                wrong += p.at(u, v, fa) != Floor && p.at(u, v, fa) != Gold;
            }
        CHECK(cut > 1000);
        CHECK(wrong == 0);
    }
}

TEST_CASE("den: gold is one ridge round the room, open at the way in, off the bed and the pillars' feet") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        CAPTURE(a[0]);
        REQUIRE(int(p.hoards.size()) == kHoards);
        std::set<std::array<int, 3>> gold;
        for (int z = p.z0; z < p.z0 + p.nz; ++z)
            for (int v = p.v0; v < p.v0 + p.nv; ++v)
                for (int u = p.u0; u < p.u0 + p.nu; ++u)
                    if (p.at(u, v, z) == Gold) gold.insert({u, v, z});
        size_t counted = 0;
        for (const Hoard& h : p.hoards) {
            CHECK(h.gap != kPillars - 1);   // never in the gap of the way in
            counted += size_t(h.blocks);
        }
        CHECK(counted == gold.size());
        const float in_u = std::cos(p.way_in), in_v = std::sin(p.way_in);
        const auto in_opening = [&](float du, float dv) { return du * in_u + dv * in_v > 0.0f && std::fabs(du * in_v - dv * in_u) <= kRidgeOpening; };
        constexpr int kBins = 72;
        bool bin_has_gold[kBins] = {};
        for (const auto& g : gold) {
            const uint8_t below = p.at(g[0], g[1], g[2] - 1);
            CHECK((below == Floor || below == Gold));
            const float du = float(g[0]) - p.cu, dv = float(g[1]) - p.cv;
            CHECK(du * du + dv * dv >= kBedRadius * kBedRadius);
            CHECK(!in_opening(du, dv));
            const float turn = std::atan2(dv, du) / (2.0f * 3.14159265f);
            bin_has_gold[std::clamp(int((turn - std::floor(turn)) * kBins), 0, kBins - 1)] = true;
            for (const Spot& s : p.pillars) CHECK(std::hypot(float(g[0]) - s.u, float(g[1]) - s.v) > kPillarFlare + 1.0f);
        }
        // the ridge goes all the way round: every direction well past the opening holds gold
        for (int b = 0; b < kBins; ++b) {
            const float a = (float(b) + 0.5f) / kBins * 2.0f * 3.14159265f, ca = std::cos(a), sa = std::sin(a);
            const float ridge = kHoardAt / std::sqrt(ca * ca / (p.rx * p.rx) + sa * sa / (p.ry * p.ry));
            const float side = std::fabs(ridge * ca * in_v - ridge * sa * in_u);
            if (ridge * (ca * in_u + sa * in_v) > 0.0f && side <= kRidgeOpening + kRidgeEase) continue;
            CAPTURE(b);
            CHECK(bin_has_gold[b]);
        }
        std::set<std::array<int, 3>> left = gold;
        size_t big = 0;
        while (!left.empty()) {
            std::vector<std::array<int, 3>> group = {*left.begin()};
            left.erase(left.begin());
            for (size_t i = 0; i < group.size(); ++i) {
                static const int d6[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
                for (const auto& d : d6) {
                    const std::array<int, 3> n = {group[i][0] + d[0], group[i][1] + d[1], group[i][2] + d[2]};
                    if (left.erase(n)) group.push_back(n);
                }
            }
            ++big;
        }
        CHECK(big == 1);   // one ridge, with no piece apart from it
    }
}

namespace {

// A made-up zone round a den: the ground's top block at ground(u, v) (local), the plan's cuts under kNeck as the fills leave them
// (they come before structure.built), and what shape_zone writes over it.
struct FakeZone {
    const Plan& p;
    std::function<int(int, int)> ground;
    std::unordered_map<int64_t, ZoneBlock> over;
    std::unordered_map<int64_t, int32_t> colmax;
    std::vector<std::array<int32_t, 3>> sets;
    std::unordered_set<int64_t> gone;   // the columns whose grass blade (one at each column's ground top, base ground + 1) was removed
    std::unordered_map<int64_t, ZoneBlock> trees;   // trunk and leaf blocks standing on the ground (test_trees)
    std::set<std::array<int32_t, 3>> tree_cleared;   // the tree blocks set to air
    FakeZone(const Plan& plan, std::function<int(int, int)> g) : p(plan), ground(std::move(g)) {}
    static int64_t key(int32_t x, int32_t y, int32_t z) { return (int64_t(x & 0xFFFFFF) << 36) | (int64_t(y & 0xFFFFFF) << 12) | int64_t(z & 0xFFF); }
    static int64_t ckey(int32_t x, int32_t y) { return (int64_t(x) << 32) ^ int64_t(uint32_t(y)); }
    void local(int32_t x, int32_t y, int& u, int& v) const { unturn(p.rot, x - p.anchor[0], y - p.anchor[1], u, v); }
    ZoneBlock base(int32_t x, int32_t y, int32_t z) const {
        int u, v;
        local(x, y, u, v);
        const int lz = z - p.anchor[2];
        if (lz < kNeck) {
            const uint8_t c = p.at(u, v, lz);
            if (c == Air) return {{0, 0, 0}, kKindAir};
            if (c == Floor || c == Pillar || c == Gold) return {{30, 30, 30}, kKindRock};
        }
        if (lz <= ground(u, v)) return {{60, 140, 40}, kKindSolid};
        return {{0, 0, 0}, kKindAir};
    }
    bool get(int32_t x, int32_t y, int32_t z, ZoneBlock& out) const {
        const auto it = over.find(key(x, y, z));
        if (it != over.end()) out = it->second;
        else {
            const auto t = trees.find(key(x, y, z));
            out = t != trees.end() ? t->second : base(x, y, z);
        }
        return true;
    }
    bool set(int32_t x, int32_t y, int32_t z, const ZoneBlock& b) {
        {
            ZoneBlock was;
            get(x, y, z, was);
            const unsigned k = was.type & kKindMask;
            if (k == kKindTree || k == kKindLeaves) tree_cleared.insert({x, y, z});
        }
        over[key(x, y, z)] = b;
        auto& m = colmax[ckey(x, y)];
        if (z > m) m = z;
        sets.push_back({x, y, z});
        return true;
    }
    uint32_t remove_plants(int32_t x, int32_t y, int32_t z0, int32_t z1) {
        int u, v;
        local(x, y, u, v);
        const int32_t base = p.anchor[2] + ground(u, v) + 1;
        return base >= z0 && base <= z1 && gone.insert(ckey(x, y)).second ? 1u : 0u;
    }
    bool top(int32_t x, int32_t y, int32_t& z) const {
        int u, v;
        local(x, y, u, v);
        z = p.anchor[2] + ground(u, v);
        const auto it = colmax.find(ckey(x, y));
        if (it != colmax.end()) z = std::max(z, it->second);
        for (int i = 0; i < 400; ++i, --z) {
            ZoneBlock b;
            get(x, y, z, b);
            const unsigned k = b.type & kKindMask;
            if (k != kKindAir && k != kKindWater) return true;
        }
        return true;
    }
    bool solid_local(int u, int v, int z) const {
        int32_t w[3];
        p.world(u, v, z, w);
        ZoneBlock b;
        get(w[0], w[1], w[2], b);
        return (b.type & kKindMask) != kKindAir;
    }
};

float bump(float u, float v, float cu, float cv, float r, float h) {
    const float d = std::sqrt((u - cu) * (u - cu) + (v - cv) * (v - cv)) / r;
    return d >= 1.0f ? 0.0f : h * smooth(1.0f - d);
}

struct Ground {
    std::string name;
    std::function<int(int, int)> at;
    int climb = 0;   // the most the steps may stop over the ground in front: a climb up a wall that high (Ctrl and W)
};
const std::vector<Ground>& grounds() {
    static const std::vector<Ground> g = {
        {"flat at the terrain height", [](int, int) { return 0; }},
        {"30 over it (the vegetation hills)", [](int, int) { return 30; }},
        {"64 over it", [](int, int) { return 64; }},
        {"6 under it", [](int, int) { return -6; }},
        {"sloping across", [](int u, int) { return 10 + int(std::floor(0.3f * float(u))); }},
        {"rising in front of the opening", [](int, int v) { return v > 0 ? int(0.4f * float(v)) : 0; }},
        {"falling in front of the opening", [](int, int v) { return v > 0 ? std::max(-7, -int(0.3f * float(v))) : 0; }},
        {"a hill beside the hole", [](int u, int v) { return int(bump(float(u), float(v), 14.0f, -12.0f, 20.0f, 16.0f)); }},
        // the hood moves up the hole's lean (+v) as its sill rises, onto this hill: no way's steps reach the ground
        {"a hill in front of the +v side", [](int u, int v) { return int(bump(float(u), float(v), 0.0f, 14.0f, 22.0f, 24.0f)); }, 6},
        {"a cliff on the +u side", [](int u, int) { return u > 8 ? 25 : 0; }},
        {"a pit round the hole", [](int u, int v) { return dist(float(u), float(v) + 12.0f) < 26.0f ? 0 : 18; }},
        {"a mound under the hood", [](int u, int v) { return int(bump(float(u), float(v), -6.0f, -16.0f, 12.0f, 9.0f)); }},
    };
    return g;
}

}  // namespace

TEST_CASE("den: the hood sits on the real ground, can be walked into from in front, and leads down the hole to the chamber") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        CAPTURE(a[0]);
        const int32_t x0 = int32_t(std::floor(double(a[0]) / kZoneSide)) * kZoneSide, y0 = int32_t(std::floor(double(a[1]) / kZoneSide)) * kZoneSide;
        for (const Ground& gr : grounds()) {
            CAPTURE(gr.name);
            FakeZone zone(p, gr.at);
            const ZoneShaped r = shape_zone(p, x0, y0, zone);
            REQUIRE(r.base != kNone);
            const Hood h = r.place.hood;
            CHECK(h.base == r.base);
            auto at_along = [&](float along, float across, int& u, int& v) {
                u = int(std::lround(h.cu + along * h.ca - across * h.sa)), v = int(std::lround(h.cv + along * h.sa + across * h.ca));
            };
            // the entrance stands over all terrain: no ground in front of its opening (kOpenClear blocks past its wall, the opening's
            // width) higher than the sill, none under the hood over half its height higher (the hollow is cut out of it), its steps
            // meet the ground
            size_t over = 0;
            for (int v = int(h.cv) - 22; v <= int(h.cv) + 22; ++v)
                for (int u = -22; u <= 22; ++u)
                    if (dist(float(u) - h.cu, float(v) - h.cv) <= p.hood_r) over += gr.at(u, v) > h.base + int(p.hood_h * kBury);
            for (int k = 1; k <= kOpenClear; ++k)
                for (int x = -int(p.open_half); x <= int(p.open_half); ++x) {
                    int u, v;
                    at_along(p.hood_r + float(k), float(x), u, v);
                    over += gr.at(u, v) > h.base;
                }
            CHECK(over == 0);
            CHECK(h.base >= r.place.ground_hole);   // the hole's rim is never under its ground
            CHECK(r.place.short_by <= gr.climb);
            // the opening: open through the wall over the sill, the sill solid
            int ou, ov;
            at_along(p.hood_r - 1.0f, 0.0f, ou, ov);
            CHECK(!zone.solid_local(ou, ov, h.base + 1));
            CHECK(!zone.solid_local(ou, ov, h.base + 2));
            CHECK(zone.solid_local(ou, ov, h.base));
            // it never faces back over the hole's lean
            CHECK(h.sa > -0.01f);
            // roofed over the hole
            bool roof = false;
            for (int z = h.base + 1; z <= h.base + int(p.hood_h * (1.0f + kHoodNoise)) + 1; ++z) roof = roof || zone.solid_local(0, int(std::lround(h.cv)), z);
            CHECK(roof);
            // nothing changed outside the hood's columns over kNeck, and under it only the plan's recolours
            std::set<std::array<int32_t, 3>> recol;
            for (const Recolor& c : p.recolors) recol.insert({c.pos[0], c.pos[1], c.pos[2]});
            size_t outside = 0, odd = 0;
            for (const auto& s : zone.sets) {
                int u, v;
                zone.local(s[0], s[1], u, v);
                if (s[2] - a[2] >= kNeck) outside += !hood_touches(p, h, u, v) && !zone.tree_cleared.count(s);
                else odd += !recol.count(s);
            }
            CHECK(outside == 0);
            CHECK(odd == 0);
            CHECK(r.hood > 500);
            // it never floats: under each column of its rim, the block under its lowest block over the ground is solid
            size_t floating = 0;
            for (int v = int(h.cv) - 26; v <= int(h.cv) + 26; ++v)
                for (int u = -26; u <= 26; ++u) {
                    if (!detail::under_hood(p, h, u, v) || detail::hole_e(p, u, v, h.base) < 1.6f) continue;
                    const int g = gr.at(u, v);
                    if (g >= h.base - int(kFunnelDrop) - 1) continue;   // the ground stands in the hood: the hollow is cut from it
                    bool tube = false;   // the hole's top runs up through this column (walled where it stands over the ground)
                    for (int z = std::max(g + 1, kNeck); z <= h.base && !tube; ++z) tube = detail::hole_e(p, u, v, z) < 1.4f;
                    if (tube) continue;
                    int lowest = INT32_MIN;
                    for (int z = g + 1; z <= h.base + 30; ++z)
                        if (zone.solid_local(u, v, z)) {
                            lowest = z;
                            break;
                        }
                    if (lowest != INT32_MIN && lowest > g + 1 && !zone.solid_local(u, v, lowest - 1)) ++floating;
                }
            CHECK(floating == 0);
            // grass is not a block: a blade on the ground's top (base ground + 1) the hood left hanging over a cut or buried in rock
            // is gone, and one it left standing on ground in the open stays
            size_t hanging = 0, buried = 0, lost = 0;
            for (int v = int(h.cv) - 40; v <= int(h.cv) + 40; ++v)
                for (int u = -40; u <= 40; ++u) {
                    int32_t w[3];
                    p.world(u, v, gr.at(u, v), w);   // the ground block
                    const bool gone = zone.gone.count(FakeZone::ckey(w[0], w[1])) != 0;
                    ZoneBlock below = {}, in = {};
                    zone.get(w[0], w[1], w[2], below);
                    zone.get(w[0], w[1], w[2] + 1, in);
                    const bool supported = ground_kind(below), free_cell = !ground_kind(in);
                    if (!gone) hanging += !supported, buried += !free_cell;
                    else lost += supported && free_cell;
                }
            CHECK(hanging == 0);
            CHECK(buried == 0);
            CHECK(lost == 0);
            CHECK(r.plants > 0);
            // a walk from the ground in front of the opening, in through it, down the funnel and the hole (falls allowed) to the
            // chamber's floor
            auto stand = [&](int u, int v, int z) { return !zone.solid_local(u, v, z) && !zone.solid_local(u, v, z + 1) && zone.solid_local(u, v, z - 1); };
            int su, sv;
            at_along(p.hood_r + float(kOpenSteps) + 3.0f, 0.0f, su, sv);
            const std::array<int, 3> start = {su, sv, gr.at(su, sv) + 1};
            REQUIRE(stand(start[0], start[1], start[2]));
            std::set<std::array<int, 3>> seen = {start};
            std::deque<std::array<int, 3>> q = {start};
            bool reached = false;
            while (!q.empty() && !reached && seen.size() < 400000) {
                const auto c = q.front();
                q.pop_front();
                if (c[2] == -kHoleDepth + 1) reached = true;
                static const int d4[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                for (const auto& d : d4) {
                    const int u = c[0] + d[0], v = c[1] + d[1];
                    if (std::abs(u) > 70 || v < -110 || v > 90) continue;
                    std::array<int, 3> n = {u, v, c[2]};
                    int up = 0;   // a block up, or a climb up a wall where the ground allows one
                    for (int k = 1; k <= 1 + gr.climb && !up; ++k) {
                        bool clear = true;
                        for (int z = c[2] + 2; z <= c[2] + k + 1 && clear; ++z) clear = !zone.solid_local(c[0], c[1], z);
                        if (clear && stand(u, v, c[2] + k)) up = k;
                    }
                    if (up) n[2] = c[2] + up;
                    else if (!stand(u, v, c[2])) {
                        if (zone.solid_local(u, v, c[2]) || zone.solid_local(u, v, c[2] + 1)) continue;
                        int z = c[2];   // over the edge: fall
                        while (z > -kHoleDepth - 4 && !zone.solid_local(u, v, z - 1)) --z;
                        if (!stand(u, v, z)) continue;
                        n[2] = z;
                    }
                    if (seen.insert(n).second) q.push_back(n);
                }
            }
            if (!reached) {
                int lowest = 1 << 30;
                float nearest = 1e9f;
                for (const auto& c : seen) {
                    lowest = std::min(lowest, c[2]);
                    nearest = std::min(nearest, dist(float(c[0]) - h.cu, float(c[1]) - h.cv));
                }
                MESSAGE("walk: " << seen.size() << " places, lowest " << lowest << ", nearest the hood's middle " << nearest << ", start " << start[0] << " " << start[1] << " " << start[2]);
            }
            if (!reached) {   // a side view along the opening, for the log: # solid, . air, g the ground's top
                for (int z = h.base + 14; z >= h.base - 30; --z) {
                    std::string row;
                    for (int k = -24; k <= 40; ++k) {
                        int u, v;
                        at_along(float(k), 0.0f, u, v);
                        row += gr.at(u, v) == z ? (zone.solid_local(u, v, z) ? 'g' : 'x') : zone.solid_local(u, v, z) ? '#' : '.';
                    }
                    MESSAGE(z << "	" << row);
                }
            }
            CHECK(reached);
            // and the climbing wall goes on up the hole's top to the hood's floor: rock past the air along u 0, moving back as it rises
            int last = INT32_MIN;
            size_t broken = 0;
            for (int z = kNeck; z < h.base - int(kFunnelDrop); ++z) {
                int front = INT32_MIN;
                for (int v = int(hole_axis_v(float(z))) + 14; v >= int(hole_axis_v(float(z))) - 2; --v)
                    if (!zone.solid_local(0, v, z)) {
                        front = v;
                        break;
                    }
                if (front == INT32_MIN || !zone.solid_local(0, front + 1, z)) ++broken;
                else if (last != INT32_MIN && (front - last < -1 || front - last > 3)) ++broken;
                last = front;
            }
            CHECK(broken == 0);
            MESSAGE("den " << a[0] << ", " << gr.name << ": sill " << r.base << " (hole " << r.place.ground_hole << ", under " << r.place.under
                           << ", front " << r.place.front_low << ".." << r.place.front << "), opening " << int(std::lround(h.open_a * 57.29578f))
                           << " deg, steps short by " << r.place.short_by << ", " << r.hood << " blocks, " << seen.size() << " places walked");
        }
    }
}

TEST_CASE("den: the hood keeps to the anchor's zone, or the den is refused") {
    size_t refused = 0, n = 0;
    std::set<int> rots;
    for (int32_t x = 3; x < 256; x += 7)
        for (int32_t y = 5; y < 256; y += 11) {
            const int32_t ax = 8388608 + x, ay = 8388608 - 256 + y;
            bool no = false;
            const int rot = hood_turn(ax, ay, den_seed(ax, ay), &no);
            ++n;
            if (no) {
                ++refused;
                continue;
            }
            rots.insert(rot);
            const int32_t zx = int32_t(std::floor(double(ax) / kZoneSide)) * kZoneSide, zy = int32_t(std::floor(double(ay) / kZoneSide)) * kZoneSide;
            for (float u : {-kHoodSideU, kHoodSideU})
                for (float v : {kHoodBackV, kHoodFrontV}) {
                    int32_t wx, wy;
                    turn(rot, int(u < 0 ? std::floor(u) : std::ceil(u)), int(v < 0 ? std::floor(v) : std::ceil(v)), wx, wy);
                    CHECK(ax + wx >= zx);
                    CHECK(ax + wx < zx + kZoneSide);
                    CHECK(ay + wy >= zy);
                    CHECK(ay + wy < zy + kZoneSide);
                }
        }
    CHECK(rots.size() == 4);
    MESSAGE(refused << " of " << n << " anchors refused");
    CHECK(refused * 100 < n * 45);
    // a refused plan's zone gets no hood
    for (int32_t x = 0; x < 8; ++x) {
        bool no = false;
        (void)hood_turn(8388608 + x, 8388608 + 128, 1u, &no);
        CHECK(no);
    }
}

TEST_CASE("den: the fills and recolours give back exactly the plan's cells") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        CAPTURE(a[0]);
        std::map<std::array<int32_t, 3>, std::pair<Rgb, uint8_t>> written;
        size_t overlaps = 0;
        for (const Fill& f : p.fills)
            for (int32_t z = f.min[2]; z < f.max[2]; ++z)
                for (int32_t y = f.min[1]; y < f.max[1]; ++y)
                    for (int32_t x = f.min[0]; x < f.max[0]; ++x)
                        if (!written.emplace(std::array<int32_t, 3>{x, y, z}, std::make_pair(f.color, f.type)).second) ++overlaps;
        CHECK(overlaps == 0);
        size_t want = 0, wrong = 0, walls = 0, high = 0;
        for (int z = p.z0; z < p.z0 + p.nz; ++z)
            for (int v = p.v0; v < p.v0 + p.nv; ++v)
                for (int u = p.u0; u < p.u0 + p.nu; ++u) {
                    const uint8_t c = p.at(u, v, z);
                    if (c != Keep) high += z >= kNeck;
                    if (c == Wall || c == TunnelFloor) ++walls;
                    if (!dragon::den::written(c)) continue;
                    ++want;
                    int32_t w[3];
                    p.world(u, v, z, w);
                    const auto it = written.find({w[0], w[1], w[2]});
                    if (it == written.end() || it->second.first != detail::color_of(p, Cell(c), u, v, z) ||
                        it->second.second != detail::type_of(Cell(c)))
                        ++wrong;
                }
        CHECK(want == written.size());
        CHECK(wrong == 0);
        CHECK(walls == p.recolors.size());
        CHECK(high == 0);   // nothing from kNeck up: that is shape_zone's, on the real ground
        MESSAGE("den " << a[0] << ": " << p.fills.size() << " fills for " << want << " blocks, " << p.recolors.size() << " to recolour, "
                       << p.glows.size() << " lights, " << p.hoards.size() << " heaps, turn " << p.rot);
    }
}

TEST_CASE("den: the structure file holds the den: reach, height, the piece's size") {
    const std::string toml = slurp_text(std::string(DB_MOD_DIR) + "/assets/structures/den.structure.toml");
    REQUIRE(!toml.empty());
    int reach = 0, hlo = 0, hhi = 0;
    const size_t r = toml.find("\nreach = "), h = toml.find("\nheight = [");
    REQUIRE(r != std::string::npos);
    REQUIRE(h != std::string::npos);
    REQUIRE(std::sscanf(toml.c_str() + r, "\nreach = %d", &reach) == 1);
    REQUIRE(std::sscanf(toml.c_str() + h, "\nheight = [%d, %d]", &hlo, &hhi) == 2);
    CHECK(reach == kReach);
    CHECK(hlo == kHeightMin);
    CHECK(hhi == kHeightMax);
    int most = 0;
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        auto within = [&](const int32_t c[3]) {
            most = std::max({most, std::abs(c[0] - a[0]), std::abs(c[1] - a[1])});
            return std::abs(c[0] - a[0]) <= reach && std::abs(c[1] - a[1]) <= reach && c[2] >= a[2] + hlo && c[2] <= a[2] + hhi;
        };
        size_t out = 0;
        for (const Fill& f : p.fills) {
            const int32_t hi[3] = {f.max[0] - 1, f.max[1] - 1, f.max[2] - 1};
            out += !within(f.min) || !within(hi);
        }
        for (const Recolor& c : p.recolors) out += !within(c.pos);
        CHECK(out == 0);
    }
    MESSAGE("the dens reach " << most << " blocks from their anchors (kReach " << kReach << ")");
    // the hood reaches at most kHoodFrontV, and up to kNeckMost plus its height
    CHECK(int(std::ceil(kHoodFrontV)) < kReach);
    // the piece is one block
    const std::string cub = slurp_text(std::string(DB_MOD_DIR) + "/assets/structures/den/mouth.cub");
    REQUIRE(cub.size() >= 12);
    uint32_t size[3];
    std::memcpy(size, cub.data(), 12);
    CHECK(size[0] == uint32_t(kMouthW));
    CHECK(size[1] == uint32_t(kMouthD));
    CHECK(size[2] == uint32_t(kMouthH));
}

TEST_CASE("den: the footprint holds the den, and placement.area holds every footprint") {
    // every block of the test dens lies within its plan's footprint
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        const double f = double(footprint(p));
        double most = 0.0;
        auto at = [&](int32_t x, int32_t y) { most = std::max(most, std::hypot(double(x - a[0]), double(y - a[1]))); };
        for (const Fill& b : p.fills)
            for (const int32_t x : {b.min[0], b.max[0] - 1})
                for (const int32_t y : {b.min[1], b.max[1] - 1}) at(x, y);
        for (const Recolor& c : p.recolors) at(c.pos[0], c.pos[1]);
        CHECK(most <= f);
        MESSAGE("den at " << a[0] << " " << a[1] << ": blocks out to " << most << ", footprint " << f);
    }
    // and kArea holds the footprint of 3,000 layouts (make_layout is enough: footprint reads the layout's parts only)
    float widest = 0.0f;
    for (int i = 0; i < 3000; ++i) {
        const Plan l = make_layout(8388608 + 128 + (i % 60) * 256, 8388608 + 128 + (i / 60) * 256, 150);
        if (!l.refused) widest = std::max(widest, footprint(l));
    }
    MESSAGE("the widest footprint of 3,000 layouts: " << widest << " blocks (kArea " << kArea << ")");
    CHECK(widest <= float(kArea));
    const std::string toml = slurp_text(std::string(DB_MOD_DIR) + "/assets/structures/den.structure.toml");
    const size_t r = toml.find("\narea = ");
    REQUIRE(r != std::string::npos);
    int area = 0;
    REQUIRE(std::sscanf(toml.c_str() + r, "\narea = %d", &area) == 1);
    CHECK(area == kArea);
}

TEST_CASE("den: the dragon's spot lies in one zone, the one that makes the dragon") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        int32_t s[3] = {0, 0, 0};
        p.dragon_spot(s);
        const int32_t x0 = int32_t(std::floor(double(s[0]) / 256.0)) * 256, y0 = int32_t(std::floor(double(s[1]) / 256.0)) * 256;
        CHECK(p.spot_in_zone(x0, y0));
        int holders = 0;
        for (int dx = -256; dx <= 256; dx += 256)
            for (int dy = -256; dy <= 256; dy += 256) holders += p.spot_in_zone(x0 + dx, y0 + dy) ? 1 : 0;
        CHECK(holders == 1);
        CHECK(s[2] < a[2]);   // the room is under the anchor
    }
}

TEST_CASE("den: turns, and the dragon facing the cave") {
    for (int rot = 0; rot < 4; ++rot)
        for (int u = -3; u <= 3; ++u)
            for (int v = -3; v <= 3; ++v) {
                int32_t x, y;
                int bu, bv;
                turn(rot, u, v, x, y);
                unturn(rot, x, y, bu, bv);
                CHECK(bu == u);
                CHECK(bv == v);
            }
    std::set<int> rots;
    for (int i = 0; i < 64; ++i) {
        const Plan p = make_layout(8388608 + 128 + (i % 8) * 3, 8388608 + 120 + (i / 8) * 3, 100);
        rots.insert(p.rot);
        // yaw_of: the yaw (counter-clockwise from +y) points along the local direction
        for (float ang : {0.0f, 1.0f, p.way_in}) {
            double f[3], b[3];
            p.world_f(10.0f * std::cos(ang), 10.0f * std::sin(ang), 0.0f, f);
            p.world_f(0.0f, 0.0f, 0.0f, b);
            const double r = double(p.yaw_of(ang)) * 3.14159265358979 / 180.0;
            CHECK(std::abs(-std::sin(r) * 10.0 - (f[0] - b[0])) < 1e-3);
            CHECK(std::abs(std::cos(r) * 10.0 - (f[1] - b[1])) < 1e-3);
        }
        CHECK(p.yaw_in() == p.yaw_of(p.way_in));
        // the piece is the anchor block
        CHECK(p.mouth_pos[2] == 100);
    }
    CHECK(rots.size() == 4);
}

TEST_CASE("den: about one den in ten holds the black dragon, fixed by its seed") {
    int black = 0;
    const int n = 4000;
    for (int i = 0; i < n; ++i) {
        const uint32_t s = den_seed(i * 31, i * 17 + 5);
        CHECK(den_is_black(s) == den_is_black(s));
        black += den_is_black(s);
    }
    CHECK(black > n / kBlackOneIn * 7 / 10);
    CHECK(black < n / kBlackOneIn * 13 / 10);
    const Plan p = make_plan(4242, 2424, 80);
    CHECK(p.black == den_is_black(den_seed(4242, 2424)));
}

TEST_CASE("den: gold_blocks lists exactly the plan's gold cells with air beside them, in world blocks") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        std::vector<std::array<int32_t, 3>> want;
        for (int v = p.v0; v < p.v0 + p.nv; ++v)
            for (int u = p.u0; u < p.u0 + p.nu; ++u)
                for (int z = p.z0; z < p.z0 + p.nz; ++z)
                    if (p.at(u, v, z) == Gold && (p.at(u + 1, v, z) == Air || p.at(u - 1, v, z) == Air || p.at(u, v + 1, z) == Air ||
                                                  p.at(u, v - 1, z) == Air || p.at(u, v, z + 1) == Air || p.at(u, v, z - 1) == Air)) {
                        int32_t w[3];
                        p.world(u, v, z, w);
                        want.push_back({w[0], w[1], w[2]});
                    }
        const std::vector<int32_t> got = gold_blocks(p);
        REQUIRE(got.size() == want.size() * 3);
        for (size_t i = 0; i < want.size(); ++i) {
            CHECK(got[i * 3] == want[i][0]);
            CHECK(got[i * 3 + 1] == want[i][1]);
            CHECK(got[i * 3 + 2] == want[i][2]);
        }
        if (!p.refused) CHECK(!want.empty());
        CHECK(want.size() <= 16384u);   // one set of emtweaks:metal
    }
    CHECK(gold_blocks(make_layout(anchors()[0][0], anchors()[0][1], anchors()[0][2])).empty());
}

TEST_CASE("den: the coin list is about one in five 2 x 2 gold places, the same from the same seed") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        const Plan q = make_plan(a[0], a[1], a[2]);
        const std::vector<Coin> c1 = coin_list(p), c2 = coin_list(q);
        REQUIRE(c1.size() == c2.size());
        for (size_t i = 0; i < c1.size(); ++i) {
            CHECK(c1[i].x == c2[i].x);
            CHECK(c1[i].y == c2[i].y);
            CHECK(c1[i].z == c2[i].z);
            CHECK(c1[i].yaw == c2[i].yaw);
            CHECK(c1[i].scale == c2[i].scale);
            CHECK(c1[i].yaw >= 0.0f);
            CHECK(c1[i].yaw < 6.2832f);
            CHECK(c1[i].scale >= kCoinScaleMin);
            CHECK(c1[i].scale <= kCoinScaleMax);
        }
        // a place is 2 x 2 gold tops at one height with air over all four; the pile stands on them, and no two places share a column
        std::vector<std::array<int, 2>> local;
        const std::vector<Coin> places = coin_places(p, &local);
        REQUIRE(places.size() == local.size());
        std::set<std::array<int, 2>> columns;
        for (size_t i = 0; i < places.size(); ++i) {
            const int u = local[i][0], v = local[i][1];
            int low = INT32_MAX, high = INT32_MIN;
            for (int dv = 0; dv < 2; ++dv)
                for (int du = 0; du < 2; ++du) {
                    CHECK(columns.insert({u + du, v + dv}).second);
                    int z = p.floor_at(u + du, v + dv) + 1;
                    REQUIRE(p.at(u + du, v + dv, z) == Gold);
                    while (p.at(u + du, v + dv, z) == Gold) ++z;
                    CHECK(p.at(u + du, v + dv, z) == Air);
                    low = std::min(low, z - 1), high = std::max(high, z - 1);
                }
            CHECK(high == low);
            int32_t w0[3], w1[3];
            p.world(u, v, low, w0);
            p.world(u + 1, v + 1, low, w1);
            CHECK(places[i].x == std::min(w0[0], w1[0]));
            CHECK(places[i].y == std::min(w0[1], w1[1]));
            CHECK(places[i].z == w0[2]);
        }
        // the coins are some of the places on the gold and beside it, about kCoinChance percent of them
        const std::vector<Coin> stone = coin_stone_places(p);
        std::set<std::array<int32_t, 3>> at;
        for (const Coin& c : places) at.insert({c.x, c.y, c.z});
        for (const Coin& c : stone) at.insert({c.x, c.y, c.z});
        for (const Coin& c : c1) CHECK(at.count({c.x, c.y, c.z}) == 1);
        if (!p.refused) {
            REQUIRE(places.size() >= 200);
            const double share = double(c1.size()) / double(places.size() + stone.size());
            CHECK(share > 0.13);
            CHECK(share < 0.27);
        }
        // a different den gives a different list
    }
    CHECK(coin_list(make_layout(anchors()[0][0], anchors()[0][1], anchors()[0][2])).empty());
    const auto& a0 = anchors()[0];
    const auto& a1 = anchors()[1];
    const std::vector<Coin> d0 = coin_list(make_plan(a0[0], a0[1], a0[2])), d1 = coin_list(make_plan(a1[0], a1[1], a1[2]));
    CHECK((d0.size() != d1.size() || (!d0.empty() && (d0[0].x != d1[0].x || d0[0].y != d1[0].y))));
}

TEST_CASE("den: every pile faces one of the four quarter turns, about evenly") {
    int count[4] = {};
    int total = 0;
    for (const auto& a : anchors())
        for (const Coin& c : coin_list(make_plan(a[0], a[1], a[2]))) {
            const float turns = c.yaw / (6.2831853f / 4.0f);
            const int q = int(std::lround(turns));
            REQUIRE(q >= 0);
            REQUIRE(q < 4);
            CHECK(std::fabs(turns - float(q)) < 1e-4f);
            ++count[q];
            ++total;
        }
    REQUIRE(total >= 500);
    for (int q = 0; q < 4; ++q) {
        CAPTURE(q);
        CHECK(std::fabs(100.0 * count[q] / total - 25.0) < 5.0);
    }
}

TEST_CASE("den: stone places are flat 2 x 2 floor beside the gold, off the bed and out of the way in") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        CAPTURE(a[0]);
        std::vector<std::array<int, 2>> local, gold_local;
        const std::vector<Coin> stone = coin_stone_places(p, &local);
        (void)coin_places(p, &gold_local);
        REQUIRE(stone.size() == local.size());
        if (!p.refused) CHECK(stone.size() >= 40);
        std::set<std::array<int, 2>> columns;
        for (const auto& g : gold_local)
            for (int dv = 0; dv < 2; ++dv)
                for (int du = 0; du < 2; ++du) columns.insert({g[0] + du, g[1] + dv});
        const float in_u = std::cos(p.way_in), in_v = std::sin(p.way_in);
        const auto has_gold = [&](int u, int v) { return p.at(u, v, p.floor_at(u, v) + 1) == Gold; };
        for (size_t i = 0; i < stone.size(); ++i) {
            const int u = local[i][0], v = local[i][1], fa = p.floor_at(u, v);
            for (int dv = 0; dv < 2; ++dv)
                for (int du = 0; du < 2; ++du) {
                    CHECK(columns.insert({u + du, v + dv}).second);   // shares a column with no other place, on stone or on gold
                    CHECK(p.floor_at(u + du, v + dv) == fa);
                    CHECK(p.at(u + du, v + dv, fa) == Floor);
                    CHECK(p.at(u + du, v + dv, fa + 1) == Air);
                    const float x = float(u + du) - p.cu, y = float(v + dv) - p.cv;
                    CHECK(x * x + y * y >= (kBedRadius + 2.0f) * (kBedRadius + 2.0f));
                    CHECK_FALSE((x * in_u + y * in_v > 0.0f && std::fabs(x * in_v - y * in_u) <= kRidgeOpening));
                }
            CHECK((has_gold(u - 1, v) || has_gold(u - 1, v + 1) || has_gold(u + 2, v) || has_gold(u + 2, v + 1) || has_gold(u, v - 1) ||
                   has_gold(u + 1, v - 1) || has_gold(u, v + 2) || has_gold(u + 1, v + 2)));
            int32_t w0[3], w1[3];
            p.world(u, v, fa, w0);
            p.world(u + 1, v + 1, fa, w1);
            CHECK(stone[i].x == std::min(w0[0], w1[0]));
            CHECK(stone[i].y == std::min(w0[1], w1[1]));
            CHECK(stone[i].z == w0[2]);
        }
    }
    CHECK(coin_stone_places(make_layout(anchors()[0][0], anchors()[0][1], anchors()[0][2])).empty());
}

TEST_CASE("den: the piles follow their shares: a 40, c 30, b, d and e 10 each") {
    CHECK(std::accumulate(std::begin(kPileShare), std::end(kPileShare), 0u) == 100u);
    int count[kPileCount] = {};
    int total = 0;
    for (const auto& a : anchors())
        for (const Coin& c : coin_list(make_plan(a[0], a[1], a[2]))) {
            const int kind = coin_kind(c);
            REQUIRE(kind >= 0);
            REQUIRE(kind < kPileCount);
            ++count[kind];
            ++total;
        }
    REQUIRE(total >= 500);
    for (int i = 0; i < kPileCount; ++i) {
        CAPTURE(i);
        CHECK(std::fabs(100.0 * count[i] / total - double(kPileShare[i])) < 5.0);
    }
}

TEST_CASE("den: a plan and a hood are quick to make") {
    auto t0 = std::chrono::steady_clock::now();
    for (const auto& a : anchors()) (void)make_plan(a[0], a[1], a[2]);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / double(anchors().size());
    const auto& a = anchors()[0];
    const Plan p = make_plan(a[0], a[1], a[2]);
    const int32_t x0 = int32_t(std::floor(double(a[0]) / kZoneSide)) * kZoneSide, y0 = int32_t(std::floor(double(a[1]) / kZoneSide)) * kZoneSide;
    t0 = std::chrono::steady_clock::now();
    FakeZone zone(p, [](int, int) { return 30; });
    (void)shape_zone(p, x0, y0, zone);
    const double hood_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    MESSAGE("make_plan: " << ms << " ms a den; shape_zone with the hood: " << hood_ms << " ms");
#if defined(__SSE2_MATH__)
    CHECK(ms < 200.0);   // the mod builds SSE
    CHECK(hood_ms < 200.0);
#else
    CHECK(ms < 450.0);   // x87 math, as the loader's tests build
    CHECK(hood_ms < 450.0);
#endif
}

// A tree the hood touches goes whole: its trunk and every leaf, even where the crown reaches past the footprint; a tree beside it
// whose crown touches it, and a tree further off, stay as they are.
TEST_CASE("den: a tree the hood touches is cleared whole, its neighbours stay") {
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        CAPTURE(a[0]);
        const int32_t x0 = int32_t(std::floor(double(a[0]) / kZoneSide)) * kZoneSide, y0 = int32_t(std::floor(double(a[1]) / kZoneSide)) * kZoneSide;
        const auto flat = [](int, int) { return 0; };
        FakeZone probe(p, flat);
        const ZoneShaped first = shape_zone(p, x0, y0, probe);
        REQUIRE(first.base != kNone);
        const Hood h = first.place.hood;
        // A: a column just outside the footprint, its crown (3 blocks round) reaching into it. C: eight columns on from A along one axis,
        // its crown touching A's and clear of every column the hood writes over. B: well away from the hood.
        auto touched = [&](int u, int w, int r) {   // does the hood write in a column within r of (u, w)?
            for (int du = -r; du <= r; ++du)
                for (int dw = -r; dw <= r; ++dw)
                    if (hood_touches(p, h, u + du, w + dw)) return true;
            return false;
        };
        auto footprint_near = [&](int u, int w, int r) {
            for (int du = -r; du <= r; ++du)
                for (int dw = -r; dw <= r; ++dw)
                    if (detail::under_hood(p, h, u + du, w + dw)) return true;
            return false;
        };
        int au = 0, av = 0, cu = 0, cv = 0, bu = 0, bv = 0;
        bool found = false;
        static const int dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        for (int w = -50; w <= 60 && !found; ++w)
            for (int u = -50; u <= 50 && !found; ++u) {
                if (detail::under_hood(p, h, u, w) || !footprint_near(u, w, 3)) continue;
                for (const auto& d : dirs)
                    if (!touched(u + 7 * d[0], w + 7 * d[1], 3) && !footprint_near(u + 7 * d[0], w + 7 * d[1], 4)) {
                        au = u, av = w, cu = u + 7 * d[0], cv = w + 7 * d[1], found = true;
                        break;
                    }
            }
        REQUIRE(found);
        found = false;
        for (int u = -60; u <= 60 && !found; u += 5)
            if (!touched(u, 55, 8)) bu = u, bv = 55, found = true;
        REQUIRE(found);
        struct Tree { int u, v; std::vector<std::array<int32_t, 3>> blocks; };
        auto plant = [&](FakeZone& z, Tree& t) {
            for (int dz = 1; dz <= 12; ++dz) {
                const bool trunk = dz <= 6;
                for (int dx = trunk ? 0 : -3; dx <= (trunk ? 0 : 3); ++dx)
                    for (int dy = trunk ? 0 : -3; dy <= (trunk ? 0 : 3); ++dy) {
                        int32_t w[3];
                        p.world(t.u + dx, t.v + dy, dz, w);
                        z.trees[FakeZone::key(w[0], w[1], w[2])] = {{trunk ? uint8_t(90) : uint8_t(20), trunk ? uint8_t(60) : uint8_t(110), 20},
                                                                  uint8_t(trunk ? kKindTree : kKindLeaves)};
                        auto& top = z.colmax[FakeZone::ckey(w[0], w[1])];   // top() reports the trees' tops, as the game's ground height does
                        top = std::max(top, w[2]);
                        t.blocks.push_back({w[0], w[1], w[2]});
                    }
            }
        };
        Tree A{au, av, {}}, C{cu, cv, {}}, B{bu, bv, {}};
        FakeZone zone(p, flat);
        plant(zone, A), plant(zone, C), plant(zone, B);
        // C's crown, though it touches A's, lies out of every column the hood writes over
        for (const auto& b : C.blocks) {
            int u, w;
            zone.local(b[0], b[1], u, w);
            REQUIRE(!detail::under_hood(p, h, u, w));
        }
        const ZoneShaped r = shape_zone(p, x0, y0, zone);
        CHECK(r.base == first.base);
        size_t a_gone = 0, b_gone = 0, c_gone = 0;
        for (const auto& b : A.blocks) a_gone += zone.tree_cleared.count(b);
        for (const auto& b : B.blocks) b_gone += zone.tree_cleared.count(b);
        for (const auto& b : C.blocks) c_gone += zone.tree_cleared.count(b);
        CHECK(a_gone == A.blocks.size());
        CHECK(b_gone == 0);
        CHECK(c_gone == 0);
        CHECK(r.trees >= A.blocks.size());
    }
}

// The recolours in one call (a loader with worldgen_blocks_get and _set) leave the zone as the block-by-block path does.
namespace {
struct BatchZone : FakeZone {
    using FakeZone::FakeZone;
    bool refuse = false;   // a loader without the calls
    bool get_many(ZoneCell* cells, uint32_t count) {
        if (refuse) return false;
        for (uint32_t i = 0; i < count; ++i) get(cells[i].x, cells[i].y, cells[i].z, cells[i].block);
        return true;
    }
    bool set_many(const ZoneCell* cells, uint32_t count, uint32_t* written) {
        if (refuse) return false;
        for (uint32_t i = 0; i < count; ++i) set(cells[i].x, cells[i].y, cells[i].z, cells[i].block);
        *written = count;
        return true;
    }
};
bool same_zone(const FakeZone& a, const FakeZone& b) {
    if (a.over.size() != b.over.size()) return false;
    for (const auto& [k, block] : a.over) {
        const auto it = b.over.find(k);
        if (it == b.over.end() || std::memcmp(&it->second, &block, sizeof block) != 0) return false;
    }
    return true;
}
}  // namespace

TEST_CASE("den: the recolours in one call leave the zone as block by block does") {
    int zones = 0;
    for (const auto& a : anchors()) {
        const Plan p = make_plan(a[0], a[1], a[2]);
        if (p.refused) continue;
        const int32_t x0 = int32_t(std::floor(double(a[0]) / kZoneSide)) * kZoneSide, y0 = int32_t(std::floor(double(a[1]) / kZoneSide)) * kZoneSide;
        const auto ground = [](int, int) { return 30; };
        FakeZone plain(p, ground);
        BatchZone batch(p, ground), old_loader(p, ground);
        old_loader.refuse = true;
        const ZoneShaped ra = shape_zone(p, x0, y0, plain), rb = shape_zone(p, x0, y0, batch), rc = shape_zone(p, x0, y0, old_loader);
        CHECK(ra.recoloured == rb.recoloured);
        CHECK(ra.recoloured == rc.recoloured);
        CHECK(ra.hood == rb.hood);
        CHECK(same_zone(plain, batch));
        CHECK(same_zone(plain, old_loader));
        if (++zones == 3) break;
    }
    CHECK(zones > 0);
}
