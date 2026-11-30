// Not used by the game: part of the procedural gait (the dragon walks with baked clips, move.hpp); the tests run it.
// draconix: see legs.hpp.
#include "legs.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

#include "rig.h"

namespace dragon::legs {

namespace {

constexpr const char* kFootNodes[kFeet] = {"leg_fl_low_m", "leg_fr_low_m", "leg_bl_low_m", "leg_br_low_m"};

// How much each offset costs (per degree or voxel, in voxels of sole error) and how far it may go.
constexpr float kWeight[kParams] = {0.03f, 0.03f, 0.03f, 0.03f,   // fl shoulder, fl elbow, fr shoulder, fr elbow
                                    0.03f, 0.04f, 0.03f, 0.04f,   // bl hip, bl hock bend, br hip, br hock bend
                                    0.05f, 0.05f,                 // splay left, right
                                    0.08f, 0.40f, 0.10f,          // hips turn, body sideways, body down
                                    0.08f};                       // body pitch
// The front elbows fold (negative) up to 110 degrees: a front leg is nearly straight in the idle, and at 70 a lifted foot could not clear
// the ground without the body rising and dragging the planted feet. They open 70 (a foot far behind).
constexpr float kLow[kParams] = {-70, -110, -70, -110, -60, -50, -60, -50, -30, -30, -25, -5, -8, -20};
constexpr float kHigh[kParams] = {70, 70, 70, 70, 60, 50, 60, 50, 30, 30, 25, 5, 8, 20};

bool read_cub(const std::string& path, int size[3], std::vector<uint8_t>& rgb) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (d.size() < 12) return false;
    for (int i = 0; i < 3; ++i) {
        uint32_t v;
        std::memcpy(&v, d.data() + 4 * i, 4);
        if (v == 0 || v > 256) return false;
        size[i] = int(v);
    }
    const size_t n = size_t(size[0]) * size[1] * size[2];
    if (d.size() != 12 + 3 * n) return false;
    rgb.assign(d.begin() + 12, d.end());
    return true;
}

float clampf(float v, float lim) { return v > lim ? lim : (v < -lim ? -lim : v); }

// Solves a n x n system in place (Gaussian elimination, partial pivoting). False when singular.
bool solve_linear(double* a, double* b, int n) {
    for (int c = 0; c < n; ++c) {
        int piv = c;
        for (int r = c + 1; r < n; ++r)
            if (std::fabs(a[r * n + c]) > std::fabs(a[piv * n + c])) piv = r;
        if (std::fabs(a[piv * n + c]) < 1e-12) return false;
        if (piv != c) {
            for (int k = 0; k < n; ++k) std::swap(a[c * n + k], a[piv * n + k]);
            std::swap(b[c], b[piv]);
        }
        for (int r = c + 1; r < n; ++r) {
            const double f = a[r * n + c] / a[c * n + c];
            if (f == 0) continue;
            for (int k = c; k < n; ++k) a[r * n + k] -= f * a[c * n + k];
            b[r] -= f * b[c];
        }
    }
    for (int c = n - 1; c >= 0; --c) {
        double s = b[c];
        for (int k = c + 1; k < n; ++k) s -= a[c * n + k] * b[k];
        b[c] = s / a[c * n + c];
    }
    return true;
}

constexpr int kResiduals = 12 + 2 * kParams;

// The residuals: 12 sole errors (voxels), the 14 weighted offsets from their priors, then the 14 damped changes from last frame's.
void residuals(const Rig& r, const anim::Pose& base, const float target[kFeet][3], const float wfoot[kFeet][3], const float x[kParams],
               const Rest& rest, double out[kResiduals]) {
    float f[kFeet][3];
    feet(r, apply(base, x), f);
    for (int i = 0; i < kFeet; ++i)
        for (int k = 0; k < 3; ++k) out[i * 3 + k] = double(wfoot[i][k]) * (double(f[i][k]) - double(target[i][k]));
    for (int i = 0; i < kParams; ++i) out[12 + i] = double(kWeight[i]) * (double(x[i]) - double(rest.prior[i]));
    for (int i = 0; i < kParams; ++i) out[12 + kParams + i] = double(rest.damp[i]) * (double(x[i]) - double(rest.before[i]));
}

double cost(const double* res) {
    double s = 0;
    for (int i = 0; i < kResiduals; ++i) s += res[i] * res[i];
    return s;
}

}  // namespace

