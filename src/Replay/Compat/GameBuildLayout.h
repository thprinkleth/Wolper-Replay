#pragma once

#include <cstddef>
#include <cstdint>

#include "SDK.hpp"

// Every build-specific offset, flag mask and byte signature for Paladins
// 8.1 (engine 10897, changelist 1532151). Native addresses in comments are
// preferred virtual addresses for Ghidra cross-reference only; the hooks
// locate code by signature. Start here after a game update.
namespace ReplayCompat {
    // --- UnrealScript core -------------------------------------------------
    constexpr std::ptrdiff_t kUFunctionNativeThunkOffset = 0xf0;
    constexpr std::ptrdiff_t kFFrameNodeOffset = 0x14;
    constexpr std::ptrdiff_t kFFrameLocalsOffset = 0x2c;
    constexpr std::uint32_t kFunctionNet = 0x00000040;
    // UObject::ProcessEvent, resolved from one of its call sites.
    constexpr char kProcessEventCallPattern[] = "E8 ? ? ? ? 8D 4E ? 41 3B CD";

    // --- Actors ------------------------------------------------------------
    constexpr std::ptrdiff_t kActorRotationOffset = 0x8c;
    constexpr std::ptrdiff_t kActorYawOffset = kActorRotationOffset + sizeof(std::int32_t);
    constexpr std::ptrdiff_t kActorRemoteRoleOffset = 0xbd;
    constexpr std::ptrdiff_t kActorRoleOffset = 0xbe;
    constexpr std::ptrdiff_t kActorFlagsOffset = 0xe4;
    constexpr std::ptrdiff_t kActorReplicationFlagsOffset = 0xec;

    constexpr std::uint32_t kActorStaticMask = 1u << 0;
    constexpr std::uint32_t kActorNoDeleteMask = 1u << 2;
    constexpr std::uint32_t kActorDeleteMeMask = 1u << 3;
    constexpr std::uint32_t kActorNetTemporaryMask = 1u << 19;
    constexpr std::uint32_t kActorNetDirtyMask = 1u << 21;
    constexpr std::uint32_t kActorNetOwnerMask = 1u << 24;
    constexpr std::uint32_t kActorTearOffMask = 1u << 27;

    constexpr std::uint8_t kRoleNone = 0;
    constexpr std::uint8_t kRoleSimulatedProxy = 1;
    constexpr std::uint8_t kRoleAutonomousProxy = 2;
    constexpr std::uint8_t kRoleAuthority = 3;

    // --- Pawns -------------------------------------------------------------
    constexpr std::ptrdiff_t kPawnControllerOffset = 0x2a4;
    constexpr std::ptrdiff_t kPawnReplicationFlagsOffset = 0x2cc;
    constexpr std::ptrdiff_t kTgPawnFlagsOffset = 0x680;
    constexpr std::ptrdiff_t kTgPawnClientViewFlagsOffset = 0x68c;
    constexpr std::ptrdiff_t kTgPawnTargetNetRotationOffset = 0x2734;
    constexpr std::ptrdiff_t kTgPawnNetRotationCountOffset = 0x2744;
    constexpr std::ptrdiff_t kTgPawnViewYawWhenLockedOffset = 0x2760;
    constexpr std::ptrdiff_t kTgPawnUnpackedRemoteViewPitchOffset = 0x2764;
    constexpr std::ptrdiff_t kTgPawnPackedSpectateRotationOffset = 0x2768;

    constexpr std::uint32_t kReplicateHealthToAllMask = 1u << 20;
    constexpr std::uint32_t kPawnPlayedDeathMask = 1u << 23;
    constexpr std::uint32_t kUseSmoothNetReceiveRotationMask = 1u << 11;
    constexpr std::uint32_t kRotationLockedForSpectateMask = 1u << 13;
    constexpr std::uint32_t kHasAccurateRotationMask = 1u << 15;
    constexpr std::uint32_t kClientForcedThirdPersonMask = 1u << 21;

    // TgPawn::UpdateDevices, the native device setup after precaching.
    constexpr char kUpdatePawnDevicesPattern[] = "40 57 41 55 48 83 EC 48 48 83 B9 8C 04 00 00 00 44 8B EA 48 8B F9 0F 84 ? "
                                                 "? ? ? 48 89 5C 24 60 48 89 6C 24 68";

    // --- Projectiles -------------------------------------------------------
    constexpr std::ptrdiff_t kTgProjectileStateFlagsOffset = 0x338;
    constexpr std::uint32_t kTgProjectileHasExplodedMask = 1u << 10;
    constexpr std::uint32_t kTgProjectileIsShutDownMask = 1u << 14;

    constexpr std::ptrdiff_t kTgProjSimulatedFlagsOffset = 0x450;
    constexpr std::uint32_t kTgProjSimulatedIgnoreClientHitsMask = 1u << 2;
    constexpr std::uint32_t kTgProjSimulatedQueueServerHitsMask = 1u << 3;
    constexpr std::uint32_t kTgProjSimulatedImpactGateMasks = kTgProjSimulatedIgnoreClientHitsMask | kTgProjSimulatedQueueServerHitsMask;

    constexpr std::ptrdiff_t kTgProjFreeGrenadeFlagsOffset = 0x52c;
    constexpr std::uint32_t kTgProjFreeGrenadeExplodeOnTouchMask = 1u << 2;

