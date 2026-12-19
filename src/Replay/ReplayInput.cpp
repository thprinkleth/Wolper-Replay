#include "ReplayInput.h"

#include <array>
#include <atomic>

#include "src/Input/InputBinding.h"
#include "src/Replay/ReplayRuntime.h"
#include "src/Replay/ReplayState.h"

namespace {
    std::array<bool, InputBinding::CodeCount> g_wasDown{};

    bool IsBound(const int key) {
        return InputBinding::IsValidCode(key) && key != InputBinding::Unbound;
    }

    bool IsDown(const int key) {
        return IsBound(key) && InputBinding::IsDown(key);
    }

    bool IsJustPressed(const int key) {
        if (!IsBound(key)) return false;

        const bool down = IsDown(key);
        const bool pressed = down && !g_wasDown[key];
        g_wasDown[key] = down;
        return pressed;
    }

    void Observe(const int key) {
        if (IsBound(key)) g_wasDown[key] = IsDown(key);
    }

    void SetQuickControlsVisible(const bool visible) {
        ReplayProduct::state.quickControlsVisible.store(visible, std::memory_order_release);
    }

    void HandleRecordKey() {
        if (!IsJustPressed(ReplayProduct::state.recordKey)) return;

        const ReplayRuntime::Snapshot snapshot = ReplayRuntime::GetSnapshot();
        if (snapshot.mode == ReplayRuntime::Mode::Recording || snapshot.mode == ReplayRuntime::Mode::Playback) {
            ReplayRuntime::RequestStop();
        } else if (snapshot.canStartRecording) {
            ReplayRuntime::RequestStartRecording();
        }
    }

    void HandleClipKey() {
        if (!IsJustPressed(ReplayProduct::state.clipKey)) return;
        if (ReplayRuntime::GetSnapshot().canClip) ReplayRuntime::RequestClipMark();
    }

    void HandleRecentClipKey() {
        if (!IsJustPressed(ReplayProduct::state.recentClipKey)) return;
        if (ReplayRuntime::GetSnapshot().clipCanSaveRecent) ReplayRuntime::RequestClipRecent();
    }

    void HandleQuickControlsKey() {
        if (!ReplayRuntime::IsPlaying()) {
            SetQuickControlsVisible(false);
            return;
        }
        if (!IsJustPressed(ReplayProduct::state.quickControlsKey)) return;

        SetQuickControlsVisible(!ReplayProduct::state.quickControlsVisible.load(std::memory_order_acquire));
    }
} // namespace

namespace ReplayInput {
    namespace {
        bool g_hiddenByMenu = false;
    }

    void Update(const bool foreground, const bool menuOpen) {
        if (!foreground || menuOpen) {
            Observe(ReplayProduct::state.recordKey);
            Observe(ReplayProduct::state.quickControlsKey);
            Observe(ReplayProduct::state.clipKey);
            Observe(ReplayProduct::state.recentClipKey);
            if (ReplayProduct::state.quickControlsVisible.load(std::memory_order_acquire)) {
                g_hiddenByMenu = true;
                SetQuickControlsVisible(false);
            }
            return;
        }

        if (g_hiddenByMenu) {
            g_hiddenByMenu = false;
            if (ReplayRuntime::IsPlaying()) SetQuickControlsVisible(true);
        }

        HandleRecordKey();
        HandleClipKey();
        HandleRecentClipKey();
        HandleQuickControlsKey();
    }

    void Reset() {
        g_wasDown.fill(false);
        g_hiddenByMenu = false;
        SetQuickControlsVisible(false);
    }

    bool IsQuickControlsVisible() {
        return ReplayProduct::state.quickControlsVisible.load(std::memory_order_acquire);
    }
} // namespace ReplayInput
