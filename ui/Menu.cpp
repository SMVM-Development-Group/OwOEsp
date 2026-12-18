#include "pch.h"
#include "Menu.h"
#include "MenuShared.h"
#include "MenuWidgets.h"
#include "MenuModel.h"
#include "MenuAssets.h"
#include "../Montserrat-Regular.h"
#include "../core/OffsetsUpdater.h"
#include "../core/OnlineConfigs.h"
#include <cctype>

// ─────────────────────────────────────────────────────────────────────────────
// ui/Menu.cpp — Glutenium-ClickGUI (Port von payload/src/ui/ClickGui.cpp)
// Fenster (1280x760 * Scale, Radius 18, 5-Layer-Schatten), Sidebar (Logo,
// Kategorien, Aktionen), scrollbares Modul-Karten-Grid, 360px-Settings-Panel
// das von rechts reinslidet, Suche als eigener View, HUD-Editor in
// Vollbreite, Configs-View. Alle Views laufen über die Tabelle in MenuModel.
// ─────────────────────────────────────────────────────────────────────────────

ImFont* g_fontIcon   = nullptr;
ImFont* g_fontBody   = nullptr;
ImFont* g_fontHeader = nullptr;

// Aus MenuWidgets (Design-px * Scale)
using ui::Px;

namespace ui {

// ── Views ────────────────────────────────────────────────────────────────────
enum class View : int { Modules, Search, HudEditor, Configs, Client };

static constexpr float kBodySize = 14.f;   // Design-px, * Scale beim Zeichnen
static constexpr float kDisplaySize = 18.f;

// Animations-/UI-Zustand (Menü ist exklusiv offen — globaler State ok)
namespace {
View   s_view       = View::Modules;
int    s_cat        = 0;            // aktive Kategorie
int    s_selected   = -1;           // Modul-Index (Settings-Panel offen)
float  s_alpha      = 0.f;          // Fenster-Open/Close
float  s_setScroll  = 0.f, s_setTarget = 0.f;
float  s_gridScroll = 0.f, s_gridTarget = 0.f;
float  s_hudScroll  = 0.f, s_hudTarget = 0.f;
float  s_cfgScroll  = 0.f, s_cfgTarget = 0.f;
char   s_query[64]  = {};
std::vector<SearchHit> s_hits;
bool   s_firstFrame = true;

ImVec2 s_winMin, s_winMax;           // Fenster-Rect (für Picker-Flip)
float  s_dt = 1.f / 60.f;

const float kFitMax = 1.0f;

float ScaleFit() {
    ImGuiIO& io = ImGui::GetIO();
    const float fbW = io.DisplaySize.x, fbH = io.DisplaySize.y;
    const float fit = fbW * 0.94f / layout::WinW < fbH * 0.94f / layout::WinH
                          ? fbW * 0.94f / layout::WinW
                          : fbH * 0.94f / layout::WinH;
    float s = g_cfg.menuScale * (fit < kFitMax ? fit : kFitMax);
    if (s < 0.3f) s = 0.3f;
    if (s > 2.5f) s = 2.5f;
    return s;
}

const CategoryDef* Cat(int i) {
    const std::vector<CategoryDef>& m = MenuModel();
    return i >= 0 && i < (int)m.size() ? &m[i] : nullptr;
}

void DrawWindow(ImDrawList* dl) {
    DrawWindowShadow(dl, s_winMin, s_winMax, Px(layout::WinRadius), s_alpha);
    Surface(dl, s_winMin, s_winMax, Px(layout::WinRadius), Pal().window);
}

// ── Sidebar ──────────────────────────────────────────────────────────────────
struct SideAction { const char* id; icons::Id icon; const char* label; View view; };
const SideAction kActions[] = {
    { "act_search", icons::Search,  "Suche",       View::Search },
    { "act_hud",    icons::Frame,   "HUD Editor",  View::HudEditor },
    { "act_cfg",    icons::File,    "Configs",     View::Configs },
    { "act_client", icons::Gear,    "Einstellungen", View::Client },
};

void RenderSidebar(ImDrawList* dl) {
    const Palette& pal = Pal();
    const float sx = s_winMin.x, sy = s_winMin.y;
    const float sideW = Px(layout::SidebarW);
    const float hairline = Px(1.f) > 1.f ? Px(1.f) : 1.f;

    // Sidebar #141415 — linke Fensterecken folgen dem r6 des Fensters.
    dl->AddRectFilled(ImVec2(sx, sy), ImVec2(sx + sideW, sy + Px(layout::WinH)),
                      ColU32(pal.sidebar), Px(layout::WinRadius), ImDrawFlags_RoundCornersLeft);

    // Logo 24/700 bei 23.5/27 — erster Buchstabe im Akzent, Rest #E8E8EB.
    ImFont* hf = g_fontHeader ? g_fontHeader : ImGui::GetFont();
    const char* kBrand = "PixelMommySense";
    const float logoSize = Px(24.f);
    const ImVec2 logoPos(sx + Px(layout::LogoX), sy + Px(layout::LogoY));
    const char first[2] = { kBrand[0], 0 };
    dl->AddText(hf, logoSize, logoPos, ColU32(pal.accent), first);
    const float firstW = hf->CalcTextSizeA(logoSize, FLT_MAX, 0.f, first).x;
    dl->AddText(hf, logoSize, ImVec2(logoPos.x + firstW, logoPos.y),
                ColU32(pal.textBright), kBrand + 1);

    // Divider 170x1 bei (24,110)
    dl->AddRectFilled(ImVec2(sx + Px(24.f), sy + Px(layout::SideDividerY)),
                      ImVec2(sx + Px(24.f) + Px(170.f), sy + Px(layout::SideDividerY) + hairline),
                      ColU32(pal.divider));

    // Section-Label 10/600 #75757B
    auto section = [&](const char* label, float y) {
        dl->AddText(g_fontBody, Px(10.f), ImVec2(sx + Px(24.f), y),
                    ColU32(pal.textFaint), label);
    };

    const float itemX = sx + Px(12.f);
    const float itemW = sideW - Px(24.f);
    const float pitch = Px(layout::SideItemH) + Px(layout::SideGap);

    float y = sy + Px(164.f);
    section("WORKSPACE", sy + Px(138.f));

    // Kategorien
    const std::vector<CategoryDef>& model = MenuModel();
    for (int i = 0; i < (int)model.size(); ++i) {
        bool active = (s_view == View::Modules || s_view == View::Search) && s_cat == i;
        if (SideItem(dl, model[i].name, ImVec2(itemX, y), itemW,
                     model[i].icon, model[i].name, active, s_dt)) {
            s_view = View::Modules;
            s_cat = i;
            s_selected = -1;
            s_gridTarget = 0.f;
            s_setTarget = 0.f;
        }
        y += pitch;
    }

    // SYSTEM-Label 16px unter der letzten Kategorie
    y += Px(16.f);
    section("SYSTEM", y);
    y += Px(26.f);

    // Aktionen
    for (const SideAction& a : kActions) {
        bool active = s_view == a.view;
        if (SideItem(dl, a.id, ImVec2(itemX, y), itemW, a.icon, a.label, active, s_dt)) {
            s_view = a.view;
            s_selected = -1;
            s_hudTarget = 0.f;
            s_cfgTarget = 0.f;
        }
        y += pitch;
    }

    // Version unten — 9/500 #75757B
    dl->AddText(g_fontBody, Px(9.f),
                ImVec2(sx + Px(24.f), s_winMax.y - Px(28.f)),
                ColU32(pal.textFaint), "PixelMommySense v1.0");
}

// ── Header über dem Grid (Kategorietitel + Info) ────────────────────────────
// Lokales min (Makro-Schatten von windows.h vermeiden)
namespace {
struct UiRect { ImVec2 mn, mx; bool Contains(const ImVec2& p) const {
    return p.x >= mn.x && p.x <= mx.x && p.y >= mn.y && p.y <= mx.y; } };
}

// Workspace-Header wie im CSS: 164px hoch, Titel 26/600 bei +57, Sub 12/400
// bei +96, Tab-Baseline #303034 bei +163, Akzent-Unterstrich 3px bei +161.
constexpr float kHeaderH = 164.f;

void RenderGridHeader(ImDrawList* dl, float x, float top, float w, const char* title,
                       const char* sub, bool titleUnderline = true) {
    const Palette& pal = Pal();
    const float hairline = Px(1.f) > 1.f ? Px(1.f) : 1.f;

    dl->AddText(g_fontHeader, Px(26.f), ImVec2(x + Px(22.5f), top + Px(57.f)),
                ColU32(pal.textBright), title);
    dl->AddText(g_fontBody, Px(12.f), ImVec2(x + Px(29.f), top + Px(96.f)),
                ColU32(pal.textDim), sub);

    dl->AddRectFilled(ImVec2(x, top + Px(163.f)), ImVec2(x + w, top + Px(163.f) + hairline),
                      ColU32(pal.divider));

    if (titleUnderline) {
        ImFont* hf = g_fontHeader ? g_fontHeader : ImGui::GetFont();
        const float titleW = hf->CalcTextSizeA(Px(26.f), FLT_MAX, 0.f, title).x + Px(12.f);
        dl->AddRectFilled(ImVec2(x + Px(22.5f), top + Px(161.f)),
                          ImVec2(x + Px(22.5f) + titleW, top + Px(164.f)),
                          ColU32(pal.accent), Px(1.f));
    }
}

// ── Module: Tabs oben, Master-Switch + Settings darunter (CSS-Referenz) ─────
// GUI.css: Modul-Reihe auf der Tab-Baseline (+163), darunter 660er
// "Visual settings"-Block mit Master-Switch (72px) und den Settings darunter.
static bool MouseHit(const ImVec2& mn, const ImVec2& mx) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.MousePos.x < mn.x || io.MousePos.x > mx.x) return false;
    if (io.MousePos.y < mn.y || io.MousePos.y > mx.y) return false;
    return ImGui::IsWindowHovered() && ImGui::IsMouseClicked(0);
}

