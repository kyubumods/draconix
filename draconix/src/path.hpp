// draconix: a short route over the blocks, for a pet whose straight line to its goal is blocked. No game access: the blocks come in
// through a callable, Ground column(int x, int y, float zfrom), the first solid block going down from zfrom, so it can be tested alone.
// A search runs a few cells a tick, so a long one cannot stall a frame. Nav decides when to search and which point of the route to walk to;
// the mover (move.hpp) does the walking.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <queue>
#include <unordered_map>
#include <utility>
#include <vector>

#include "steer.hpp"

namespace dragon::path {

constexpr float kClearAbove = 3.0f;     // blocks over the ground the column is read from, as the steering reads it: a lower roof is a wall
constexpr float kRise = 1.0f;           // the most a step between two neighbouring cells goes up
constexpr float kDrop = 6.0f;           // the most it goes down (a fall it can walk off and is not stranded by)
constexpr int kScanDepth = 11;          // blocks a column is read: kClearAbove + kDrop and the block itself, and a little more
constexpr int kMaxNodes = 4800;         // cells a search may hold (about 2 s at kExpandPerTick): past this the answer is "unknown", not "no way"
constexpr int kExpandPerTick = 48;      // cells a search looks at each tick
constexpr float kNearWall = 0.6f;       // the extra cost of leaving a cell beside a wall: the body is wider than a cell
constexpr float kLookAhead = 16.0f;     // blocks of the straight line that are checked
constexpr float kCarrot = 5.0f;         // the farthest point of the route it walks straight to
constexpr float kGallopFrom = 4.0f;     // blocks to the route's next point: nearer than this (a corner) it walks, even if it was galloping
constexpr float kCheckS = 0.2f;         // seconds between the checks of the straight line
constexpr float kRetryS = 1.0f;         // seconds before it searches again after a search that found nothing
constexpr float kBlockedS = 0.15f;      // blocked this long, it searches even if the line looks clear (the body is longer than the line is wide)
constexpr float kRouteBlockedS = 0.7f;  // blocked this long on a route: the route is no good
constexpr float kHoldS = 0.8f;          // a new route is kept this long even if the line looks clear, so it cannot flip between the two
constexpr float kGoalMoved = 2.5f;      // blocks the goal may move before the route is searched again
constexpr float kOffRoute = 6.0f;       // blocks from the route's next point: it has left the route
constexpr float kWalkCheckS = 0.5f;     // in the air: seconds between the searches for a walk to its owner

struct Cell {
    int x = 0, y = 0;
    float z = 0.0f;     // the top of its ground
};

struct Rules {
    float max_water = 0.75f;   // deeper water is no way
    float rise = kRise;        // a swimming pet climbs out higher
};

// Can a body on ground `z` step onto column (x, y); `out` is the ground it would stand on.
template <class Column>
bool step_to(Column& c, float z, int x, int y, const Rules& r, float& out) {
    const Ground g = c(x, y, z + kClearAbove);
    if (!g.ok || g.water > r.max_water) return false;
    if (g.top - z > r.rise + 1e-3f || z - g.top > kDrop + 1e-3f) return false;
    out = g.top;
    return true;
}

// Is the way from (ax, ay) on ground z toward (bx, by) walkable for its first kLookAhead blocks, with a wall neither on the line nor within
// `half` of it. A drop beside the line is no obstacle.
template <class Column>
bool line_clear(Column& c, double ax, double ay, float z, double bx, double by, const Rules& r, float half = 0.6f) {
    const double dx = bx - ax, dy = by - ay, len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-3) return true;
    const double ux = dx / len, uy = dy / len, reach = std::min(len, double(kLookAhead));
    int px = int(std::floor(ax)), py = int(std::floor(ay));
    float cur = z;
    for (double d = 0.4; d <= reach; d += 0.4) {
        const double x = ax + ux * d, y = ay + uy * d;
        const int cx = int(std::floor(x)), cy = int(std::floor(y));
        if (cx != px || cy != py) {
            float next = cur;
            if (!step_to(c, cur, cx, cy, r, next)) return false;
            cur = next;
            px = cx;
            py = cy;
        }
        if (d < 0.8) continue;   // a wall right beside where it stands now does not bar the way it is leaving by
        for (int side = -1; side <= 1; side += 2) {
            const int sx = int(std::floor(x - uy * half * side)), sy = int(std::floor(y + ux * half * side));
            if (sx == cx && sy == cy) continue;
            const Ground g = c(sx, sy, cur + kClearAbove);
            if (g.ok && g.top - cur > r.rise + 1e-3f) return false;
        }
    }
    return true;
}

