#include "src/Replay/Ui/ReplayUiTheme.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#include "ext/imgui/imgui_internal.h"
#include "src/Overlay/ChampionPortraits.h"
#include "src/Overlay/UiColor.h"
#include "src/Overlay/UiFeedback.h"

namespace ReplayUiTheme {
    namespace {
        namespace Palette = OverlayMenuTheme::Palette;
        using UiWidgets::Tone;

        // How far a filled row reaches beyond its content, and the room the
        // scroll bar has beside it.
        constexpr float kRowInset = 8.0f;
        constexpr float kScrollRoom = 10.0f;

        float PortraitRounding(const float size) {
            return std::round(size * 0.16f);
        }

        class ScopedFont {
        public:
            explicit ScopedFont(const TextStyle& style) {
                ImGui::PushFont(style.strong ? OverlayMenuTheme::StrongFont() : ImGui::GetFont(), style.detail ? SmallSize() : ImGui::GetFontSize());
            }
            ~ScopedFont() {
                ImGui::PopFont();
            }
            ScopedFont(const ScopedFont&) = delete;
            ScopedFont& operator=(const ScopedFont&) = delete;
        };
    } // namespace

    ImU32 TeamColor(const int column) {
        return column == 0 ? kLeftTeamColor : kRightTeamColor;
    }

    const char* StageLabel(const ReplayRuntime::Stage stage) {
        switch (stage) {
            case ReplayRuntime::Stage::Lobby:
                return "Ready";
            case ReplayRuntime::Stage::MatchLive:
                return "Match live";
            case ReplayRuntime::Stage::Recording:
                return "Recording";
            case ReplayRuntime::Stage::PlaybackLoading:
                return "Loading replay";
            case ReplayRuntime::Stage::PlaybackPlaying:
                return "Playing";
            case ReplayRuntime::Stage::PlaybackPaused:
                return "Paused";
            case ReplayRuntime::Stage::NoGame:
            default:
                return "Waiting for Paladins";
        }
    }

    const char* LoadDetail(const ReplayRuntime::LoadPhase phase) {
        switch (phase) {
            case ReplayRuntime::LoadPhase::WaitingForStream:
                return "Downloading the start of the stream";
            case ReplayRuntime::LoadPhase::Travelling:
                return "Leaving the menu and opening the file";
            case ReplayRuntime::LoadPhase::WorldReady:
                return "The map is loaded, setting up the camera";
            case ReplayRuntime::LoadPhase::Stabilising:
                return "The camera is ready, waiting for it to settle";
            case ReplayRuntime::LoadPhase::Ready:
            case ReplayRuntime::LoadPhase::None:
            default:
                return "Getting ready to play";
        }
    }

    Tone StageTone(const ReplayRuntime::Stage stage) {
        switch (stage) {
            case ReplayRuntime::Stage::Recording:
                return Tone::Danger;
            case ReplayRuntime::Stage::PlaybackPlaying:
                return Tone::Info;
            case ReplayRuntime::Stage::PlaybackPaused:
                return Tone::Warning;
            case ReplayRuntime::Stage::PlaybackLoading:
                return Tone::Accent;
            case ReplayRuntime::Stage::Lobby:
            case ReplayRuntime::Stage::MatchLive:
                return Tone::Success;
            case ReplayRuntime::Stage::NoGame:
            default:
                return Tone::Neutral;
        }
    }

    bool RingSwitch(const char* label, std::atomic_bool& value, const char* help) {
        bool plain = value.load(std::memory_order_acquire);
        if (!UiWidgets::RingSwitch(label, &plain, help)) return false;
        value.store(plain, std::memory_order_release);
        return true;
    }

    ImU32 Faded(const ImU32 color, const float opacity) {
        return UiColor::ScaleAlpha(color, ImGui::GetStyle().Alpha * opacity);
    }

    float SmallSize() {
        return std::round(ImGui::GetFontSize() * 0.86f);
    }

    float TextWidth(const char* text, const TextStyle& style) {
        const ScopedFont font(style);
        return ImGui::CalcTextSize(text).x;
    }