void RenderModules(ImDrawList* dl, ImVec2 gmin, ImVec2 gmax) {
    const CategoryDef* c = Cat(s_cat);
    if (!c) return;
    const Palette& pal = Pal();
    const float pad = Px(layout::GridPad);
    const float contentX = gmin.x + pad;
    const float contentW = gmax.x - gmin.x - pad * 2.f;

    RenderGridHeader(dl, contentX, gmin.y, contentW, c->name,
                     "Modul wählen  •  Einstellungen darunter", false);

    const int count = (int)c->modules.size();
    if (count == 0) return;
    if (s_selected < 0 || s_selected >= count) s_selected = 0;

    // ── Modul-Tabs auf der Baseline (+163), aktiver Tab mit Akzent-Unterstrich
    const float baseY = gmin.y + Px(163.f);
    const float tabY  = baseY - Px(26.f);
    float tx = contentX;
    for (int i = 0; i < count; ++i) {
        const ModuleDef& md = c->modules[i];
        const float tw = MeasureText(md.name, 12.f);
        const ImVec2 hitMin(tx - Px(8.f), tabY - Px(6.f));
        const ImVec2 hitMax(tx + tw + Px(8.f), baseY + Px(2.f));
        const ImGuiIO& io = ImGui::GetIO();
        const bool hov = io.MousePos.x >= hitMin.x && io.MousePos.x <= hitMax.x &&
                         io.MousePos.y >= hitMin.y && io.MousePos.y <= hitMax.y;
        const bool act = (i == s_selected);

        ImU32 col = act ? ColU32(pal.textBright)
                        : ColU32(hov ? Mix(pal.textDim, pal.textBright, 0.45f) : pal.textDim);
        dl->AddText(g_fontBody, Px(12.f), ImVec2(tx, tabY), col, md.name);

        if (act)
            dl->AddRectFilled(ImVec2(tx, baseY - Px(3.f)),
                              ImVec2(tx + tw + Px(6.f), baseY), ColU32(pal.accent), Px(1.f));
        else if (hov)
            dl->AddRectFilled(ImVec2(tx, baseY - Px(1.f)),
                              ImVec2(tx + tw + Px(6.f), baseY), ColU32(pal.border));

        if (MouseHit(hitMin, hitMax)) {
            s_selected = i;
            s_setTarget = 0.f;
        }
        tx += tw + Px(28.f);
    }

    // ── Master-Switch (660x72) + Settings darunter ─────────────────────────
    ModuleDef& md = const_cast<CategoryDef*>(c)->modules[s_selected];
    const float panelW = Px(660.f);
    const float panelY = gmin.y + Px(kHeaderH) + Px(20.f);

    char mid[96];
    snprintf(mid, sizeof(mid), "master_%s", md.name);
    MasterCard(dl, mid, ImVec2(contentX, panelY), panelW, md.name, md.desc,
               md.enabled, s_dt, c->icon);

    // CSS "Visual settings": 660x650 ab +184 — die Liste endet mit dem Block,
    // nicht mit dem Fensterrand.
    const float listTop = panelY + Px(72.f) + Px(18.f);
    float listBottom = panelY + Px(650.f);
    if (listBottom > gmax.y - Px(16.f)) listBottom = gmax.y - Px(16.f);
    const float listH   = listBottom - listTop;
    const float rowPitch = Px(layout::SettingH) + Px(layout::SettingGap);
    const float contentH = (float)md.settings.size() * rowPitch;
    const float maxScroll = contentH - listH > 0.f ? contentH - listH : 0.f;
    s_setTarget = s_setTarget < -maxScroll ? -maxScroll : (s_setTarget > 0.f ? 0.f : s_setTarget);
    s_setScroll = Approach(s_setScroll, s_setTarget, 14.f, s_dt);

    ImGuiIO& io = ImGui::GetIO();
    if (io.MousePos.x >= gmin.x && io.MousePos.x <= gmax.x &&
        io.MousePos.y >= gmin.y && io.MousePos.y <= gmax.y && io.MouseWheel != 0.f)
        s_setTarget += io.MouseWheel * Px(48.f);

    dl->PushClipRect(ImVec2(contentX, listTop - Px(8.f)),
                     ImVec2(contentX + panelW, listBottom), true);

    const float hairline = Px(1.f) > 1.f ? Px(1.f) : 1.f;
    float cy = listTop + s_setScroll;
    for (size_t si = 0; si < md.settings.size(); ++si) {
        const SettingDef& s = md.settings[si];
        // Divider zwischen den Gruppen (CSS "Divider" 1px #303034).
        if (si > 0)
            dl->AddRectFilled(ImVec2(contentX, cy - Px(1.f)),
                              ImVec2(contentX + panelW, cy - Px(1.f) + hairline),
                              ColU32(ImVec4(pal.divider.x, pal.divider.y, pal.divider.z,
                                             pal.divider.w * 0.55f)));
        if (cy + Px(layout::SettingH) >= listTop - Px(8.f) && cy <= listBottom) {
            char id[96];
            snprintf(id, sizeof(id), "set_%s_%s", md.name, s.label);
            switch (s.type) {
            case SettingType::Bool:
                BoolRow(dl, id, ImVec2(contentX, cy), panelW, s.label, (bool*)s.ptr, s_dt);
                break;
            case SettingType::Float:
                SliderRow(dl, id, ImVec2(contentX, cy), panelW, s.label,
                          (float*)s.ptr, s.mn, s.mx, s.fmt, s_dt);
                break;
            case SettingType::Int:
                SliderRowInt(dl, id, ImVec2(contentX, cy), panelW, s.label,
                             (int*)s.ptr, (int)s.mn, (int)s.mx, s.fmt, s_dt);
                break;
            case SettingType::Choice:
                ChoiceRow(dl, id, ImVec2(contentX, cy), panelW, s.label,
                          (int*)s.ptr, s.options, s.optCount, s_dt);
                break;
            case SettingType::Color: {
                float* col4 = (float*)s.ptr;
                ColorRow(dl, id, ImVec2(contentX, cy), panelW, s.label, col4, s_dt);
                break;
            }
            case SettingType::Key:
                KeyRow(dl, id, ImVec2(contentX, cy), panelW, s.label,
                       (int*)s.ptr, s.keyTarget, s_dt);
                break;
            case SettingType::Text:
                TextRow(dl, id, ImVec2(contentX, cy), panelW, s.label,
                        (char*)s.ptr, s.textMax, s_dt);
                break;
            case SettingType::Secret:
                SecretRow(dl, id, ImVec2(contentX, cy), panelW, s.label,
                          (char*)s.ptr, s.textMax, s_dt);
                break;
            }
        }
        cy += rowPitch;
    }

    // Color-Picker oben zeichnen (liegen ueber den Rows).
    cy = listTop + s_setScroll;
    for (const SettingDef& s : md.settings) {
        if (s.type == SettingType::Color) {
            char id[96];
            snprintf(id, sizeof(id), "set_%s_%s", md.name, s.label);
            float* col4 = (float*)s.ptr;
            const ImVec2 anchor(contentX + panelW - Px(layout::RowPadX) - Px(17.f),
                                cy + Px(10.f));
            ColorPickerPopup(dl, id, anchor, contentX + panelW, col4, s_dt);
        }
        cy += rowPitch;
    }

    dl->PopClipRect();
}