// A* over the block columns, eight ways, no cutting of a corner. It ends at a cell within `reach` of the goal and within 2 blocks of its height.
class Search {
public:
    enum class State : uint8_t { Idle, Running, Found, None, Limit };   // None: every reachable cell was tried. Limit: it ran out of cells first

    State state() const { return state_; }
    const std::vector<Cell>& cells() const { return cells_; }   // Found: the cells after the start, in order

    void stop() {
        state_ = State::Idle;
        nodes_.clear();
        index_.clear();
        columns_.clear();
        open_ = {};
    }

    void start(const Cell& from, int gx, int gy, float gz, float reach, const Rules& r) {
        stop();
        cells_.clear();
        state_ = State::Running;
        ox_ = from.x;
        oy_ = from.y;
        gx_ = gx;
        gy_ = gy;
        gz_ = gz;
        reach2_ = reach * reach;
        rules_ = r;
        nodes_.push_back({from.x, from.y, from.z, 0.0f, -1, false});
        index_[key(from.x, from.y, from.z)] = 0;
        open_.push({guess(from.x, from.y), 0});
    }

    template <class Column>
    State run(Column& c, int budget) {
        if (state_ != State::Running) return state_;
        auto cached = [&](int x, int y, float zfrom) {
            const uint64_t k = key(x, y, zfrom);
            const auto it = columns_.find(k);
            if (it != columns_.end()) return it->second;
            const Ground g = c(x, y, zfrom);
            columns_[k] = g;
            return g;
        };
        for (; budget > 0; --budget) {
            int n = -1;
            while (!open_.empty()) {
                const int i = open_.top().second;
                open_.pop();
                if (!nodes_[size_t(i)].closed) {
                    n = i;
                    break;
                }
            }
            if (n < 0 || nodes_.size() >= size_t(kMaxNodes)) {
                state_ = n < 0 ? State::None : State::Limit;
                return state_;
            }
            nodes_[size_t(n)].closed = true;
            const Node cur = nodes_[size_t(n)];
            const float gdx = float(cur.x - gx_), gdy = float(cur.y - gy_);
            if (gdx * gdx + gdy * gdy <= reach2_ && std::fabs(cur.z - gz_) <= 2.0f) {
                finish(n);
                return state_;
            }
            static constexpr int kDx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
            static constexpr int kDy[8] = {0, 0, 1, -1, 1, -1, 1, -1};
            static constexpr int kSideA[4] = {0, 0, 1, 1};   // of a diagonal: the two straight neighbours it passes between
            static constexpr int kSideB[4] = {2, 3, 2, 3};
            bool ok[8] = {};
            float tops[8] = {};
            int walls = 0;
            for (int d = 0; d < 8; ++d) {
                if (d >= 4 && !(ok[kSideA[d - 4]] && ok[kSideB[d - 4]])) continue;
                ok[d] = step_to(cached, cur.z, cur.x + kDx[d], cur.y + kDy[d], rules_, tops[d]);
                if (d < 4 && !ok[d]) ++walls;
            }
            const float extra = walls > 0 ? kNearWall : 0.0f;
            for (int d = 0; d < 8; ++d) {
                if (!ok[d]) continue;
                const int x = cur.x + kDx[d], y = cur.y + kDy[d];
                const float g = cur.g + (d < 4 ? 1.0f : 1.41421356f) + extra + std::fabs(tops[d] - cur.z) * 0.25f;
                const uint64_t k = key(x, y, tops[d]);
                const auto it = index_.find(k);
                if (it == index_.end()) {
                    const int at = int(nodes_.size());
                    nodes_.push_back({x, y, tops[d], g, n, false});
                    index_[k] = at;
                    open_.push({g + guess(x, y), at});
                } else if (g < nodes_[size_t(it->second)].g) {
                    Node& o = nodes_[size_t(it->second)];
                    o.g = g;
                    o.parent = n;
                    o.closed = false;
                    open_.push({g + guess(x, y), it->second});
                }
            }
        }
        return state_;
    }

private:
    struct Node {
        int x, y;
        float z, g;
        int parent;
        bool closed;
    };
    using Open = std::pair<float, int>;

