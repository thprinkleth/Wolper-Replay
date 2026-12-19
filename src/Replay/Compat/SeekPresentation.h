#pragma once

namespace SDK {
    class AWorldInfo;
}

namespace ReplayCompat::SeekPresentation {
    void BeforeSeek(SDK::AWorldInfo* world);
    void AfterSeek(SDK::AWorldInfo* world);
} // namespace ReplayCompat::SeekPresentation