// ── Search-View ──────────────────────────────────────────────────────────────
void RenderSearch(ImDrawList* dl, ImVec2 gmin, ImVec2 gmax) {
    const float pad = Px(layout::GridPad);
    const float areaW = (gmax.x - gmin.x) - pad * 2.f;
    const Palette& pal = Pal();

    RenderGridHeader(dl, gmin.x + pad, gmin.y, areaW, "Suche",
                     "Einstellungen über alle Module filtern");

    // Eingabefeld oben (ImGui-native, im CSS-Chip-Look gestylt)
    const float inputTop = gmin.y + Px(kHeaderH) + Px(20.f);
    ImGui::SetCursorScreenPos(ImVec2(gmin.x + pad, inputTop));
    ImGui::PushItemWidth(areaW);
    ImGui::InputText("##searchquery", s_query, sizeof(s_query));
    ImGui::PopItemWidth();

    const float inputH = ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().FramePadding.y * 2.f;
    const float listTop = inputTop + inputH + Px(16.f);

    SearchSettings(s_query, s_hits);

    const float rowW = areaW;
    const float rowPitch = Px(layout::SettingH) + Px(layout::SettingGap);
    float totalH = (float)s_hits.size() * rowPitch + Px(4.f);
    const float listH = gmax.y - Px(8.f) - listTop;
    const float maxScroll = totalH - listH > 0.f ? totalH - listH : 0.f;
    s_gridTarget = s_gridTarget < -maxScroll ? -maxScroll : (s_gridTarget > 0.f ? 0.f : s_gridTarget);
    s_gridScroll = Approach(s_gridScroll, s_gridTarget, 14.f, s_dt);

    ImGuiIO& io = ImGui::GetIO();
    UiRect gr{ gmin, gmax };
    if (gr.Contains(io.MousePos) && io.MouseWheel != 0.f) s_gridTarget += io.MouseWheel * Px(48.f);

    // Eine Karte um die Trefferliste — Rows bleiben flach darin.
    const ImVec2 cmin(gmin.x + pad, listTop);
    const ImVec2 cmax(gmin.x + pad + areaW, gmax.y - Px(8.f));
    Surface(dl, cmin, cmax, Px(layout::CardRadius), pal.card);
    dl->AddRect(cmin, cmax, ColU32(pal.border), Px(layout::CardRadius), 0, Px(1.f));

    dl->PushClipRect(ImVec2(cmin.x + Px(1.f), cmin.y + Px(1.f)),
                     ImVec2(cmax.x - Px(1.f), cmax.y - Px(1.f)), true);
    const std::vector<CategoryDef>& model = MenuModel();
    const float innerX = cmin.x + Px(1.f);
    float cy = listTop + s_gridScroll;
    for (const SearchHit& h : s_hits) {
        if (cy + Px(layout::SettingH) < listTop || cy > cmax.y) {
            cy += rowPitch;
            continue;
        }
        const ModuleDef& md = model[h.cat].modules[h.mod];
        const SettingDef& s = md.settings[h.set];
        char id[128];
        snprintf(id, sizeof(id), "srch_%s_%s", md.name, s.label);

        // Modulname klein ueber der Row? Nein — Referenz zeigt flache Rows.
        switch (s.type) {
        case SettingType::Bool:
            BoolRow(dl, id, ImVec2(innerX, cy), rowW, s.label, (bool*)s.ptr, s_dt);
            break;
        case SettingType::Float:
            SliderRow(dl, id, ImVec2(innerX, cy), rowW, s.label,
                      (float*)s.ptr, s.mn, s.mx, s.fmt, s_dt);
            break;
        case SettingType::Int:
            SliderRowInt(dl, id, ImVec2(innerX, cy), rowW, s.label,
                         (int*)s.ptr, (int)s.mn, (int)s.mx, s.fmt, s_dt);
            break;
        case SettingType::Choice:
            ChoiceRow(dl, id, ImVec2(innerX, cy), rowW, s.label,
                      (int*)s.ptr, s.options, s.optCount, s_dt);
            break;
        case SettingType::Color:
            ColorRow(dl, id, ImVec2(innerX, cy), rowW, s.label, (float*)s.ptr, s_dt);
            break;
        case SettingType::Key:
            KeyRow(dl, id, ImVec2(innerX, cy), rowW, s.label,
                   (int*)s.ptr, s.keyTarget, s_dt);
            break;
        case SettingType::Text:
            TextRow(dl, id, ImVec2(innerX, cy), rowW, s.label,
                    (char*)s.ptr, s.textMax, s_dt);
            break;
        case SettingType::Secret:
            SecretRow(dl, id, ImVec2(innerX, cy), rowW, s.label,
                      (char*)s.ptr, s.textMax, s_dt);
            break;
        }
        cy += rowPitch;
    }
    if (s_hits.empty() && s_query[0]) {
        dl->AddText(g_fontBody, Px(12.f), ImVec2(innerX + Px(layout::RowPadX), listTop),
                    ColU32(Pal().textDim), "Keine Einstellungen gefunden.");
    }
    dl->PopClipRect();
}