    uint64_t key(int x, int y, float z) const {
        return uint64_t(uint16_t(x - ox_)) << 32 | uint64_t(uint16_t(y - oy_)) << 16 | uint64_t(uint16_t(int(std::floor(z))));
    }

    float guess(int x, int y) const {   // the length of the shortest way with eight directions
        const float a = std::fabs(float(x - gx_)), b = std::fabs(float(y - gy_));
        return std::fmax(a, b) + 0.41421356f * std::fmin(a, b);
    }

    void finish(int n) {
        cells_.clear();
        for (int i = n; i >= 0 && nodes_[size_t(i)].parent >= 0; i = nodes_[size_t(i)].parent)
            cells_.push_back({nodes_[size_t(i)].x, nodes_[size_t(i)].y, nodes_[size_t(i)].z});
        std::reverse(cells_.begin(), cells_.end());
        state_ = State::Found;
    }

    State state_ = State::Idle;
    int ox_ = 0, oy_ = 0, gx_ = 0, gy_ = 0;
    float gz_ = 0.0f, reach2_ = 0.0f;
    Rules rules_;
    std::vector<Node> nodes_;
    std::vector<Cell> cells_;
    std::unordered_map<uint64_t, int> index_;
    std::unordered_map<uint64_t, Ground> columns_;
    std::priority_queue<Open, std::vector<Open>, std::greater<Open>> open_;
};

// What a walking pet keeps between ticks.
struct Nav {
    Search search;
    std::vector<Cell> route;
    size_t at = 0;              // the point of the route it walks to
    float check_s = 0.0f, retry_s = 0.0f, blocked_s = 0.0f, hold_s = 0.0f;
    double planned_x = 0.0, planned_y = 0.0;
    bool no_route = false;      // the last search found no walk to the goal

    bool on_route() const { return !route.empty(); }

    void drop_route() {
        route.clear();
        at = 0;
    }

    // It has stopped, or an attack holds it. A search that found nothing still waits out its retry.
    void stop() {
        search.stop();
        drop_route();
        check_s = blocked_s = hold_s = 0.0f;
        no_route = false;
    }
};

