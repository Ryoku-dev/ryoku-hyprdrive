// Z19 (FlightController.cpp): this block must be FIRST. m_Value is private in
// hyprutils and m_realPosition protected in Hyprland's window, and show desktop
// moves only the DRAWN position -- a goal change would configure every client
// on the desktop. Every std header goes in clean first; then everything that
// defines those classes is included under private=public, so this TU's view of
// them is the open one from their first inclusion on.
#include <sstream>
#include <functional>
#include <memory>
#include <chrono>
#include <string>
#include <vector>
#include <algorithm>
#include <cmath>
#include <any>
#include <cstdio>
#include <format>
#include <optional>
#include <ranges>
#define private public
#define protected public
#include <hyprutils/animation/AnimatedVariable.hpp>
#include "ShowDesktop.hpp"
#include "MotionClock.hpp"
#include "ShowDesktopMath.hpp"
#include "Minimize.hpp"
#include "ScratchpadRule.hpp"
#include "Config.hpp"
#include "DebugPaths.hpp"
#include "IOverview.hpp"
#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/workspace/HLWorkspace.hpp>
#include "HyprCompat.hpp"
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/state/GlobalWindowController.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/helpers/time/Time.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/layout/target/Target.hpp>
#include <hyprland/src/managers/input/InputManager.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/state/MonitorState.hpp>
#include <hyprland/src/state/WorkspaceState.hpp>
#undef protected
#undef private

namespace Hyprdrive::ShowDesktop {
    namespace {
        using namespace ShowDesktopMath;

        // Past the edge by this much more, so a window's shadow or its blur's
        // spill goes out of view with it.
        constexpr double MARGIN = 48;

        // Own park workspace -- not special:minimized. Minimize floats every
        // window for the dock stash and restore reflows Mosaic/scrolling, so
        // Super+D came back floating and off its canvas places. special:desktop
        // is never shown; we only move, and put each window back with the box
        // and floating flag it had.
        constexpr const char* PARK_NAME = ScratchpadRule::PARK_NAME;
        PHLWORKSPACE          g_park;

        struct SWin {
            PHLWINDOWREF window;
            Vector2D     out; // its way out of view, from its place
            bool         parked = false;
            WORKSPACEID  homeId = WORKSPACE_INVALID;
            std::string  homeName;
            std::string  homeAddress;
            bool         homeSpecial  = false;
            MONITORID    homeMonitor  = MONITOR_INVALID;
            CBox         homeBox;     // layout/goal box before park
            bool         wasFloating  = false;
        };

        struct SState {
            PHLWORKSPACEREF   workspace;
            WORKSPACEID       workspaceId = WORKSPACE_INVALID;
            PHLMONITORREF     monitor;
            std::vector<SWin> wins;
            PHLWINDOWREF      focused;         // the focus when the desktop was shown
            bool              out     = true;  // heading out of view, or back
            bool              resting = false; // parked, nothing to draw
            SSpring           spring;
            Time::steady_tp   last;
        };

        std::optional<SState> g_state;
        CHyprSignalListener   g_openHook, g_focusHook, g_desktopHook, g_monitorHook;
        // True while hideAll is moving windows onto the park. Focus changes
        // from those moves must not call comeBack mid-park.
        bool g_parking = false;

        // THE TICK (main.cpp, "THE LETTER TICK"): a frame asked for from inside
        // the render pass is absorbed by the one being drawn, so with nothing
        // else on the screen moving the slide stalled part way (rig,
        // 2026-11-10: on an idle desktop the windows were still on their way
        // 1.4 s after the key). An event-loop timer books the next frame
        // instead, every half 60 Hz frame while the windows move, and lapses
        // by itself when they rest.
        wl_event_source* g_tick  = nullptr;
        constexpr int    TICK_MS = 8;

        int tick(void*) {
            if (!g_state || g_state->resting)
                return 0;
            if (const auto MON = g_state->monitor.lock()) {
                g_pHyprRenderer->damageMonitor(MON);
                MON->scheduleFrame(Aquamarine::IOutput::AQ_SCHEDULE_ANIMATION);
            }
            if (g_tick)
                wl_event_source_timer_update(g_tick, TICK_MS);
            return 0;
        }

        void armTick() {
            if (!g_pCompositor)
                return;
            if (!g_tick)
                g_tick = wl_event_loop_add_timer(g_pCompositor->m_wlEventLoop, tick, nullptr);
            if (g_tick)
                wl_event_source_timer_update(g_tick, TICK_MS);
        }

