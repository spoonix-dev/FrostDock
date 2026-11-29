// SpringPhysics.hpp - FrostDock
// Copyright (c) 2026 Mustafa Al-Aqrawi (spoonix-dev) - MIT License
//
// Closed-form damped-spring solver. Because the solution is analytic, a step is
// unconditionally stable for ANY frame time (no explosions after a stall), which is
// what lets the same code drive the 120 fps taskbar wave inside explorer.exe and the
// Dynamic Island / switch / slider morphs inside GlassStudio.exe.
//
// Platform neutral: no Windows headers.
#pragma once

#include <cstddef>
#include <vector>

namespace frostdock {

// Target frame cadence for every animation in the project.
inline constexpr double kFrameHz      = 120.0;
inline constexpr double kFrameSeconds = 1.0 / kFrameHz;

struct SpringParams {
    float stiffness = 520.0f;  // k  (N/m)
    float damping   = 34.0f;   // c  (N*s/m)
    float mass      = 1.0f;    // m  (kg)
};

// Tuned feels. Damping ratio zeta = c / (2*sqrt(k*m)).
namespace SpringPresets {
    inline constexpr SpringParams Wave   {900.0f, 52.0f, 1.0f};  // zeta ~0.87  crisp magnification
    inline constexpr SpringParams Bounce {380.0f, 14.0f, 1.0f};  // zeta ~0.36  playful click bounce
    inline constexpr SpringParams Island {420.0f, 30.0f, 1.0f};  // zeta ~0.73  Dynamic Island morph
    inline constexpr SpringParams Switch {600.0f, 36.0f, 1.0f};  // zeta ~0.73  iOS toggle
    inline constexpr SpringParams Orb    {500.0f, 18.0f, 1.0f};  // zeta ~0.40  colour orb bounce
    inline constexpr SpringParams Slider {800.0f, 56.0f, 1.0f};  // zeta ~0.99  capsule slider thumb
}

// ---------------------------------------------------------------------------------
// Spring: one scalar, one target.
// ---------------------------------------------------------------------------------
class Spring {
public:
    Spring() = default;
    explicit Spring(float initial, SpringParams params = {});

    void SetParams(SpringParams params);
    void SetTarget(float target);
    void SnapTo(float value);            // jump, zero velocity, target = value
    void Impulse(float velocityDelta);   // kick the velocity (click bounce)
    void Step(float dtSeconds);          // advance analytically

    float Value() const    { return pos_; }
    float Velocity() const { return vel_; }
    float Target() const   { return target_; }
    bool  AtRest(float posEps = 0.0005f, float velEps = 0.005f) const;

private:
    float        pos_    = 0.0f;
    float        vel_    = 0.0f;
    float        target_ = 0.0f;
    SpringParams p_{};
};

// ---------------------------------------------------------------------------------
// SpringVec2: two springs that move together (Dynamic Island width/height, etc.).
// ---------------------------------------------------------------------------------
class SpringVec2 {
public:
    SpringVec2() = default;
    SpringVec2(float x, float y, SpringParams params = {});

    void SetParams(SpringParams params);
    void SetTarget(float x, float y);
    void SnapTo(float x, float y);
    void Step(float dtSeconds);

    float X() const { return x_.Value(); }
    float Y() const { return y_.Value(); }
    bool  AtRest() const { return x_.AtRest() && y_.AtRest(); }

private:
    Spring x_, y_;
};

// ---------------------------------------------------------------------------------
// FrameClock: dt provider, clamped so a debugger pause or a stalled shell never
// feeds a huge step into the solver.
// ---------------------------------------------------------------------------------
class FrameClock {
public:
    explicit FrameClock(double maxDtSeconds = 0.05);
    void   Reset();
    double Tick();            // seconds since previous Tick (clamped to [0, maxDt])
private:
    long long last_ = 0;      // steady_clock ticks (ns)
    double    maxDt_;
};

// ---------------------------------------------------------------------------------
// DockWave: macOS "fisheye" magnification field plus click bounce.
//
//   scale_i = 1 + (maxScale - 1) * K(|pointerX - centerX_i| / (pitch * influence))
//   K(d)    = 0.5 * (1 + cos(pi * d))  for d < 1, else 0
//
// Every icon owns a scale spring (Wave preset) and a bounce spring (Bounce preset).
// ---------------------------------------------------------------------------------
class DockWave {
public:
    DockWave();

    // Icon centres in any consistent horizontal unit (pixels). `pitch` is the typical
    // distance between neighbouring icon centres in the same unit.
    void SetIcons(const std::vector<float>& centersX, float pitch);
    void SetMaxScale(float maxScale);          // 1.0 = no magnification
    void SetInfluence(float iconsWide);        // default 2.6 icons either side

    void SetPointer(float x, bool inside);     // inside=false relaxes everything to 1.0
    void Bounce(std::size_t index, float strength = 1.0f);
    void Step(float dtSeconds);

    std::size_t Count() const { return scale_.size(); }
    float Scale(std::size_t i) const;          // >= 1
    float Lift(std::size_t i) const;           // bounce lift, in "icon heights", >= 0
    bool  Active() const;                      // pointer inside OR anything still moving

private:
    std::vector<Spring> scale_;
    std::vector<Spring> bounce_;
    std::vector<float>  centers_;
    float pitch_     = 48.0f;
    float maxScale_  = 1.6f;
    float influence_ = 2.6f;
    float pointerX_  = 0.0f;
    bool  inside_    = false;
};

}  // namespace frostdock
