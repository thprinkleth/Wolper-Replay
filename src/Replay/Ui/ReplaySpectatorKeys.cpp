#include "src/Replay/Ui/ReplaySpectatorKeys.h"

#include <cmath>
#include <span>

#include "ext/imgui/imgui.h"
#include "src/Overlay/OverlayMenuTheme.h"
#include "src/Overlay/UiWidgets.h"
#include "src/Replay/ReplayState.h"
#include "src/Replay/Ui/ReplayUiTheme.h"

namespace ReplaySpectatorKeys {
    namespace {
        namespace Palette = OverlayMenuTheme::Palette;
        namespace Theme = ReplayUiTheme;

        struct CameraKey {
            const char* action;
            const char* key;
        };

        // A key that can only be read, as large as a RingKey's so that both
        // line up in one group of columns.
        void FixedKey(const CameraKey& binding) {
            constexpr float kEdge = 3.0f;
            const float fontSize = ImGui::GetFontSize();
            const ImVec2 cap(std::round(fontSize * 6.2f), ImGui::GetFrameHeight());
            const float height = cap.y + std::round(fontSize * 0.4f);
            const ImVec2 row = ImGui::GetCursorScreenPos();
            const ImVec2 origin(row.x, row.y + std::floor((height - cap.y) * 0.5f));
            const float width = ImGui::GetContentRegionAvail().x;
            constexpr float rounding = OverlayMenuTheme::Metrics::ControlRounding;

            ImDrawList* const draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(ImVec2(origin.x, origin.y + kEdge), ImVec2(origin.x + cap.x, origin.y + cap.y), Theme::Faded(Palette::KeyEdge), rounding);
            draw->AddRectFilled(origin, ImVec2(origin.x + cap.x, origin.y + cap.y - kEdge), Theme::Faded(Palette::Fill), rounding);
            const float textY = origin.y + std::floor((cap.y - kEdge - fontSize) * 0.5f);
            const float keyWidth = Theme::TextWidth(binding.key, {Palette::Text, true});
            Theme::TextLine(ImVec2(std::floor(origin.x + (cap.x - keyWidth) * 0.5f), textY), origin.x + cap.x, binding.key, {Palette::Text, true});
            Theme::TextLine(ImVec2(origin.x + cap.x + std::round(fontSize * 0.8f), textY), row.x + width, binding.action);
            ImGui::Dummy(ImVec2(width, height));
        }

        void Group(const char* title, const std::span<const CameraKey> bindings, const char* info = nullptr) {
            UiWidgets::BeginRings(title, info);
            for (const CameraKey& binding : bindings)
                FixedKey(binding);
            UiWidgets::EndRings();
        }
    } // namespace

    void RenderPlayerKeys() {
        UiWidgets::RingKey("ReplayQuickControls", "Player menu", ReplayProduct::state.quickControlsKey, "Opens the players and controls over the game.");
        UiWidgets::RingKey("ReplayClipKey", "Start or end a clip", ReplayProduct::state.clipKey);
        UiWidgets::RingKey("ReplayRecentClipKey", "Save the last 30 seconds", ReplayProduct::state.recentClipKey, "Saves them as a clip.");
    }

    void RenderRecordKey() {
        UiWidgets::RingKey("ReplayRecordKey", "Start or stop recording", ReplayProduct::state.recordKey);
    }

    void RenderCameraKeys() {
        static constexpr CameraKey kCamera[] = {{"Outlines", "O"}, {"Fly up", "E"}, {"Fly down", "Q"}, {"Fly fast", "Shift"}, {"Third-person", "C"}, {"HUD", "P"}, {"Set a viewpoint", "Shift+6-9"}, {"Go to a viewpoint", "6-9"}};
        static constexpr CameraKey kHudPanels[] = {{"Skills", "F1"}, {"Items", "F2"}, {"Cards", "F3"}};
        static constexpr CameraKey kAllPanels[] = {{"Items", "F6"}, {"Cards", "F7"}, {"KDA", "F8"}, {"Close panels", "F5"}};
        static constexpr CameraKey kAllStats[] = {{"Net worth", "1"}, {"Damage", "2"}, {"Shielding", "3"}, {"Healing", "4"}, {"Objective", "5"}, {"Close stats", "0"}};

        Group("Camera", kCamera, "The game's own keys while a replay plays. They can't be changed here.");
        Group("HUD panels", kHudPanels);
        Group("Panels for everyone", kAllPanels);
        Group("Stats for everyone", kAllStats);
    }
} // namespace ReplaySpectatorKeys
