#pragma once

#include <string_view>

// Which special workspaces are the user's scratchpads: every one but the
// plugin's own hiding places, the minimize stash and show desktop's park.
// Neither is ever shown, so a window sent to one as a scratchpad is lost.
// Host-tested in tests/unit/scratchpad_rule_test.cpp.
namespace Hyprdrive::ScratchpadRule {

    inline constexpr const char* STASH_NAME = "special:minimized";
    inline constexpr const char* PARK_NAME  = "special:desktop";

    constexpr bool hidingPlace(std::string_view name) {
        return name == STASH_NAME || name == PARK_NAME;
    }

}