        void trace(const std::string& s) {
            if (!DebugPaths::flagOn("hyprdrive-mosaic.on"))
                return;
            if (FILE* const F = DebugPaths::openLog("hyprdrive-mosaic.log")) {
                std::fprintf(F, "showdesktop %s\n", s.c_str());
                std::fclose(F);
            }
        }

        bool ours(const PHLWINDOW& w) {
            if (!g_state || !w)
                return false;
            return std::ranges::any_of(g_state->wins, [&](const SWin& e) { return e.window.lock() == w; });
        }

        // The shown desktop, taken up again when Hyprland remade it under the
        // same id (onShownDesktop): otherwise the key, or a new window there,
        // no longer counts as on it and the parked windows never come back.
        PHLWORKSPACE shownDesktop(SState& s) {
            const auto WS     = s.workspace.lock();
            const auto MON    = s.monitor.lock();
            const auto ACTIVE = MON ? MON->m_activeWorkspace : PHLWORKSPACE{};
            if (!WS && ACTIVE && onShownDesktop(false, false, s.workspaceId, Hyprdrive::Compat::id(ACTIVE))) {
                s.workspace = ACTIVE;
                return ACTIVE;
            }
            return WS;
        }

        void damage() {
            if (const auto MON = g_state ? g_state->monitor.lock() : PHLMONITOR{})
                g_pHyprRenderer->damageMonitor(MON);
        }

        void place(const SWin& e, double x) {
            const auto W = e.window.lock();
            if (!W || !W->mapped() || !W->m_realPosition)
                return;
            W->m_realPosition->m_Value = W->m_realPosition->goal() + e.out * x;
        }

        void giveFocusBack(const SState& s) {
            const auto F   = s.focused.lock();
            const auto WS  = s.workspace.lock();
            const auto MON = s.monitor.lock();
            if (!F || !WS || !MON || MON->m_activeWorkspace != WS)
                return;
            if (F->mapped() && !F->isHidden() && F->m_workspace == WS && !Desktop::focusState()->window())
                Desktop::focusState()->fullWindowFocus(F, Desktop::FOCUS_REASON_OTHER);
        }

        PHLWORKSPACE parkWorkspace(const PHLMONITOR& monitor) {
            if (g_park)
                return g_park;
            for (const auto& w : State::workspaceState()->workspaces()) {
                const auto WS = w.lock();
                if (WS && WS->displayName() == PARK_NAME) {
                    g_park = WS;
                    return g_park;
                }
            }
            if (!monitor)
                return nullptr;
            g_park = State::workspaceState()->createSpecial(PARK_NAME, monitor);
            return g_park;
        }

        PHLWORKSPACE workspaceByID(WORKSPACEID id) {
            for (const auto& w : State::workspaceState()->workspaces()) {
                const auto WS = w.lock();
                if (WS && Hyprdrive::Compat::id(WS) == id)
                    return WS;
            }
            return nullptr;
        }

        PHLWORKSPACE recreateHome(const SWin& e) {
            const auto MON = State::monitorState()->query().id(e.homeMonitor).run();
            if (!MON)
                return nullptr;
            if (e.homeSpecial)
                return State::workspaceState()->createSpecial(e.homeAddress, MON);
            if (e.homeId > 0)
                return State::workspaceState()->createNumbered(Workspace::SWorkspaceNumberedID{sc<uint32_t>(e.homeId)}, MON, e.homeName);
            return State::workspaceState()->createNamed(e.homeAddress, MON, e.homeName);
        }

        // Move home first; geometry is applied in a second pass after every
        // parked window is back, so the layout does not reflow one arrival into
        // the gaps of the ones still on special:desktop.
        void moveHome(SWin& e) {
            const auto W = e.window.lock();
            if (!W || !e.parked)
                return;
            auto HOME = workspaceByID(e.homeId);
            if (!HOME)
                HOME = recreateHome(e);
            if (!HOME)
                return;
            Desktop::globalWindowController()->moveWindowToWorkspace(W, HOME);
            e.parked = false;
        }