    // --- Networking and demo driver ----------------------------------------
    constexpr std::ptrdiff_t kChannelConnectionOffset = 0x60;
    constexpr std::ptrdiff_t kChannelFlagsOffset = 0xd0;
    constexpr std::ptrdiff_t kActorChannelActorOffset = 0xa8;
    constexpr std::uint32_t kChannelActorStillDirtyMask = 1u << 1;
    constexpr std::ptrdiff_t kConnectionDriverOffset = 0x8c;
    // UNetConnection::State; USOCK_Open once demo playback left its handshake.
    constexpr std::ptrdiff_t kConnectionStateOffset = 0x94;
    constexpr std::int32_t kConnectionStateOpen = 3;
    // UNetConnection::AllowMerge: every raw send sets it, only FlushNet
    // (0x140b3b745) clears it. While set, UChannel::SendBunch (0x140b3b780)
    // appends a bunch to the connection's last one and copies into that
    // bunch's record, which may already be freed.
    constexpr std::ptrdiff_t kConnectionAllowMergeOffset = 0x1d8;
    constexpr std::ptrdiff_t kNetDriverServerConnectionOffset = 0x80;
    // UNetDriver::NetServerMaxTickRate and LanServerMaxTickRate. A recording
    // demo driver's UpdateDemoTime (0x140289d20) records a frame once
    // 1 / GetNetServerMaxTickRate (0x140b4b4b0, the LAN rate in LAN games)
    // has passed, reading the field on every tick.
    constexpr std::ptrdiff_t kNetDriverMaxTickRateOffset = 0xc8;
    constexpr std::ptrdiff_t kNetDriverLanMaxTickRateOffset = 0xcc;
    // The playback frame the demo driver reads up to (TickDispatch 0x1402889f0).
    constexpr std::ptrdiff_t kDemoDriverFrameOffset = 0x25c;
    // The marshal context's live channel connection.
    constexpr std::ptrdiff_t kLiveConnectionOffset = 0x60;
    // The marshal owner (the world): its net driver, demo driver and the
    // pending stream driver a DEMOPLAY stream<ID> creates.
    constexpr std::ptrdiff_t kMarshalOwnerNetDriverOffset = 0x120;
    constexpr std::ptrdiff_t kDemoDriverOffset = 0x198;
    constexpr std::ptrdiff_t kPendingStreamDriverOffset = 0x1a0;
    // The RIP-relative load of the marshal owner inside ResolveMarshalConnection.
    constexpr std::ptrdiff_t kMarshalOwnerInstructionOffset = 9;
    constexpr std::ptrdiff_t kEnginePendingLevelOffset = 0x8a4;
    constexpr std::ptrdiff_t kPendingLevelDemoDriverOffset = 0x100;

    constexpr char kResolveMarshalConnectionPattern[] = "40 57 48 83 EC 20 48 8B F9 48 8B 0D ? ? ? ? 48 85 C9 75 08 "
                                                        "33 C0 48 83 C4 20 5F C3 48 83 B9 98 01 00 00 00 75 0A 48 8B 47 60";
    constexpr char kReceiveControlBunchPattern[] = "48 8B C4 55 56 57 41 54 41 55 41 56 41 57 48 8D 68 A1 "
                                                   "48 81 EC D0 00 00 00 48 C7 45 8F FE FF FF FF 48 89 58 10";
    // Matches UFileChannel::ReceivedBunch (0x140b35630), not the actor
    // channel's; file channels carry nothing in demos or matches.
    constexpr char kReceiveActorBunchPattern[] = "48 8B C4 55 41 54 41 55 41 56 41 57 48 8D A8 A8 FE FF FF "
                                                 "48 81 EC 30 02 00 00 48 C7 45 80 FE FF FF FF 48 89 58 10 "
                                                 "48 89 70 18 48 89 78 20 4C 8B F2 48 8B F1";
    // UActorChannel::ReceivedBunch (0x140b33b30): spawn, property loop, RPCs.
    constexpr char kReceiveActorChannelBunchPattern[] = "40 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 70 FE FF FF "
                                                        "48 81 EC 90 02 00 00 48 C7 45 68 FE FF FF FF 48 89 9C 24 E0 02 00 00 "
                                                        "48 8B 05 ? ? ? ? 48 33 C4 48 89 85 80 01 00 00 4C 8B E2";
    // UActorChannel::ReplicateActor; the demo serializer (0x140600600) calls it per channel.
    constexpr char kReplicateActorPattern[] = "40 55 53 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 78 FE FF FF "
                                              "48 81 EC 88 02 00 00 48 C7 85 F0 00 00 00 FE FF FF FF 4C 8B F1 "
                                              "48 8B 41 60 83 B8 BC 01 00 00 00";
    constexpr char kReplicateActorForConnectionPattern[] = "48 85 C9 0F 84 ? ? ? ? 53 55 57 48 83 EC 20 41 8B E8 48 8B FA "
                                                           "48 8B D9 45 85 C0 74 0C F7 81 E4 00 00 00 00 00 00 08";
    // UActorChannel cleanup (0x140b24330); on a client it destroys the channel's actor after a closing bunch.
    constexpr char kActorChannelCleanUpPattern[] = "40 53 48 83 EC 20 48 8B 01 48 8B D9 FF 90 88 02 00 00 83 BB DC 00 00 00 00 7E ? 83 BB DC 00 00 00 FF 7F ? 4C 8D 0D ? ? ? ? 48 8D 15 ? ? ? ? "
                                                   "48 8D 0D ? ? ? ? 41 B8 3F 02 00 00 E8 ? ? ? ? 48 8B 93 B0 00 00 00 48 8B 8B D4 00 00 00 E8 ? ? ? ? 48 8B 4B 60 48 8B 81 8C 00 00 00";
    constexpr char kFindFxPlayerControllerPattern[] = "40 53 48 83 EC 20 48 8B 0D ? ? ? ? E8 ? ? ? ? 48 8B D8 48 85 C0 74 ? "
                                                      "48 8B 0D ? ? ? ? 48 85 C9 75 ? 48 8D 0D ? ? ? ? E8 ? ? ? ? "
                                                      "48 89 05 ? ? ? ? E8 ? ? ? ?";
    constexpr char kValidateInboundRemoteFunctionPattern[] = "40 55 56 57 41 56 41 57 48 8B EC 48 83 EC 60 48 C7 45 D0 FE FF FF FF "
                                                             "48 89 9C 24 90 00 00 00 48 8B FA 48 8B D9";
    constexpr char kProcessRemoteFunctionPattern[] = "4C 89 4C 24 20 4C 89 44 24 18 48 89 54 24 10 48 89 4C 24 08 "
                                                     "55 53 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 B8 48 81 EC 48 01 00 00 "
                                                     "48 C7 44 24 60 FE FF FF FF 4D 8B F8 4C 8B E2 4C 8B E9 48 8B 02 48 8B CA "
                                                     "FF 90 88 02 00 00 48 85 C0 74 0F 4D 8B A4 24 04 B1 00 00";
    constexpr char kSwitchLocalPlayerControllerPattern[] = "48 89 54 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8B EC 48 83 EC 60 "
                                                           "48 C7 45 D0 FE FF FF FF 48 89 9C 24 B0 00 00 00 4C 8B E9 33 F6 44 8B E6 "
                                                           "48 8B 0D ? ? ? ? E8 ? ? ? ? 4C 8B F0";

