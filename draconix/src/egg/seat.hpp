// draconix: where a rider sits on the dragon. No game access.
#pragma once
#include <cmath>

namespace dragon::pet {

// The seat, in the voxels of the rig's `chest` node (x right, y forward, z up): on the middle of the back, in the dip
// between the shoulders and the hips, just behind the wing roots. Both pet bodies share this rig, so it holds for the
// half-detail body and the full one. It scales with the body and follows the chest through every clip.
inline constexpr float kSeat[3] = {0.0f, -7.0f, 10.5f};

// The `chest_m` piece of a body, as its rig places it on the `chest` node: the model's size in voxels, its centre on the node and its scale.
struct SeatPiece {
    float size[3];
    float at[3];
    float scale;
};
inline constexpr SeatPiece kSeatFullBody = {{28.0f, 33.0f, 32.0f}, {0.0f, 3.32f, 0.52f}, 1.0f};   // data/dragon.rig.toml
inline constexpr SeatPiece kSeatHalfBody = {{14.0f, 17.0f, 16.0f}, {0.0f, 3.0f, 0.52f}, 2.0f};    // data/pet.rig.toml

// kSeat as a point of the piece's model, the voxels creature_body_point takes.
inline void seat_on_piece(const SeatPiece& piece, float out[3]) {
    for (int k = 0; k < 3; ++k) out[k] = 0.5f * piece.size[k] + (kSeat[k] - piece.at[k]) / piece.scale;
}

// How far the seat has moved from where it is at rest, in blocks along the rider's own axes (x right, y forward, z up), which are the axes of the game's
// rider offset. `now` and `rest` are the seat's world positions; the rider's yaw is in degrees. The flight clips raise the chest by about 40 voxels, and
// the game knows nothing of it. Zero when a position is not a number.
inline void seat_shift(const float now[3], const float rest[3], float rider_yaw_deg, float out[3]) {
    const float dx = now[0] - rest[0], dy = now[1] - rest[1], dz = now[2] - rest[2];
    if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz) || !std::isfinite(rider_yaw_deg)) {
        out[0] = out[1] = out[2] = 0.0f;
        return;
    }
    const float r = rider_yaw_deg * 0.017453292519943295f, c = std::cos(r), s = std::sin(r);
    out[0] = c * dx + s * dy;
    out[1] = -s * dx + c * dy;
    out[2] = dz;
}

}  // namespace dragon::pet
