#include <windows.h>

#include <shellapi.h>
#include <wtsapi32.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "idleharbor/platform/windows/system_snapshot.hpp"

namespace {

int failures = 0;
int assertions = 0;
std::wstring last_dialog;
int show_requests = 0;
std::vector<HWND> close_calls;
std::vector<HWND> disable_calls;
std::map<HWND, bool> dropped_state;
int event_seq = 0;
int close_seq = -1;
int disable_seq = -1;
idleharbor::platform::windows::SessionSnapshot session_snapshot{};
bool session_registration_succeeds = true;

void Expect(bool condition, std::string_view label) {
    ++assertions;
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << label << '\n';
    }
}

void ResetComboOrdering() {
    close_calls.clear();
    disable_calls.clear();
    event_seq = 0;
    close_seq = -1;
    disable_seq = -1;
}

void ResetDialog() {
    last_dialog.clear();
    show_requests = 0;
}

}  // namespace

namespace idleharbor::platform::windows {
SessionSnapshot TestQuerySessionSnapshot() noexcept {
    return session_snapshot;
}
}  // namespace idleharbor::platform::windows

static auto RealSendMessageW = &::SendMessageW;
static auto RealEnableWindow = &::EnableWindow;

LRESULT WINAPI TestSendMessageW(HWND window, UINT message, WPARAM w_param, LPARAM l_param) {
    if (message == CB_GETDROPPEDSTATE) {
        const auto found = dropped_state.find(window);
        if (found != dropped_state.end()) {
            return found->second ? TRUE : FALSE;
        }
        return RealSendMessageW(window, message, w_param, l_param);
    }
    if (message == CB_SHOWDROPDOWN && w_param == FALSE) {
        close_calls.push_back(window);
        if (close_seq < 0) {
            close_seq = ++event_seq;
        }
        dropped_state[window] = false;
        // Production relies on Windows delivering CBN_CLOSEUP synchronously
        // here; clearing the flag lets the entry ApplyQueued drain the queue.
        return 0;
    }
    if (message == CB_SHOWDROPDOWN && w_param == TRUE) {
        dropped_state[window] = true;
        return 0;
    }
    return RealSendMessageW(window, message, w_param, l_param);
}

BOOL WINAPI TestEnableWindow(HWND window, BOOL enable) {
    if (enable == FALSE) {
        disable_calls.push_back(window);
        if (disable_seq < 0) {
            disable_seq = ++event_seq;
        }
    }
    return RealEnableWindow(window, enable);
}

BOOL WINAPI TestNotifyIcon(DWORD action, PNOTIFYICONDATAW icon) {
    (void)action;
    (void)icon;
    return TRUE;
}

int WINAPI TestMessageBox(HWND, LPCWSTR text, LPCWSTR, UINT) {
    last_dialog = text != nullptr ? text : L"";
    return IDOK;
}

BOOL WINAPI TestShowWindow(HWND, int command) {
    if (command == SW_SHOW) {
        ++show_requests;
    }
    return TRUE;
}

BOOL WINAPI TestForegroundWindow(HWND) {
    return TRUE;
}

BOOL WINAPI TestPostMessage(HWND, UINT, WPARAM, LPARAM) {
    return TRUE;
}

BOOL WINAPI TestRegisterSession(HWND, DWORD) {
    return session_registration_succeeds ? TRUE : FALSE;
}

// Only the generated test copy has a friend access declaration. Its methods are
// otherwise byte-identical to main.cpp. The application target uses main.cpp
// directly and has no private-access or API interception macros.
#define Shell_NotifyIconW TestNotifyIcon
#define MessageBoxW TestMessageBox
#define ShowWindow TestShowWindow
#define SetForegroundWindow TestForegroundWindow
#define PostMessageW TestPostMessage
#define EnableWindow TestEnableWindow
#define SendMessageW TestSendMessageW
#define QuerySessionSnapshot TestQuerySessionSnapshot
#define WTSRegisterSessionNotification TestRegisterSession
#include "application-under-test.inc"
#undef WTSRegisterSessionNotification
#undef QuerySessionSnapshot
#undef SendMessageW
#undef EnableWindow
#undef PostMessageW
#undef SetForegroundWindow
#undef ShowWindow
#undef MessageBoxW
#undef Shell_NotifyIconW

