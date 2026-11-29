// SpringPhysicsTests.cpp - FrostDock
// Copyright (c) 2026 Mustafa Al-Aqrawi (spoonix-dev) - MIT License
// Platform-neutral checks for the spring solver. Build with -DFROSTDOCK_BUILD_TESTS=ON.
#include "SpringPhysics.hpp"
#include <cstdio>
#include <cmath>
using namespace frostdock;
int main() {
    int fails = 0;
    auto check = [&](bool ok, const char* what) { std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what); if (!ok) ++fails; };
    for (float damping : {10.0f, 2.0f * std::sqrt(500.0f), 200.0f}) {
        Spring s(0.0f, {500.0f, damping, 1.0f});
        s.SetTarget(1.0f);
        for (int i = 0; i < 480; ++i) s.Step((float)kFrameSeconds);
        check(std::fabs(s.Value() - 1.0f) < 1e-3f && s.AtRest(), "converges to target");
    }
    Spring a(0.0f, SpringPresets::Wave), b(0.0f, SpringPresets::Wave);
    a.SetTarget(1.0f); b.SetTarget(1.0f);
    a.Step(0.2f);
    for (int i = 0; i < 200; ++i) b.Step(0.001f);
    check(std::fabs(a.Value() - b.Value()) < 1e-3f, "step-size independent");
    Spring c(0.0f, SpringPresets::Bounce); c.SetTarget(5.0f); c.Step(50.0f);
    check(std::isfinite(c.Value()) && std::fabs(c.Value() - 5.0f) < 1e-3f, "huge dt is stable");
    DockWave w; w.SetIcons({0,48,96,144,192,240,288,336,384}, 48.0f); w.SetMaxScale(1.75f); w.SetPointer(192.0f, true);
    for (int i = 0; i < 240; ++i) w.Step((float)kFrameSeconds);
    check(std::fabs(w.Scale(4) - 1.75f) < 0.01f, "centre icon reaches maxScale");
    check(w.Scale(4) > w.Scale(3) && w.Scale(3) > w.Scale(1) && std::fabs(w.Scale(0) - 1.0f) < 0.01f, "falloff is monotonic");
    w.SetPointer(0, false);
    for (int i = 0; i < 480; ++i) w.Step((float)kFrameSeconds);
    check(!w.Active() && std::fabs(w.Scale(4) - 1.0f) < 0.001f, "relaxes to rest when pointer leaves");
    w.Bounce(2, 1.0f); float peak = 0; for (int i = 0; i < 60; ++i) { w.Step((float)kFrameSeconds); peak = std::fmax(peak, w.Lift(2)); }
    check(peak > 0.01f, "bounce produces lift");
    for (int i = 0; i < 480; ++i) w.Step((float)kFrameSeconds);
    check(!w.Active(), "bounce settles");
    FrameClock fc; double dt = fc.Tick(); check(dt >= 0.0 && dt <= 0.05, "clock clamped");
    std::printf("%s\n", fails ? "SOME FAILED" : "ALL PASSED");
    return fails;
}
