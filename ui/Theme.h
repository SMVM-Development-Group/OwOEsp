#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// ui/Theme.h — Glutenium-CSS-Palette
// Ein dunkler Slab, ein Akzent. Die Werte sind 1:1 aus GUI.css / HUD.css
// gezogen (Hex, nicht angenaehert): Fenster #101011, Sidebar #141415,
// Karten #19191B + #303033, Akzent #E45C69, HUD-Panel #19191C + #333337.
// 4 Themes, 1 lebender Akzent — Dark ist die CSS-Referenz.
// ─────────────────────────────────────────────────────────────────────────────
#include "pch.h"

namespace ui {

enum class Theme : int {
    Dark        = 0,
    Translucent = 1,
    Crimson     = 2,
    Midnight    = 3,
    Count       = 4,
};

const char* ThemeName(Theme theme);

struct Palette {
    // ── GUI.css ─────────────────────────────────────────────────────────────
    ImVec4 window;        // #101011  Fensterkoerper (Radius 6)
    ImVec4 sidebar;       // #141415  Sidebar
    ImVec4 card;          // #19191B  Karte/Panel
    ImVec4 cardHover;     // #1F1F22  Hover-Tint
    ImVec4 setting;       // #19191B  Settings-Panel
    ImVec4 settingHover;  // #1F1F22
    ImVec4 button;        // #242426  Choice-Chip aus
    ImVec4 buttonHover;   // #2C2C2F
    ImVec4 track;         // #353538  Slider-Track (3px)
    ImVec4 sidebarActive; // #302025  aktive Nav-Pill (Radius 4)
    ImVec4 border;        // #303033  Kartenkante (1px)
    ImVec4 borderStrong;  // #3C3C40
    ImVec4 divider;       // #303034  Trenner (1px)
    ImVec4 viewport;      // #121214  Preview-Viewport
    ImVec4 gridLine;      // #1C1C20  Preview-Raster
    ImVec4 handle;        // #F1D4D8  Slider-Handle (11px)
    ImVec4 toggleOff;     // #3C3C40  Toggle aus
    ImVec4 thumbOn;       // #36171D  Thumb an
    ImVec4 thumbOff;      // #96969C  Thumb aus
    ImVec4 keyChip;       // #303033  Hotkey-Chip (GUI)
    ImVec4 keyChipHud;    // #28282C  Key-Chip (HUD)

    // ── HUD.css ─────────────────────────────────────────────────────────────
    ImVec4 panel;         // #19191C  HUD-Panel
    ImVec4 panelBorder;   // #333337  HUD-Kante (1px)
    ImVec4 hudText;       // #E5E5E8
    ImVec4 hudSub;        // #99999F
    ImVec4 hudMicro;      // #727278

    // ── Akzent ──────────────────────────────────────────────────────────────
    ImVec4 accent;        // #E45C69
    ImVec4 accentSoft;    // 16% Alpha
    ImVec4 accentDim;     // Akzent * 0.7 (Hover-Border)
    ImVec4 accentDeep;    // #352126  Icon-Slab (32x32, Radius 8)
    ImVec4 accentPill;    // #302025  aktive Nav-Pill
    ImVec4 accentChip;    // #3A242A  Choice-Chip gewaehlt

    // ── Text ────────────────────────────────────────────────────────────────
    ImVec4 textBright;    // #E8E8EB
    ImVec4 text;          // #E8E8EB  Row-Label
    ImVec4 textDim;       // #929296  Nav / Sub
    ImVec4 textFaint;     // #75757B  Section-Label
    ImVec4 textMuted;     // #A0A0A5  Karten-Sub / kleine Labels
    ImVec4 textMicro;     // #727278  Caps-Micro
    ImVec4 textIndex;     // #818188  Karten-Index

    ImVec4 positive;
    ImVec4 warning;
    ImVec4 negative;

    ImVec4 shadow;
};

const Palette& Pal();

// Re-skinnt jede Flaeche auf einmal. Der Akzent bleibt erhalten.
void SetTheme(Theme theme);
Theme GetTheme();

// Der Akzent ist lebendig: Menue, HUD-Editor und Search bewegen sich mit.
void SetAccent(const ImVec4& accent);

/* Der Akzent, entlang der eigenen Achse verschoben statt auf eine andere
 * Hue. lightness < 1 -> Richtung Schwarz, > 1 -> Richtung Weiss. */
ImVec4 AccentShade(float lightness, float alpha = 1.0f);

// 5 geschichtete, weiche Schatten-Rects hinter einem abgerundeten Fenster.
void DrawWindowShadow(ImDrawList* dl, const ImVec2& min, const ImVec2& max,
                      float radius, float alpha);

}  // namespace ui