        void applyHome(SWin& e) {
            const auto W = e.window.lock();
            if (!W || !W->mapped())
                return;
            if (const auto TARGET = W->layoutTarget()) {
                if (TARGET->floating() != e.wasFloating && TARGET->space())
                    g_layoutManager->changeFloatingMode(TARGET);
                if (!e.homeBox.empty()) {
                    if (e.wasFloating)
                        TARGET->rememberFloatingSize(e.homeBox.size());
                    // Mosaic (and own-size) keeps geometry on the target even
                    // when not floating; scrolling/dwindle may retile after.
                    TARGET->setPositionGlobal(e.homeBox);
                    TARGET->warpPositionSize();
                }
            }
            if (W->m_realPosition)
                W->m_realPosition->m_Value = W->m_realPosition->goal();
            if (W->m_realSize)
                W->m_realSize->m_Value = W->m_realSize->goal();
        }

        // A parked window focused from the dock or a notification makes
        // Hyprland open special:desktop to show it: closed once they are home.
        void closePark() {
            for (const auto& MON : State::monitorState()->monitors())
                if (MON && MON->m_activeSpecialWorkspace && MON->m_activeSpecialWorkspace->displayName() == PARK_NAME)
                    MON->setSpecialWorkspace(PHLWORKSPACE{});
        }

        void unparkAll(std::vector<SWin>& wins) {
            for (auto& E : wins)
                if (E.parked)
                    moveHome(E);
            for (auto& E : wins)
                applyHome(E);
            closePark();
        }

        void finish(const char* why) {
            if (!g_state)
                return;
            SState s = std::move(*g_state);
            g_state.reset();
            unparkAll(s.wins);
            for (const auto& E : s.wins) {
                if (const auto W = E.window.lock(); W && W->m_realPosition)
                    W->m_realPosition->m_Value = W->m_realPosition->goal();
            }
            giveFocusBack(s);
            if (const auto MON = s.monitor.lock())
                g_pHyprRenderer->damageMonitor(MON);
            trace(std::format("back in place ({})", why));
        }

        void hideAll() {
            auto& S    = *g_state;
            const auto PARK = parkWorkspace(S.monitor.lock());
            if (!PARK) {
                trace("park workspace missing");
                return;
            }
            g_parking = true;
            for (auto& E : S.wins) {
                const auto W = E.window.lock();
                if (!W || E.parked || !W->mapped())
                    continue;
                // Dock-minimized first: otherwise we would move a stash window
                // and Minimize would still believe it owned it.
                if (Minimize::isMinimized(W))
                    Minimize::restore(W);
                // home* recorded in begin(); only refresh if still empty.
                if (E.homeId == WORKSPACE_INVALID) {
                    if (const auto WS = W->m_workspace) {
                        E.homeId      = Hyprdrive::Compat::id(WS);
                        E.homeName    = WS->displayName();
                        E.homeAddress = WS->addressableName();
                        E.homeSpecial = Hyprdrive::Compat::isSpecial(WS);
                        E.homeMonitor = WS->m_monitor ? WS->m_monitor->m_id : MONITOR_INVALID;
                    }
                }
                // Drawn position back to the goal so the move does not carry
                // the slide's off-screen box into the park.
                if (W->m_realPosition)
                    W->m_realPosition->m_Value = W->m_realPosition->goal();
                if (W->m_realSize)
                    W->m_realSize->m_Value = W->m_realSize->goal();
                Desktop::globalWindowController()->moveWindowToWorkspace(W, PARK);
                E.parked = true;
            }
            // Never leave special:desktop open on the monitor.
            if (const auto MON = S.monitor.lock(); MON && MON->m_activeSpecialWorkspace == PARK)
                MON->setSpecialWorkspace(PHLWORKSPACE{});
            g_parking = false;
            if (const auto F = Desktop::focusState()->window(); !F || ours(F))
                Desktop::focusState()->fullWindowFocus(nullptr, Desktop::FOCUS_REASON_OTHER);
            g_pInputManager->simulateMouseMovement();
            S.resting = true;
            trace(std::format("out of view: {} windows parked on {}", S.wins.size(), PARK_NAME));
        }

        // The window picked from the dock or a notification while parked:
        // Hyprland focused it on the park, so show its own desktop and focus
        // it there, as it would have been without show desktop.
        void focusChosen(const PHLWINDOW& w) {
            const auto WS  = w->m_workspace;
            const auto MON = WS ? WS->m_monitor.lock() : nullptr;
            if (!MON || !w->mapped())
                return;
            if (MON->m_activeWorkspace != WS)
                MON->changeWorkspace(WS, false, true, true);
            Desktop::focusState()->fullWindowFocus(w, Desktop::FOCUS_REASON_OTHER);
        }

