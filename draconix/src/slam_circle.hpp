// draconix: each slam of the black dragon leaves a purple magic circle with a six-point star where it
// landed. It burns who stands in it and stays until the dragon gives up the fight (its reset) or is slain, or until it is the
// oldest of that dragon's circles and a new one takes its place. Here: the numbers, the server side's list and what it tells the
// clients on `draconix:circles`. No game access.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace dragon::slam_circle {

constexpr const char* kChannel = "draconix:circles";
constexpr float kRadius = 8.0f;        // blocks, to the middle of the ring's line
constexpr float kTickS = 0.5f;         // seconds between two burns
constexpr float kDamage = 0.08f;       // a burn, times the dragon's damage stat as the other attacks
constexpr float kBelow = 2.0f;         // blocks: a target whose centre is this far under the circle's ground,
constexpr float kAbove = 4.0f;         // or this far over it, still stands in it
constexpr size_t kMost = 8;            // each black dragon's circles: past this the oldest goes
constexpr float kResendS = 1.0f;       // the list is told again this often while it has circles
constexpr float kForgetS = 4.0f;       // a client drops a dragon's circles it has not been told of this long (left world, lost server)

struct Spot {
    int64_t pos[3] = {0, 0, 0};   // the centre on the ground, world units
};

// The server side's circles of one dragon. A circle's serial is `first` plus its place in `spots`; serials are not used twice.
struct Set {
    uint32_t first = 0;
    std::vector<Spot> spots;
    float tick_left = kTickS;
    float resend_left = 0.0f;
    bool dirty = false;   // the clients have not been told of a change

    void add(const Spot& s) {
        if (spots.empty()) tick_left = kTickS;   // the slam has just hit: the first burn is a tick away
        if (spots.size() >= kMost) {
            spots.erase(spots.begin());
            ++first;
        }
        spots.push_back(s);
        dirty = true;
    }
    void clear() {
        if (spots.empty()) return;
        first += uint32_t(spots.size());
        spots.clear();
        dirty = true;
    }
    // True when a burn is due after `dt` seconds. One timer for all the circles: standing where several overlap burns once.
    bool burn_due(float dt) {
        if (spots.empty()) return false;
        tick_left -= dt;
        if (tick_left > 0.0f) return false;
        tick_left += kTickS;
        if (tick_left <= 0.0f) tick_left = kTickS;
        return true;
    }
    // Whether a target at `pos` (world units, its centre) with half width `width` blocks stands in a circle.
    bool holds(const int64_t pos[3], float width) const {
        for (const Spot& s : spots) {
            const double dx = double(pos[0] - s.pos[0]) / 65536.0, dy = double(pos[1] - s.pos[1]) / 65536.0;
            const double dz = double(pos[2] - s.pos[2]) / 65536.0, r = double(kRadius + width);
            if (dx * dx + dy * dy <= r * r && dz >= -double(kBelow) && dz <= double(kAbove)) return true;
        }
        return false;
    }
};

// A message is this and `count` Spots, little endian.
struct Head {
    int64_t id;        // the dragon's game id
    uint32_t first;    // the serial of the first Spot
    uint32_t count;
};
static_assert(sizeof(Head) == 16 && sizeof(Spot) == 24, "circle message layout");

inline std::vector<uint8_t> pack(int64_t id, const Set& s) {
    const Head h = {id, s.first, uint32_t(s.spots.size())};
    const uint8_t* head = reinterpret_cast<const uint8_t*>(&h);
    const uint8_t* spots = reinterpret_cast<const uint8_t*>(s.spots.data());
    std::vector<uint8_t> out(head, head + sizeof h);
    out.insert(out.end(), spots, spots + s.spots.size() * sizeof(Spot));
    return out;
}
inline bool unpack(const uint8_t* data, size_t len, Head& h, std::vector<Spot>& spots) {
    if (len < sizeof h) return false;
    std::memcpy(&h, data, sizeof h);
    if (h.count > kMost || len != sizeof h + size_t(h.count) * sizeof(Spot)) return false;
    spots.resize(h.count);
    if (h.count) std::memcpy(spots.data(), data + sizeof h, size_t(h.count) * sizeof(Spot));
    return true;
}

}  // namespace dragon::slam_circle