namespace {

struct ApplicationComboTestAccess {
    static void Prepare(Application& app, HINSTANCE instance, HWND window) {
        app.window_ = window;
        app.instance_ = instance;
        app.dpi_ = USER_DEFAULT_SCREEN_DPI;
        app.taskbar_created_message_ = WM_APP + 100;
        app.session_active_ = false;
        app.tray_added_ = false;
        app.tray_unavailable_ = false;
        app.session_notifications_available_ = false;
        app.session_state_available_ = false;
        app.locked_ = false;
        app.disconnected_ = false;
        app.settings_ = {};
        app.settings_.session.pause_on_user_activity = false;
        app.settings_.session.pause_on_low_battery = false;
        app.settings_.session.pause_when_locked = false;
        app.settings_.session.pause_when_disconnected = false;
        app.settings_.session.motion = MotionMode::Zen;
        app.settings_.session.power = PowerMode::None;
        app.settings_.session.interval = Seconds{86400};
        app.settings_.emergency_hotkey = false;
        app.settings_.show_notifications = false;
        app.saved_settings_ = app.settings_;
        app.dirty_ = false;
        app.queued_combo_selection_ = 0;
        app.CreateControls();
        app.RefreshControls();
    }
    static HWND Profile(Application& app) {
        return app.profile_;
    }
    static HWND Motion(Application& app) {
        return app.motion_;
    }
    static HWND Power(Application& app) {
        return app.power_;
    }
    static void SetQueued(Application& app, int id) {
        app.queued_combo_selection_ = id;
    }
    static int Queued(Application& app) {
        return app.queued_combo_selection_;
    }
    static void SetDropped(HWND combo, bool dropped) {
        dropped_state[combo] = dropped;
    }
    static Settings Session(const Application& app) {
        return app.settings_.session;
    }
    static bool Dirty(const Application& app) {
        return app.dirty_;
    }
    static bool Running(const Application& app) {
        return app.session_active_;
    }
    static void Stop(Application& app) {
        app.StopSession();
    }
    static void EstablishForStart(Application& app) {
        app.session_notifications_available_ = true;
        app.session_state_available_ = true;
    }
    static void Teardown(Application& app) {
        if (app.session_active_) {
            app.StopSession();
        }
        if (app.help_tips_ != nullptr) {
            ::DestroyWindow(app.help_tips_);
            app.help_tips_ = nullptr;
        }
        if (app.ui_font_ != nullptr) {
            ::DeleteObject(app.ui_font_);
            app.ui_font_ = nullptr;
        }
        if (app.heading_font_ != nullptr) {
            ::DeleteObject(app.heading_font_);
            app.heading_font_ = nullptr;
        }
        if (app.hint_font_ != nullptr) {
            ::DeleteObject(app.hint_font_);
            app.hint_font_ = nullptr;
        }
        const HWND window = app.window_;
        app.window_ = nullptr;
        app.profile_ = nullptr;
        app.motion_ = nullptr;
        app.power_ = nullptr;
        app.status_ = nullptr;
        app.settings_viewport_ = nullptr;
        if (window != nullptr) {
            ::DestroyWindow(window);
        }
        dropped_state.clear();
    }
};

int ComboIndexOf(HWND combo) {
    return static_cast<int>(::SendMessageW(combo, CB_GETCURSEL, 0, 0));
}

void SelectNative(HWND combo, int index) {
    ::SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(index), 0);
}

int ProfileIndex(ProfileKind value) {
    const auto found = std::find(kProfiles.begin(), kProfiles.end(), value);
    return found == kProfiles.end() ? -1 : static_cast<int>(found - kProfiles.begin());
}

