#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// ui/Icons.h — Stroke-Icon-Set im 24x24-Designraster (lucide-Geometrie).
// Gezeichnet als Pfade über ImDrawList, damit die 1.333px-Linien aus GUI.css
// bei jedem Menü-Scale scharf bleiben (nanosvg rastert nur Fills).
// ─────────────────────────────────────────────────────────────────────────────
#include "pch.h"

namespace ui {
namespace icons {

enum Id : int {
    Grid = 0,      // 4 Felder — Workspace/UI
    Frame,         // Layout-Panel — HUD-Editor
    Crosshair,     // Combat
    Target,        // Präzision/Aim
    Eye,           // Visuals
    Globe,         // World
    Move,          // Movement (4-Wege-Pfeil)
    Backpack,      // Inventory
    Sliders,       // Einstellungen (Schieber)
    Gear,          // Settings/Zahnrad
    Search,
    File,          // Configs
    Activity,      // Watermark/Puls
    Bomb,
    Scissors,      // Defuse
    Spark,         // Burst / Stern
    Keyboard,
    Gauge,
    Flame,
    Zap,
    Users,         // Social
    Radar,
    Bell,
    Shield,
    Clock,
    Count
};

// Zentriert um `center`, Kantenlänge `size`. thickness <= 0 → 1.75/24 * size.
void Draw(ImDrawList* dl, Id id, const ImVec2& center, float size, ImU32 col,
          float thickness = 0.f);

// Top-Left-Variante (Icon-Box wie im CSS: 20x20 an x/y).
inline void DrawBox(ImDrawList* dl, Id id, const ImVec2& topLeft, float size,
                    ImU32 col, float thickness = 0.f) {
    Draw(dl, id, ImVec2(topLeft.x + size * 0.5f, topLeft.y + size * 0.5f), size,
         col, thickness);
}

}  // namespace icons
}  // namespace ui