// ── HUD-Editor (Vollbreite, wie der alte Tab F) ─────────────────────────────
void RenderHudEditor(ImDrawList* dl, ImVec2 gmin, ImVec2 gmax) {
    RenderGridHeader(dl, gmin.x + Px(layout::GridPad), gmin.y,
                     gmax.x - gmin.x - Px(layout::GridPad) * 2.f,
                     "HUD Editor", "Elemente ziehen — Positionen landen in der Config");
    const float headerH = Px(kHeaderH);

    const float pad = Px(layout::GridPad);
    const float ctrlW = Px(220.f);
    const float listTop = gmin.y + headerH + Px(20.f);
    const float areaH = gmax.y - listTop;

    // Steuerleiste links (scrollbar)
    float contentH = Px(300.f);
    const float maxScroll = contentH - areaH > 0.f ? contentH - areaH : 0.f;
    s_hudTarget = s_hudTarget < -maxScroll ? -maxScroll : (s_hudTarget > 0.f ? 0.f : s_hudTarget);
    s_hudScroll = Approach(s_hudScroll, s_hudTarget, 14.f, s_dt);
    ImGuiIO& io = ImGui::GetIO();
    UiRect cr{ ImVec2(gmin.x, listTop), ImVec2(gmin.x + pad + ctrlW, gmax.y) };
    if (cr.Contains(io.MousePos) && io.MouseWheel != 0.f) s_hudTarget += io.MouseWheel * Px(48.f);

    dl->PushClipRect(ImVec2(gmin.x, listTop), gmax, true);
    float y = listTop + s_hudScroll;
    const float rowW = ctrlW;

    // Offsets-Anzeige
    char buf[128];
    snprintf(buf, sizeof(buf), "X: %.0f  Y: %.0f", g_cfg.nameOffsetX, g_cfg.nameOffsetY);
    dl->AddText(g_fontBody, Px(13.f), ImVec2(gmin.x + pad, y), ColU32(Pal().textDim), buf);
    y += Px(24.f);

    if (PillButton(dl, "hud_reset", ImVec2(gmin.x + pad, y), rowW - Px(10.f), Px(30.f), "Reset", s_dt)) {
        g_cfg.nameOffsetX = 0.f;       g_cfg.nameOffsetY = -15.f;
        g_cfg.healthBarOffsetX = -7.f; g_cfg.healthBarOffsetY = 0.f;
        g_cfg.weaponIconOffsetX = 0.f; g_cfg.weaponIconOffsetY = 2.f;
        g_cfg.distanceOffsetX = 0.f;   g_cfg.distanceOffsetY = -30.f;
    }
    y += Px(38.f);

    if (PillButton(dl, "hud_upd", ImVec2(gmin.x + pad, y), rowW - Px(10.f), Px(30.f),
                   "Offsets aktualisieren", s_dt)) {
        offsetsupdater::StartAutoRefresh();
    }
    y += Px(38.f);

    // Status (mit Dump-Stand — bei CS2-Update sofort sichtbar ob a2x aktuell ist)
    {
        int ost = offsetsupdater::Status();
        char stbuf[96];
        const char* txt = nullptr;
        if (ost == 1) txt = "Update läuft ...";
        else if (ost == 2) {
            snprintf(stbuf, sizeof(stbuf), "OK — Dump %s (%d Werte)",
                     offsetsupdater::DumpDate(), offsetsupdater::AppliedCount());
            txt = stbuf;
        }
        else if (ost == 3) txt = "Fehler — offline?";
        else txt = "Noch nicht geprüft";
        ImU32 col = ost == 2 ? ColU32(Pal().positive) : ColU32(Pal().textDim);
        dl->AddText(g_fontBody, Px(13.f), ImVec2(gmin.x + pad, y), col, txt);
        y += Px(24.f);
    }

    // HUD-Canvas rechts (Stick-Figur + draggable Elemente) — Port des alten Codes
    const float canvasX = gmin.x + pad + ctrlW + Px(24.f);
    const float canvasW = gmax.x - pad - canvasX;
    const ImVec2 cmin(canvasX, listTop);
    const ImVec2 cmax(gmax.x - pad, gmax.y - Px(8.f));

    // Preview-Viewport wie im CSS: #121214 r4, Raster #1C1C20, Akzent-Ecke.
    Surface(dl, cmin, cmax, Px(layout::CardRadius), Pal().viewport);
    {
        const float step = Px(26.f);
        for (float gx = cmin.x + step; gx < cmax.x; gx += step)
            dl->AddLine(ImVec2(gx, cmin.y), ImVec2(gx, cmax.y), ColU32(Pal().gridLine), Px(1.f));
        for (float gy = cmin.y + step; gy < cmax.y; gy += step)
            dl->AddLine(ImVec2(cmin.x, gy), ImVec2(cmax.x, gy), ColU32(Pal().gridLine), Px(1.f));
    }
    dl->AddRect(cmin, cmax, ColU32(Pal().border), Px(layout::CardRadius), 0, Px(1.f));
    {
        const ImU32 accent = ColU32(Pal().accent);
        const float arm = Px(14.f), t = Px(1.5f);
        dl->AddLine(ImVec2(cmin.x, cmin.y), ImVec2(cmin.x + arm, cmin.y), accent, t);
        dl->AddLine(ImVec2(cmin.x, cmin.y), ImVec2(cmin.x, cmin.y + arm), accent, t);
        dl->AddLine(ImVec2(cmax.x, cmax.y), ImVec2(cmax.x - arm, cmax.y), accent, t);
        dl->AddLine(ImVec2(cmax.x, cmax.y), ImVec2(cmax.x, cmax.y - arm), accent, t);
    }

    const ImU32 stick = ColU32(Pal().textMuted);

    float cx = (cmin.x + cmax.x) * 0.5f;
    float cyy = (cmin.y + cmax.y) * 0.5f;
    float bodyH = Px(150.f);
    float bodyW = bodyH * 0.4f;
    float headR = bodyH * 0.2f;
    float headY = cyy - bodyH * 0.5f - headR;

    dl->AddCircleFilled(ImVec2(cx, headY), headR, stick, 24);
    dl->AddLine(ImVec2(cx, headY + headR), ImVec2(cx, headY + headR + bodyH), stick, Px(2.f));
    float armY = headY + headR + bodyH * 0.35f;
    dl->AddLine(ImVec2(cx - bodyW, armY), ImVec2(cx + bodyW, armY), stick, Px(2.f));
    float legSpread = bodyW * 1.2f;
    float bodyBot = headY + headR + bodyH;
    dl->AddLine(ImVec2(cx, bodyBot), ImVec2(cx - legSpread, bodyBot + bodyH * 0.4f), stick, Px(2.f));
    dl->AddLine(ImVec2(cx, bodyBot), ImVec2(cx + legSpread, bodyBot + bodyH * 0.4f), stick, Px(2.f));

    float boxL = cx - bodyW * 1.6f, boxR = cx + bodyW * 1.6f;
    float boxT = headY - headR - Px(8.f), boxB = bodyBot + bodyH * 0.4f + Px(8.f);
    dl->AddRect(ImVec2(boxL, boxT), ImVec2(boxR, boxB), IM_COL32(255, 255, 255, 60), 0.f, 0, Px(1.f));

    // Draggable Elemente (Name/HP/Waffe/Distanz) — gleiche Mechanik wie vorher
    static int dragTarget = -1;
    static float dragOffX = 0.f, dragOffY = 0.f;
    ImVec2 mp = io.MousePos;
    bool canvasHovered = mp.x >= cmin.x && mp.x <= cmax.x && mp.y >= cmin.y && mp.y <= cmax.y;

    auto inRect = [&](float x, float yy, float w, float h) {
        return mp.x >= x - w * 0.5f && mp.x <= x + w * 0.5f && mp.y >= yy - 2.f && mp.y <= yy + h;
    };

    auto nameBox = [&]() { return ImVec2(boxL + (boxR - boxL) * 0.5f + g_cfg.nameOffsetX, boxT + g_cfg.nameOffsetY); };
    auto hpBox   = [&]() { return ImVec2(boxL + g_cfg.healthBarOffsetX, boxT + g_cfg.healthBarOffsetY); };
    auto wpBox   = [&]() { return ImVec2(boxL + (boxR - boxL) * 0.5f + g_cfg.weaponIconOffsetX - 10.f, boxB + g_cfg.weaponIconOffsetY); };
    auto distBox = [&]() { return ImVec2(boxL + (boxR - boxL) * 0.5f + g_cfg.distanceOffsetX, boxT + g_cfg.distanceOffsetY); };

    int hovered = -1;
    if (canvasHovered) {
        ImVec2 p;
        p = nameBox(); if (inRect(p.x, p.y, Px(60.f), Px(16.f))) hovered = 0;
        p = hpBox();   if (inRect(p.x, p.y, Px(16.f), (boxB - boxT) * 0.7f)) hovered = 1;
        p = wpBox();   if (inRect(p.x + Px(10.f), p.y, Px(24.f), Px(24.f))) hovered = 2;
        p = distBox(); if (inRect(p.x, p.y, Px(40.f), Px(16.f))) hovered = 3;
    }

    if (canvasHovered && io.MouseClicked[0] && hovered >= 0 && !g_keyBinding) {
        dragTarget = hovered; dragOffX = 0.f; dragOffY = 0.f;
        g_hudDragTarget = hovered;
    }
    if (!io.MouseDown[0]) {
        if (dragTarget >= 0) {
            float* ox = nullptr; float* oy = nullptr;
            if (dragTarget == 0) { ox = &g_cfg.nameOffsetX; oy = &g_cfg.nameOffsetY; }
            else if (dragTarget == 1) { ox = &g_cfg.healthBarOffsetX; oy = &g_cfg.healthBarOffsetY; }
            else if (dragTarget == 2) { ox = &g_cfg.weaponIconOffsetX; oy = &g_cfg.weaponIconOffsetY; }
            else if (dragTarget == 3) { ox = &g_cfg.distanceOffsetX; oy = &g_cfg.distanceOffsetY; }
            if (ox) { *ox += dragOffX; *oy += dragOffY; }
        }
        dragTarget = -1; g_hudDragTarget = -1; dragOffX = 0.f; dragOffY = 0.f;
    } else if (dragTarget >= 0) {
        dragOffX += io.MouseDelta.x; dragOffY += io.MouseDelta.y;
    }

    auto disp = [&](int e) -> ImVec2 {
        return dragTarget == e ? ImVec2(dragOffX, dragOffY) : ImVec2(0.f, 0.f);
    };
    auto drawBox = [&](int e, ImVec2 a, ImVec2 b) {
        if (dragTarget == e || hovered == e)
            dl->AddRect(a, b, dragTarget == e ? IM_COL32(255, 200, 50, 255) : IM_COL32(255, 255, 255, 80), Px(2.f), 0, Px(1.f));
    };

    // Name
    {
        ImVec2 p = nameBox() + disp(0);
        dl->AddText(g_fontBody, Px(13.f), ImVec2(p.x + 1.f, p.y + 1.f), IM_COL32(0, 0, 0, 180), "Player");
        dl->AddText(g_fontBody, Px(13.f), p, IM_COL32(230, 230, 240, 235), "Player");
        drawBox(0, ImVec2(p.x - Px(32.f), p.y - 2.f), ImVec2(p.x + Px(32.f), p.y + Px(16.f)));
    }
    // Healthbar
    {
        ImVec2 p = hpBox() + disp(1);
        float hpH = (boxB - boxT) * 0.7f;
        dl->AddRectFilled(ImVec2(p.x, p.y), ImVec2(p.x + Px(4.f), p.y + hpH), IM_COL32(80, 200, 90, 220), Px(2.f));
        drawBox(1, ImVec2(p.x - Px(6.f), p.y), ImVec2(p.x + Px(10.f), p.y + hpH));
    }
    // Waffe
    {
        ImVec2 p = wpBox() + disp(2);
        dl->AddRectFilled(p, ImVec2(p.x + Px(20.f), p.y + Px(22.f)), IM_COL32(90, 110, 255, 180), Px(2.f));
        dl->AddText(g_fontBody, Px(11.f), ImVec2(p.x + Px(4.f), p.y + Px(4.f)), IM_COL32(220, 220, 235, 230), "AK");
        drawBox(2, ImVec2(p.x - Px(4.f), p.y - 2.f), ImVec2(p.x + Px(24.f), p.y + Px(24.f)));
    }
    // Distanz
    {
        ImVec2 p = distBox() + disp(3);
        dl->AddText(g_fontBody, Px(13.f), ImVec2(p.x + 1.f, p.y + 1.f), IM_COL32(0, 0, 0, 180), "12m");
        dl->AddText(g_fontBody, Px(13.f), p, IM_COL32(220, 220, 235, 230), "12m");
        drawBox(3, ImVec2(p.x - Px(20.f), p.y - 2.f), ImVec2(p.x + Px(20.f), p.y + Px(16.f)));
    }

    dl->PopClipRect();
}

