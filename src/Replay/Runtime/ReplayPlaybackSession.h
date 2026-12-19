#pragma once

#include <windows.h>

#include "SDK.hpp"
#include "src/Replay/ReplayRuntime.h"

namespace ReplayPlayback {
    bool IsActive();
    bool AreControlsReady();
    ReplayRuntime::LoadPhase Phase();

    void Begin(ULONGLONG timeoutMs = 30000);
    void Clear();
    void SuppressDetectionUntilExit();

    enum class Transition {
        None,
        StartupTimedOut,
        Ended,
    };

    Transition Update(APlayerController* controller, AWorldInfo* world, ATgDemoRecSpectator* demoController, ULONGLONG now);

    void BeginTravelQuietWindow();
    bool IsInTravelQuietWindow(ULONGLONG now);

    void RefreshPrecaches(AWorldInfo* world, ULONGLONG now);
    void PrecachePawn(ATgPawn* pawn);
    bool IsMountPrecached(int deviceId, int skinId);
} // namespace ReplayPlayback
