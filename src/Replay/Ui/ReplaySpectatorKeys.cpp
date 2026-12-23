#include "src/Replay/Ui/ReplaySpectatorKeys.h"

#include <algorithm>
#include <cstddef>
#include <span>

#include "ext/imgui/imgui.h"
#include "src/Overlay/OverlayMenuTheme.h"
#include "src/Overlay/UiColor.h"
#include "src/Overlay/UiWidgets.h"

namespace ReplaySpectatorKeys {
    namespace {
        struct SpectatorKeybind {
            const char* action;
            const char* key;
        };

        void ReferenceKeybindRow(const SpectatorKeybind& binding) {
            constexpr float kKeyHorizontalPadding = 7.0f;
            constexpr float kKeyRounding = 4.0f;

            const ImVec2 rowStart = ImGui::GetCursorScreenPos();
            const ImVec2 keyTextSize = ImGui::CalcTextSize(binding.key);
            const float keyHeight = ImGui::GetTextLineHeight();
            const ImVec2 keySize(keyTextSize.x + kKeyHorizontalPadding * 2.0f, keyHeight);
            const float keyX = rowStart.x + (std::max)(0.0f, ImGui::GetContentRegionAvail().x - keySize.x);
            const ImVec2 keyMinimum(keyX, rowStart.y);
            const ImVec2 keyMaximum(keyX + keySize.x, rowStart.y + keySize.y);

            // A small keycap: a face over a darker lower edge, like the
            // keycaps on the Keybinds page.
            ImDrawList* const draw = ImGui::GetWindowDrawList();
            const float alpha = ImGui::GetStyle().Alpha;
            draw->AddRectFilled(ImVec2(keyMinimum.x, keyMinimum.y + 2.0f), ImVec2(keyMaximum.x, keyMaximum.y + 2.0f), UiColor::ScaleAlpha(OverlayMenuTheme::Palette::KeyEdge, alpha), kKeyRounding);
            draw->AddRectFilled(keyMinimum, keyMaximum, UiColor::ScaleAlpha(OverlayMenuTheme::Palette::Fill, alpha), kKeyRounding);
            draw->AddText(OverlayMenuTheme::StrongFont(), ImGui::GetFontSize(), ImVec2(keyMinimum.x + kKeyHorizontalPadding, keyMinimum.y + (keyHeight - keyTextSize.y) * 0.5f), UiColor::ScaleAlpha(OverlayMenuTheme::Palette::Text, alpha), binding.key);

            ImGui::TextUnformatted(binding.action);
        }

        struct Group {
            const char* title;
            std::span<const SpectatorKeybind> bindings;
        };

        void RenderGroups(std::span<const Group> groups) {
            for (std::size_t index = 0; index < groups.size(); ++index) {
                if (index > 0) ImGui::Spacing();
                UiWidgets::SubHeader(groups[index].title);
                for (const SpectatorKeybind& binding : groups[index].bindings) {
                    ReferenceKeybindRow(binding);
                }
            }
        }
    } // namespace

    void Render() {
        constexpr SpectatorKeybind kCameraBindings[] = {
            {"Outlines", "O"}, {"Fly up", "E"}, {"Fly down", "Q"}, {"Fly fast", "Shift"}, {"Third-person", "C"}, {"HUD", "P"},
        };
        constexpr SpectatorKeybind kHudPanelBindings[] = {
            {"Skills", "F1"},
            {"Items", "F2"},
            {"Cards", "F3"},
        };
        constexpr SpectatorKeybind kViewpointBindings[] = {
            {"Set viewpoint", "Shift+6-9"},
            {"Go to viewpoint", "6-9"},
        };
        constexpr SpectatorKeybind kAllPanelBindings[] = {
            {"Items", "F6"},
            {"Cards", "F7"},
            {"KDA", "F8"},
            {"Close Panels", "F5"},
        };
        constexpr SpectatorKeybind kAllStatBindings[] = {
            {"Net worth", "1"}, {"Damage", "2"}, {"Shielding", "3"}, {"Healing", "4"}, {"Objective", "5"}, {"Close stats", "0"},
        };

        const Group groups[] = {
            {"Camera", kCameraBindings}, {"HUD panels", kHudPanelBindings}, {"Viewpoints", kViewpointBindings}, {"Panels for everyone", kAllPanelBindings}, {"Stats for everyone", kAllStatBindings},
        };
        // Groups per column for one, two and four columns.
        constexpr std::size_t kOneColumn[] = {5};
        constexpr std::size_t kTwoColumns[] = {3, 2};
        constexpr std::size_t kFourColumns[] = {1, 2, 1, 1};

        UiWidgets::SectionHeader("Spectator camera keys");

        const float width = ImGui::GetContentRegionAvail().x;
        const std::span<const std::size_t> layout = width >= 760.0f ? std::span<const std::size_t>(kFourColumns) : width >= 400.0f ? std::span<const std::size_t>(kTwoColumns) : std::span<const std::size_t>(kOneColumn);
        constexpr ImGuiTableFlags flags = ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_BordersInnerV;
        const ImGuiStyle& style = ImGui::GetStyle();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, 3.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(style.CellPadding.x + 2.0f, 3.0f));
        if (ImGui::BeginTable("PaladinsSpectatorKeybinds", static_cast<int>(layout.size()), flags)) {
            std::size_t first = 0;
            for (const std::size_t count : layout) {
                ImGui::TableNextColumn();
                RenderGroups(std::span<const Group>(groups).subspan(first, count));
                first += count;
            }
            ImGui::EndTable();
        }
        ImGui::PopStyleVar(2);
    }
} // namespace ReplaySpectatorKeys
