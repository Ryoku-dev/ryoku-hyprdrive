#pragma once

#include <cmath>

// Hyprland checks a float setting against its bounds as a Lua number, a
// double, so 0.9 written in a config is above the float 0.9F and refused.
// A decimal bound goes through these, one float step wider, so the value
// the settings write is accepted. Host-tested in float_bound_rule_test.cpp.
namespace Hyprdrive::FloatBound {

    inline float floatMax(float v) {
        return std::nextafter(v, INFINITY);
    }

    inline float floatMin(float v) {
        return std::nextafter(v, -INFINITY);
    }

}