// One tick, before the mover: where to walk. The body is at (x, y) on ground z, its goal at (gx, gy) on ground gz, `reach` blocks from which
// counts as there. (tx, ty) is the goal itself, or the route's next point if the straight line is blocked; true on a route.
template <class Column>
bool nav_step(Nav& n, double x, double y, float z, double gx, double gy, float gz, float reach, float dt, Column& c, const Rules& r, double& tx, double& ty) {
    n.retry_s = std::fmax(0.0f, n.retry_s - dt);
    n.hold_s = std::fmax(0.0f, n.hold_s - dt);
    n.check_s -= dt;
    const bool check = n.check_s <= 0.0f;
    bool clear = true;
    if (check) {
        n.check_s = kCheckS;
        clear = line_clear(c, x, y, z, gx, gy, r);
        if (clear) n.no_route = false;
        if (clear && n.blocked_s < kBlockedS && n.hold_s <= 0.0f) {
            n.search.stop();
            n.drop_route();
        }
    }
    const double mx = gx - n.planned_x, my = gy - n.planned_y;
    const bool moved = n.on_route() && mx * mx + my * my > double(kGoalMoved * kGoalMoved);
    const bool wanted = moved || (!n.on_route() && ((check && !clear) || n.blocked_s >= kBlockedS));
    if (wanted && n.retry_s <= 0.0f && n.search.state() != Search::State::Running) {
        n.planned_x = gx;
        n.planned_y = gy;
        n.search.start({int(std::floor(x)), int(std::floor(y)), z}, int(std::floor(gx)), int(std::floor(gy)), gz, reach, r);
    }
    const Search::State st = n.search.run(c, kExpandPerTick);
    if (st == Search::State::Found) {
        n.route = n.search.cells();
        n.at = 0;
        n.blocked_s = 0.0f;
        n.hold_s = kHoldS;
        n.no_route = false;
        n.search.stop();
    } else if (st == Search::State::None) {
        n.retry_s = kRetryS;
        n.no_route = true;
        n.search.stop();
        n.drop_route();
    } else if (st == Search::State::Limit) {   // not proof that no walk exists: any route it has stays, and the walk's stuck rule covers the rest
        n.retry_s = kRetryS;
        n.no_route = false;
        n.search.stop();
    }
    if (n.on_route()) {
        auto dist = [&](const Cell& p) {
            const double px = double(p.x) + 0.5 - x, py = double(p.y) + 0.5 - y;
            return std::sqrt(px * px + py * py);
        };
        while (n.at + 1 < n.route.size() && dist(n.route[n.at]) < 1.0) ++n.at;
        if (n.at + 1 < n.route.size() && dist(n.route[n.at + 1]) <= double(kCarrot) &&
            line_clear(c, x, y, z, double(n.route[n.at + 1].x) + 0.5, double(n.route[n.at + 1].y) + 0.5, r))
            ++n.at;   // one a tick: a straight stretch of the route is walked straight
        const double left = dist(n.route[n.at]);
        if (left > double(kOffRoute) || (n.at + 1 == n.route.size() && left < 0.8)) {
            n.drop_route();
        } else {
            tx = double(n.route[n.at].x) + 0.5;
            ty = double(n.route[n.at].y) + 0.5;
            return true;
        }
    }
    tx = gx;
    ty = gy;
    return false;
}

// A flying pet's standing question: is there a walk from the ground under it to its goal?
struct WalkCheck {
    Search search;
    float wait_s = 0.0f;
    bool ok = false;

    void stop() {
        search.stop();
        wait_s = 0.0f;
        ok = false;
    }
};

// One tick of that search, a few cells at a time; the last answer until the next one is in.
template <class Column>
bool walk_check(WalkCheck& w, const Cell& from, int gx, int gy, float gz, float reach, float dt, Column& c, const Rules& r) {
    w.wait_s = std::fmax(0.0f, w.wait_s - dt);
    if (w.search.state() != Search::State::Running && w.wait_s <= 0.0f) w.search.start(from, gx, gy, gz, reach, r);
    const Search::State st = w.search.run(c, kExpandPerTick);
    if (st == Search::State::Found || st == Search::State::None || st == Search::State::Limit) {
        w.ok = st == Search::State::Found;
        w.wait_s = kWalkCheckS;
        w.search.stop();
    }
    return w.ok;
}

// One tick, after the mover: was its step blocked. A route it stays blocked on is dropped.
inline void nav_after(Nav& n, bool blocked, float dt) {
    n.blocked_s = blocked ? n.blocked_s + dt : 0.0f;
    if (n.on_route() && n.blocked_s >= kRouteBlockedS) {
        n.drop_route();
        n.retry_s = kRetryS;
        n.blocked_s = 0.0f;
    }
}

}  // namespace dragon::path
