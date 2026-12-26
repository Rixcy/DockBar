#pragma once
#include <algorithm>
#include <cmath>

namespace DockMotion {

// Exact critically damped motion. Keep the velocity on reversal, even when a frame takes longer than usual.
struct Spring {
    float value = 0, velocity = 0;

    bool step(float target, float rate, double dt) {
        if (value == target && velocity == 0) return false;
        float offset = value - target, slope = velocity + rate * offset;
        float decay = (float)std::exp(-rate * dt);
        value = target + (offset + slope * (float)dt) * decay;
        velocity = (velocity - rate * slope * (float)dt) * decay;
        if (std::fabs(value - target) < .001f && std::fabs(velocity) < .03f) *this = {target};
        return true;
    }
};

// Integrate the magnification curve over each slot, so neighbouring icons always share an edge.
struct Lens {
    static constexpr float reach = 3.2f, pi = 3.14159265f;
    float start, focus, radius, strength;

    static float expansion(float cell, float zoom) {
        return 2 * (zoom - cell) * reach / (1 + 2 * reach / pi * std::sin(pi / (2 * reach)));
    }
    Lens(float length, float total, float margin, float cell, float zoom, float mouse, float amount) {
        start = (length - total) / 2;
        float end = std::min(cell, total) / 2;
        focus = std::clamp(mouse - start, end, total - end);
        radius = reach * cell;
        float room = std::max(0.f, length - 2 * margin - total);
        strength = amount * std::min(expansion(cell, zoom), room) / (2 * radius);
    }
    float place(float edge) const {
        float d = edge - focus;
        float shift = std::fabs(d) >= radius ? std::copysign(radius, d) : d + radius / pi * std::sin(pi * d / radius);
        return start + edge + strength * shift;
    }
};

struct Launch {
    static constexpr double cycle = .68;
    double start = 0, end = 0;

    void begin(double now) { start = now; end = now + 9 * cycle; }
    void opened(double now) {
        if (now < end) end = start + (std::floor((now - start) / cycle) + 1) * cycle;
    }
    float lift(double now) const {
        if (now >= end) return 0;
        double t = std::fmod(now - start, cycle);
        // A high first arc, a small rebound and a moment at rest before another launch pulse.
        if (t >= .62) return 0;
        float phase = (float)(t < .46 ? t / .46 : (t - .46) / .16);
        return 4 * phase * (1 - phase) * (t < .46 ? .54f : .065f);
    }
};

}
