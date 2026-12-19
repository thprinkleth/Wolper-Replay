#include "src/Replay/Compat/RecordingChatAudio.h"

#include "src/Replay/Compat/CompatState.h"
#include "src/Replay/Compat/GameBuildLayout.h"
#include "src/Replay/Compat/RecordingHooks.h"

namespace ReplayCompat::RecordingChatAudio {
    namespace {
        using ReceiveFn = void (*)(void* chat, int route, int channel, const wchar_t* sender, void* message);

        ReceiveFn g_receive = nullptr;

        void HookedReceive(void* chat, const int route, const int channel, const wchar_t* sender, void* message) {
            if (!IsRecording() || IsPlayingBack() || !Recording::IsOnRecordingThread()) {
                g_receive(chat, route, channel, sender, message);
                return;
            }
            WithDemoDriverMasked([&] { g_receive(chat, route, channel, sender, message); });
        }

        bool Resolve() {
            void* const target = FindCode(kReceiveChatMessagePattern);
            if (!target) return false;
            g_receive = reinterpret_cast<ReceiveFn>(target);
            return true;
        }

        void BindAll(std::vector<HookBinding>& bindings) {
            bindings.push_back(Bind(g_receive, HookedReceive, "recording-chat-audio"));
        }
    } // namespace

    const HookGroup& Group() {
        static const HookGroup group{"Replay recording chat audio", Resolve, BindAll};
        return group;
    }
} // namespace ReplayCompat::RecordingChatAudio