int MotionIndex(MotionMode value) {
    const auto found = std::find(kMotionModes.begin(), kMotionModes.end(), value);
    return found == kMotionModes.end() ? -1 : static_cast<int>(found - kMotionModes.begin());
}

int PowerIndex(PowerMode value) {
    const auto found = std::find(kPowerModes.begin(), kPowerModes.end(), value);
    return found == kPowerModes.end() ? -1 : static_cast<int>(found - kPowerModes.begin());
}

HWND MakeHiddenParent(HINSTANCE instance) {
    return ::CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 640, 800, nullptr, nullptr, instance, nullptr);
}

void PendingProfileCommitsOnStatus(HINSTANCE instance) {
    const HWND window = MakeHiddenParent(instance);
    Expect(window != nullptr, "combo fixture creates a hidden native parent");
    if (window == nullptr) {
        return;
    }
    {
        Application app(instance);
        ApplicationComboTestAccess::Prepare(app, instance, window);
        ResetComboOrdering();
        ResetDialog();
        dropped_state.clear();
        const int target = ProfileIndex(ProfileKind::Presentation);
        Expect(target >= 0, "presentation profile index resolves");
        SelectNative(ApplicationComboTestAccess::Profile(app), target);
        ApplicationComboTestAccess::SetQueued(app, kProfile);
        ApplicationComboTestAccess::SetDropped(ApplicationComboTestAccess::Profile(app), true);
        CommandLineOptions command;
        command.command = RequestedCommand::Status;
        app.HandleCommand(command);
        Expect(ApplicationComboTestAccess::Session(app).profile == ProfileKind::Presentation,
               "pending dropped profile commits through forwarded Status");
        Expect(ComboIndexOf(ApplicationComboTestAccess::Profile(app)) == target,
               "committed profile survives the command refresh");
        Expect(ApplicationComboTestAccess::Queued(app) == 0, "pending queue drains on Status");
        Expect(!close_calls.empty(), "forwarded Status closes the open list");
        Expect(::IsWindowVisible(window) == FALSE, "combo fixture never shows a desktop window");
        ApplicationComboTestAccess::Teardown(app);
        Expect(::IsWindow(window) == FALSE, "teardown frees the hidden fixture window");
    }
}

void PendingProfileThenExplicitOverride(HINSTANCE instance) {
    const HWND window = MakeHiddenParent(instance);
    Expect(window != nullptr, "override fixture creates a hidden native parent");
    if (window == nullptr) {
        return;
    }
    {
        Application app(instance);
        ApplicationComboTestAccess::Prepare(app, instance, window);
        ResetComboOrdering();
        ResetDialog();
        dropped_state.clear();
        const int target = ProfileIndex(ProfileKind::Presentation);
        SelectNative(ApplicationComboTestAccess::Profile(app), target);
        ApplicationComboTestAccess::SetQueued(app, kProfile);
        ApplicationComboTestAccess::SetDropped(ApplicationComboTestAccess::Profile(app), true);
        CommandLineOptions command;
        command.command = RequestedCommand::Show;
        command.motion_mode = L"circle";
        app.HandleCommand(command);
        Expect(ApplicationComboTestAccess::Session(app).profile == ProfileKind::Presentation,
               "pending profile defaults commit before explicit CLI overrides");
        Expect(ApplicationComboTestAccess::Session(app).motion == MotionMode::Circle,
               "explicit --motion wins over committed profile defaults");
        Expect(
            ComboIndexOf(ApplicationComboTestAccess::Motion(app)) == MotionIndex(MotionMode::Circle),
            "explicit motion survives the command refresh");
        ApplicationComboTestAccess::Teardown(app);
    }
}

