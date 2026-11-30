// draconix: the flying pet's way through the blocks in 3D (if there is a way up, such as going back and then up, it
// finds it). No game access: the blocks come in through a callable, bool solid(int x, int y, int z), world blocks. Water counts as solid here,
// so a route stays over it. A cell is where the feet are; the body fits a cell with its 3 x 3 x 3 blocks free, so it can turn there.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <queue>
#include <unordered_map>
#include <utility>
#include <vector>

namespace dragon::pet::air {

constexpr int kWall = 100;              // Cache::fill: the blocks right over the cell are not free
constexpr int kMaxNodes = 2000;         // cells a search may hold
constexpr int kExpandPerTick = 32;      // cells a search looks at each tick
constexpr float kGreed = 1.3f;          // how much the search leans toward its goal: a route a little longer than the shortest, found with far fewer cells
constexpr int kRange = 36;              // blocks a route may stray from where it starts
constexpr int kBelow = 8, kAbove = 28;  // blocks under the lower and over the higher of its start and goal
constexpr int kEscapeSteps = 4;         // a body that starts against a wall may take this many steps through cells that are not wholly free
constexpr float kLook = 10.0f;          // blocks of the straight line that are checked
constexpr float kCheckS = 0.2f;         // seconds between the checks of the straight line
constexpr float kRetryS = 1.0f;         // seconds before it searches again after a search that found nothing
constexpr float kBlockedS = 0.15f;      // blocked this long, it searches even if the line looks clear
constexpr float kRouteBlockedS = 0.7f;  // blocked this long on a route: the route is no good
constexpr float kHoldS = 0.8f;          // a new route is kept this long even if the line looks clear
constexpr float kGoalMoved = 2.5f;      // blocks the goal may move before the route is searched again
constexpr float kPass = 0.1f;           // blocks from a route's point that count as having reached it: a corner cut by more would put its tail in the blocks
constexpr float kOffRoute = 18.0f;      // blocks from the route's next point: it has left the route (a leg is up to 12 steps, about 17 blocks on the diagonal)
constexpr float kFeetOver = 0.05f;      // the feet in a cell are this far over its floor
constexpr float kBodyFoot = 0.2f;       // the lowest point of the body that collides, over its feet: feet resting on a block are up to this far into it

// The layer of blocks a body with its feet at z starts in.
inline int foot_layer(float z) { return int(std::floor(z + kBodyFoot)); }

struct Point {
    double x = 0.0, y = 0.0;
    float z = 0.0f;
};

inline float dist3(const Point& a, const Point& b) {
    const double x = a.x - b.x, y = a.y - b.y, z = double(a.z) - double(b.z);
    return float(std::sqrt(x * x + y * y + z * z));
}

// Whether a block kind (the low five bits of its type; -1: not loaded) stops the body in the air. Air and water do not: the game's creatures
// collide with everything else (leaves included), and the pet swims (swim.hpp).
inline bool blocks_body(int kind) { return kind != 0 && kind != 2; }

// How many of the body's sample points are in a solid block. It is 2.6 long and 0.9 wide: at any yaw that stays inside a free cell's 3 x 3 blocks
// with the feet up to kPass off the cell's middle (the thin tips of the nose and tail may graze). It reaches 2.2 blocks over its feet.
template <class Solid>
int body_hits(Solid& solid, double x, double y, float feet, float yaw) {
    static constexpr float kUp[4] = {kBodyFoot, 0.9f, 1.6f, 2.2f};
    const double r = double(yaw) * 0.017453292519943295, fx = -std::sin(r), fy = std::cos(r);
    int cells[21][2];
    int n = 0;
    for (int a = -3; a <= 3; ++a)
        for (int b = -1; b <= 1; ++b) {
            const double along = double(a) * 1.3 / 3.0, side = double(b) * 0.45;
            const int cx = int(std::floor(x + fx * along + fy * side)), cy = int(std::floor(y + fy * along - fx * side));
            bool seen = false;
            for (int k = 0; k < n && !seen; ++k) seen = cells[k][0] == cx && cells[k][1] == cy;
            if (seen) continue;
            cells[n][0] = cx;
            cells[n][1] = cy;
            ++n;
        }
    int hits = 0;
    for (int k = 0; k < n; ++k)
        for (const float up : kUp)
            if (solid(cells[k][0], cells[k][1], int(std::floor(feet + up)))) ++hits;
    return hits;
}

// The blocks and cells read so far.
class Cache {
public:
    void clear() {
        blocks_.clear();
        fills_.clear();
    }

