#pragma once

namespace ReplayCompatibility {
    bool EnsureInstalled();
    bool IsInstalled();

    bool SetClientRecordingActive(bool active);

    bool SetDemoPlaybackActive(bool active);
    void PrepareForSeek();

    bool EnsureCombatPlayerId(void* playerController);

} // namespace ReplayCompatibility
