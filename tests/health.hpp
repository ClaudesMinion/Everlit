// The network's change of a picture, counted as lmxxf's engine does in its black probe: values that are not a number or infinite, values
// over 1.5 (white is 1; so large a change blacks out or saturates a pixel), the largest and the mean. For the tests, not for games.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <cstdint>

struct Health {
    size_t values = 0, broken = 0, over = 0; double sum = 0; float largest = 0;
    void add(float before, float after) {
        const float v = std::fabs(after - before); ++values;
        uint32_t bits; std::memcpy(&bits, &v, 4);   // by its bits: a build with fast maths may take isfinite() away
        if ((bits >> 23 & 255u) == 255u) { ++broken; return; }
        over += v > 1.5f; largest = std::max(largest, v); sum += v;
    }
    // No broken value and at most `most` of 1 over 1.5: today none is (docs/GATES.md, health probe)
    bool good(double most = 0.0001) const { return values && !broken && double(over) <= most * double(values); }
    void print(const char* what) const {
        std::printf("health %s: %zu broken, %zu over 1.5 (%.4f %%), largest %.3f, mean %.4f: %s\n", what, broken, over, 100.0 * double(over) / double(values ? values : 1), double(largest),
                    sum / double(values > broken ? values - broken : 1), good() ? "good" : "BAD");
    }
    static bool works() {   // it finds what it is there to find
        Health a, b, c; for (int i = 0; i < 1000; ++i) { a.add(0.5f, 0.6f); b.add(0.5f, i ? 0.6f : INFINITY - INFINITY); c.add(0, i < 2 ? 2.0f : 0.1f); }
        return a.good() && !b.good() && b.broken == 1 && !c.good() && c.over == 2;
    }
};
