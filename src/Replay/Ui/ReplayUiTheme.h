#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include "ext/imgui/imgui.h"
#include "src/Overlay/OverlayMenuTheme.h"
#include "src/Overlay/UiWidgets.h"
#include "src/Replay/ReplayRuntime.h"

namespace ReplayUiTheme {
    constexpr ImU32 kLeftTeamColor = IM_COL32(91, 177, 255, 255);
    constexpr ImU32 kRightTeamColor = IM_COL32(247, 104, 116, 255);
    constexpr ImU32 kStarColor = IM_COL32(255, 198, 74, 255);

    ImU32 TeamColor(int column);

    const char* StageLabel(ReplayRuntime::Stage stage);
    // What opening a replay is busy with.
    const char* LoadDetail(ReplayRuntime::LoadPhase phase);
    UiWidgets::Tone StageTone(ReplayRuntime::Stage stage);

    // A ring switch bound to a setting the game thread also reads.
    bool RingSwitch(const char* label, std::atomic_bool& value, const char* help = nullptr);

    // Colours for the draw list, which knows nothing of the style's opacity.
    ImU32 Faded(ImU32 color, float opacity = 1.0f);
    // The size of details and titles under or beside normal text.
    float SmallSize();

    struct TextStyle {
        ImU32 color = OverlayMenuTheme::Palette::Text;
        bool strong = false;
        // In the size of details.
        bool detail = false;
    };
    float TextWidth(const char* text, const TextStyle& style = {});
    // One line that ends in "..." where `right` cuts it. True when it was cut.
    bool TextLine(const ImVec2& position, float right, const char* text, const TextStyle& style = {});

    void Dot(const ImVec2& center, UiWidgets::Tone tone, bool pulse = false, float opacity = 1.0f);
    // How far a dot takes the text beside it in.
    float DotIndent();
    // A state and a line about it, always two lines tall, for what must not
    // move what is under it. `tooltip` shows on hover, or the detail where it
    // is cut.
    void State(UiWidgets::Tone tone, const char* text, const char* detail, bool pulse, const char* tooltip = nullptr);
    // The same with as many lines as the words need.
    void Status(UiWidgets::Tone tone, const char* text, const char* detail = nullptr, bool pulse = false);
    float StateHeight();

    void PlayGlyph(const ImVec2& center, float size, ImU32 color);
    // False while it loads or for an unknown champion, when nothing is drawn.
    bool Portrait(const ImVec2& position, float size, const std::string& champion, float opacity = 1.0f);
    // What a click on the row plays: the champion's portrait, which a play
    // glyph covers while the row is pointed at, or the glyph alone.
    void PlayablePortrait(const ImVec2& position, float size, const std::string& champion, bool pointed, float opacity = 1.0f);

    // A list that stands on the page, with rows parted by hairlines. Its
    // content lines up with the page, and the row under the pointer is filled
    // a little beyond it.
    bool BeginList(const char* id, const ImVec2& size);
    void EndList();
    // How wide its rows are: as wide as the list, or short of the scroll bar
    // where `contentHeight` needs one.
    float ListWidth(float contentHeight);
    float RowHeight();
    float RowPortraitSize();
    struct Row {
        ImVec2 position;
        ImVec2 size;
        bool pressed = false;
    };
    struct RowOptions {
        // How much of the row, from its left, is a button.
        float clickable = 0.0f;
        bool enabled = true;
        // Without the hairline above it.
        bool first = false;
        bool chosen = false;
    };
    // The cursor stays at the row's start, and the button is the last item.
    Row BeginRow(const char* id, const ImVec2& size, const RowOptions& options);
    // Moves on to the next row, `extra` further down for what a row opened.
    void EndRow(const Row& row, float extra = 0.0f);

    std::string FileSizeLabel(std::uint64_t bytes);
    std::string DurationLabel(int seconds);
    // Case-insensitive substring match; an empty search matches everything.
    bool MatchesSearch(const std::string& text, const char* search);
} // namespace ReplayUiTheme
