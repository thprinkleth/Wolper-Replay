#include "src/Runtime/ProductComposition.h"

#include "src/Game/SoundPool.h"
#include "src/Replay/ReplayProductExtension.h"

void RegisterBuiltInProductExtensions() {
    // Runs seconds before the game starts its sound engine. A replay can hold
    // more champions and skins than a match.
    SoundPool::EnlargeBeforeEngineStart();
    ReplayProduct::RegisterExtension();
}