    // --- Controllers, replication info and combat HUD ----------------------
    constexpr std::ptrdiff_t kControllerPlayerReplicationInfoOffset = 0x290;
    constexpr std::ptrdiff_t kControllerPlayerIdOffset = 0x87c;
    constexpr std::ptrdiff_t kTgPlayerReplicationInfoPlayerIdOffset = 0x480;
    constexpr std::ptrdiff_t kCombatHudSettingsOffset = 0xb14;
    constexpr std::ptrdiff_t kClientSettingsSpectatorFlagsOffset = 0x88;
    // The combat HUD receiver's (0x141576bf0) demo-client filters.
    constexpr std::uint32_t kSpectateDamageMask = 1u << 7;
    constexpr std::uint32_t kSpectateHealsMask = 1u << 8;
    constexpr std::uint32_t kSpectateCritsMask = 1u << 9;

    constexpr char kSendCombatMessagePattern[] = "40 57 48 83 EC 60 48 C7 44 24 20 FE FF FF FF 48 89 5C 24 78 "
                                                 "48 8B FA 48 8B D9 83 B9 7C 08 00 00 00";
    constexpr char kReceiveCombatHudMessagePattern[] = "48 8B C4 48 89 48 08 55 56 57 41 54 41 55 41 56 41 57 "
                                                       "48 8D A8 A8 FD FF FF 48 81 EC 20 03 00 00 48 C7 85 78 01 00 00 FE FF FF "
                                                       "FF";
    // UIWorldOverlay healing-number writer.
    constexpr char kCreateHealingNumberPattern[] = "48 8B C4 55 57 41 57 48 8D 68 A1 48 81 EC 00 01 00 00 48 C7 45 27 FE FF FF FF 48 89 58 10 48 89";
    // Incoming chat dispatch, which rejects clients that hold a demo driver.
    constexpr char kReceiveChatMessagePattern[] = "40 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 50 FD FF FF 48 81 EC B0 03 00 00 48 C7 45 E0 FE FF FF FF 48 89 9C 24 00 04 00 00";

    // --- Spectator HUD -----------------------------------------------------
    constexpr char kUpdateHudCenterAmmoPattern[] = "48 8B C4 55 41 56 41 57 48 8D 68 A1 48 81 EC C0 00 00 00 48 C7 45 A7 FE FF FF FF 48 89 58 10 48 89 70 18 48 89 78 20 0F 29 70 D8 0F 29 78 C8 48 8B DA 48 8B F9";
    // UIHudCenter reticle update (0x141522900); its reload branches queue ammo-root fades.
    constexpr char kUpdateHudCenterReticlePattern[] = "48 8B C4 55 41 54 41 55 41 56 41 57 48 8D A8 48 FF FF FF 48 81 EC 90 01 00 00 48 C7 45 F0 FE FF FF FF 48 89 58 10 48 89 70 18 48 89 78 20 0F 29 70 C8 0F 29 78 B8";
    // UIHudScore::UpdateSiege.
    constexpr char kUpdateSiegeHudPattern[] = "48 8B C4 55 56 57 41 54 41 55 41 56 41 57 48 8D 68 A1 48 81 EC F0 00 00 00 48 C7 45 CF FE FF FF FF 48 89 58 08 0F 29 70 B8 0F 29 78 A8 44 0F 29 40 98 44 0F 29 48 88 44 0F 29 90 78 FF FF FF 48 8B F9 33 DB";
    constexpr char kUpdateNativeScoreboardPattern[] = "89 54 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 D9 48 81 EC D0 00 00 00 48 C7 45 1F FE FF FF FF 48 89 9C 24 10 01 00 00 44 8B E2 48 8B D9";
    constexpr char kPopulateNativeScoreboardRowPattern[] = "48 85 D2 0F 84 ? ? ? ? 48 8B C4 4C 89 40 18 48 89 48 08 55 56 57 41 54 41 55 41 56 41 57 48 8D 68 A1 48 81 EC E0 00 00 00 48 C7 45 0F FE FF FF FF";
    constexpr char kFindNativeScoreboardCardPattern[] = "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20 33 DB 8B EA 48 8B F1 8B FB 39 99 18 01 00 00 7E ? 48 85 FF";
    constexpr char kPlayerHealthBarColorPattern[] = "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 48 8B F1 48 8D 0D ? ? ? ? 8B DA BF 01 00 00 00 E8 ? ? ? ? 48 85 C0 74 0C 8B";
    // The overlay's call to the team-colour resolver for player names.
    constexpr char kWorldOverlayNameColorCallPattern[] = "8B CB 80 7F 7D 02 0F 95 C1 45 8B C6 8B 54 24 58 E8 ? ? ? ? 8B D8 83 7C 24 58 00 0F 85 ? ? ? ?";
    constexpr std::ptrdiff_t kWorldOverlayNameColorCallOffset = 16;
    // UIHudSkills casting-bar writer (0x14153f990) and one row (0x141529770);
    // the row labels itself through the GFx text setter called at +0xe0.
    constexpr char kUpdateCastingBarsPattern[] = "4C 8B DC 53 57 41 57 48 81 EC 80 00 00 00 0F 29 7C 24 50 48 8B 05 ? ? ? ? 48 33 C4 48 89 44 24 48 49 89 6B 10 48 8B F9 48 8B 89 B4 01 00 00";
    constexpr char kUpdateCastingBarPattern[] = "40 57 48 83 EC 50 48 C7 44 24 20 FE FF FF FF 48 89 5C 24 60 48 89 6C 24 70 48 89 74 24 78 0F 29 74 24 40 49 8B D9 41 8B E8 48 8B FA 48 8B F1 0F 57 F6 C7 44 24 68 00 00 00 00 48 85 D2 0F 84 ? ? ? ? 48 8B 02 4C 8D 44 24 68 8B D5 48 8B CF FF 90 A0 1E 00 00";
    constexpr std::ptrdiff_t kCastingBarLabelCallOffset = 0xe0;
    // TgPawn_Character timer query (0x14125f650): asks the slot device for its timer bar.
    constexpr char kPawnDeviceTimerBarPattern[] = "40 53 48 83 EC 20 48 8B 01 49 8B D8 FF 90 98 0C 00 00 48 85 C0 74 1B 4C 8B 08 48 8B D3 48 8B C8 41 FF 91 68 0D 00 00 85 C0 0F 95 C0";
    // UIComponent_HudSkillIcon_Ult update (0x141434de0); the shadow alpha setter is called at +0x1e1.
    constexpr char kUpdateUltimateIconPattern[] = "48 8B C4 57 41 54 41 55 41 56 41 57 48 81 EC 90 00 00 00 48 C7 40 88 FE FF FF FF 48 89 58 10 48 89 68 18 48 89 70 20 0F 29 70 C8 0F 29 78 B8 44 0F 29 40 A8 0F 28 F9 48 8B D9 44 8B A1 B0 01 00 00 E8 ? ? ? ? 45 33 ED 41 8B ED 45 8D 7D 64";
    constexpr std::ptrdiff_t kUltimateIconShadowAlphaCallOffset = 0x1e1;

