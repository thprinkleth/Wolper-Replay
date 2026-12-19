#pragma once

#include "src/Replay/Compat/HookGroup.h"

namespace ReplayCompat::RecordingChatAudio {
    // The incoming-chat audio dispatch rejects any client with a demo driver;
    // hide the recorder's driver from it so VGS and chat sounds still play.
    const HookGroup& Group();
} // namespace ReplayCompat::RecordingChatAudio