    template <class Solid>
    bool block(Solid& s, int x, int y, int z) {
        const uint64_t k = key(x, y, z);
        const auto it = blocks_.find(k);
        if (it != blocks_.end()) return it->second;
        const bool v = s(x, y, z);
        blocks_[k] = v;
        return v;
    }

    // 0: the body fits this cell. kWall: its centre column is not free. Else how many of the blocks round it are solid.
    template <class Solid>
    int fill(Solid& s, int x, int y, int z) {
        const uint64_t k = key(x, y, z);
        const auto it = fills_.find(k);
        if (it != fills_.end()) return it->second;
        int n = 0;
        for (int h = 0; h < 3 && n < kWall; ++h)
            if (block(s, x, y, z + h)) n = kWall;
        if (n < kWall)
            for (int i = -1; i <= 1; ++i)
                for (int j = -1; j <= 1; ++j) {
                    if (i == 0 && j == 0) continue;
                    for (int h = 0; h < 3; ++h)
                        if (block(s, x + i, y + j, z + h)) ++n;
                }
        fills_[k] = n;
        return n;
    }

private:
    static uint64_t key(int x, int y, int z) {
        return uint64_t(uint32_t(x) & 0xFFFFFFu) << 40 | uint64_t(uint32_t(y) & 0xFFFFFFu) << 16 | uint64_t(uint16_t(z));
    }
    std::unordered_map<uint64_t, bool> blocks_;
    std::unordered_map<uint64_t, int> fills_;
};

// Whether the body can go straight from a to b. A point between cells needs every cell it overlaps to be free.
template <class Solid>
bool line_free(Cache& c, Solid& s, const Point& a, const Point& b) {
    const float len = dist3(a, b);
    const int steps = std::max(1, int(std::ceil(len / 0.4f)));
    for (int i = 0; i <= steps; ++i) {
        const double t = double(i) / double(steps);
        const double x = a.x + (b.x - a.x) * t, y = a.y + (b.y - a.y) * t;
        const float z = a.z + (b.z - a.z) * float(t);
        const int x0 = int(std::floor(x - 0.49)), x1 = int(std::floor(x + 0.49));
        const int y0 = int(std::floor(y - 0.49)), y1 = int(std::floor(y + 0.49));
        const int z0 = foot_layer(z), z1 = std::max(z0, int(std::floor(z + 0.9f)));
        for (int cx = x0; cx <= x1; ++cx)
            for (int cy = y0; cy <= y1; ++cy)
                for (int cz = z0; cz <= z1; ++cz)
                    if (c.fill(s, cx, cy, cz) != 0) return false;
    }
    return true;
}

// A* over the free cells: eight ways level, straight up and straight down. It ends at a cell within `reach` of the goal, within about a block of
// its height and, with `need_floor`, with ground just under it. The route is the straight stretches of the way found.
class Search {
public:
    enum class State : uint8_t { Idle, Running, Found, None };

    State state() const { return state_; }
    const std::vector<Point>& route() const { return route_; }
    size_t nodes() const { return nodes_.size(); }

    void stop() {
        state_ = State::Idle;
        nodes_.clear();
        index_.clear();
        cache_.clear();
        open_ = {};
    }

    void start(const Point& from, const Point& goal, float reach, bool need_floor) {
        stop();
        route_.clear();
        state_ = State::Running;
        goal_ = goal;
        reach2_ = reach * reach;
        need_floor_ = need_floor;
        const int x = int(std::floor(from.x)), y = int(std::floor(from.y)), z = foot_layer(from.z);
        x0_ = x;
        y0_ = y;
        z_lo_ = std::min(z, int(std::floor(goal.z))) - kBelow;
        z_hi_ = std::max(z, int(std::floor(goal.z))) + kAbove;
        nodes_.push_back({x, y, z, 0.0f, -1, 0, false});
        index_[key(x, y, z)] = 0;
        open_.push({guess(x, y, z), 0});
    }

