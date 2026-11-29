#pragma once

// Which overviews a close request closes by hand. COverview::close() closes
// every other overview before its own teardown, so the one it is called on has
// the last word on focus. A toggle or close of several monitors therefore closes
// only the overview the user is on when it is among them; closing them in
// monitor order let the leftmost one commit its auto-picked window and pull the
// focus and cursor across (ryoku-hyprdrive#1). Pure, for
// tests/unit/overview_close_decision_test.cpp.

#include <algorithm>
#include <vector>

namespace Hyprdrive::OverviewCloseDecision {

    template <class T>
    std::vector<T> overviewsToClose(std::vector<T> open, const T& active) {
        if (active && std::ranges::find(open, active) != open.end())
            return {active};
        return open;
    }

} // namespace Hyprdrive::OverviewCloseDecision