// ── Configs-View ─────────────────────────────────────────────────────────────
// Slots in configs/*.cfg: Name eingeben + Speichern, Liste wählen + Laden /
// Löschen / Exportieren, Import über Datei-Dialog, Ordner öffnen.
// PixelMommySense.cfg bleibt Autoload beim Start + Autosave beim Beenden.
void RenderConfigs(ImDrawList* dl, ImVec2 gmin, ImVec2 gmax) {
    RenderGridHeader(dl, gmin.x + Px(layout::GridPad), gmin.y,
                     gmax.x - gmin.x - Px(layout::GridPad) * 2.f,
                     "Configs", "Slots in configs/ — Autoload: PixelMommySense.cfg");
    const float headerH = Px(kHeaderH);
    const float pad = Px(layout::GridPad);
    const float listW = (gmax.x - gmin.x) - pad * 2.f;
    float y = gmin.y + headerH + Px(24.f);

    static char s_name[33] = {};
    static int s_sel = -1;
    static std::vector<std::string> s_list;
    static char s_status[128] = {};
    static bool s_needRefresh = true;

    if (s_needRefresh) {
        ListConfigs(s_list);
        if (s_sel >= (int)s_list.size()) s_sel = -1;
        s_needRefresh = false;
    }

    auto setStatus = [&](const char* txt) {
        snprintf(s_status, sizeof(s_status), "%s", txt);
    };

    // ── Online-Configs (GitHub-Repo configs/): Liste beim Oeffnen des Tabs
    // automatisch holen; Klick = Download nach configs/ + sofort laden. ────
    OnlineConfigs::EnsureStarted();
    {
        std::string done;
        const int dr = OnlineConfigs::TakeDownloadResult(done);
        if (dr == 1) {
            if (LoadConfigByName(done.c_str())) {
                ApplyMenuThemeFromConfig();
                snprintf(s_name, sizeof(s_name), "%s", done.c_str());
                setStatus("Online-Config geladen.");
            } else {
                setStatus("Online-Config: Laden fehlgeschlagen.");
            }
            s_needRefresh = true;
        } else if (dr == 2) {
            snprintf(s_status, sizeof(s_status), "Online-Download fehlgeschlagen (%s).", done.c_str());
        }
    }

    // Namensfeld
    ImGui::SetCursorScreenPos(ImVec2(gmin.x + pad, y));
    ImGui::PushItemWidth(listW);
    ImGui::InputText("##cfgname", s_name, sizeof(s_name));
    ImGui::PopItemWidth();
    y += ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().FramePadding.y * 2.f + Px(12.f);

    // Aktionsreihe
    const float bw = (listW - Px(12.f) * 2.f) / 3.f;
    ImGui::SetCursorScreenPos(ImVec2(gmin.x + pad, y));
    if (ImGui::Button("Speichern", ImVec2(bw, Px(32.f)))) {
        if (SaveConfigAs(s_name[0] ? s_name : "default")) {
            setStatus("Gespeichert.");
            s_needRefresh = true;
        } else setStatus("Speichern fehlgeschlagen (Name?).");
    }
    ImGui::SameLine(0.f, Px(12.f));
    if (ImGui::Button("Laden", ImVec2(bw, Px(32.f)))) {
        const char* target = s_sel >= 0 && s_sel < (int)s_list.size()
            ? s_list[s_sel].c_str() : (s_name[0] ? s_name : nullptr);
        if (target && LoadConfigByName(target)) {
            ApplyMenuThemeFromConfig();
            snprintf(s_name, sizeof(s_name), "%s", target);
            setStatus("Geladen.");
        } else setStatus("Laden fehlgeschlagen.");
    }
    ImGui::SameLine(0.f, Px(12.f));
    if (ImGui::Button("Löschen", ImVec2(bw, Px(32.f)))) {
        if (s_sel >= 0 && s_sel < (int)s_list.size() && DeleteConfig(s_list[s_sel].c_str())) {
            s_sel = -1;
            s_needRefresh = true;
            setStatus("Gelöscht.");
        } else setStatus("Nichts gewählt.");
    }
    y += Px(32.f) + Px(12.f);

    // Zweite Reihe: Import / Export / Ordner / Refresh
    ImGui::SetCursorScreenPos(ImVec2(gmin.x + pad, y));
    if (ImGui::Button("Import", ImVec2(bw, Px(32.f)))) {
        if (ImportConfig()) { s_needRefresh = true; setStatus("Importiert."); }
        else setStatus("Import abgebrochen.");
    }
    ImGui::SameLine(0.f, Px(12.f));
    if (ImGui::Button("Export", ImVec2(bw, Px(32.f)))) {
        const char* target = s_sel >= 0 && s_sel < (int)s_list.size()
            ? s_list[s_sel].c_str() : (s_name[0] ? s_name : nullptr);
        if (target && ExportConfig(target)) setStatus("Exportiert.");
        else setStatus("Export abgebrochen.");
    }
    ImGui::SameLine(0.f, Px(12.f));
    if (ImGui::Button("Ordner", ImVec2(bw, Px(32.f)))) {
        OpenConfigsFolder();
        setStatus("Ordner geöffnet.");
    }
    y += Px(32.f) + Px(12.f);
    if (PillButton(dl, "cfg_refresh", ImVec2(gmin.x + pad, y), Px(180.f), Px(30.f),
                   "Aktualisieren", s_dt)) {
        s_needRefresh = true;
        setStatus("Liste aktualisiert.");
    }
    y += Px(30.f) + Px(8.f);

    if (s_status[0]) {
        dl->AddText(g_fontBody, Px(13.f), ImVec2(gmin.x + pad, y),
                    ColU32(Pal().textDim), s_status);
        y += Px(22.f);
    }

    // ── Listen: links lokale Slots, rechts Online-Configs (GitHub) ─────────
    const float colGap = Px(16.f);
    const float colW = (listW - colGap) * 0.5f;
    const float lx = gmin.x + pad;
    const float rx = lx + colW + colGap;
    const float rowH = 30.f;
    const float listBottom = gmax.y - Px(8.f);

    // Links: lokale Slots
    dl->AddText(g_fontBody, Px(13.f), ImVec2(lx, y),
                ColU32(Pal().textDim), "Slots (Klick = wählen):");
    float ly = y + Px(22.f);
    for (int i = 0; i < (int)s_list.size(); i++) {
        if (ly + rowH > listBottom) break;
        ImGui::SetCursorScreenPos(ImVec2(lx, ly));
        char label[64];
        snprintf(label, sizeof(label), "%s##cfg_%d", s_list[i].c_str(), i);
        if (ImGui::Selectable(label, s_sel == i, 0, ImVec2(colW, rowH))) {
            s_sel = i;
            snprintf(s_name, sizeof(s_name), "%s", s_list[i].c_str());
        }
        ly += rowH + 2.f;
    }
    if (s_list.empty()) {
        dl->AddText(g_fontBody, Px(13.f), ImVec2(lx, ly),
                    ColU32(Pal().textDim), "Keine Slots — Namen eingeben + Speichern.");
    }

    // Rechts: Online-Configs (Repo-Ordner configs/) — Klick = Download + Laden
    dl->AddText(g_fontBody, Px(13.f), ImVec2(rx, y),
                ColU32(Pal().textDim), "Online-Configs (Klick = laden):");
    {
        const float pillW = Px(170.f), pillH = Px(28.f);
        if (PillButton(dl, "cfg_online_refresh", ImVec2(rx + colW - pillW, y - Px(6.f)),
                       pillW, pillH, "Online neu laden", s_dt)) {
            OnlineConfigs::EnsureStarted(true);
            setStatus("Online-Liste wird neu geladen ...");
        }
    }
    float oy = y + Px(22.f);
    {
        const int st = OnlineConfigs::GetState();
        if (st == OnlineConfigs::Loading) {
            dl->AddText(g_fontBody, Px(13.f), ImVec2(rx, oy), ColU32(Pal().textDim),
                        "Lade Liste von GitHub ...");
            oy += Px(20.f);
        } else if (st == OnlineConfigs::Error) {
            std::string msg = "Fehler: " + OnlineConfigs::StatusText();
            dl->AddText(g_fontBody, Px(13.f), ImVec2(rx, oy),
                        IM_COL32(230, 120, 110, 255), msg.c_str());
            oy += Px(20.f);
        }
        if (OnlineConfigs::DownloadRunning()) {
            std::string msg = "Lade " + OnlineConfigs::DownloadFileName() + " ...";
            dl->AddText(g_fontBody, Px(13.f), ImVec2(rx, oy),
                        IM_COL32(240, 200, 120, 255), msg.c_str());
            oy += Px(20.f);
        }
    }
    {
        auto endsLocal = [&](const std::string& stem) {
            for (const auto& localName : s_list) {
                if (localName.size() != stem.size()) continue;
                bool eq = true;
                for (size_t k = 0; k < stem.size(); k++) {
                    if (tolower((unsigned char)localName[k]) != tolower((unsigned char)stem[k])) {
                        eq = false;
                        break;
                    }
                }
                if (eq) return true;
            }
            return false;
        };
        std::vector<std::string> online = OnlineConfigs::List();
        for (int i = 0; i < (int)online.size(); i++) {
            if (oy + rowH > listBottom) break;
            std::string stem = online[i];
            if (stem.size() > 4) stem.resize(stem.size() - 4);
            char label[128];
            snprintf(label, sizeof(label), "%s%s##onl_%d", stem.c_str(),
                     endsLocal(stem) ? "  (lokal)" : "", i);
            ImGui::SetCursorScreenPos(ImVec2(rx, oy));
            if (ImGui::Selectable(label, false, 0, ImVec2(colW, rowH))) {
                if (OnlineConfigs::StartDownload(online[i].c_str())) {
                    snprintf(s_status, sizeof(s_status), "Lade %s ...", stem.c_str());
                } else {
                    setStatus("Download laeuft bereits ...");
                }
            }
            oy += rowH + 2.f;
        }
        if (OnlineConfigs::GetState() == OnlineConfigs::Ready && online.empty()) {
            dl->AddText(g_fontBody, Px(13.f), ImVec2(rx, oy),
                        ColU32(Pal().textDim), "Keine Online-Configs im Repo.");
        }
    }
}