    template <class Solid>
    State run(Solid& s, int budget) {
        if (state_ != State::Running) return state_;
        static constexpr int kD[10][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {1, 1, 0}, {1, -1, 0}, {-1, 1, 0}, {-1, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        static constexpr int kSideA[4] = {0, 0, 1, 1}, kSideB[4] = {2, 3, 2, 3};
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
                state_ = State::None;
                return state_;
            }
            nodes_[size_t(n)].closed = true;
            const Node cur = nodes_[size_t(n)];
            if (at_goal(s, cur)) {
                finish(s, n);
                return state_;
            }
            const int here = cache_.fill(s, cur.x, cur.y, cur.z);
            bool ok[10] = {};
            for (int d = 0; d < 10; ++d) {
                if (d >= 4 && d < 8 && !(ok[kSideA[d - 4]] && ok[kSideB[d - 4]])) continue;
                const int x = cur.x + kD[d][0], y = cur.y + kD[d][1], z = cur.z + kD[d][2];
                if (std::abs(x - x0_) > kRange || std::abs(y - y0_) > kRange || z < z_lo_ || z > z_hi_) continue;
                const int f = cache_.fill(s, x, y, z);
                ok[d] = f == 0 || (f < kWall && cur.steps < kEscapeSteps && here > 0 && f <= here);
                if (!ok[d]) continue;
                const float cost = d < 4 ? 1.0f : d < 8 ? 1.41421356f : d == 8 ? 2.0f : 1.2f;
                const float g = cur.g + cost;
                const uint64_t k = key(x, y, z);
                const auto it = index_.find(k);
                const uint8_t steps = uint8_t(std::min(int(cur.steps) + 1, 255));
                if (it == index_.end()) {
                    const int at = int(nodes_.size());
                    nodes_.push_back({x, y, z, g, n, steps, false});
                    index_[k] = at;
                    open_.push({g + guess(x, y, z), at});
                } else if (g < nodes_[size_t(it->second)].g) {
                    Node& o = nodes_[size_t(it->second)];
                    o.g = g;
                    o.parent = n;
                    o.steps = steps;
                    o.closed = false;
                    open_.push({g + guess(x, y, z), it->second});
                }
            }
        }
        return state_;
    }

private:
    struct Node {
        int x, y, z;
        float g;
        int parent;
        uint8_t steps;
        bool closed;
    };
    using Open = std::pair<float, int>;

    uint64_t key(int x, int y, int z) const {
        return uint64_t(uint16_t(x - x0_)) << 32 | uint64_t(uint16_t(y - y0_)) << 16 | uint64_t(uint16_t(z));
    }

    float guess(int x, int y, int z) const {
        const float a = std::fabs(float(double(x) + 0.5 - goal_.x)), b = std::fabs(float(double(y) + 0.5 - goal_.y));
        const float up = goal_.z - float(z);
        return kGreed * (std::fmax(a, b) + 0.41421356f * std::fmin(a, b) + (up > 0.0f ? up * 2.0f : -up * 1.2f));
    }

    template <class Solid>
    bool at_goal(Solid& s, const Node& n) {
        const double dx = double(n.x) + 0.5 - goal_.x, dy = double(n.y) + 0.5 - goal_.y;
        if (dx * dx + dy * dy > double(reach2_) || std::fabs(float(n.z) - goal_.z) > 1.25f) return false;
        if (!need_floor_) return true;
        for (int k = 1; k <= 3; ++k)
            if (cache_.block(s, n.x, n.y, n.z - k)) return true;
        return false;
    }

    template <class Solid>
    void finish(Solid& s, int n) {
        std::vector<Point> cells;
        for (int i = n; i >= 0; i = nodes_[size_t(i)].parent)
            cells.push_back({double(nodes_[size_t(i)].x) + 0.5, double(nodes_[size_t(i)].y) + 0.5, float(nodes_[size_t(i)].z) + kFeetOver});
        std::reverse(cells.begin(), cells.end());
        route_.clear();
        for (size_t i = 0; i + 1 < cells.size();) {
            size_t j = i + 1;
            while (j + 1 < cells.size() && j - i < 12 && line_free(cache_, s, cells[i], cells[j + 1])) ++j;
            route_.push_back(cells[j]);
            i = j;
        }
        state_ = State::Found;
    }

