#pragma once

namespace ReplayCompat::AssetPrecache {
    // The game loads the last live match's lineup again for every later match
    // or replay map, so a replay of another match would hold two lineups and
    // fill Wwise's memory. A game that has not played a match since it started has none,
    // and the next match brings its own.
    void ForgetLiveMatchLineup();

    bool LoadDeviceSkin(int deviceId, int skinId);

    // Loads resident auto-load banks Wwise does not have, while its default
    // pool keeps room for the emitters the game still has to register.
    void RefreshAudioBanks();

    // Periodic garbage collection purges cooked sound events that no referencer
    // holds, and seekfree playback cannot reload them. Keep every resident Wwise
    // event and bank rooted until ReleaseAudioObjects.
    void RetainAudioObjects();
    void ReleaseAudioObjects();
} // namespace ReplayCompat::AssetPrecache