    // --- Asset-manager device setup (UTgDeviceForm::m_pAmSetup) -------------
    // MSVC red-black tree of fire-mode properties, not an engine TMap.
    constexpr std::ptrdiff_t kDeviceSetupNameOffset = 0xc8;
    constexpr std::ptrdiff_t kDeviceSetupClassNameOffset = 0x1e0;
    constexpr std::ptrdiff_t kDeviceSetupModesBeginOffset = 0x23c;
    constexpr std::ptrdiff_t kDeviceSetupModesEndOffset = 0x244;
    constexpr std::ptrdiff_t kFireModePropertiesOffset = 0x140;
    constexpr std::ptrdiff_t kSetupPropertyLeftOffset = 0x0;
    constexpr std::ptrdiff_t kSetupPropertyParentOffset = 0x8;
    constexpr std::ptrdiff_t kSetupPropertyRightOffset = 0x10;
    constexpr std::ptrdiff_t kSetupPropertyIdOffset = 0x1c;
    constexpr std::ptrdiff_t kSetupPropertyValueOffset = 0x20;
    constexpr std::size_t kSetupMaximumFireModes = 32;
    constexpr int kSetupMaximumPropertyDepth = 64;

    // The asset manager's precache group and the device precache call site.
    constexpr std::ptrdiff_t kAssetManagerPrecacheGroupOffset = 0x8a0;
    constexpr char kDevicePrecacheCallSitePattern[] = "48 8D 0D ? ? ? ? 44 8B C3 85 C0 8B D7 0F 95 C0 45 33 C9 88 44 24 20 "
                                                      "E8 ? ? ? ? 84 C0 74 27 48 8B 0D ? ? ? ? 48 8D 15 ? ? ? ? 44 8B CB 44 8B "
                                                      "C7 "
                                                      "E8 ? ? ? ? 48 8D 0D ? ? ? ? B2 01 E8 ? ? ? ?";
    constexpr std::ptrdiff_t kPrecacheDeviceCallOffset = 0x18;
    constexpr std::ptrdiff_t kFlushPrecacheCallOffset = 0x43;
    // CTgBattleClient (static at 0x143d5aa00) caches the live match's lineup
    // in a list at +0x90 that only the next live match replaces. Each non-lobby
    // map load precaches it into the precache group, and demo travel copies it
    // into the demo's map change. The site passes the list at 0x1410b0e56; the clear is
    // virtual 0x100 (0x140d35230: add rcx, 0x90; jmp to the list clear).
    constexpr char kMatchCompositionSitePattern[] = "48 8D 15 ? ? ? ? 48 8B CF FF 90 A8 0B 00 00";
    constexpr std::ptrdiff_t kBattleClientCompositionOffset = 0x90;
    constexpr std::ptrdiff_t kBattleClientClearCompositionVirtualOffset = 0x100;
    constexpr std::uint8_t kClearCompositionPrologue[] = {0x48, 0x81, 0xC1, 0x90, 0x00, 0x00, 0x00};

