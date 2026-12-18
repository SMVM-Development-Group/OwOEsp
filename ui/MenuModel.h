#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// ui/MenuModel.h — statisches Feature-Modell (Kategorie → Modul → Settings)
// Ersetzt die alten Tab-Funktionen: Menu.cpp rendert generisch aus dieser
// Tabelle, die Suche filtert sie, der Grid-View zeigt Module als Karten.
// Alle Zeiger zeigen direkt auf g_cfg — kein zweiter State.
// ─────────────────────────────────────────────────────────────────────────────
#include "pch.h"
#include "Icons.h"
#include <vector>

namespace ui {

enum class SettingType : int { Bool, Float, Int, Choice, Color, Key, Text, Secret };

struct SettingDef {
    SettingType        type;
    const char*        label;
    void*              ptr;        // bool* / float* / int* / float[4]* / char*
    float              mn = 0.f, mx = 1.f;
    const char*        fmt = "%.1f";
    const char* const* options = nullptr; // Choice
    int                optCount = 0;
    int                keyTarget = 0;      // Key (1=triggerbot, 2=aim)
    int                textMax = 0;        // Text (Puffergroesse inkl. '\0')
};

struct ModuleDef {
    const char*              name;
    const char*              desc;
    bool*                    enabled;       // Master-Flag in g_cfg
    std::vector<SettingDef>  settings;
};

struct CategoryDef {
    const char*             name;
    icons::Id               icon;           // Stroke-Glyph (ui/Icons.h)
    std::vector<ModuleDef>  modules;
};

// Aufgebaut einmal in RegisterMenuModel() (idempotent).
const std::vector<CategoryDef>& MenuModel();
void RegisterMenuModel();

// Suche: flache Liste aller Settings mit Modul-Name (fuer den Search-View).
struct SearchHit {
    int cat, mod, set;
};
void SearchSettings(const char* query, std::vector<SearchHit>& out);

}  // namespace ui
