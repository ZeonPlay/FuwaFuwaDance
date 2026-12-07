// The editor's palette and sizes, in one place.
//
// Direction: a stage's control booth.  The chrome is quiet graphite with a
// faint ink tint (the app icon's tile is #1d1930); the lit stage, the 3D
// view, carries the colour.  One accent, the icon's coral #ff6f91, marks
// what matters: the primary action, the selection, the playhead and the
// keyframe diamonds (the icon cuts the same diamonds into its ribbon).
#pragma once

#include <imgui.h>

namespace mds::theme {

constexpr ImU32 Rgb(unsigned r, unsigned g, unsigned b, unsigned a = 255) { return IM_COL32(r, g, b, a); }
inline ImVec4 Vec(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

// Neutral ramp (dark), deepest to most raised.
constexpr ImU32 kDeep = Rgb(15, 15, 18);     // menu bar, title bars, rulers
constexpr ImU32 kPanel = Rgb(21, 21, 24);    // panel background
constexpr ImU32 kField = Rgb(28, 28, 32);    // inputs, popups, row stripe
constexpr ImU32 kRaised = Rgb(36, 36, 41);   // buttons, selected rows
constexpr ImU32 kHover = Rgb(44, 44, 50);
constexpr ImU32 kPressed = Rgb(53, 53, 60);
constexpr ImU32 kLine = Rgb(236, 236, 240, 20);   // hairline (text at 8 %)
constexpr ImU32 kGrid = Rgb(236, 236, 240, 12);   // grid lines inside tracks

// Text roles.
constexpr ImU32 kText = Rgb(236, 236, 239);
constexpr ImU32 kText2 = Rgb(163, 163, 171);
constexpr ImU32 kMuted = Rgb(133, 133, 141);

// The accent and its states; text on it is dark (contrast 7:1).
constexpr ImU32 kAccent = Rgb(255, 111, 145);
constexpr ImU32 kAccentHover = Rgb(255, 134, 163);
constexpr ImU32 kAccentPress = Rgb(232, 94, 128);
constexpr ImU32 kOnAccent = Rgb(26, 15, 20);

// Meaning only.  kChanged: edits not yet registered as keys.
constexpr ImU32 kChanged = Rgb(230, 165, 74);
constexpr ImU32 kGood = Rgb(76, 195, 138);
constexpr ImU32 kBad = Rgb(229, 72, 77);

// Axes (gizmo, curve handles): the usual X red, Y green, Z blue, toned.
constexpr ImU32 kAxisX = Rgb(229, 72, 77);
constexpr ImU32 kAxisY = Rgb(76, 195, 138);
constexpr ImU32 kAxisZ = Rgb(76, 141, 255);

// Type sizes (unscaled pixels).
constexpr float kFontBody = 15.0f;
constexpr float kFontMeta = 13.0f;

// Draws text at the meta size in the given colour.
inline void MetaText(ImU32 color, const char* text) {
    ImGui::PushFont(nullptr, kFontMeta);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

} // namespace mds::theme