        void comeBack(const char* why, PHLWINDOW chosen = nullptr) {
            if (!g_state || !g_state->out)
                return;
            auto& S     = *g_state;
            S.out       = false;
            S.resting   = false;
            bool parked = std::ranges::any_of(S.wins, [](const SWin& e) { return e.parked; });
            g_parking   = true;
            if (parked)
                unparkAll(S.wins);
            g_parking = false;
            if (parked)
                S.spring.snap(1.0);
            for (const auto& E : S.wins)
                place(E, parked ? 1.0 : S.spring.x);
            if (chosen && parked)
                focusChosen(chosen);
            else
                giveFocusBack(S);
            S.last = Time::steadyNow();
            damage();
            armTick();
            trace(std::format("coming back from {:.3f} ({})", S.spring.x, why));
        }

        void begin(const PHLMONITOR& mon) {
            const auto WS = mon ? mon->m_activeWorkspace : PHLWORKSPACE{};
            if (!WS)
                return;
            SState      s;
            const SRect SCREEN{mon->m_position.x, mon->m_position.y, mon->m_size.x, mon->m_size.y};
            for (const auto& W : Desktop::windowState()->windows()) {
                // A pinned window is on every desktop on purpose; a hidden one
                // (a group's other tabs) is not on view to begin with.
                if (!W || !W->mapped() || W->isHidden() || Hyprdrive::Compat::pinned(W) || W->m_workspace != WS || !W->m_realPosition)
                    continue;
                const CBox     B     = W->getFullWindowBoundingBox();
                const Vector2D SHIFT = W->m_realPosition->goal() - W->m_realPosition->value();
                const SVec     D     = outOf({B.x + SHIFT.x, B.y + SHIFT.y, B.w, B.h}, SCREEN, MARGIN);
                SWin e;
                e.window = W;
                e.out    = Vector2D{D.x, D.y};
                // Record place NOW, before the slide, so park/restore does not
                // depend on layout state after every neighbour has left.
                if (const auto TARGET = W->layoutTarget()) {
                    e.wasFloating = TARGET->floating();
                    e.homeBox     = TARGET->position();
                } else {
                    e.wasFloating = W->isFloating();
                    if (W->m_realPosition && W->m_realSize)
                        e.homeBox = CBox{W->m_realPosition->goal(), W->m_realSize->goal()};
                }
                if (const auto HOME = W->m_workspace) {
                    e.homeId      = Hyprdrive::Compat::id(HOME);
                    e.homeName    = HOME->displayName();
                    e.homeAddress = HOME->addressableName();
                    e.homeSpecial = Hyprdrive::Compat::isSpecial(HOME);
                    e.homeMonitor = HOME->m_monitor ? HOME->m_monitor->m_id : MONITOR_INVALID;
                }
                s.wins.push_back(e);
            }
            if (s.wins.empty())
                return; // nothing between you and the desktop already
            s.workspace   = WS;
            s.workspaceId = Hyprdrive::Compat::id(WS);
            s.monitor     = mon;
            s.focused   = Desktop::focusState()->window();
            s.last      = Time::steadyNow();
            g_state     = std::move(s);
            damage();
            armTick();
            trace(std::format("showing the desktop of {}: {} windows", WS->displayName(), g_state->wins.size()));
        }

        bool deliberate(Desktop::eFocusReason r) {
            switch (r) {
                case Desktop::FOCUS_REASON_UNKNOWN:
                case Desktop::FOCUS_REASON_FFM:
                case Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE:
                case Desktop::FOCUS_REASON_GROUP_CURRENT_WINDOW_CHANGE:
                case Desktop::FOCUS_REASON_WORKSPACE_CHANGE:
                case Desktop::FOCUS_REASON_TOGGLE_SPECIAL_WORKSPACE:
                case Desktop::FOCUS_REASON_UNMAP_WINDOW_TILING:
                case Desktop::FOCUS_REASON_UNMAP_WINDOW_FLOATING:
                case Desktop::FOCUS_REASON_UNMAP_GROUPED_WINDOW:
                case Desktop::FOCUS_REASON_GHOSTS: return false;
                default: return true;
            }
        }
    }