    // --- Presentation safety -----------------------------------------------
    // ADecalManager::GetPooledDecalComponent (0x140274ad0) resets the oldest pool entry unchecked.
    constexpr char kGetPooledDecalPattern[] = "48 89 5C 24 18 48 89 74 24 20 57 48 83 EC 40 8B 81 90 02 00 00 48 8B D9 85 C0 0F 8E";
    // ATgPawn_LanePusherBase spline physics (0x1411a9800) moves along
    // m_Spline->Connections(0).SplineComponent and dereferences it after
    // logging that it is missing.
    constexpr char kLanePusherSplineMovePattern[] = "48 8B C4 F3 0F 11 48 10 55 53 56 57 41 54 41 55 41 56 41 57 48 8D A8 F8 FD FF FF 48 81 EC C8 02 00 00";
    // ACamera::CheckViewTarget (0x1404c0b10) dereferences PCOwner unchecked.
    constexpr char kCheckCameraViewTargetPattern[] = "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 55 48 8B EC 48 83 EC 30 48 83 3A 00 48 8B DA 48 8B F9 75 0A 48 8B 81 80 02 00 00 48 89 02 48 8B 0A 33 F6 48 3B 8F 80 02 00 00";
    // Required-bone collector (0x1407ba420) and USkeletalMeshComponent::UpdateParentBoneMap (0x1407c8790).
    constexpr char kGatherRequiredBonesPattern[] = "44 89 4C 24 20 48 89 4C 24 08 53 55 56 57 41 54 41 55 41 56 41 57 48 83 EC 68 48 C7 44 24 40 FE FF FF FF 49 63 D9 4C 8B EA 48 8B E9";
    constexpr char kUpdateParentBoneMapPattern[] = "40 55 57 41 56 48 83 EC 20 4C 8D B1 B0 03 00 00 33 FF 48 8B E9 41 89 7E 08 41 39 7E 0C";
    // TgPawn::SetParamOnReplacementMats (0x1412459c0) and the UMaterialInstance scalar setter it calls.
    constexpr char kSetReplacementMaterialParamPattern[] = "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 30 33 ED 0F 29 74 24 20 4C 8B F2 0F 28 F2 48 8B D9 8B F5 8B FD 39 A9 94 2D 00 00";
    constexpr std::ptrdiff_t kMaterialSetScalarVirtualOffset = 0x428;
    // TgAnimNodePlayTgCameraAnim::OnCeaseRelevant (0x140e12250) and TickAnim
    // (0x140e28a80) both call UWorld::GetFirstController at +0x31.
    constexpr std::ptrdiff_t kCameraShakeFirstControllerCallOffset = 0x31;
    constexpr char kCameraShakeCeaseRelevantPattern[] = "40 56 48 83 EC 20 48 8B F1 E8 ? ? ? ? 48 83 BE 1C 01 00 00 00 0F 84 F7 00 00 00 48 8B 0D ? ? ? ? 48 85 C9 0F 84 E7 00 00 00 48 89 5C 24 38 E8 ? ? ? ?";
    constexpr char kCameraShakeTickAnimPattern[] = "40 56 48 83 EC 20 48 8B F1 E8 ? ? ? ? 48 83 BE 1C 01 00 00 00 0F 84 19 01 00 00 48 8B 0D ? ? ? ? 48 85 C9 0F 84 09 01 00 00 48 89 5C 24 38 E8 ? ? ? ?";

    // --- Packages ----------------------------------------------------------
    constexpr std::ptrdiff_t kPackageGuidOffset = 0x80;
    constexpr std::ptrdiff_t kPackageGenerationCountOffset = 0xb0;
    // FPackageInfo, filled by the control-message package parser (0x140b31b70).
    // UGameEngine::LoadMap (0x140583560) and UWorld::VerifyPackageInfo
    // (0x140860aa0) compare its Guid with the local package's, and
    // UPackageMap::Compute (0x140174d90) numbers static objects from its
    // generations, indexing the package's generation table with them.
    constexpr std::ptrdiff_t kPackageInfoParentOffset = 0x8;
    constexpr std::ptrdiff_t kPackageInfoGuidOffset = 0x10;
    constexpr std::ptrdiff_t kPackageInfoLocalGenerationOffset = 0x28;
    // The parser sets 1 for the demo's message types.
    constexpr std::ptrdiff_t kPackageInfoRemoteGenerationOffset = 0x2c;
    constexpr std::ptrdiff_t kPackageInfoForcedExportOffset = 0x34;
    // ULinkerLoad export table, as UPackage net info (0x14017c660) reads it.
    constexpr std::ptrdiff_t kLinkerExportsOffset = 0x140;
    constexpr std::size_t kLinkerExportStride = 0x64;
    constexpr std::ptrdiff_t kExportOuterOffset = 0x8;
    constexpr std::ptrdiff_t kExportNameOffset = 0xc;
    constexpr std::ptrdiff_t kExportGenerationCountsOffset = 0x40;
    constexpr std::ptrdiff_t kExportPackageGuidOffset = 0x50;
    constexpr unsigned int kReplayPackageLinkerLoadFlags = 0x2082;
    // GetPackageLinker (0x1401c9720), FindPackage (0x1401c78c0),
    // BeginLoad (0x1401c50f0), EndLoad (0x1401c6940) and FlushAsyncLoading
    // (0x1401486e0).
    constexpr char kGetPackageLinkerPattern[] = "40 53 56 57 41 54 41 55 41 56 41 57 48 81 EC A0 03 00 00 48 C7 84 24 80 01 00 00 FE FF FF FF 48 8B 05 ? ? ? ?";
    constexpr char kFindPackagePattern[] = "48 89 4C 24 08 55 53 56 57 41 56 48 8B EC 48 83 EC 60 48 C7 45 D8 FE FF FF FF 48 8B FA 48 8B F1 45 33 F6 44 89 75 D0";
    constexpr char kBeginPackageLoadPattern[] = "40 53 48 83 EC 40 48 C7 44 24 20 FE FF FF FF E8 ? ? ? ? 8B D8 48 8D 05 ? ? ? ? 48 89 44 24 28 89 5C 24 30";
    constexpr char kEndPackageLoadPattern[] = "48 8B C4 41 54 41 56 41 57 48 81 EC 70 01 00 00 48 C7 80 28 FF FF FF FE FF FF FF 48 89 58 08 48 89 70 10 48 89 78 18";
    constexpr char kFlushAsyncLoadingPattern[] = "40 55 56 57 48 83 EC 40 48 C7 44 24 20 FE FF FF FF 48 89 5C 24 60 8B F1 83 3D ? ? ? ? 00 0F 84 ? ? ? ? 48 8B 0D ? ? ? ? 48 8B 01 33 D2 FF 50 08";
    constexpr char kParsePackageInfoPattern[] = "48 8B C4 55 41 54 41 55 41 56 41 57 48 8B EC 48 83 EC 60 48 C7 45 C0 FE FF FF FF 48 89 58 08 48 89 70 18 48 89 78 20 4D 8B E1 49 8B F8 4C 8B E9";
    // UObject::CreatePackage (0x1401c6170) and appFree (0x140154640).
    constexpr char kCreatePackagePattern[] = "48 89 4C 24 08 55 53 56 57 41 56 48 8B EC 48 83 EC 60 48 C7 45 D8 FE FF FF FF 41 8B F0 48 8B DA 45 33 F6 44 89 75 D0 4C 89 75 E0 4C 89 75 E8";
    constexpr char kFreeMemoryPattern[] = "40 53 48 83 EC 20 48 8B D9 48 8B 0D ? ? ? ? 48 85 C9 75 0C E8 ? ? ? ? 48 8B 0D ? ? ? ? 48 8B 01 48 8B D3 48 83 C4 20 5B 48 FF 60 20";
    // GPackageFileCache load in UWorld::VerifyPackageInfo; FindPackageFile is vtable slot 3.
    constexpr char kPackageFileCacheSitePattern[] = "48 8B 0D ? ? ? ? 48 8B 01 48 89 5C 24 20 4C 8D 4D CF 4D 8B C6 FF 50 18";
    constexpr std::ptrdiff_t kPackageFileCacheFindFileVirtualOffset = 0x18;

