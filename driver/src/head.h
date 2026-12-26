// The goggles' head attitude, extrapolated by the time a picture needs to reach the eyes.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>

struct Quat { double w = 1, x = 0, y = 0, z = 0; };
inline Quat mul(const Quat &a, const Quat &b) {
    return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
inline Quat conj(const Quat &q) { return {q.w, -q.x, -q.y, -q.z}; }
// turn by the vector v (radians, axis times angle)
inline Quat turn(double x, double y, double z) {
    double a = std::sqrt(x * x + y * y + z * z), s = a < 1e-9 ? .5 : std::sin(a / 2) / a;
    return {std::cos(a / 2), x * s, y * s, z * s};
}
inline void rotate(const Quat &q, const double v[3], double out[3]) {
    Quat r = mul(mul(q, {0, v[0], v[1], v[2]}), conj(q)); out[0] = r.x; out[1] = r.y; out[2] = r.z;
}

class Head {
public:
    // degrees: yaw + right, pitch + up, roll + right ear down. SteamVR: x right, y up, z back.
    void feed(double yaw, double pitch, double roll, double tSeconds) {
        const double r = 3.14159265358979323846 / 180;
        Quat q = mul(mul(turn(0, -yaw * r, 0), turn(pitch * r, 0, 0)), turn(0, 0, -roll * r));
        double dt = tSeconds - t_;
        if (have_ && dt > .001 && dt < .1) {
            Quat d = mul(conj(q_), q); if (d.w < 0) d = {-d.w, -d.x, -d.y, -d.z};
            double s = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z), k = s < 1e-9 ? 2 : 2 * std::atan2(s, d.w) / s;
            double v[3] = {d.x * k / dt, d.y * k / dt, d.z * k / dt};
            double jump = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (jump > 20) w_[0] = w_[1] = w_[2] = 0;             // a recenter, not a movement
            else { double a = 1 - std::exp(-dt / .020); for (int i = 0; i < 3; i++) w_[i] += a * (v[i] - w_[i]); }
        } else if (!have_ || dt >= .1) w_[0] = w_[1] = w_[2] = 0;
        if (!have_ || dt > 0 || dt < -1) t_ = tSeconds;
        q_ = q; have_ = true;
    }
    Quat predict(double seconds) const {
        double w = std::sqrt(w_[0] * w_[0] + w_[1] * w_[1] + w_[2] * w_[2]);
        double k = std::clamp((w - .05) / .2, 0.0, 1.0);          // at rest: the measured attitude, no noise
        k = k * k * (3 - 2 * k) * seconds;
        return mul(q_, turn(w_[0] * k, w_[1] * k, w_[2] * k));
    }
private:
    Quat q_; double w_[3] = {0, 0, 0}, t_ = 0; bool have_ = false;
};
