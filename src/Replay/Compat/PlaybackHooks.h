#pragma once

#include <cstdint>

#include "SDK.hpp"
#include "src/Replay/Compat/HookGroup.h"
#include "src/Replay/Compat/ProjectileModel.h"

namespace ReplayCompat::Playback {
    // Scans the playback targets; part of the mandatory signature set.
    bool ResolveTargets();
    // Keeps the demo spectator in control and guards the Wwise position index
    // against stale actors.
    const HookGroup& Group();

    // Observes the nested ExplodeOnTarget call that identifies a terminal
    // impact on the projectile this scope was opened for.
    struct ImpactScope {
        explicit ImpactScope(void* trackedProjectile) noexcept;
        ~ImpactScope();

        ImpactScope(const ImpactScope&) = delete;
        ImpactScope& operator=(const ImpactScope&) = delete;

        bool SawExplodeOnTarget() const noexcept {
            return sawExplodeOnTarget_;
        }

        void* projectile_ = nullptr;
        bool sawExplodeOnTarget_ = false;
        ImpactScope* previous_ = nullptr;
    };

    void NoteExplodeOnTarget(void* projectile);
    void OnProjectileEventBegin(void* projectile, Projectile::Event event);

    // The object to dispatch a recorded controller RPC on: the demo spectator
    // for sounds and the round countdown, the object itself for other actors,
    // or null to drop the call.
    void* RouteRecordedControllerRpc(void* object, const void* function);

    // Finishes demo projectiles whose script ending playback never runs.
    void HandleTerminalEvent(void* projectile, Projectile::Event event, const void* function, bool confirmedTerminalImpact);

    // Returns the Atlas time wall a dispatch may slow projectiles into.
    void* TimeWallForDispatch(void* object, const void* function, const void* params, bool isProjectile);
    // Slowed projectiles rely on a dilated ShutDown timer; finish them on contact.
    void FinishTimeWallProjectiles(void* timeWall);

    void Forget(void* projectile);

    void* RecordedPlayerController() noexcept;
    void ClearProjectileEvents();
    void OnPlaybackStarted();
    void OnPlaybackStopped();
} // namespace ReplayCompat::Playback
