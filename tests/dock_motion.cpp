// c++ -std=c++17 tests/dock_motion.cpp -o build/dock_motion && build/dock_motion
#include "../src/dock_motion.h"
#include <cassert>
#include <cstdio>

using namespace DockMotion;

static bool closeTo(float a, float b) { return std::fabs(a - b) < .001f; }

int main() {
    Spring reference;
    reference.step(1, 36, .10);
    for (int hz : {60, 90, 120, 240}) {
        Spring zoom;
        for (int n = 0; n < hz / 10; n++) zoom.step(1, 36, 1. / hz);
        assert(closeTo(zoom.value, reference.value));
        for (int n = 0; n < hz; n++) {
            zoom.step(0, 36, 1. / hz);
            assert(zoom.value >= 0 && zoom.value <= 1);
        }
        assert(zoom.value == 0 && !zoom.step(0, 36, .01));
    }

    // Sweep from one end through the divider to the bin, with and without room to grow.
    for (float width : {514.f, 1440.f}) {
        float cell = 58, total = cell * 8.28f, left = (width - total) / 2;
        for (float x = left - 20; x <= left + total + 20; x += .5f) {
            Lens lens(width, total, 12, cell, 96, x, 1);
            assert(lens.place(0) >= 11.999f && lens.place(total) <= width - 11.999f);
            float at = 0;
            for (int i = 0; i < 9; i++) {
                float slot = i == 7 ? cell * .28f : cell;
                float size = lens.place(at + slot) - lens.place(at);
                assert(size >= slot - .001f && size <= 96.001f);
                at += slot;
            }
        }
        for (float x : {cell / 2, 3.5f * cell, total - cell / 2}) {
            Lens lens(width, total, 12, cell, 96, left + x, 1);
            assert(closeTo(lens.place(x), left + x));
            if (width == 1440) assert(closeTo(lens.place(x + cell / 2) - lens.place(x - cell / 2), 96));
        }
    }

    Launch launch;
    launch.begin(10);
    float peak = launch.lift(10.23);
    launch.opened(10.23);
    assert(peak > .5f && launch.lift(10.23) == peak);
    assert(launch.lift(10.54) > 0 && launch.lift(10.54) < peak);
    assert(launch.lift(10.64) == 0 && launch.lift(10.9) == 0);
    launch.begin(20);
    assert(launch.lift(21) > 0 && launch.lift(30) == 0);
    puts("Dock motion passed at 60, 90, 120 and 240 Hz, including reversal, edge magnification and launch landing.");
}