    void init() {
        g_openHook = Event::bus()->m_events.window.openLate.listen([](PHLWINDOW w) {
            if (g_parking)
                return;
            if (g_state && g_state->out && w && w->m_workspace == shownDesktop(*g_state) && !ours(w))
                comeBack("a window opened");
        });
        g_focusHook = Event::bus()->m_events.window.active.listen([](PHLWINDOW w, Desktop::eFocusReason reason) {
            if (g_parking)
                return;
            if (g_state && g_state->out && w && ours(w) && deliberate(reason))
                comeBack("one of them was focused", w);
        });
        g_desktopHook = Event::bus()->m_events.workspace.active.listen([](PHLWORKSPACE) {
            // Leaving the shown desktop must not restore: parked windows stay
            // on special:desktop until Super+D, a new window, a deliberate focus,
            // the overview, or unload. Mid-slide out: park now. Mid-slide in:
            // finish them in place.
            if (!g_state)
                return;
            const auto WS  = shownDesktop(*g_state);
            const auto MON = g_state->monitor.lock();
            if (WS && MON && MON->m_activeWorkspace == WS)
                return;
            if (g_state->out) {
                if (!g_state->resting)
                    hideAll();
            } else {
                finish("the desktop left the screen");
            }
        });
        g_monitorHook = Event::bus()->m_events.monitor.removed.listen([](PHLMONITOR mon) {
            if (g_state && g_state->monitor.lock() == mon)
                finish("its screen went away");
        });
    }

    void shutdown() {
        g_openHook.reset();
        g_focusHook.reset();
        g_desktopHook.reset();
        g_monitorHook.reset();
        finish("unloading");
        g_park.reset();
        if (g_tick) {
            wl_event_source_remove(g_tick);
            g_tick = nullptr;
        }
    }

    SDispatchResult dispatch(std::string arg) {
        if (arg.empty())
            arg = "toggle";
        const auto MON = Desktop::focusState()->monitor();
        if (!MON)
            return {};
        if (!::scrollOverviews().empty())
            return {};
        if (g_state && (g_state->monitor.lock() != MON || shownDesktop(*g_state) != MON->m_activeWorkspace))
            finish("the key was pressed on another desktop");
        const bool OUT = arg == "on" ? true : arg == "off" ? false : !(g_state && g_state->out);
        if (!OUT) {
            comeBack("the key");
            return {};
        }
        if (!g_state)
            begin(MON);
        else if (!g_state->out) {
            g_state->out  = true;
            g_state->last = Time::steadyNow();
            damage();
            armTick();
            trace(std::format("out again from {:.3f}", g_state->spring.x));
        }
        return {};
    }

    void preRender(PHLMONITOR monitor) {
        if (!g_state || !monitor || g_state->monitor.lock() != monitor)
            return;
        auto&      S  = *g_state;
        const auto WS = shownDesktop(S);
        if (!WS || monitor->m_activeWorkspace != WS) {
            if (S.out) {
                if (!S.resting)
                    hideAll();
            } else {
                finish("the desktop left the screen");
            }
            return;
        }
        if (S.resting)
            return;

        const double TARGET = S.out ? 1.0 : 0.0;
        const auto   NOW    = Time::steadyNow();
        const double DT     = std::min(0.05, Hyprdrive::Motion::secondsBetween<double>(NOW, S.last));
        S.last              = NOW;
        const double ADT    = Hyprdrive::Motion::Clock::animDt(DT);
        if (Hyprdrive::Motion::isSnapDt(ADT))
            S.spring.snap(TARGET);
        else
            S.spring.step(ADT, TARGET, S.out ? OUT_OMEGA : IN_OMEGA);
        if (S.spring.settled(TARGET))
            S.spring.snap(TARGET);

        for (const auto& E : S.wins)
            if (!E.parked)
                place(E, S.spring.x);
        g_pHyprRenderer->damageMonitor(monitor);

        if (S.out) {
            // Park once off-screen; do not wait for the spring's asymptotic settle.
            if (S.spring.x >= 0.94 || S.spring.settled(TARGET)) {
                S.spring.snap(1.0);
                hideAll();
            }
        } else if (S.spring.x == TARGET && S.spring.v == 0) {
            finish("arrived");
        }
    }

    void restoreNow() {
        finish("the overview opened");
    }

    bool active() {
        return g_state.has_value();
    }
}