void MotionAndPowerPendingSurvive(HINSTANCE instance) {
    const HWND window = MakeHiddenParent(instance);
    Expect(window != nullptr, "motion/power fixture creates a hidden native parent");
    if (window == nullptr) {
        return;
    }
    {
        Application app(instance);
        ApplicationComboTestAccess::Prepare(app, instance, window);
        ResetComboOrdering();
        ResetDialog();
        dropped_state.clear();
        const int circle = MotionIndex(MotionMode::Circle);
        SelectNative(ApplicationComboTestAccess::Motion(app), circle);
        ApplicationComboTestAccess::SetQueued(app, kMotion);
        ApplicationComboTestAccess::SetDropped(ApplicationComboTestAccess::Motion(app), true);
        CommandLineOptions command;
        command.command = RequestedCommand::Status;
        app.HandleCommand(command);
        Expect(ApplicationComboTestAccess::Session(app).motion == MotionMode::Circle,
               "pending dropped motion survives forwarded Status");
        Expect(ComboIndexOf(ApplicationComboTestAccess::Motion(app)) == circle,
               "committed motion survives the command refresh");
        ApplicationComboTestAccess::Teardown(app);
    }
    const HWND second = MakeHiddenParent(instance);
    Expect(second != nullptr, "second motion/power fixture creates a hidden native parent");
    if (second == nullptr) {
        return;
    }
    {
        Application app(instance);
        ApplicationComboTestAccess::Prepare(app, instance, second);
        ResetComboOrdering();
        ResetDialog();
        dropped_state.clear();
        const int display = PowerIndex(PowerMode::Display);
        SelectNative(ApplicationComboTestAccess::Power(app), display);
        ApplicationComboTestAccess::SetQueued(app, kPower);
        ApplicationComboTestAccess::SetDropped(ApplicationComboTestAccess::Power(app), true);
        CommandLineOptions command;
        command.command = RequestedCommand::Show;
        app.HandleCommand(command);
        Expect(ApplicationComboTestAccess::Session(app).power == PowerMode::Display,
               "pending dropped power survives forwarded Show");
        Expect(ComboIndexOf(ApplicationComboTestAccess::Power(app)) == display,
               "committed power survives the command refresh");
        ApplicationComboTestAccess::Teardown(app);
    }
}

void ClosedListQueueDrains(HINSTANCE instance) {
    const HWND window = MakeHiddenParent(instance);
    Expect(window != nullptr, "closed-queue fixture creates a hidden native parent");
    if (window == nullptr) {
        return;
    }
    {
        Application app(instance);
        ApplicationComboTestAccess::Prepare(app, instance, window);
        ResetComboOrdering();
        ResetDialog();
        dropped_state.clear();
        const int target = ProfileIndex(ProfileKind::LongTask);
        SelectNative(ApplicationComboTestAccess::Profile(app), target);
        ApplicationComboTestAccess::SetQueued(app, kProfile);
        ApplicationComboTestAccess::SetDropped(ApplicationComboTestAccess::Profile(app), false);
        CommandLineOptions command;
        command.command = RequestedCommand::Status;
        app.HandleCommand(command);
        Expect(ApplicationComboTestAccess::Session(app).profile == ProfileKind::LongTask,
               "pending closed-list profile drains through forwarded Status");
        Expect(ApplicationComboTestAccess::Queued(app) == 0, "closed-list queue clears");
        ApplicationComboTestAccess::Teardown(app);
    }
}

void NoPendingIsNoOp(HINSTANCE instance) {
    const HWND window = MakeHiddenParent(instance);
    Expect(window != nullptr, "no-op fixture creates a hidden native parent");
    if (window == nullptr) {
        return;
    }
    {
        Application app(instance);
        ApplicationComboTestAccess::Prepare(app, instance, window);
        ResetComboOrdering();
        ResetDialog();
        dropped_state.clear();
        const Settings before = ApplicationComboTestAccess::Session(app);
        CommandLineOptions command;
        command.command = RequestedCommand::Status;
        app.HandleCommand(command);
        const Settings after = ApplicationComboTestAccess::Session(app);
        Expect(after.profile == before.profile && after.motion == before.motion && after.power == before.power,
               "no pending selection leaves session settings alone");
        Expect(close_calls.empty(), "closed-list empty-queue path closes nothing");
        Expect(ApplicationComboTestAccess::Queued(app) == 0, "empty queue stays empty");
        ApplicationComboTestAccess::Teardown(app);
    }
}

