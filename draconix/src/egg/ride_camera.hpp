// draconix: the camera of a ridden flight. No game access.
#pragma once
#include <algorithm>
#include <cmath>

namespace dragon::pet {

struct RideCameraTuning {
    float zoom_out = 8.0f;   // blocks added to the wheel's distance in flight
    float max_lift = 8.0f;   // the focus never rises further than this, whatever the seat reports
    float lift_s = 0.5f;     // time constant of the rise: long enough that a wing beat does not bob the camera
    float zoom_s = 0.6f;     // time constant of the zoom
};

// What the game's camera gets on top of its own targets, in blocks.
struct RideCamera {
    float lift = 0.0f;
    float zoom = 0.0f;
};

// One frame. `seat_rise` is how far the clip has raised the rider's seat above its place at rest. Out of flight both values ease back to exactly 0, so
// the camera hooks stop touching the game's targets.
inline void ride_camera_step(RideCamera& c, bool in_flight, float seat_rise, float dt, const RideCameraTuning& t = {}) {
    if (!(dt > 0.0f) || !std::isfinite(dt)) return;
    float lift_goal = 0.0f, zoom_goal = 0.0f;
    if (in_flight) {
        lift_goal = std::isfinite(seat_rise) ? std::clamp(seat_rise, 0.0f, t.max_lift) : 0.0f;
        zoom_goal = t.zoom_out;
    }
    c.lift += (lift_goal - c.lift) * (1.0f - std::exp(-dt / t.lift_s));
    c.zoom += (zoom_goal - c.zoom) * (1.0f - std::exp(-dt / t.zoom_s));
    if (!in_flight && c.lift < 0.01f) c.lift = 0.0f;
    if (!in_flight && c.zoom < 0.01f) c.zoom = 0.0f;
}

// The distance the game's camera should ease toward. A wheel at 0 is first person: the flight does not pull the camera out of it.
inline float ride_camera_distance(float wheel, const RideCamera& c) { return wheel > 0.0f ? wheel + c.zoom : wheel; }

}  // namespace dragon::pet