bool Rig::init(std::shared_ptr<const body::BodyDef> d, const std::string& models_dir, std::string& why) {
    def = std::move(d);
    if (!def) {
        why = "no body definition";
        return false;
    }
    idle = def->clip_index("idle");
    if (idle < 0) {
        why = "the body has no idle clip";
        return false;
    }
    body::Instance in;
    in.def = def;
    const kanimator::Solved s = kanimator::solve_pose(def->rig, in.pose_of(idle, 0.0f, true));
    for (int i = 0; i < kFeet; ++i) {
        foot_node[i] = def->rig.find(kFootNodes[i]);
        if (foot_node[i] < 0) {
            why = std::string("the rig has no node ") + kFootNodes[i];
            return false;
        }
        const kanimator::Node& n = def->rig.nodes[foot_node[i]];
        int size[3];
        std::vector<uint8_t> rgb;
        const std::string path = models_dir + "/db-" + n.model.name;
        if (n.model.kind != kanimator::Model::Kind::Named || !read_cub(path, size, rgb)) {
            why = "cannot read " + path;
            return false;
        }
        // every solid voxel's centre in the rig frame; the lowest ones (within a voxel of the lowest) make the sole
        struct P { float l[3]; float z; };
        std::vector<P> pts;
        float lo = 1e9f;
        for (int z = 0; z < size[2]; ++z)
            for (int y = 0; y < size[1]; ++y)
                for (int xx = 0; xx < size[0]; ++xx) {
                    const uint8_t* c = &rgb[3 * (size_t(xx) + size_t(size[0]) * (size_t(y) + size_t(size[1]) * z))];
                    if (!c[0] && !c[1] && !c[2]) continue;
                    P p;
                    p.l[0] = xx + 0.5f - 0.5f * size[0];
                    p.l[1] = y + 0.5f - 0.5f * size[1];
                    p.l[2] = z + 0.5f - 0.5f * size[2];
                    float w[3];
                    s.world[foot_node[i]].apply(p.l, w);
                    p.z = w[2];
                    lo = std::fmin(lo, p.z);
                    pts.push_back(p);
                }
        double sum[3] = {0, 0, 0};
        int cnt = 0;
        for (const P& p : pts) {
            if (p.z > lo + 1.0f) continue;
            for (int k = 0; k < 3; ++k) sum[k] += p.l[k];
            ++cnt;
        }
        if (!cnt) {
            why = path + " has no voxel";
            return false;
        }
        for (int k = 0; k < 3; ++k) foot_p[i][k] = float(sum[k] / cnt);
        s.world[foot_node[i]].apply(foot_p[i], rest[i]);
    }
    // lat_c: the feet's sideways (x) moves for one unit of the left splay, the right splay and the body's shift are three columns over the
    // four feet; lat_c is the direction at right angles to all three (the 4-D cross product), so lat_c . x = 0 wherever they put the feet
    // (the hips' turn lies in their span on this rig).
    float col[3][kFeet];
    const int which[3] = {8, 9, 11};
    float x0[kParams] = {}, f0[kFeet][3];
    const anim::Pose base = in.pose_of(idle, 0.0f, true);
    feet(*this, apply(base, x0), f0);
    for (int c = 0; c < 3; ++c) {
        float xd[kParams] = {}, f1[kFeet][3];
        xd[which[c]] = 1.0f;
        feet(*this, apply(base, xd), f1);
        for (int i = 0; i < kFeet; ++i) col[c][i] = f1[i][0] - f0[i][0];
    }
    auto det3 = [&](int a, int b, int c) {
        return col[0][a] * (col[1][b] * col[2][c] - col[1][c] * col[2][b]) - col[0][b] * (col[1][a] * col[2][c] - col[1][c] * col[2][a]) +
               col[0][c] * (col[1][a] * col[2][b] - col[1][b] * col[2][a]);
    };
    lat_c[0] = det3(1, 2, 3);
    lat_c[1] = -det3(0, 2, 3);
    lat_c[2] = det3(0, 1, 3);
    lat_c[3] = -det3(0, 1, 2);
    const float n = std::sqrt(lat_c[0] * lat_c[0] + lat_c[1] * lat_c[1] + lat_c[2] * lat_c[2] + lat_c[3] * lat_c[3]);
    for (float& c : lat_c) c = n > 1e-9f ? c / n : 0.0f;
    return true;
}

