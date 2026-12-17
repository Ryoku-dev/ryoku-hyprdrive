// Host test for FloatBoundRule.hpp: a decimal written in a config (a double,
// as Hyprland reads it) at a float setting's bound is inside that bound.
#include "FloatBoundRule.hpp"

#include <cstdio>

using namespace Hyprdrive::FloatBound;

static int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                                                                                                                                   \
    do {                                                                                                                                                                           \
        ++g_checks;                                                                                                                                                                \
        if (!(c)) {                                                                                                                                                                \
            ++g_failed;                                                                                                                                                            \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                                                                                                               \
        }                                                                                                                                                                          \
    } while (0)

// Hyprland's range check: the config's number against the registered bounds.
static bool accepted(double v, float lo, float hi) {
    return !(v < lo) && !(v > hi);
}

int main() {
    // The overview scale (0.1 .. 0.9) and the workspace-drag detent (0 .. 0.9):
    // Ryoku's sliders write 0.9 at their far right.
    CHECK(accepted(0.9, floatMin(0.1F), floatMax(0.9F)));
    CHECK(accepted(0.1, floatMin(0.1F), floatMax(0.9F)));
    CHECK(accepted(0.9, 0.F, floatMax(0.9F)));
    // The open and close speeds (0.1 .. 20) and the drag proxy size (0.05 .. 1).
    CHECK(accepted(0.1, floatMin(0.1F), 20.F));
    CHECK(accepted(0.05, floatMin(0.05F), 1.F));
    // Still a bound: the next decimal past it is refused.
    CHECK(!accepted(0.91, floatMin(0.1F), floatMax(0.9F)));
    CHECK(!accepted(0.09, floatMin(0.1F), floatMax(0.9F)));
    CHECK(!accepted(0.04, floatMin(0.05F), 1.F));
    // An exact bound stays exact enough to hold its own value.
    CHECK(accepted(1.0, 0.F, floatMax(1.F)));

    std::printf("float_bound_rule_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
