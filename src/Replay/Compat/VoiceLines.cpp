#include "src/Replay/Compat/VoiceLines.h"

#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <iterator>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "SDK.hpp"
#include "src/Platform/DebugLog.h"
#include "src/Platform/RelativeAddress.h"
#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Support/ReplayMemory.h"

namespace ReplayCompat::VoiceLines {
    namespace {
        BuildVoiceNameFn g_buildVoiceName = nullptr;
        AssignNativeStringFn g_assignString = nullptr;
        const void* g_staticData = nullptr;

        // Built once on the game thread, which owns every emote lookup.
        std::unordered_map<int, std::wstring> g_championVoices;
        bool g_championVoicesIndexed = false;

        // The native builder's name for an item: its voice set without "WW_VGS_".
        std::wstring VoiceOfItem(const void* item) {
            SDK::FName voiceSet{};
            auto& names = SDK::FName::GetGlobalNames();
            if (!ReplayMemory::ReadField(item, kItemVoiceSetOffset, &voiceSet) || voiceSet.Index <= 0 || static_cast<std::size_t>(voiceSet.Index) >= names.Num() || !names[voiceSet.Index]) return {};
            const std::string text = voiceSet.GetName();
            if (text.size() <= kVoiceSetPrefixLength) return {};
            return {text.begin() + kVoiceSetPrefixLength, text.end()};
        }

        // "Alchemist_Skin4" and "Alchemist" share the stem "Alchemist".
        std::wstring VoiceStem(const std::wstring& voice) {
            std::wstring lower = voice;
            for (wchar_t& character : lower)
                character = static_cast<wchar_t>(std::towlower(character));
            return voice.substr(0, lower.find(L"_skin"));
        }

        // A champion's voice packs and voiced skins share its voice stem, so
        // the most common stem is its default voice. A stray pack, such as an
        // Inara pack that carries Ying's voice, never outnumbers it.
        void IndexChampionVoices() {
            g_championVoicesIndexed = true;
            const ReplayMemory::RegionScope regions;
            const void* head = nullptr;
            const void* root = nullptr;
            if (!ReplayMemory::ReadField(g_staticData, kStaticItemMapOffset, &head) || !ReplayMemory::ReadField(head, kItemNodeParentOffset, &root)) return;

            std::unordered_map<int, std::map<std::wstring, int>> stemCounts;
            std::vector<const void*> pending{root};
            for (std::size_t visited = 0; !pending.empty() && visited < kMaximumStaticItems; ++visited) {
                const void* const node = pending.back();
                pending.pop_back();
                std::uint8_t isNil = 1;
                const void* left = nullptr;
                const void* right = nullptr;
                const void* item = nullptr;
                if (!ReplayMemory::ReadField(node, kItemNodeIsNilOffset, &isNil) || isNil) continue;
                if (!ReplayMemory::ReadField(node, kItemNodeLeftOffset, &left) || !ReplayMemory::ReadField(node, kItemNodeRightOffset, &right) || !ReplayMemory::ReadField(node, kItemNodeRecordOffset, &item)) continue;
                pending.push_back(left);
                pending.push_back(right);

                int botId = 0;
                if (!ReplayMemory::ReadField(item, kItemBotIdOffset, &botId) || botId <= 0) continue;
                const std::wstring voice = VoiceOfItem(item);
                if (!voice.empty()) ++stemCounts[botId][VoiceStem(voice)];
            }

            for (const auto& [botId, counts] : stemCounts) {
                auto best = counts.begin();
                for (auto stem = counts.begin(); stem != counts.end(); ++stem) {
                    if (stem->second > best->second) best = stem;
                }
                g_championVoices.emplace(botId, best->first);
            }
            DebugLog::Print("replay indexed %zu champion voices", g_championVoices.size());
        }

        bool IsChampionVoicePreference(const int voicePreference) {
            // The server always sends one; zero is a pawn whose preference the demo lacks.
            return voicePreference == 0 || voicePreference == kVoicePreferenceLoadout || voicePreference == kVoicePreferenceSkin;
        }

        bool IsFallbackName(const void* name) {
            NativeString value{};
            if (!ReplayMemory::ReadField(name, 0, &value) || value.count != static_cast<int>(std::size(kFallbackVoiceName))) return false;
            return ReplayMemory::IsReadable(value.data, sizeof(kFallbackVoiceName)) && std::wmemcmp(value.data, kFallbackVoiceName, std::size(kFallbackVoiceName)) == 0;
        }

        void* HookedBuildVoiceName(void* name, const int voicePreference, const int botId, const int itemId) {
            void* const result = g_buildVoiceName(name, voicePreference, botId, itemId);
            if (!IsPlayingBack() || !IsChampionVoicePreference(voicePreference) || !IsFallbackName(name)) return result;

            if (!g_championVoicesIndexed) IndexChampionVoices();
            const auto found = g_championVoices.find(botId);
            if (found == g_championVoices.end()) return result;
            const std::wstring& voice = found->second;
            const int length = static_cast<int>(voice.size() + 1);
            const NativeString value{voice.c_str(), length, length};
            g_assignString(name, &value);

            static unsigned int reports = 0;
            if (reports++ < 16) DebugLog::Print("replay voice stand-in: bot=%d item=%d voice=%ls", botId, itemId, voice.c_str());
            return result;
        }

        bool Resolve() {
            const auto* const builder = static_cast<const std::byte*>(FindCode(kBuildEmoteEventPattern));
            void* const assignString = FindCode(kNativeStringAssignPattern);
            if (!builder || !assignString) return false;

            g_staticData = RelativeAddress::ResolveRipRelativeTarget<const void*>(builder + kBuildEmoteStaticDataOffset);
            g_buildVoiceName = RelativeAddress::ResolveCallTarget<BuildVoiceNameFn>(builder + kBuildEmoteVoiceNameCallOffset);
            g_assignString = reinterpret_cast<AssignNativeStringFn>(assignString);
            return ReplayMemory::IsExecutable(reinterpret_cast<void*>(g_buildVoiceName));
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_buildVoiceName, HookedBuildVoiceName, "voice-line-names"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay voice lines", Resolve, BindAll};
        return group;
    }
} // namespace ReplayCompat::VoiceLines