void offsets(const float x[kParams], float v[7][3]) {
    v[0][0] = x[0], v[0][1] = -(x[0] + x[1]), v[0][2] = x[1];   // hand_l.rot: fl shoulder, fl claw, fl elbow
    v[1][0] = x[2], v[1][1] = -(x[2] + x[3]), v[1][2] = x[3];   // hand_r.rot
    v[2][0] = x[4], v[2][1] = -x[4] + x[5], v[2][2] = x[8];     // hand_l.pos: bl hip, bl hock, splay left
    v[3][0] = x[6], v[3][1] = -x[6] + x[7], v[3][2] = x[9];     // hand_r.pos: br hip, br hock, splay right
    v[4][0] = 0, v[4][1] = x[10], v[4][2] = 0;                  // tail.rot: hips turn
    v[5][0] = x[11], v[5][1] = 0, v[5][2] = x[12];              // body.pos: sideways, down
    v[6][0] = 0, v[6][1] = x[13], v[6][2] = 0;                  // head.rot: body pitch (head.rot.x is the jaw, .z the roll)
}

anim::Pose apply(const anim::Pose& base, const float x[kParams]) {
    float v[7][3];
    offsets(x, v);
    anim::Pose p = base;
    auto add = [](float* dst, const float* s) { for (int k = 0; k < 3; ++k) dst[k] += s[k]; };
    add(p.parts[int(anim::Part::HandL)].rot, v[0]);
    add(p.parts[int(anim::Part::HandR)].rot, v[1]);
    add(p.parts[int(anim::Part::HandL)].pos, v[2]);
    add(p.parts[int(anim::Part::HandR)].pos, v[3]);
    add(p.parts[int(anim::Part::Tail)].rot, v[4]);
    add(p.parts[int(anim::Part::Body)].pos, v[5]);
    add(p.parts[int(anim::Part::Head)].rot, v[6]);
    return p;
}

void feet(const Rig& r, const anim::Pose& pose, float out[kFeet][3]) {
    const kanimator::Solved s = kanimator::solve_pose(r.def->rig, pose);
    for (int i = 0; i < kFeet; ++i) s.world[r.foot_node[i]].apply(r.foot_p[i], out[i]);
}

float solve(const Rig& r, const anim::Pose& base, const float target[kFeet][3], const float wfoot[kFeet][3], float x[kParams], int iters, float crouch,
            const bool* free) {
    Rest rest;
    rest.prior[12] = -crouch;
    return solve(r, base, target, wfoot, x, iters, rest, free);
}

void body_damping(float dt, float tau, float damp[kParams]) {
    // every offset: an unconstrained one moves dt / tau of the way to its prior a frame (the prior's weight against this one). The legs'
    // joints too: a planted leg's joints otherwise jumped toward the clip's pose (their prior) the frame its foot came down, lifting the
    // body 2 voxels at once; solve_walk takes it off the legs in the air.
    const float k = dt > 0.0f && tau > dt ? std::sqrt(tau / dt - 1.0f) : 0.0f;
    for (int j = 0; j < kParams; ++j) damp[j] = kWeight[j] * k;
}

float solve(const Rig& r, const anim::Pose& base, const float target[kFeet][3], const float wfoot[kFeet][3], float x[kParams], int iters,
            const Rest& rest, const bool* free) {
    constexpr int M = kResiduals;
    double res[M], cur = 0;
    residuals(r, base, target, wfoot, x, rest, res);
    cur = cost(res);
    double mu = 1e-3;
    for (int it = 0; it < iters; ++it) {
        double jac[M][kParams];
        for (int j = 0; j < kParams; ++j) {
            if (free && !free[j]) {
                for (int i = 0; i < M; ++i) jac[i][j] = 0.0;
                continue;
            }
            float xd[kParams];
            std::memcpy(xd, x, sizeof xd);
            const float h = 0.25f;
            xd[j] += h;
            double rd[M];
            residuals(r, base, target, wfoot, xd, rest, rd);
            for (int i = 0; i < M; ++i) jac[i][j] = (rd[i] - res[i]) / h;
        }
        double a[kParams * kParams], g[kParams];
        for (int j = 0; j < kParams; ++j) {
            g[j] = 0;
            for (int i = 0; i < M; ++i) g[j] -= jac[i][j] * res[i];
            for (int k = 0; k < kParams; ++k) {
                double s = 0;
                for (int i = 0; i < M; ++i) s += jac[i][j] * jac[i][k];
                a[j * kParams + k] = s;
            }
        }
        bool better = false;
        for (int tries = 0; tries < 4 && !better; ++tries) {
            double aa[kParams * kParams], gg[kParams];
            std::memcpy(aa, a, sizeof aa);
            std::memcpy(gg, g, sizeof gg);
            for (int j = 0; j < kParams; ++j) aa[j * kParams + j] += mu * (1.0 + a[j * kParams + j]);
            if (free)
                for (int j = 0; j < kParams; ++j)
                    if (!free[j]) aa[j * kParams + j] = 1.0;   // its row and column are 0: a step of 0
            if (!solve_linear(aa, gg, kParams)) {
                mu *= 10;
                continue;
            }
            float xn[kParams];
            for (int j = 0; j < kParams; ++j) xn[j] = std::fmin(kHigh[j], std::fmax(kLow[j], x[j] + clampf(float(gg[j]), 10.0f)));
            double rn[M];
            residuals(r, base, target, wfoot, xn, rest, rn);
            const double c = cost(rn);
            if (c < cur) {
                std::memcpy(x, xn, sizeof xn);
                std::memcpy(res, rn, sizeof res);
                cur = c;
                mu = std::fmax(mu * 0.3, 1e-6);
                better = true;
            } else {
                mu *= 10;
            }
        }
        if (!better) break;
    }
    float worst = 0;
    for (int i = 0; i < kFeet; ++i) {
        if (wfoot[i][0] < 0.5f || wfoot[i][1] < 0.5f || wfoot[i][2] < 0.5f) continue;   // a foot in the air gives way sideways
        const double a = res[3 * i] / wfoot[i][0], b = res[3 * i + 1] / wfoot[i][1], c = res[3 * i + 2] / wfoot[i][2];
        const double d = std::sqrt(a * a + b * b + c * c);
        worst = std::fmax(worst, float(d));
    }
    return worst;
}


