#include "src/Replay/Compat/PackageStandIns.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>

#include "SDK.hpp"
#include "src/Platform/DebugLog.h"
#include "src/Platform/ModuleScanner.h"
#include "src/Platform/RelativeAddress.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Runtime/ReplayEngineAccess.h"
#include "src/Replay/Support/ReplayMemory.h"

// The map load skips entries that already carry a package object, and the
// seekfree package map resolves replicated objects by name, so a stand-in
// needs no contents: references into it resolve to null with the usual warning.
namespace ReplayCompat::PackageStandIns {
    namespace {
        using Guid = std::array<std::uint32_t, 4>;
        using ParsePackageInfoFn = std::int64_t (*)(void* connection, std::uint8_t messageType, void* archive, void* packageInfo);
        using FindPackageFn = SDK::UPackage* (*)(void* outer, const wchar_t* name);
        using CreatePackageFn = SDK::UPackage* (*)(void* outer, const wchar_t* name, int unused);
        using FreeMemoryFn = void (*)(void* block);
        using FindPackageFileFn = int (*)(void* cache, const wchar_t* name, const Guid* guid, void* fileName, const wchar_t* language);
        using GetPackageLinkerFn = void* (*)(SDK::UPackage*, const wchar_t*, unsigned int, void*, const Guid*);
        using BeginLoadFn = void (*)();
        using EndLoadFn = void (*)(const wchar_t* context);
        using FlushAsyncLoadingFn = void (*)(int reason);

        struct NativeString {
            wchar_t* data = nullptr;
            int count = 0;
            int capacity = 0;
        };

        struct NativeArray {
            const std::byte* data = nullptr;
            int count = 0;
            int capacity = 0;
        };

        ParsePackageInfoFn g_parsePackageInfo = nullptr;
        FindPackageFn g_findPackage = nullptr;
        CreatePackageFn g_createPackage = nullptr;
        FreeMemoryFn g_freeMemory = nullptr;
        GetPackageLinkerFn g_getLinker = nullptr;
        BeginLoadFn g_beginLoad = nullptr;
        EndLoadFn g_endLoad = nullptr;
        FlushAsyncLoadingFn g_flushAsyncLoading = nullptr;
        void** g_packageFileCache = nullptr;
        std::unordered_map<std::string, SDK::UPackage*> g_standIns;

        struct LoadScope {
            LoadScope() {
                g_beginLoad();
            }
            ~LoadScope() {
                g_endLoad(nullptr);
            }
        };

        bool IsPackageName(const std::string& name) {
            if (name.empty() || name.size() > 128) return false;
            for (const unsigned char ch : name) {
                if (!(ch >= 'a' && ch <= 'z') && !(ch >= 'A' && ch <= 'Z') && !(ch >= '0' && ch <= '9') && ch != '_') return false;
            }
            return true;
        }

        bool IsLoadingArt(const std::string& name) {
            return name.size() > 11 && _strnicmp(name.c_str(), "LoadingArt_", 11) == 0;
        }

        bool SameName(const SDK::FName& left, const SDK::FName& right) {
            static_assert(sizeof(SDK::FName) == 8);
            return std::memcmp(&left, &right, sizeof(left)) == 0;
        }

        // The same lookup the map load makes before it reports a package as
        // missing. Unresolvable state counts as present so the engine keeps
        // its own behaviour.
        bool PackageFileExists(const wchar_t* name) {
            void* cache = nullptr;
            void* vtable = nullptr;
            FindPackageFileFn findPackageFile = nullptr;
            if (!ReplayMemory::ReadField(g_packageFileCache, 0, &cache) || !ReplayMemory::ReadField(cache, 0, &vtable) || !ReplayMemory::ReadField(vtable, kPackageFileCacheFindFileVirtualOffset, &findPackageFile) || !ReplayMemory::IsExecutable(reinterpret_cast<const void*>(findPackageFile))) return true;

            NativeString fileName;
            const bool found = findPackageFile(cache, name, nullptr, &fileName, nullptr) != 0;
            if (fileName.data) g_freeMemory(fileName.data);
            return found;
        }

        bool IsOwnStandIn(const std::string& name, const SDK::UPackage* package) {
            const auto standIn = g_standIns.find(name);
            return standIn != g_standIns.end() && standIn->second == package;
        }

        SDK::UPackage* CreateStandIn(const std::string& name) {
            const std::wstring wide(name.begin(), name.end());
            auto* const package = g_createPackage(nullptr, wide.c_str(), 0);
            if (!ReplayEngine::IsLiveInstance(package, SDK::UPackage::StaticClass())) return nullptr;
            g_standIns[name] = package;
            return package;
        }

