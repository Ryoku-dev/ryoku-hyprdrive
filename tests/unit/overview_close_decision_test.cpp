// Host test for OverviewCloseDecision.hpp: the overview the user is on is the
// only one closed by hand when it is among those asked for; otherwise all are.
#include "OverviewCloseDecision.hpp"

#include <cstdio>
#include <memory>
#include <vector>

using Hyprdrive::OverviewCloseDecision::overviewsToClose;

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
    using P         = std::shared_ptr<int>;
    const P LEFT    = std::make_shared<int>(0);
    const P RIGHT   = std::make_shared<int>(1);
    const P ELSEWHERE = std::make_shared<int>(2);

    // Two monitors, left listed first, the user on the right: only the right
    // one is closed, so its teardown runs last.
    CHECK(overviewsToClose<P>({LEFT, RIGHT}, RIGHT) == std::vector<P>{RIGHT});
    CHECK(overviewsToClose<P>({LEFT, RIGHT}, LEFT) == std::vector<P>{LEFT});

    // No active overview, or one outside the request: every requested one.
    CHECK((overviewsToClose<P>({LEFT, RIGHT}, nullptr) == std::vector<P>{LEFT, RIGHT}));
    CHECK((overviewsToClose<P>({LEFT, RIGHT}, ELSEWHERE) == std::vector<P>{LEFT, RIGHT}));
    CHECK(overviewsToClose<P>({}, RIGHT).empty());

    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