    // --- Audio (Wwise) -----------------------------------------------------
    constexpr std::ptrdiff_t kAudioBankMapOffset = 0x90;
    constexpr char kLoadAudioBankPattern[] = "40 57 48 83 EC 40 48 C7 44 24 20 FE FF FF FF 48 89 5C 24 50 48 8B F9 48 8B 05 ? ? ? ? 48 85 C0 0F 84 ? ? ? ? F6 80 F8 03 00 00 20 0F 84 ? ? ? ? 83 3D ? ? ? ? 00 0F 85";
    constexpr char kFindAudioBankPattern[] = "48 89 5C 24 08 57 48 83 EC 30 48 8B D9 48 8D 0D ? ? ? ? 48 8B FA FF 15 ? ? ? ? 44 8B 43 08 45 85 C0 74 ? 0F 10 17 48 8B 1B";
    constexpr char kAudioBankManagerSitePattern[] = "48 8B 0D ? ? ? ? 48 8B 01 FF 50 20 83 F8 01 0F 85 ? ? ? ? 8B 03 48 8B 0D ? ? ? ? 89 75 97 89 45 9B";
    // Wwise exports of Paladins.exe: AK::MemoryMgr::GetPoolStats and the id of
    // the default pool, which holds every loaded bank's structures and every
    // registered emitter.
    constexpr char kAudioPoolStatsExport[] = "?GetPoolStats@MemoryMgr@AK@@YA?AW4AKRESULT@@JAEAUPoolStats@12@@Z";
    constexpr char kAudioDefaultPoolIdExport[] = "?g_DefaultPoolId@@3JA";
    // AK::SoundEngine::RegisterGameObj(id, listener mask) only queues the
    // registration; the audio thread drops it when the default pool is full.
    constexpr char kRegisterAudioObjectExport[] = "?RegisterGameObj@SoundEngine@AK@@YA?AW4AKRESULT@@_KK@Z";
    // AK::SoundEngine::Query::GetActiveGameObjects (0x1419fda90) enters
    // g_csMain (lea rcx) and loads g_pRegistryMgr (mov rcx) before its walk.
    constexpr char kActiveAudioObjectsExport[] = "?GetActiveGameObjects@Query@SoundEngine@AK@@YA?AW4AKRESULT@@AEAV?$AkArray@_K_KU?$AkArrayAllocatorNoAlign@U_ArrayPoolDefault@@@@$0CA@U?$AkAssignmentMovePolicy@_K@@@@@Z";
    constexpr char kActiveAudioObjectsPrologue[] = "40 53 48 83 EC 20 48 8B D9 48 8D 0D ? ? ? ? FF 15 ? ? ? ? 48 8B 0D ? ? ? ? 48 8B D3 E8";
    constexpr std::ptrdiff_t kActiveAudioObjectsLockOffset = 0x09;
    constexpr std::ptrdiff_t kActiveAudioObjectsRegistryOffset = 0x16;
    // CAkRegistryMgr's emitter map (CAkRegistryMgr::GetActiveGameObjects,
    // 0x141a08a80): bucket array and count; an id's bucket is its low 32 bits
    // modulo the count, and each node is {next, game object id,
    // CAkRegisteredObj*}. An emitter is active, playing something, while
    // its reference count, under the mask, is above the map's own reference.
    constexpr std::ptrdiff_t kAudioRegistryBucketsOffset = 0x30;
    constexpr std::ptrdiff_t kAudioRegistryBucketCountOffset = 0x38;
    constexpr std::ptrdiff_t kAudioRegistryNodeIdOffset = 0x08;
    constexpr std::ptrdiff_t kAudioRegistryNodeObjectOffset = 0x10;
    constexpr std::ptrdiff_t kAudioRegisteredObjectReferencesOffset = 0xa0;
    constexpr std::uint32_t kAudioRegisteredObjectReferenceMask = 0x3fffffff;
    // UAkAudioDevice's TArray of every AkComponent the engine created.
    constexpr std::ptrdiff_t kAkAudioDeviceComponentsOffset = 0x68;

