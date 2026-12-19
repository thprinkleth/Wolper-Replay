#pragma once

namespace ReplayDeviceSetup {
    // Reads a fire-mode property from an asset-manager device setup
    // (UTgDeviceForm::m_pAmSetup). Base data only: server-side modifiers such
    // as talents and cards are not applied.
    bool ReadFireModeProperty(const void* setup, int modeIndex, int propertyId, float* value);
} // namespace ReplayDeviceSetup
