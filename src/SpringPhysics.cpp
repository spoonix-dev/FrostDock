// SpringPhysics.cpp - FrostDock
// Copyright (c) 2026 Mustafa Al-Aqrawi (spoonix-dev) - MIT License
#include "SpringPhysics.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace frostdock {

namespace {
constexpr double kPi = 3.14159265358979323846;

float Clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

SpringParams Sanitize(SpringParams p) {
    if (!(p.stiffness >= 1.0f)) p.stiffness = 1.0f;
    if (!(p.mass >= 0.01f))     p.mass = 0.01f;
    if (!(p.damping >= 0.0f))   p.damping = 0.0f;
    return p;
}

long long NowNs() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}
}  // namespace

// ------------------------------- Spring --------------------------------------------
Spring::Spring(float initial, SpringParams params)
    : pos_(initial), vel_(0.0f), target_(initial), p_(Sanitize(params)) {}

void Spring::SetParams(SpringParams params) { p_ = Sanitize(params); }
void Spring::SetTarget(float target)        { target_ = target; }
void Spring::SnapTo(float value)            { pos_ = value; target_ = value; vel_ = 0.0f; }
void Spring::Impulse(float velocityDelta)   { vel_ += velocityDelta; }

bool Spring::AtRest(float posEps, float velEps) const {
    return std::fabs(pos_ - target_) <= posEps && std::fabs(vel_) <= velEps;
}

void Spring::Step(float dtSeconds) {
    if (!(dtSeconds > 0.0f)) return;

    const double dt   = static_cast<double>(dtSeconds);
    const double k    = p_.stiffness;
    const double m    = p_.mass;
    const double c    = p_.damping;
    const double w0   = std::sqrt(k / m);                 // undamped natural frequency
    const double zeta = c / (2.0 * std::sqrt(k * m));     // damping ratio
    const double x0   = static_cast<double>(pos_) - static_cast<double>(target_);
    const double v0   = static_cast<double>(vel_);

    double x = 0.0, v = 0.0;

    if (zeta < 1.0 - 1e-4) {
        // Under-damped: x(t) = e^(-zeta*w0*t) * (A cos(wd t) + B sin(wd t))
        const double wd = w0 * std::sqrt(1.0 - zeta * zeta);
        const double e  = std::exp(-zeta * w0 * dt);
        const double cs = std::cos(wd * dt);
        const double sn = std::sin(wd * dt);
        const double A  = x0;
        const double B  = (v0 + zeta * w0 * x0) / wd;
        x = e * (A * cs + B * sn);
        v = e * (-zeta * w0 * (A * cs + B * sn) + (-A * wd * sn + B * wd * cs));
    } else if (zeta <= 1.0 + 1e-4) {
        // Critically damped: x(t) = e^(-w0 t) * (x0 + (v0 + w0 x0) t)
        const double e = std::exp(-w0 * dt);
        const double C = v0 + w0 * x0;
        x = e * (x0 + C * dt);
        v = e * (v0 - w0 * C * dt);
    } else {
        // Over-damped: x(t) = c1 e^(r1 t) + c2 e^(r2 t)
        const double s  = w0 * std::sqrt(zeta * zeta - 1.0);
        const double r1 = -zeta * w0 + s;
        const double r2 = -zeta * w0 - s;
        const double c2 = (v0 - r1 * x0) / (r2 - r1);
        const double c1 = x0 - c2;
        const double e1 = std::exp(r1 * dt);
        const double e2 = std::exp(r2 * dt);
        x = c1 * e1 + c2 * e2;
        v = c1 * r1 * e1 + c2 * r2 * e2;
    }

    if (std::fabs(x) < 1e-6 && std::fabs(v) < 1e-5) {   // settle exactly, stop denormal churn
        x = 0.0;
        v = 0.0;
    }
    pos_ = static_cast<float>(static_cast<double>(target_) + x);
    vel_ = static_cast<float>(v);
}

// ------------------------------ SpringVec2 -----------------------------------------
SpringVec2::SpringVec2(float x, float y, SpringParams params) : x_(x, params), y_(y, params) {}
void SpringVec2::SetParams(SpringParams params) { x_.SetParams(params); y_.SetParams(params); }
void SpringVec2::SetTarget(float x, float y)    { x_.SetTarget(x); y_.SetTarget(y); }
void SpringVec2::SnapTo(float x, float y)       { x_.SnapTo(x); y_.SnapTo(y); }
void SpringVec2::Step(float dt)                 { x_.Step(dt); y_.Step(dt); }

// ------------------------------ FrameClock -----------------------------------------
FrameClock::FrameClock(double maxDtSeconds) : last_(NowNs()), maxDt_(maxDtSeconds) {}
void FrameClock::Reset() { last_ = NowNs(); }

double FrameClock::Tick() {
    const long long now = NowNs();
    double dt = static_cast<double>(now - last_) * 1e-9;
    last_ = now;
    if (dt < 0.0) dt = 0.0;
    if (dt > maxDt_) dt = maxDt_;
    return dt;
}

// ------------------------------- DockWave ------------------------------------------
DockWave::DockWave() = default;

void DockWave::SetIcons(const std::vector<float>& centersX, float pitch) {
    const std::size_t n = centersX.size();
    centers_ = centersX;
    pitch_   = pitch > 1.0f ? pitch : 1.0f;

    // Keep existing springs when the icon count is unchanged so a re-scan does not
    // snap the animation; rebuild when it changes.
    if (scale_.size() != n) {
        scale_.assign(n, Spring(1.0f, SpringPresets::Wave));
        bounce_.assign(n, Spring(0.0f, SpringPresets::Bounce));
    }
}

void DockWave::SetMaxScale(float maxScale)   { maxScale_ = Clampf(maxScale, 1.0f, 3.0f); }
void DockWave::SetInfluence(float iconsWide) { influence_ = Clampf(iconsWide, 1.0f, 6.0f); }

void DockWave::SetPointer(float x, bool inside) {
    pointerX_ = x;
    inside_   = inside;
}

void DockWave::Bounce(std::size_t index, float strength) {
    if (index >= bounce_.size()) return;
    bounce_[index].Impulse(6.0f * Clampf(strength, 0.0f, 2.0f));   // upward kick
}

void DockWave::Step(float dt) {
    const std::size_t n = scale_.size();
    const double reach = static_cast<double>(pitch_) * static_cast<double>(influence_);

    for (std::size_t i = 0; i < n; ++i) {
        float target = 1.0f;
        if (inside_ && maxScale_ > 1.0f) {
            const double d = std::fabs(static_cast<double>(pointerX_) - static_cast<double>(centers_[i])) / reach;
            if (d < 1.0) {
                const double kernel = 0.5 * (1.0 + std::cos(kPi * d));
                target = 1.0f + (maxScale_ - 1.0f) * static_cast<float>(kernel);
            }
        }
        scale_[i].SetTarget(target);
        scale_[i].Step(dt);
        bounce_[i].SetTarget(0.0f);
        bounce_[i].Step(dt);
    }
}

float DockWave::Scale(std::size_t i) const {
    return i < scale_.size() ? std::max(1.0f, scale_[i].Value()) : 1.0f;
}

float DockWave::Lift(std::size_t i) const {
    return i < bounce_.size() ? std::max(0.0f, bounce_[i].Value()) * 0.06f : 0.0f;
}

bool DockWave::Active() const {
    if (inside_) return true;
    for (const Spring& s : scale_)  if (!s.AtRest()) return true;
    for (const Spring& s : bounce_) if (!s.AtRest()) return true;
    return false;
}

}  // namespace frostdock
