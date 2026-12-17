// Host test for ScratchpadRule.hpp: the plugin's hiding places are never
// taken for a scratchpad, the user's special workspaces always are.
#include "ScratchpadRule.hpp"

#include <cstdio>

using namespace Hyprdrive::ScratchpadRule;

static int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                                                                                                                                   \
    do {                                                                                                                                                                           \
        ++g_checks;                                                                                                                                                                \
        if (!(c)) {                                                                                                                                                                \
            ++g_failed;                                                                                                                                                            \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                                                                                                               \
        }                                                                                                                                                                          \
    } while (0)

int main() {
    // The minimize stash and the park show desktop moves windows to.
    CHECK(hidingPlace("special:minimized"));
    CHECK(hidingPlace("special:desktop"));
    // Ryoku's scratchpad and any the user makes.
    CHECK(!hidingPlace("special:scratch"));
    CHECK(!hidingPlace("special:magic"));
    CHECK(!hidingPlace("special:desktop2"));
    CHECK(!hidingPlace("desktop"));

    std::printf("scratchpad_rule_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