float solve_walk(const Rig& r, const anim::Pose& base, const float target[kFeet][3], const bool planted[kFeet], float x[kParams], int iters,
                 float crouch) {
    Rest rest;
    rest.prior[12] = -crouch;
    return solve_walk(r, base, target, planted, x, iters, rest);
}

float solve_walk(const Rig& r, const anim::Pose& base, const float target[kFeet][3], const bool planted[kFeet], float x[kParams], int iters,
                 const Rest& rest) {
    // a planted foot weighs 3 a voxel: the offsets' priors (the hips turn the spine asks for, the legs' clip pose) give way before a
    // planted foot slides (at 1, a side planted while the body walked sideways was dragged 0.6 voxel)
    float w[kFeet][3];
    bool any_up = false;
    for (int f = 0; f < kFeet; ++f) {
        const float k = planted[f] ? 3.0f : 0.0f;
        w[f][0] = w[f][1] = w[f][2] = k;
        any_up = any_up || !planted[f];
    }
    if (!any_up) return solve(r, base, target, w, x, iters, rest);
    // a leg in the air keeps last frame's joints through the first stage (with no foot to reach, the prior alone would pull it
    // straight every frame)
    bool held[kParams];
    for (int j = 0; j < kParams; ++j) held[j] = true;
    for (int f = 0; f < kFeet; ++f)
        if (!planted[f]) held[2 * f] = held[2 * f + 1] = false;
    const float miss = solve(r, base, target, w, x, iters, rest, held);
    // the second stage: the legs in the air on their own joints; a side with both feet in the air also on its splay (8 left, 9 right)
    const bool side_up[2] = {!planted[0] && !planted[2], !planted[1] && !planted[3]};
    bool free[kParams] = {};
    for (int f = 0; f < kFeet; ++f) {
        const int sd = (f == 0 || f == 2) ? 0 : 1;
        w[f][0] = !planted[f] && side_up[sd] ? 1.0f : 0.0f;   // sideways is the splay's, shared with the planted leg of that side
        w[f][1] = w[f][2] = planted[f] ? 0.0f : 1.0f;
        if (!planted[f]) free[2 * f] = free[2 * f + 1] = true;   // fl 0 1, fr 2 3, bl 4 5, br 6 7 (kWeight)
    }
    if (side_up[0]) free[8] = true;
    if (side_up[1]) free[9] = true;
    // the legs in the air follow their arcs: only a light damping (air_damp), which keeps a leg near full stretch from whipping its
    // elbow 40 degrees in a frame as the foot comes down (a damped least-squares solve)
    Rest air = rest;
    for (int j = 0; j < kParams; ++j)
        if (free[j]) air.damp[j] = rest.air_damp[j];
    // a front leg stands nearly straight, and a straight leg shortens as well by folding its elbow forward as back: the solve picked
    // either, step by step. In the first part of a swing (Rest::fold_k) a front leg's elbow is drawn toward Rest::fold (negative: folding
    // back, the paw going back and up, as a quadruped's front leg does); fold_k easing to 0 hands it back to its arc smoothly
    for (int f = 0; f < 2; ++f)
        if (!planted[f] && rest.fold_k[f] > 0.0f) air.prior[2 * f + 1] = x[2 * f + 1] + (rest.fold[f] - x[2 * f + 1]) * rest.fold_k[f];
    solve(r, base, target, w, x, iters, air, free);
    return miss;
}

}  // namespace dragon::legs