// ── Client-View (Theme/Akzent/Scale + Info) ─────────────────────────────────
void RenderClient(ImDrawList* dl, ImVec2 gmin, ImVec2 gmax) {
    const Palette& pal = Pal();
    const float pad = Px(layout::GridPad);
    const float cardW = Px(layout::CardW);

    RenderGridHeader(dl, gmin.x + pad, gmin.y,
                     gmax.x - gmin.x - pad * 2.f,
                     "Einstellungen", "Look & Feel des Menüs");

    // Eine Karte, flache Rows darin — GUI.css "Additional controls".
    const int rowCount = 10;
    const float rowPitch = Px(layout::SettingH);
    const float cardH = Px(75.f) + (float)rowCount * rowPitch + Px(8.f);
    const ImVec2 cmin(gmin.x + pad, gmin.y + Px(kHeaderH) + Px(20.f));
    const ImVec2 cmax(cmin.x + cardW, cmin.y + cardH);

    Surface(dl, cmin, cmax, Px(layout::CardRadius), pal.card);
    dl->AddRect(cmin, cmax, ColU32(pal.border), Px(layout::CardRadius), 0, Px(1.f));

    dl->AddText(g_fontBody, Px(14.f), ImVec2(cmin.x + Px(layout::RowPadX), cmin.y + Px(20.f)),
                ColU32(pal.textBright), "Darstellung");
    const float hairline = Px(1.f) > 1.f ? Px(1.f) : 1.f;
    dl->AddRectFilled(ImVec2(cmin.x + Px(layout::RowPadX), cmin.y + Px(55.f)),
                      ImVec2(cmax.x - Px(layout::RowPadX), cmin.y + Px(55.f) + hairline),
                      ColU32(pal.divider));

    const float innerX = cmin.x + Px(1.f);
    const float innerW = cardW - Px(2.f);
    float y = cmin.y + Px(75.f);

    // Theme-Choice
    static const char* kThemes[] = { "Dark", "Translucent", "Crimson", "Midnight" };
    int themeIdx = (int)g_cfg.menuTheme;
    if (ChoiceRow(dl, "client_theme", ImVec2(innerX, y), innerW, "Theme",
                  &themeIdx, kThemes, 4, s_dt)) {
        g_cfg.menuTheme = themeIdx;
        ApplyMenuThemeFromConfig();
    }
    y += rowPitch;

    // Akzent
    ColorRow(dl, "client_accent", ImVec2(innerX, y), innerW, "Akzentfarbe", g_cfg.menuAccent, s_dt);
    ColorPickerPopup(dl, "client_accent",
                     ImVec2(innerX + innerW - Px(layout::RowPadX) - Px(17.f), y + Px(10.f)),
                     gmax.x - Px(8.f), g_cfg.menuAccent, s_dt);
    // Akzent live anwenden (nur wenn sich was geaendert hat — billig genug)
    ApplyMenuThemeFromConfig();
    y += rowPitch;

    // Scale
    SliderRow(dl, "client_scale", ImVec2(innerX, y), innerW, "Menü-Scale",
              &g_cfg.menuScale, 0.5f, 2.f, "%.2fx", s_dt);
    y += rowPitch;

    // Overlay-Performance (Flip-Model + Waitable-Latency)
    BoolRow(dl, "client_vsync", ImVec2(innerX, y), innerW, "VSync (FPS-schonend)",
            &g_cfg.overlayVsync, s_dt);
    y += rowPitch;

    SliderRowInt(dl, "client_fps", ImVec2(innerX, y), innerW, "FPS-Limit (0 = Auto)",
                 &g_cfg.targetFps, 0, 240, "%d", s_dt);
    y += rowPitch;

    SliderRowInt(dl, "client_reader", ImVec2(innerX, y), innerW, "Reader-Hz (240 reicht)",
                 &g_cfg.readerHz, 60, 360, "%d Hz", s_dt);
    y += rowPitch;

    // Ein-Klick-Latenz-Modus: VSync aus (kein Present-Wait), Auto-FPS-Cap
    // (Refresh + 10%), Reader 240 Hz. Minimale Latenz ohne GPU-Spin.
    if (PillButton(dl, "client_latency", ImVec2(innerX + Px(layout::RowPadX), y + Px(5.f)),
                   innerW - Px(layout::RowPadX) * 2.f, Px(layout::ChipH),
                   "Latenz-Modus (VSync aus, Auto-FPS)", s_dt)) {
        g_cfg.overlayVsync = false;
        g_cfg.targetFps = 0;
        g_cfg.readerHz = 240;
        SaveConfig();
    }
    y += rowPitch;

    BoolRow(dl, "client_dcomp", ImVec2(innerX, y), innerW, "DComp/Flip + Waitable (Neustart!)",
            &g_cfg.overlayDcomp, s_dt);
    y += rowPitch;

    BoolRow(dl, "client_prof", ImVec2(innerX, y), innerW, "Profiler (Leistung)",
            &g_cfg.showProfiler, s_dt);
    y += rowPitch;

    BoolRow(dl, "client_dbg", ImVec2(innerX, y), innerW, "Debug-Log (Konsole, bremst!)",
            &g_cfg.debugLog, s_dt);

    // Info-Liste rechts neben der Karte — 11/400 #A0A0A5, Zeilen 20px.
    float iy = cmin.y + Px(24.f);
    const float ix = cmax.x + Px(32.f);
    const char* info[] = {
        "Render + Reader getrennt (Thread-Modell)",
        "DISCARD Swap (LWA_COLORKEY kompatibel)",
        "VSync an = kein Busy-Loop, DWM atmet",
        "DComp/Profiler-Umschalter brauchen ggf. Neustart",
    };
    for (const char* line : info) {
        dl->AddText(g_fontBody, Px(11.f), ImVec2(ix, iy), ColU32(pal.textMuted), line);
        iy += Px(20.f);
    }
}