    State state_ = State::Idle;
    Point goal_;
    float reach2_ = 0.0f;
    bool need_floor_ = false;
    int x0_ = 0, y0_ = 0, z_lo_ = 0, z_hi_ = 0;
    Cache cache_;
    std::vector<Node> nodes_;
    std::vector<Point> route_;
    std::unordered_map<uint64_t, int> index_;
    std::priority_queue<Open, std::vector<Open>, std::greater<Open>> open_;
};

enum class Go : uint8_t { Direct, Route, Hold };

struct Nav {
    Search search;
    std::vector<Point> route;
    size_t at = 0;
    float check_s = 0.0f, retry_s = 0.0f, blocked_s = 0.0f, hold_s = 0.0f;
    Point planned;
    bool there = false;     // as near its goal as a free cell gets: it holds there
    bool none = false;      // the last search found no way
    size_t found = 0;       // this tick: the points of the route just found

    bool on_route() const { return !route.empty(); }

    void drop_route() {
        route.clear();
        at = 0;
    }

    void stop() {
        search.stop();
        drop_route();
        check_s = blocked_s = hold_s = 0.0f;
        there = none = false;
    }
};

// One tick: how to get from `me` to `goal`. Route: toward `to`. Hold: stay. Direct: straight at the goal.
template <class Solid>
Go nav_step(Nav& n, const Point& me, const Point& goal, float reach, bool need_floor, float dt, Solid& solid, Point& to) {
    n.found = 0;
    n.retry_s = std::fmax(0.0f, n.retry_s - dt);
    n.hold_s = std::fmax(0.0f, n.hold_s - dt);
    n.check_s -= dt;
    const bool check = n.check_s <= 0.0f;
    bool clear = true;
    if (check) {
        n.check_s = kCheckS;
        const float len = dist3(me, goal);
        Point end = goal;
        if (len > kLook) {
            const float k = kLook / len;
            end.x = me.x + (goal.x - me.x) * k;
            end.y = me.y + (goal.y - me.y) * k;
            end.z = me.z + (goal.z - me.z) * k;
        }
        Cache c;
        clear = line_free(c, solid, me, end);
        if (clear && n.blocked_s < kBlockedS && n.hold_s <= 0.0f) {
            n.search.stop();
            n.drop_route();
            n.there = n.none = false;
        }
    }
    const bool moved = (n.on_route() || n.there) && dist3(goal, n.planned) > kGoalMoved;
    if (moved) n.there = false;
    const bool wanted = moved || (!n.on_route() && !n.there && ((check && !clear) || n.blocked_s >= kBlockedS));
    if (wanted && n.retry_s <= 0.0f && n.search.state() != Search::State::Running) {
        n.planned = goal;
        n.search.start(me, goal, reach, need_floor);
    }
    const Search::State st = n.search.run(solid, kExpandPerTick);
    if (st == Search::State::Found) {
        n.route = n.search.route();
        if (!n.route.empty()) {   // the route is from the middle of its cell: it goes there first if it cannot go straight from where it is
            Cache c;
            if (!line_free(c, solid, me, n.route[0]))
                n.route.insert(n.route.begin(), Point{std::floor(me.x) + 0.5, std::floor(me.y) + 0.5, float(foot_layer(me.z)) + kFeetOver});
        }
        n.at = 0;
        n.found = n.route.size();
        n.blocked_s = 0.0f;
        n.hold_s = kHoldS;
        n.none = false;
        n.there = n.route.empty();
        n.search.stop();
    } else if (st == Search::State::None) {
        n.retry_s = kRetryS;
        n.none = true;
        n.search.stop();
        n.drop_route();
    }
    if (n.on_route()) {
        while (n.at + 1 < n.route.size() && dist3(me, n.route[n.at]) < kPass) ++n.at;
        const float left = dist3(me, n.route[n.at]);
        if (n.at + 1 == n.route.size() && left < kPass) {
            n.drop_route();
            n.there = true;
        } else if (left > kOffRoute) {
            n.drop_route();
        } else {
            to = n.route[n.at];
            return Go::Route;
        }
    }
    return n.there ? Go::Hold : Go::Direct;
}

inline void nav_after(Nav& n, bool blocked, float dt) {
    n.blocked_s = blocked ? n.blocked_s + dt : 0.0f;
    if (n.on_route() && n.blocked_s >= kRouteBlockedS) {
        n.drop_route();
        n.retry_s = kRetryS;
        n.blocked_s = 0.0f;
    }
}

}  // namespace dragon::pet::air