    // The sound position index left over from server-side replay code.
    constexpr std::size_t kAudioPositionIndexHeaderSize = 0x13;
    constexpr std::size_t kAudioPositionMemberEnd = 0x25c;
    constexpr std::size_t kSearchAudioPositionIndexSize = 0x12b;
    constexpr std::uint32_t kMaximumAudioPositionCount = 65536;
    constexpr char kInsertAudioPositionPattern[] = "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 48 83 EC 30 "
                                                   "8B 82 50 02 00 00 8B 79 08 48 8B F2";
    constexpr char kRebuildAudioPositionIndexPattern[] = "4C 8B DC 53 48 83 EC 50 8B 41 08 48 8B D9 85 C0 0F 84 42 01 00 00 "
                                                         "49 89 73 18 4D 89 63 F0 33 F6 4D 89 6B E8";
    constexpr char kRemoveAudioPositionPattern[] = "40 53 48 83 EC 30 8B 82 50 02 00 00 4C 8D 44 24 40 48 8B D9 "
                                                   "89 44 24 20 8B 82 54 02 00 00 89 44 24 24";
    constexpr char kUpdateAudioPositionPattern[] = "40 53 41 56 41 57 48 83 EC 30 8B 02 49 8B D8 4C 8D 44 24 58 "
                                                   "89 44 24 20 8B 42 04 4D 8B F9 89 44 24 24";
    constexpr char kSearchAudioPositionIndexPattern[] = "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 4C 89 74 24 20 "
                                                        "8B 59 08 33 FF 49 8B F0 FF CB";

    // --- Voice lines -------------------------------------------------------
    // TgPawn emote AkEvent builder (0x14121c5e0, behind GetEmoteAkEvent): it
    // names WW_VOX_<voice>.<voice>_<line>_Play, where the voice name builder
    // (0x14121aa60) falls back to "Announcer" when it cannot resolve one.
    constexpr char kBuildEmoteEventPattern[] = "48 8B C4 55 41 56 41 57 48 8D 68 A1 48 81 EC A0 00 00 00 48 C7 45 F7 FE FF FF FF 48 89 58 08 48 89 70 10 48 89 78 18 4C 89 60 20 "
                                               "41 8B D9 45 8B F0 44 0F B6 FA 8B F1 45 33 E4 4C 89 65 FF 4C 89 65 07 41 8B FC B8 3D 2A 00 00 41 81 F9 3E 2A 00 00 0F 44 D8 "
                                               "8B D1 48 8D 0D ? ? ? ? E8 ? ? ? ? 48 85 C0 74 06 8B B8 28 01 00 00 44 8B CE 44 8B C7 8B D3 48 8D 4D 0F E8 ? ? ? ?";
    constexpr std::ptrdiff_t kBuildEmoteStaticDataOffset = 0x56;
    constexpr std::ptrdiff_t kBuildEmoteVoiceNameCallOffset = 0x79;
    // TgPawn::r_eVoicePref values the builder accepts. Apart from a voiced
    // skin, it looks the champion up among the signed-in account's voice packs
    // (client data table 0x1fc), which a viewer that never signed in lacks.
    constexpr int kVoicePreferenceLoadout = 0x2a3d;
    constexpr int kVoicePreferenceSkin = 0x2a3f;
    constexpr wchar_t kFallbackVoiceName[] = L"Announcer";
    // The builder strips "WW_VGS_" from an item's voice set name.
    constexpr std::size_t kVoiceSetPrefixLength = 7;
    // Static data (the asset manager): MSVC map of item records by id.
    constexpr std::ptrdiff_t kStaticItemMapOffset = 0x138;
    constexpr std::ptrdiff_t kItemNodeLeftOffset = 0x0;
    constexpr std::ptrdiff_t kItemNodeParentOffset = 0x8;
    constexpr std::ptrdiff_t kItemNodeRightOffset = 0x10;
    constexpr std::ptrdiff_t kItemNodeIsNilOffset = 0x19;
    constexpr std::ptrdiff_t kItemNodeRecordOffset = 0x28;
    constexpr std::ptrdiff_t kItemBotIdOffset = 0x128;
    constexpr std::ptrdiff_t kItemVoiceSetOffset = 0x13c;
    constexpr std::size_t kMaximumStaticItems = 200000;

    // --- Streaming: shared recordings and the native stream consumer -------
    // The demo archive factory and the DEMOREC call site that creates one;
    // native stream recording passes FILEWRITE_AllowRead, ordinary demos do not.
    constexpr char kDemoArchiveCreatePattern[] = "41 56 48 83 EC 50 48 C7 44 24 20 FE FF FF FF 48 89 5C 24 60 48 89 6C 24 68 48 89 74 24 70 48 89 7C 24 78 49 8B E9 45 8B F0 48 8B DA 48 8B F9";
    constexpr char kDemoArchiveCreateCallPattern[] = "FF 53 18 48 89 86 44 02 00 00 48 63 5E 78 8D 4B 01 89 4E 78";
    constexpr char kDemoArchiveSerializePattern[] = "48 89 5C 24 18 48 89 6C 24 20 41 56 48 83 EC 20 44 01 81 AC 00 00 00 48 89 74 24 30 BE 00 10 00 00";
    constexpr char kDemoArchiveFlushPattern[] = "40 57 48 83 EC 50 48 C7 44 24 30 FE FF FF FF 48 89 5C 24 68 48 89 74 24 70 48 8B F9 44 8B 81 B0 00 00 00 33 DB 45 85 C0";
    constexpr unsigned int kFileWriteAllowReadFlag = 0x10;
    constexpr std::ptrdiff_t kDemoDriverArchiveOffset = 0x244;
    constexpr std::ptrdiff_t kDemoDriverArchiveLockOffset = 0x1a6260;
    constexpr std::size_t kArchiveSerializeVirtualIndex = 1;
    constexpr std::ptrdiff_t kArchiveFlushVirtualOffset = 0xa0;

