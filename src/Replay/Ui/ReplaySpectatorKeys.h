#pragma once

namespace ReplaySpectatorKeys {
    // Replay's own keys, as rings between BeginRings and EndRings.
    void RenderPlayerKeys();
    void RenderRecordKey();
    // The keys the game itself gives its spectator camera, as groups to stand
    // between BeginGroups and EndGroups.
    void RenderCameraKeys();
} // namespace ReplaySpectatorKeys
