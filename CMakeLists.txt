# No longer maintained, so it is built only when selected by name.
if(NOT WOLPER_PRODUCT STREQUAL "REPLAY")
    return()
endif()

set(WOLPER_REPLAY_SOURCES
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/ReplayProductExtension.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/ReplaySettings.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/ReplayInput.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Support/ReplayMemory.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Support/SoundOutputMeter.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/CompatState.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/HookGroup.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/HookInstall.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/SharedHooks.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/RecordingHooks.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Streaming/RecordingStream.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/RecordingChatAudio.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/RecordingCameraShake.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/RecordingAbilityTimers.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/SpectatorState.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/AudioModel.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/ControllerRpcs.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/ProjectileModel.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/SimulatedProjectiles.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/LiveCombatFeedback.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/PlaybackHooks.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Streaming/StreamPlayback.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/CameraOwnership.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/DecalPools.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/PawnMaterials.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/PawnBoneMaps.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/PawnPresentation.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/MountPresentation.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/SeekPresentation.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/AssetPrecache.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/AudioEmitters.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/WwiseStats.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/PackageStandIns.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/LanePusherSync.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/DeployableLinks.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/StrixStealthJuice.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/SpectatorKeybinds.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/ReceivedHealing.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/CaptureHud.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/AmmoHud.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/PlaybackAbilityTimers.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/PlaybackUltimateIcon.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/FreecamHealthBars.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/NativeScoreboard.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/FastForward.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Compat/VoiceLines.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/ReplayRuntime.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplayText.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplayEngineAccess.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplayFavorites.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplayLibrary.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplayClipFile.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplayClips.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Streaming/ReplayStreamCatalog.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Streaming/ReplayRelay.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Streaming/ReplayConnection.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Streaming/ReplayPublisher.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplayPlaybackSession.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplayObjectiveAlerts.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplayTransport.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplayCatalog.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplayRoster.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplayCooldowns.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplayDeviceSetup.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplayAmmo.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplaySpectatorHud.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Runtime/ReplaySoundCheck.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/ReplayUi.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Ui/ReplayUiTheme.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Ui/ReplayStatusPanel.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Ui/ReplayRecorderPanel.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Ui/ReplayPlaybackPanel.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Ui/ReplaySpectatorKeys.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Ui/ReplayLibraryPanel.cpp"
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/Ui/ReplaySpectatePanel.cpp")
set(WOLPER_REPLAY_COMPOSITION_SOURCE
    "${WOLPER_RUNTIME_ROOT}/products/replay/src/Replay/ReplayProductComposition.cpp")

wolper_add_product(
    TARGET WolperReplay OUTPUT WolperReplay
    SETTINGS_FILE "replay.json" MENU_ID "WolperReplayMenu"
    VERSION 5.1.0
    PRODUCT_BIT 10 TAB 11
    PACKAGE WOLPER-REPLAY.tempest ALL_IN_ONE PUBLIC
    COMPOSITION_SOURCE "${WOLPER_REPLAY_COMPOSITION_SOURCE}"
    EXTRA_SOURCES
        ${WOLPER_REPLAY_SOURCES}
    EXTRA_INCLUDE_DIRECTORIES
        "${WOLPER_RUNTIME_ROOT}/products/replay"
    EXTRA_LIBRARIES shell32 crypt32)