    bool TextLine(const ImVec2& position, const float right, const char* text, const TextStyle& style) {
        if (right <= position.x) return true;
        const ScopedFont font(style);
        const ImVec2 size = ImGui::CalcTextSize(text);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(style.color));
        // Letters such as "g" reach a little under the line.
        ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), position, ImVec2(right, position.y + size.y * 1.4f), right, text, nullptr, &size);
        ImGui::PopStyleColor();
        return position.x + size.x > right;
    }

    void Dot(const ImVec2& center, const Tone tone, const bool pulse, const float opacity) {
        const float breathe = pulse ? 0.35f + 0.65f * (0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 3.0f)) : 1.0f;
        ImGui::GetWindowDrawList()->AddCircleFilled(center, std::round(ImGui::GetFontSize() * 0.25f), Faded(UiWidgets::ToneColor(tone), breathe * opacity), 16);
    }

    float DotIndent() {
        return UiWidgets::RingIndent();
    }

    float StateHeight() {
        return ImGui::GetFontSize() + 3.0f + SmallSize();
    }

    void State(const Tone tone, const char* text, const char* detail, const bool pulse, const char* tooltip) {
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float fontSize = ImGui::GetFontSize();
        const float right = origin.x + ImGui::GetContentRegionAvail().x;
        const float textX = origin.x + DotIndent();
        ImGui::Dummy(ImVec2(right - origin.x, StateHeight()));
        const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort);

        Dot(ImVec2(origin.x + std::round(fontSize * 0.42f), origin.y + std::round(fontSize * 0.55f)), tone, pulse);
        const bool alarming = tone == Tone::Danger && !pulse;
        const bool cut = TextLine(ImVec2(textX, origin.y), right, text, {alarming ? Palette::Danger : Palette::Text});
        const bool detailCut = detail && TextLine(ImVec2(textX, origin.y + fontSize + 3.0f), right, detail, {Palette::TextMuted, false, true});
        if (!hovered) return;
        if (tooltip && *tooltip)
            UiWidgets::Tooltip(tooltip);
        else if (cut)
            UiWidgets::Tooltip(text);
        else if (detailCut)
            UiWidgets::Tooltip(detail);
    }

    void Status(const Tone tone, const char* text, const char* detail, const bool pulse) {
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float fontSize = ImGui::GetFontSize();
        const ImGuiStyle& style = ImGui::GetStyle();
        const bool alarming = tone == Tone::Warning || tone == Tone::Danger;
        Dot(ImVec2(origin.x + std::round(fontSize * 0.42f), origin.y + std::round(fontSize * 0.55f)), tone, pulse);

        ImGui::Indent(DotIndent());
        ImGui::PushTextWrapPos(0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, detail ? 3.0f : style.ItemSpacing.y));
        ImGui::PushStyleColor(ImGuiCol_Text, alarming ? UiWidgets::ToneColor(tone) : Palette::Text);
        ImGui::TextUnformatted(text);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        if (detail) {
            const ScopedFont font({Palette::TextMuted, false, true});
            ImGui::PushStyleColor(ImGuiCol_Text, Palette::TextMuted);
            ImGui::TextUnformatted(detail);
            ImGui::PopStyleColor();
        }
        ImGui::PopTextWrapPos();
        ImGui::Unindent(DotIndent());
    }

    void PlayGlyph(const ImVec2& center, const float size, const ImU32 color) {
        // The triangle's weight lies left of its box, so it moves right a little.
        const float half = size * 0.5f;
        const float left = center.x - half * 0.62f;
        ImGui::GetWindowDrawList()->AddTriangleFilled(ImVec2(left, center.y - half), ImVec2(left + size * 0.86f, center.y), ImVec2(left, center.y + half), color);
    }

    bool Portrait(const ImVec2& position, const float size, const std::string& champion, const float opacity) {
        const ImTextureID portrait = champion.empty() ? ImTextureID_Invalid : ChampionPortraits::Get(champion);
        if (portrait == ImTextureID_Invalid) return false;
        ImGui::GetWindowDrawList()->AddImageRounded(portrait, position, ImVec2(position.x + size, position.y + size), ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), Faded(IM_COL32_WHITE, opacity), PortraitRounding(size));
        return true;
    }

    void PlayablePortrait(const ImVec2& position, const float size, const std::string& champion, const bool pointed, const float opacity) {
        const bool shown = Portrait(position, size, champion, pointed ? opacity * 0.4f : opacity);
        if (!shown) ImGui::GetWindowDrawList()->AddRectFilled(position, ImVec2(position.x + size, position.y + size), Faded(Palette::Fill, opacity), PortraitRounding(size));
        if (pointed || !shown) PlayGlyph(ImVec2(position.x + size * 0.5f, position.y + size * 0.5f), std::round(size * 0.4f), Faded(pointed ? Palette::Text : Palette::TextMuted, opacity));
    }

    bool BeginList(const char* id, const ImVec2& size) {
        const ImVec2 position = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(position.x - kRowInset, position.y));
        UiWidgets::PrepareSmoothScroll(id);
        const bool visible = ImGui::BeginChild(id, ImVec2(size.x + kRowInset * 2.0f, size.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
        UiWidgets::FinishSmoothScroll();
        ImGui::Indent(kRowInset);
        return visible;
    }

    void EndList() {
        ImGui::Dummy(ImVec2(0.0f, 0.0f));
        ImGui::Unindent(kRowInset);
        UiWidgets::ScrollAffordance();
        ImGui::EndChild();
    }

    float ListWidth(const float contentHeight) {
        const float width = ImGui::GetContentRegionAvail().x - kRowInset;
        return (std::max)(1.0f, contentHeight > ImGui::GetWindowSize().y ? width - kScrollRoom : width);
    }

    float RowHeight() {
        return std::round(ImGui::GetFontSize() * 2.7f);
    }

    float RowPortraitSize() {
        return std::round(ImGui::GetFontSize() * 1.95f);
    }

    Row BeginRow(const char* id, const ImVec2& size, const RowOptions& options) {
        Row row{ImFloor(ImGui::GetCursorScreenPos()), size};
        const ImRect bounds(ImVec2(row.position.x - kRowInset, row.position.y), ImVec2(row.position.x + size.x + kRowInset, row.position.y + size.y));
        const bool hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && bounds.Contains(ImGui::GetIO().MousePos);

        ImDrawList* const draw = ImGui::GetWindowDrawList();
        if (!options.first) draw->AddRectFilled(row.position, ImVec2(row.position.x + size.x, row.position.y + 1.0f), Faded(Palette::Divider));
        if (hovered || options.chosen) draw->AddRectFilled(ImVec2(bounds.Min.x, bounds.Min.y + 1.0f), bounds.Max, Faded(options.chosen ? Palette::Fill : Palette::BoxHover), OverlayMenuTheme::Metrics::ControlRounding);

        ImGui::SetCursorScreenPos(bounds.Min);
        ImGui::BeginDisabled(!options.enabled);
        row.pressed = ImGui::InvisibleButton(id, ImVec2(kRowInset + options.clickable, size.y));
        if (ImGui::IsItemActivated()) UiFeedback::Play(UiFeedback::Sound::Click);
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::RenderNavCursor(ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax()), ImGui::GetItemID());
        ImGui::EndDisabled();
        ImGui::SetCursorScreenPos(row.position);
        return row;
    }

    void EndRow(const Row& row, const float extra) {
        ImGui::SetCursorScreenPos(ImVec2(row.position.x, row.position.y + row.size.y + extra));
    }

    std::string FileSizeLabel(const std::uint64_t bytes) {
        constexpr double kKibibyte = 1024.0;
        constexpr double kMebibyte = kKibibyte * kKibibyte;

        char buffer[32]{};
        const double mebibytes = static_cast<double>(bytes) / kMebibyte;
        if (mebibytes >= 1.0) {
            sprintf_s(buffer, "%.1f MB", mebibytes);
        } else {
            sprintf_s(buffer, "%.0f KB", static_cast<double>(bytes) / kKibibyte);
        }
        return buffer;
    }

    std::string DurationLabel(const int seconds) {
        const int safe = seconds < 0 ? 0 : seconds;
        char buffer[32]{};
        if (safe >= 3600) {
            sprintf_s(buffer, "%d:%02d:%02d", safe / 3600, (safe / 60) % 60, safe % 60);
        } else {
            sprintf_s(buffer, "%d:%02d", safe / 60, safe % 60);
        }
        return buffer;
    }

    bool MatchesSearch(const std::string& text, const char* search) {
        if (!search || *search == '\0') return true;

        const std::string pattern(search);
        const auto match = std::search(text.begin(), text.end(), pattern.begin(), pattern.end(), [](const unsigned char a, const unsigned char b) { return std::tolower(a) == std::tolower(b); });
        return match != text.end();
    }
} // namespace ReplayUiTheme