        // The package map numbers objects from these generations and indexes
        // the package's table with them, so the recording never asks for more
        // than this package has.
        void LimitRemoteGenerations(void* info, const int generations) {
            int remote = 0;
            if (!ReplayMemory::ReadField(info, kPackageInfoRemoteGenerationOffset, &remote) || remote <= generations) return;
            std::memcpy(ReplayMemory::FieldAt<int>(info, kPackageInfoRemoteGenerationOffset), &generations, sizeof(generations));
        }

        // Fills the entry the way the map load does after its own check, which
        // then skips it; a later announcement passes because the Guids agree.
        void BindEntry(void* info, SDK::UPackage* package, const Guid& guid) {
            int generations = 0;
            ReplayMemory::ReadField(package, kPackageGenerationCountOffset, &generations);
            std::memcpy(ReplayMemory::FieldAt<Guid>(info, kPackageInfoGuidOffset), &guid, sizeof(guid));
            std::memcpy(ReplayMemory::FieldAt<SDK::UPackage*>(info, kPackageInfoParentOffset), &package, sizeof(package));
            std::memcpy(ReplayMemory::FieldAt<int>(info, kPackageInfoLocalGenerationOffset), &generations, sizeof(generations));
            LimitRemoteGenerations(info, generations);
        }

        void BindStandIn(void* info, SDK::UPackage* standIn, const Guid& guid) {
            std::memcpy(ReplayMemory::FieldAt<Guid>(standIn, kPackageGuidOffset), &guid, sizeof(guid));
            BindEntry(info, standIn, guid);
        }

        struct LocalExport {
            Guid guid{};
            int generations = 0;
        };

        // How this game's cooked container exports the package, read from its
        // linker the way the native fallback opens it; a zero Guid when the
        // container or the export is missing here.
        LocalExport ContainerExport(const SDK::FName& name, const SDK::FName& containerName) {
            const std::string containerText = containerName.GetName();
            if (containerName.Number != 0 || !IsPackageName(containerText)) return {};
            const std::wstring containerWide(containerText.begin(), containerText.end());
            SDK::UPackage* container = g_findPackage(nullptr, containerWide.c_str());
            if (!container) {
                if (!PackageFileExists(containerWide.c_str())) return {};
                container = g_createPackage(nullptr, containerWide.c_str(), 0);
            }
            if (!ReplayEngine::IsLiveInstance(container, SDK::UPackage::StaticClass())) return {};

            // Native linker loads first wait for streaming packages, so a
            // container being streamed never gets a second linker.
            g_flushAsyncLoading(0);
            const LoadScope loadScope;
            void* const linker = g_getLinker(container, nullptr, kReplayPackageLinkerLoadFlags, nullptr, nullptr);
            NativeArray exports{};
            if (!linker || !ReplayMemory::ReadField(linker, kLinkerExportsOffset, &exports) || exports.count <= 0 || exports.count > 100000 || exports.capacity < exports.count || !ReplayMemory::IsReadable(exports.data, static_cast<std::size_t>(exports.count) * kLinkerExportStride)) return {};
            for (int index = 0; index < exports.count; ++index) {
                const std::byte* const entry = exports.data + static_cast<std::size_t>(index) * kLinkerExportStride;
                int outer = 0;
                SDK::FName exportName{};
                std::memcpy(&outer, entry + kExportOuterOffset, sizeof(outer));
                std::memcpy(&exportName, entry + kExportNameOffset, sizeof(exportName));
                if (outer != 0 || !SameName(exportName, name)) continue;
                LocalExport local;
                NativeArray generations{};
                std::memcpy(&local.guid, entry + kExportPackageGuidOffset, sizeof(local.guid));
                std::memcpy(&generations, entry + kExportGenerationCountsOffset, sizeof(generations));
                local.generations = generations.count;
                return local;
            }
            return {};
        }