// ── Haupt-Render ─────────────────────────────────────────────────────────────
} // namespace

} // namespace ui

// Global (Deklaration in Menu.h) — wendet Theme/Akzent aus der Config an.
void ApplyMenuThemeFromConfig() {
    ui::Theme t = ui::Theme::Dark;
    if (g_cfg.menuTheme >= 0 && g_cfg.menuTheme < (int)ui::Theme::Count)
        t = (ui::Theme)g_cfg.menuTheme;
    ui::SetTheme(t);
    ui::SetAccent(ImVec4(g_cfg.menuAccent[0], g_cfg.menuAccent[1],
                         g_cfg.menuAccent[2], 1.f));
}

// ── Init ─────────────────────────────────────────────────────────────────────
#ifdef _WIN32
void InitMenu(ID3D11Device* device) {
#else
void InitMenu() {
#endif
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 0.f; s.FrameRounding = 5.f;
    s.WindowBorderSize = 0.f; s.FrameBorderSize = 1.f; s.PopupBorderSize = 0.f;
    s.WindowPadding = ImVec2(0, 0);
    s.FramePadding = ImVec2(Px(8.f), Px(4.f));
    s.ItemSpacing = ImVec2(0, 0);
    s.ScrollbarSize = 0.f;
    s.TabBarOverlineSize = 0.f;

    // Eingebettete ImGui-Widgets (Suchfeld, Config-Name) im CSS-Chip-Look:
    // #242426 r5, 1px #303033, Text #E8E8EB.
    auto* c = s.Colors;
    c[ImGuiCol_FrameBg]         = ImVec4(0x24 / 255.f, 0x24 / 255.f, 0x26 / 255.f, 1.f);
    c[ImGuiCol_FrameBgHovered]  = ImVec4(0x2C / 255.f, 0x2C / 255.f, 0x2F / 255.f, 1.f);
    c[ImGuiCol_FrameBgActive]   = ImVec4(0x24 / 255.f, 0x24 / 255.f, 0x26 / 255.f, 1.f);
    c[ImGuiCol_Border]          = ImVec4(0x30 / 255.f, 0x30 / 255.f, 0x33 / 255.f, 1.f);
    c[ImGuiCol_Text]            = ImVec4(0xE8 / 255.f, 0xE8 / 255.f, 0xEB / 255.f, 1.f);
    c[ImGuiCol_TextDisabled]    = ImVec4(0x75 / 255.f, 0x75 / 255.f, 0x7B / 255.f, 1.f);
    c[ImGuiCol_TextSelectedBg]  = ImVec4(0xE4 / 255.f, 0x5C / 255.f, 0x69 / 255.f, 0.35f);
    c[ImGuiCol_Button]          = ImVec4(0x24 / 255.f, 0x24 / 255.f, 0x26 / 255.f, 1.f);
    c[ImGuiCol_ButtonHovered]   = ImVec4(0x2C / 255.f, 0x2C / 255.f, 0x2F / 255.f, 1.f);
    c[ImGuiCol_ButtonActive]    = ImVec4(0x3A / 255.f, 0x24 / 255.f, 0x2A / 255.f, 1.f);
    c[ImGuiCol_Header]          = ImVec4(0x30 / 255.f, 0x20 / 255.f, 0x25 / 255.f, 1.f);
    c[ImGuiCol_HeaderHovered]   = ImVec4(0x1F / 255.f, 0x1F / 255.f, 0x22 / 255.f, 1.f);
    c[ImGuiCol_HeaderActive]    = ImVec4(0x3A / 255.f, 0x24 / 255.f, 0x2A / 255.f, 1.f);

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    ImFontConfig fcfg;
    fcfg.FontDataOwnedByAtlas = false;
    // 2x Oversampling: TTF-Atlas in doppelter Auflösung -> ESP-Labels (12px
    // aus 16px-Font skaliert) bleiben glatt statt matschig.
    fcfg.OversampleH = 2;
    fcfg.OversampleV = 2;
    // Cyrillic-Ranges = Default + Umlaute (0x20-0xFF) + kyrillisch — deckt
    // alle deutschen Labels ab ("Groesse", "Staerke", "Zielhoehe", ...).
    const ImWchar* ranges = io.Fonts->GetGlyphRangesCyrillic();

    g_fontIcon   = io.Fonts->AddFontFromMemoryTTF((void*)Icons, sizeof(Icons), 18.f, &fcfg, ranges);
    g_fontHeader = io.Fonts->AddFontFromMemoryTTF((void*)LexendDeca, sizeof(LexendDeca), 28.f, &fcfg, ranges);
    g_fontBody   = io.Fonts->AddFontFromMemoryTTF((void*)Intermedium, sizeof(Intermedium), 16.f, &fcfg, ranges);
    io.FontDefault = g_fontBody;

#ifdef _WIN32
    LoadMenuAssets(device);
#else
    LoadMenuAssets();
#endif
    ui::RegisterMenuModel();
    ApplyMenuThemeFromConfig();
}

// ── RenderMenu ───────────────────────────────────────────────────────────────
void RenderMenu() {
    using namespace ui;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetIO().DisplaySize.x, ImGui::GetIO().DisplaySize.y),
                             ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.f);
    ImGuiWindowFlags wf = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoScrollbar
                        | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove
                        | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (!ImGui::Begin("##pms_gui", nullptr, wf)) {
        ImGui::End();
        ImGui::PopStyleVar();
        return;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    s_dt = io.DeltaTime > 0.f ? io.DeltaTime : 1.f / 60.f;
    if (s_dt > 0.1f) s_dt = 0.1f;

    g_menuScale = ScaleFit();
    RegisterMenuModel();  // ui:: dank using-declaration oben

    // Fenster zentriert
    const float winW = Px(layout::WinW), winH = Px(layout::WinH);
    const ImVec2 ds = io.DisplaySize;
    s_winMin = ImVec2((ds.x - winW) * 0.5f, (ds.y - winH) * 0.5f);
    s_winMax = ImVec2(s_winMin.x + winW, s_winMin.y + winH);

    DrawWindow(dl);
    RenderSidebar(dl);

    // Grid/Content-Bereich rechts der Sidebar
    const ImVec2 gmin(s_winMin.x + Px(layout::SidebarW), s_winMin.y);
    const ImVec2 gmax(s_winMax.x, s_winMax.y);

    switch (s_view) {
    case View::Modules:
        RenderModules(dl, gmin, gmax);
        break;
    case View::Search:
        s_selected = -1;
        RenderSearch(dl, gmin, gmax);
        break;
    case View::HudEditor:
        s_selected = -1;
        RenderHudEditor(dl, gmin, gmax);
        break;
    case View::Configs:
        s_selected = -1;
        RenderConfigs(dl, gmin, gmax);
        break;
    case View::Client:
        s_selected = -1;
        RenderClient(dl, gmin, gmax);
        break;
    }

    ImGui::End();
    ImGui::PopStyleVar();
}

// ── Preview-Harness: Auswahl deterministisch setzen ─────────────────────────
// Maus-Injektion ueber SetCursorPos/mouse_event kommt im Offscreen-Capture
// nicht zuverlaessig an — das Preview setzt die Auswahl deshalb direkt.
void PreviewSelectCategory(int index) {
    using namespace ui;
    const CategoryDef* c = Cat(index);
    if (!c) return;
    s_cat = index;
    s_selected = c->modules.empty() ? -1 : 0;
    s_gridTarget = s_gridScroll = 0.f;
    s_setTarget = s_setScroll = 0.f;
}

void PreviewSelectModule(int index) {
    using namespace ui;
    const CategoryDef* c = Cat(s_cat);
    if (!c || index < 0 || index >= (int)c->modules.size()) return;
    s_selected = index;
    s_setTarget = s_setScroll = 0.f;
}

void PreviewSelectView(int index) {
    using namespace ui;
    if (index < 0 || index > (int)View::Client) return;
    s_view = (View)index;
    s_selected = -1;
    s_cfgTarget = s_cfgScroll = 0.f;
    s_hudTarget = s_hudScroll = 0.f;
}
