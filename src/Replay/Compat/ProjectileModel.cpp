#include "src/Replay/Compat/ProjectileModel.h"

#include <cstdint>
#include <iterator>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat::Projectile {
    namespace {
        constexpr int kMaximumClassDepth = 64;
        constexpr int kMaximumFieldsPerClass = 4096;

        struct NameBinding {
            const char* name;
            Event event;
            bool terminalImpact;
        };

        constexpr NameBinding kProjectileFunctions[] = {
            {"PreBeginPlay", Event::Spawned, false},
            {"Destroyed", Event::Destroyed, false},
            {"TornOff", Event::TornOff, false},
            {"HitWall", Event::HitWall, false},
            {"ProcessTouch", Event::Touch, false},
            {"ProcessTouchAsEvent", Event::Touch, false},
            {"Explode", Event::Explosion, true},
            {"ClientExplode", Event::Explosion, true},
            {"ClientExplodeSpecial", Event::Explosion, true},
            {"ForceExplodeOnTarget", Event::Explosion, true},
            {"ExplodeOnTarget", Event::Explosion, true},
            {"ClientHitUpdate", Event::Explosion, false},
            {"SetShouldQueueServerHits", Event::Explosion, false},
            {"SendExplodeToServer", Event::Explosion, false},
        };

        struct FunctionClassification {
            Event event = Event::Other;
            bool terminalImpact = false;
        };

        const std::vector<FunctionClassification>& EventsByNameIndex() {
            static const std::vector<FunctionClassification> resolved = [] {
                auto& globalNames = SDK::FName::GetGlobalNames();
                std::vector<FunctionClassification> events(globalNames.Num());
                std::size_t resolvedCount = 0;
                for (std::uint32_t index = 0; index < globalNames.Num() && resolvedCount < std::size(kProjectileFunctions); ++index) {
                    const auto* entry = globalNames[index];
                    if (!entry) continue;
                    const std::string name = entry->GetName();
                    for (const NameBinding& binding : kProjectileFunctions) {
                        if (name != binding.name) continue;
                        events[index] = {binding.event, binding.terminalImpact};
                        ++resolvedCount;
                        break;
                    }
                }
                return events;
            }();
            return resolved;
        }

        thread_local std::uint64_t g_classCacheGeneration = 0;
        thread_local SDK::UClass* g_classCacheBase = nullptr;
        thread_local std::unordered_map<SDK::UClass*, bool> g_classCache;
        thread_local SDK::UClass* g_lastActorClass = nullptr;
        thread_local bool g_lastActorClassResult = false;

        std::mutex g_functionCacheMutex;
        std::unordered_map<SDK::UClass*, SDK::UFunction*> g_shutDownByClass;
        std::unordered_map<SDK::UClass*, SDK::UFunction*> g_cleanUpExplodedByClass;

        bool DerivesFrom(SDK::UClass* actorClass, SDK::UClass* expected) {
            SDK::UClass* current = actorClass;
            for (int depth = 0; current && depth < kMaximumClassDepth; ++depth) {
                if (current == expected) return true;
                if (!ReplayMemory::IsReadable(current, sizeof(SDK::UClass))) break;
                current = static_cast<SDK::UClass*>(current->SuperField);
            }
            return false;
        }

        SDK::UFunction* ResolveOverride(SDK::UClass* projectileClass, SDK::UFunction* baseFunction, std::unordered_map<SDK::UClass*, SDK::UFunction*>& cache) {
            if (!projectileClass || !baseFunction) return nullptr;
            {
                std::scoped_lock lock(g_functionCacheMutex);
                if (const auto cached = cache.find(projectileClass); cached != cache.end()) {
                    return cached->second;
                }
            }

            SDK::UFunction* resolved = baseFunction;
            SDK::UClass* const functionClass = SDK::UFunction::StaticClass();
            const int wantedName = baseFunction->Name.Index;
            SDK::UClass* currentClass = projectileClass;
            for (int classDepth = 0; currentClass && classDepth < kMaximumClassDepth; ++classDepth) {
                if (!ReplayMemory::IsReadable(currentClass, sizeof(SDK::UClass))) break;

                SDK::UField* field = currentClass->Children;
                for (int fieldDepth = 0; field && fieldDepth < kMaximumFieldsPerClass; ++fieldDepth) {
                    if (!ReplayMemory::IsReadable(field, sizeof(SDK::UField))) {
                        field = nullptr;
                        break;
                    }
                    if (field->Name.Index == wantedName && field->Class == functionClass) {
                        resolved = static_cast<SDK::UFunction*>(field);
                        currentClass = nullptr;
                        field = nullptr;
                        break;
                    }
                    field = field->Next;
                }
                if (currentClass) currentClass = static_cast<SDK::UClass*>(currentClass->SuperField);
            }

            std::scoped_lock lock(g_functionCacheMutex);
            cache[projectileClass] = resolved;
            return resolved;
        }

        bool IsInstanceOf(void* object, const std::atomic<SDK::UClass*>& classHandle) {
            SDK::UClass* const expected = classHandle.load(std::memory_order_acquire);
            return object && expected && static_cast<SDK::UObject*>(object)->IsA(expected);
        }

        const FunctionClassification* ClassificationFor(const void* function) {
            if (!function || !SDK::FName::GNames) return nullptr;
            const int nameIndex = static_cast<const SDK::UFunction*>(function)->Name.Index;
            const auto& events = EventsByNameIndex();
            if (nameIndex < 0 || static_cast<std::size_t>(nameIndex) >= events.size()) return nullptr;
            return &events[static_cast<std::size_t>(nameIndex)];
        }
    } // namespace

    Event Classify(const void* function) {
        const FunctionClassification* const classification = ClassificationFor(function);
        return classification ? classification->event : Event::Other;
    }

    bool IsTerminalImpactFunction(const void* function) {
        const FunctionClassification* const classification = ClassificationFor(function);
        return classification && classification->terminalImpact;
    }

    void PrepareClassificationCache() {
        if (SDK::FName::GNames) (void)EventsByNameIndex();
    }

    bool Is(void* actor) {
        SDK::UClass* const expected = Objects().projectile.load(std::memory_order_acquire);
        if (!actor || !expected) return false;

        const std::uint64_t generation = RecordingGeneration();
        if (g_classCacheGeneration != generation || g_classCacheBase != expected) {
            g_classCache.clear();
            g_classCache.reserve(256);
            g_classCacheGeneration = generation;
            g_classCacheBase = expected;
            g_lastActorClass = nullptr;
        }

        SDK::UClass* const actorClass = static_cast<SDK::UObject*>(actor)->Class;
        if (!actorClass) return false;
        if (actorClass == g_lastActorClass) return g_lastActorClassResult;
        if (const auto cached = g_classCache.find(actorClass); cached != g_classCache.end()) {
            g_lastActorClass = actorClass;
            g_lastActorClassResult = cached->second;
            return cached->second;
        }

        const bool matches = DerivesFrom(actorClass, expected);
        g_classCache.emplace(actorClass, matches);
        g_lastActorClass = actorClass;
        g_lastActorClassResult = matches;
        return matches;
    }

    namespace {
        std::uint32_t StateFlags(void* projectile) {
            if (!IsInstanceOf(projectile, Objects().tgProjectile) || !ReplayMemory::HasField<std::uint32_t>(projectile, kTgProjectileStateFlagsOffset)) {
                return 0;
            }

            return *ReplayMemory::FieldAt<std::uint32_t>(projectile, kTgProjectileStateFlagsOffset);
        }
    } // namespace

    bool HasExploded(void* projectile) {
        return (StateFlags(projectile) & kTgProjectileHasExplodedMask) != 0;
    }

    bool IsShutDown(void* projectile) {
        return (StateFlags(projectile) & kTgProjectileIsShutDownMask) != 0;
    }

    unsigned int TerminalState(void* projectile) {
        return StateFlags(projectile) & (kTgProjectileHasExplodedMask | kTgProjectileIsShutDownMask);
    }

    bool IsFreeGrenade(void* projectile) {
        return IsInstanceOf(projectile, Objects().tgProjFreeGrenade);
    }

    bool FreeGrenadeExplodesOnTouch(void* projectile) {
        if (!IsFreeGrenade(projectile) || !ReplayMemory::HasField<std::uint32_t>(projectile, kTgProjFreeGrenadeFlagsOffset)) {
            return false;
        }

        const std::uint32_t flags = *ReplayMemory::FieldAt<std::uint32_t>(projectile, kTgProjFreeGrenadeFlagsOffset);
        return (flags & kTgProjFreeGrenadeExplodeOnTouchMask) != 0;
    }

    SDK::UFunction* ResolveShutDown(SDK::UClass* projectileClass) {
        return ResolveOverride(projectileClass, Objects().projectileShutDown.load(std::memory_order_acquire), g_shutDownByClass);
    }

    SDK::UFunction* ResolveCleanUpExploded(SDK::UClass* projectileClass) {
        return ResolveOverride(projectileClass, Objects().projectileCleanUpExploded.load(std::memory_order_acquire), g_cleanUpExplodedByClass);
    }

    void ResetFunctionCaches() {
        std::scoped_lock lock(g_functionCacheMutex);
        g_shutDownByClass.clear();
        g_cleanUpExplodedByClass.clear();
    }
} // namespace ReplayCompat::Projectile