    // The stream driver (DEMOPLAY stream<ID>): init (0x1402777b0), cache
    // cleanup (0x14026ede0), cancellation (0x140273160) and the chunk fetch
    // (0x140272b70) its downloader thread calls.
    constexpr char kStreamDriverInitPattern[] = "48 8B C4 55 41 54 41 55 41 56 41 57 48 8D 68 A1 48 81 EC 90 00 00 00 48 C7 45 DF FE FF FF FF 48 89 58 08 48 89 70 10 48 89 78 18 0F 29 70 C8 0F 29 78 B8 48 8B D9 45 33 FF";
    constexpr char kStreamCacheCleanPattern[] = "48 8B C4 55 41 56 41 57 48 8B EC 48 83 EC 70 48 C7 45 C0 FE FF FF FF 48 89 58 08 48 89 70 10 48 89 78 20 48 8B F2 4C 8D 05 ? ? ? ?";
    constexpr char kStreamCancelPattern[] = "48 83 EC 28 48 8B 0D ? ? ? ? 48 83 B9 A0 01 00 00 00 74 42 48 8B 0D ? ? ? ? 48 8D 15 ? ? ? ? E8 ? ? ? ? 48 8B 05 ? ? ? ? 48 8B 88 A0 01 00 00";
    constexpr char kStreamFetchPattern[] = "48 8B C4 57 41 54 41 55 41 56 41 57 48 83 EC 60 48 C7 40 B0 FE FF FF FF 48 89 58 08 48 89 68 10 48 89 70 18 4D 8B E1";
    // FString assignment and TArray<BYTE> copy through the engine allocator.
    constexpr char kNativeStringAssignPattern[] = "48 89 5C 24 08 57 48 83 EC 20 48 8B FA 48 8B D9 48 3B CA 74 6F 8B 52 08 89 51 0C 89 51 08 48 8B 09 48 85 C9 75 04 85 D2 74 10 03 D2";
    constexpr char kNativeBytesCopyPattern[] = "48 3B CA 0F 84 B8 00 00 00 48 89 5C 24 10 57 48 83 EC 20 33 C0 48 8B FA 8B 52 08 48 8B D9 89 41 08 85 D2 7E 74";
    // The RIP-relative load of the stream client object.
    constexpr char kStreamClientSitePattern[] = "48 8B 15 ? ? ? ? 48 81 C2 88 06 00 00 48 83 7A 18 08 72 03 48 8B 12 48 8D BB 78 03 00 00";
    constexpr std::ptrdiff_t kStreamDriverEndpointOffset = 0x378;
    // Both cleared so the driver downloads over HTTP even with -DEMOLAN.
    constexpr std::ptrdiff_t kStreamDriverLanFlagOffset = 0x1a62a1;
    constexpr std::ptrdiff_t kStreamDriverLanAltFlagOffset = 0x1a62a3;
    // The downloader thread object is at +0x3b0; its kernel handle at +0x18.
    constexpr std::ptrdiff_t kStreamDriverWorkerHandleOffset = 0x3c8;
    constexpr std::ptrdiff_t kStreamDriverCompleteOffset = 0x1a62b0;
    constexpr std::ptrdiff_t kStreamDriverBufferingOffset = 0x1a62b4;
    // Native cancellation ignores a demo driver with this byte set.
    constexpr std::ptrdiff_t kDemoDriverCancelSkipFlagOffset = 0x1a6254;
    // The optional XOR payload transform's flags; both must be zero.
    constexpr std::ptrdiff_t kStreamClientEncodingOffset = 0xee0;
    constexpr std::ptrdiff_t kStreamClientAltEncodingOffset = 0x1730;

    // --- Native function signatures ----------------------------------------
    // An FString view; native assignment copies it into the engine allocator.
    struct NativeString {
        const wchar_t* data;
        int count;
        int capacity;
    };
    using AssignNativeStringFn = void* (*)(void* string, const NativeString* value);
    using UpdatePawnDevicesFn = void (*)(SDK::ATgPawn* pawn, int force);
    using UpdateHudCenterAmmoFn = void (*)(SDK::UUIHudCenter* center, SDK::ATgDevice* device);
    using UpdateHudCenterReticleFn = void (*)(SDK::UUIHudCenter* center);
    using PrecacheDeviceFn = bool (*)(void* assetManager, int deviceId, int skinId, bool firstPersonOnly, bool serverOnly);
    using FlushPrecacheFn = void (*)(void* assetManager, bool synchronous);
    using ResolveMarshalConnectionFn = void* (*)(void* context);
    using ReceiveBunchFn = void (*)(void* channel, void* bunch);
    using ReceiveCombatHudMessageFn = void (*)(void* combatHud, void* message);
    using SendCombatMessageFn = void (*)(void* controller, const SDK::FCombatMessageInfo* message);
    using ReplicateActorForConnectionFn = void (*)(void* actor, void* connection, int demoRecording, void* errorContext);
    using ActorChannelCleanUpFn = void (*)(void* channel);
    using FindFxPlayerControllerFn = void* (*)(void* effect);
    using ReplicateActorFn = std::int64_t (*)(void* channel);
    using ValidateInboundRemoteFunctionFn = bool (*)(void* actor, void* function);
    using ProcessEventFn = void (*)(void* object, void* function, const void* params, std::int64_t result);
    using ProcessRemoteFunctionFn = void (*)(void* actor, void* connection, void* function, void* params, void* stack, int forceSend);
    using SwitchLocalPlayerControllerFn = void (*)(void* localPlayer, void* controller);
    using InsertAudioPositionFn = std::uint64_t (*)(void* index, void* object);
    using RebuildAudioPositionIndexFn = void (*)(void* index);
    using RemoveAudioPositionFn = void (*)(void* index, void* object);
    using UpdateAudioPositionFn = void (*)(void* index, const void* oldPosition, const void* newPosition, void* object);
    using RegisterAudioObjectFn = int (*)(std::uint64_t gameObjectId, std::uint32_t listenerMask);
    using BuildVoiceNameFn = void* (*)(void* name, int voicePreference, int botId, int itemId);
    // The UnrealScript native thunk signature (context, FFrame, result).
    using NativeExecFn = void (*)(void* context, void* stack, void* result);
} // namespace ReplayCompat