        // A loading-art mod on either side changes these packages' Guids, and
        // the map load and mid-replay checks then end the whole replay. The
        // entry takes the Guid of the art this game has, or a stand-in when it
        // has none.
        void ReconcileLoadingArt(void* info, const SDK::FName& name, const std::string& text, const Guid& recorded, const SDK::FName& container) {
            const std::wstring wide(text.begin(), text.end());
            SDK::UPackage* const resident = g_findPackage(nullptr, wide.c_str());
            Guid local{};
            if (ReplayEngine::IsLiveInstance(resident, SDK::UPackage::StaticClass())) ReplayMemory::ReadField(resident, kPackageGuidOffset, &local);
            if (local != Guid{}) {
                // The map load can collect the resident package before its own
                // check, so the entry is bound to it here and skipped there.
                BindEntry(info, resident, local);
                if (local != recorded) DebugLog::Print("replay loading art %s differs from the recording; using the loaded one", text.c_str());
                return;
            }

            const LocalExport cooked = ContainerExport(name, container);
            if (cooked.guid == recorded) return;
            if (cooked.guid != Guid{}) {
                std::memcpy(ReplayMemory::FieldAt<Guid>(info, kPackageInfoGuidOffset), &cooked.guid, sizeof(cooked.guid));
                LimitRemoteGenerations(info, cooked.generations);
                DebugLog::Print("replay loading art %s differs from the recording; using this game's", text.c_str());
                return;
            }

            SDK::UPackage* const standIn = CreateStandIn(text);
            if (!standIn) return;
            BindStandIn(info, standIn, recorded);
            DebugLog::Print("replay stand-in package %s: this game has no such loading art", text.c_str());
        }

        void ReconcilePackage(void* info) {
            SDK::FName name{};
            SDK::FName forcedExportBase{};
            SDK::UPackage* parent = nullptr;
            Guid guid{};
            if (!ReplayMemory::ReadField(info, 0, &name) || !ReplayMemory::ReadField(info, kPackageInfoParentOffset, &parent) || !ReplayMemory::ReadField(info, kPackageInfoGuidOffset, &guid) || !ReplayMemory::ReadField(info, kPackageInfoForcedExportOffset, &forcedExportBase)) return;
            if (parent || name.Number != 0) return;
            const std::string text = name.GetName();
            if (!IsPackageName(text)) return;
            if (IsLoadingArt(text) && forcedExportBase.Index != 0) {
                ReconcileLoadingArt(info, name, text, guid, forcedExportBase);
                return;
            }
            if (forcedExportBase.Index != 0 || forcedExportBase.Number != 0) return;

            const std::wstring wide(text.begin(), text.end());
            SDK::UPackage* package = g_findPackage(nullptr, wide.c_str());
            if (package && !IsOwnStandIn(text, package)) return;
            if (PackageFileExists(wide.c_str())) return;
            if (!package) {
                package = CreateStandIn(text);
                if (!package) return;
                DebugLog::Print("replay stand-in package %s: the recording lists a package this game does not have", text.c_str());
            }
            BindStandIn(info, package, guid);
        }

        std::int64_t HookedParsePackageInfo(void* connection, const std::uint8_t messageType, void* archive, void* packageInfo) {
            const std::int64_t result = g_parsePackageInfo(connection, messageType, archive, packageInfo);
            if (IsPlayingBack()) ReconcilePackage(packageInfo);
            return result;
        }

        bool Resolve() {
            void* const parse = FindCode(kParsePackageInfoPattern);
            void* const findPackage = FindCode(kFindPackagePattern);
            void* const createPackage = FindCode(kCreatePackagePattern);
            void* const freeMemory = FindCode(kFreeMemoryPattern);
            void* const getLinker = FindCode(kGetPackageLinkerPattern);
            void* const beginLoad = FindCode(kBeginPackageLoadPattern);
            void* const endLoad = FindCode(kEndPackageLoadPattern);
            void* const flushAsyncLoading = FindCode(kFlushAsyncLoadingPattern);
            const PBYTE cacheSite = ModuleScanner::FindPattern(kPackageFileCacheSitePattern, L"Paladins.exe");
            if (!parse || !findPackage || !createPackage || !freeMemory || !getLinker || !beginLoad || !endLoad || !flushAsyncLoading || !cacheSite) return false;

            g_parsePackageInfo = reinterpret_cast<ParsePackageInfoFn>(parse);
            g_findPackage = reinterpret_cast<FindPackageFn>(findPackage);
            g_createPackage = reinterpret_cast<CreatePackageFn>(createPackage);
            g_freeMemory = reinterpret_cast<FreeMemoryFn>(freeMemory);
            g_getLinker = reinterpret_cast<GetPackageLinkerFn>(getLinker);
            g_beginLoad = reinterpret_cast<BeginLoadFn>(beginLoad);
            g_endLoad = reinterpret_cast<EndLoadFn>(endLoad);
            g_flushAsyncLoading = reinterpret_cast<FlushAsyncLoadingFn>(flushAsyncLoading);
            g_packageFileCache = RelativeAddress::ResolveRipRelativeTarget<void**>(cacheSite);
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_parsePackageInfo, HookedParsePackageInfo, "recorded-package-reconcile"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay package stand-ins", Resolve, BindAll};
        return group;
    }
} // namespace ReplayCompat::PackageStandIns