void CancelledSameProfilePreservesEdits(HINSTANCE instance) {
    const HWND window = MakeHiddenParent(instance);
    Expect(window != nullptr, "cancel fixture creates a hidden native parent");
    if (window == nullptr) {
        return;
    }
    {
        Application app(instance);
        ApplicationComboTestAccess::Prepare(app, instance, window);
        ResetComboOrdering();
        ResetDialog();
        dropped_state.clear();
        // Escape reverts the combo to the profile already in effect; the
        // closeup must not reload defaults over the user's edits.
        const int balanced = ProfileIndex(ProfileKind::Balanced);
        SelectNative(ApplicationComboTestAccess::Profile(app), balanced);
        ApplicationComboTestAccess::SetQueued(app, kProfile);
        ApplicationComboTestAccess::SetDropped(ApplicationComboTestAccess::Profile(app), false);
        CommandLineOptions command;
        command.command = RequestedCommand::Status;
        app.HandleCommand(command);
        Expect(ApplicationComboTestAccess::Session(app).profile == ProfileKind::Balanced,
               "cancelled same-profile closeup keeps the current profile");
        Expect(ApplicationComboTestAccess::Session(app).interval == Seconds{86400},
               "cancelled same-profile closeup preserves edited settings");
        ApplicationComboTestAccess::Teardown(app);
    }
}

void ForwardedStartClosesBeforeDisabling(HINSTANCE instance) {
    const HWND window = MakeHiddenParent(instance);
    Expect(window != nullptr, "start fixture creates a hidden native parent");
    if (window == nullptr) {
        return;
    }
    {
        Application app(instance);
        ApplicationComboTestAccess::Prepare(app, instance, window);
        ResetComboOrdering();
        ResetDialog();
        dropped_state.clear();
        session_snapshot = {true, false, false};
        const int circle = MotionIndex(MotionMode::Circle);
        SelectNative(ApplicationComboTestAccess::Motion(app), circle);
        ApplicationComboTestAccess::SetQueued(app, kMotion);
        ApplicationComboTestAccess::SetDropped(ApplicationComboTestAccess::Motion(app), true);
        CommandLineOptions command;
        command.command = RequestedCommand::Start;
        command.minimized = false;
        app.HandleCommand(command);
        Expect(!close_calls.empty(), "forwarded Start closes the open list");
        Expect(ApplicationComboTestAccess::Running(app), "forwarded Start runs without real hooks");
        Expect(!disable_calls.empty(), "forwarded Start disables settings controls");
        Expect(close_seq >= 0 && disable_seq >= 0 && close_seq < disable_seq,
               "forwarded Start closes the list before disabling controls");
        Expect(ApplicationComboTestAccess::Session(app).motion == MotionMode::Circle,
               "forwarded Start keeps the pending motion selection");
        Expect(::IsWindowVisible(window) == FALSE, "start fixture never shows a desktop window");
        ApplicationComboTestAccess::Teardown(app);
    }
}

}  // namespace

int main() {
    const HINSTANCE instance = ::GetModuleHandleW(nullptr);
    PendingProfileCommitsOnStatus(instance);
    PendingProfileThenExplicitOverride(instance);
    MotionAndPowerPendingSurvive(instance);
    ClosedListQueueDrains(instance);
    NoPendingIsNoOp(instance);
    CancelledSameProfilePreservesEdits(instance);
    ForwardedStartClosesBeforeDisabling(instance);
    if (failures != 0) {
        std::cerr << failures << " of " << assertions << " combo assertions failed.\n";
        return 1;
    }
    std::cout << "Application combo contracts passed (" << assertions << " assertions).\n";
    return 0;
}
