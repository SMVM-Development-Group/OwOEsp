#include "pch.h"
#include "Theme.h"

// ─────────────────────────────────────────────────────────────────────────────
// ui/Theme.cpp — Glutenium-CSS-Palette (1:1 aus GUI.css / HUD.css)
// Reset-then-override: Dark IST die CSS-Referenz. Die anderen Themes behalten
// ihre Hue-Familie, erben aber die CSS-Struktur (Kanten, Radien-Tokens,
// Akzent-Ableitungen) — ein Wechsel zurueck auf Dark hinterlaesst nichts.
// ─────────────────────────────────────────────────────────────────────────────

namespace ui {
namespace {

Palette kPal;
Theme   kTheme = Theme::Dark;

// Der Akzent des Spielers ueberlebt den Theme-Wechsel.
ImVec4 kAccent     = ImVec4(0xE4 / 255.f, 0x5C / 255.f, 0x69 / 255.f, 1.f);
ImVec4 kAccentSoft = ImVec4(0xE4 / 255.f, 0x5C / 255.f, 0x69 / 255.f, 0.16f);

ImVec4 HexCol(unsigned hex, float a = 1.f) {
    return ImVec4(((hex >> 16) & 0xFF) / 255.f,
                  ((hex >> 8) & 0xFF) / 255.f,
                  (hex & 0xFF) / 255.f,
                  a);
}

// Akzent-Ableitungen wie in den CSS-Flaechen: Slab/Pill/Chip sind der Akzent
// ueber der Kartenfarbe, nicht ein eigener Farbton.
ImVec4 Over(const ImVec4& base, const ImVec4& top, float t) {
    return ImVec4(base.x + (top.x - base.x) * t,
                  base.y + (top.y - base.y) * t,
                  base.z + (top.z - base.z) * t,
                  1.f);
}

}  // namespace

const char* ThemeName(Theme theme) {
    switch (theme) {
        case Theme::Dark:        return "Dark";
        case Theme::Translucent: return "Translucent";
        case Theme::Crimson:     return "Crimson";
        case Theme::Midnight:    return "Midnight";
        default:                 return "Dark";
    }
}

const Palette& Pal() { return kPal; }

Theme GetTheme() { return kTheme; }

void SetTheme(Theme theme) {
    kTheme = theme;
    const ImVec4 savedAccent = kAccent;
    const ImVec4 savedSoft   = kAccentSoft;

    /* ── GUI.css — Dark ist die Referenz ─────────────────────────────────── */
    kPal.window        = HexCol(0x101011);  // Fenster
    kPal.sidebar       = HexCol(0x141415);  // Sidebar
    kPal.card          = HexCol(0x19191B);  // Karte
    kPal.cardHover     = HexCol(0x1F1F22);
    kPal.setting       = HexCol(0x19191B);  // Settings-Panel
    kPal.settingHover  = HexCol(0x1F1F22);
    kPal.button        = HexCol(0x242426);  // Chip aus
    kPal.buttonHover   = HexCol(0x2C2C2F);
    kPal.track         = HexCol(0x353538);  // Slider-Track
    kPal.sidebarActive = HexCol(0x302025);  // aktive Nav-Pill
    kPal.border        = HexCol(0x303033);
    kPal.borderStrong  = HexCol(0x3C3C40);
    kPal.divider       = HexCol(0x303034);
    kPal.viewport      = HexCol(0x121214);
    kPal.gridLine      = HexCol(0x1C1C20);
    kPal.handle        = HexCol(0xF1D4D8);
    kPal.toggleOff     = HexCol(0x3C3C40);
    kPal.thumbOn       = HexCol(0x36171D);
    kPal.thumbOff      = HexCol(0x96969C);
    kPal.keyChip       = HexCol(0x303033);
    kPal.keyChipHud    = HexCol(0x28282C);

    /* ── HUD.css ─────────────────────────────────────────────────────────── */
    kPal.panel         = HexCol(0x19191C);
    kPal.panelBorder   = HexCol(0x333337);
    kPal.hudText       = HexCol(0xE5E5E8);
    kPal.hudSub        = HexCol(0x99999F);
    kPal.hudMicro      = HexCol(0x727278);

    /* ── Text ────────────────────────────────────────────────────────────── */
    kPal.textBright = HexCol(0xE8E8EB);
    kPal.text       = HexCol(0xE8E8EB);
    kPal.textDim    = HexCol(0x929296);
    kPal.textFaint  = HexCol(0x75757B);
    kPal.textMuted  = HexCol(0xA0A0A5);
    kPal.textMicro  = HexCol(0x727278);
    kPal.textIndex  = HexCol(0x818188);

    /* ── Status ──────────────────────────────────────────────────────────── */
    kPal.positive = HexCol(0x5BE59A);
    kPal.warning  = HexCol(0xFFC55C);
    kPal.negative = HexCol(0xE45C69);
    kPal.shadow   = HexCol(0x000000);

    switch (theme) {
        case Theme::Translucent: {
            /* Frosted Glass: ohne echtes Backdrop-Blur im Overlay bleiben nur
             * die Alpha-Tints — gleiche Struktur, kuehlere Slabs. */
            const float a = 0.78f;
            kPal.window        = HexCol(0x101216, a);
            kPal.sidebar       = HexCol(0x14161B, a);
            kPal.card          = HexCol(0x191C22, 0.82f);
            kPal.cardHover     = HexCol(0x1F232B, 0.86f);
            kPal.setting       = HexCol(0x191C22, 0.82f);
            kPal.settingHover  = HexCol(0x1F232B, 0.86f);
            kPal.button        = HexCol(0x24272E, 0.88f);
            kPal.buttonHover   = HexCol(0x2C3038, 0.90f);
            kPal.track         = HexCol(0x33373F, 0.92f);
            kPal.border        = HexCol(0x30343C, 0.90f);
            kPal.borderStrong  = HexCol(0x3C414A, 0.92f);
            kPal.divider       = HexCol(0x30343C, 0.90f);
            kPal.viewport      = HexCol(0x121418, 0.90f);
            kPal.gridLine      = HexCol(0x1C1F25, 0.90f);
            kPal.toggleOff     = HexCol(0x3C4048, 0.92f);
            kPal.keyChip       = HexCol(0x30343C, 0.90f);
            kPal.panel         = HexCol(0x191C22, 0.86f);
            kPal.panelBorder   = HexCol(0x33373F, 0.90f);
            break;
        }
        case Theme::Crimson: {
            /* Getrocknetes Blutrot: warme Slabs, Akzent sitzt in der Familie. */
            kPal.window        = HexCol(0x140F11);
            kPal.sidebar       = HexCol(0x191114);
            kPal.card          = HexCol(0x1E1518);
            kPal.cardHover     = HexCol(0x261A1E);
            kPal.setting       = HexCol(0x1E1518);
            kPal.settingHover  = HexCol(0x261A1E);
            kPal.button        = HexCol(0x2A1B1F);
            kPal.buttonHover   = HexCol(0x332125);
            kPal.track         = HexCol(0x3A2529);
            kPal.sidebarActive = HexCol(0x352024);
            kPal.border        = HexCol(0x35242A);
            kPal.borderStrong  = HexCol(0x402C32);
            kPal.divider       = HexCol(0x35242A);
            kPal.viewport      = HexCol(0x160F11);
            kPal.gridLine      = HexCol(0x241619);
            kPal.toggleOff     = HexCol(0x402C32);
            kPal.keyChip       = HexCol(0x35242A);
            kPal.panel         = HexCol(0x1E1518);
            kPal.panelBorder   = HexCol(0x3A282E);
            break;
        }
        case Theme::Midnight: {
            /* Kaltes Abyss-Blau: tiefe Slate-Slabs mit Stahlkanten. */
            kPal.window        = HexCol(0x0C1018);
            kPal.sidebar       = HexCol(0x0F141D);
            kPal.card          = HexCol(0x131A26);
            kPal.cardHover     = HexCol(0x18202E);
            kPal.setting       = HexCol(0x131A26);
            kPal.settingHover  = HexCol(0x18202E);
            kPal.button        = HexCol(0x1A2230);
            kPal.buttonHover   = HexCol(0x212A3A);
            kPal.track         = HexCol(0x263143);
            kPal.sidebarActive = HexCol(0x222C3C);
            kPal.border        = HexCol(0x27313F);
            kPal.borderStrong  = HexCol(0x333E4E);
            kPal.divider       = HexCol(0x27313F);
            kPal.viewport      = HexCol(0x0E131C);
            kPal.gridLine      = HexCol(0x1A2230);
            kPal.toggleOff     = HexCol(0x333E4E);
            kPal.keyChip       = HexCol(0x27313F);
            kPal.panel         = HexCol(0x131A26);
            kPal.panelBorder   = HexCol(0x2A3546);
            break;
        }
        default:
            break;
    }

    /* Der Akzent ist des Spielers eigener. */
    kAccent     = savedAccent;
    kAccentSoft = savedSoft;
    kPal.accent     = kAccent;
    kPal.accentSoft = kAccentSoft;
    kPal.accentDim  = ImVec4(kAccent.x * 0.7f, kAccent.y * 0.7f, kAccent.z * 0.7f, 1.f);

    const ImVec4 card = kPal.card;
    if (theme == Theme::Dark) {
        /* CSS-Hex, nicht approximiert. */
        kPal.accentDeep = HexCol(0x352126);
        kPal.accentPill = HexCol(0x302025);
        kPal.accentChip = HexCol(0x3A242A);
    } else {
        kPal.accentDeep = Over(card, kAccent, 0.14f);
        kPal.accentPill = Over(card, kAccent, 0.11f);
        kPal.accentChip = Over(card, kAccent, 0.22f);
    }
}

void SetAccent(const ImVec4& accent) {
    kAccent = accent;
    kPal.accent = accent;
    kPal.accentSoft = ImVec4(accent.x, accent.y, accent.z, 0.16f);
    /* Die aktive Sidebar-Pill ist der Akzent abgestuft statt fadend — eine
     * halbtransparente Pill nimmt an was hinter ihr liegt und hoert auf,
     * zum Akzent ueberall sonst zu passen. */
    kPal.accentDim = ImVec4(accent.x * 0.7f, accent.y * 0.7f, accent.z * 0.7f, 1.f);

    const ImVec4 card = kPal.card;
    kPal.accentDeep = Over(card, accent, 0.14f);
    kPal.accentPill = Over(card, accent, 0.11f);
    kPal.accentChip = Over(card, accent, 0.22f);
}

ImVec4 AccentShade(float lightness, float alpha) {
    const ImVec4& accent = kPal.accent;
    if (lightness <= 1.f) {
        const float s = lightness < 0.f ? 0.f : (lightness > 1.f ? 1.f : lightness);
        return ImVec4(accent.x * s, accent.y * s, accent.z * s, accent.w * alpha);
    }
    /* Ueber 1 geht der Schritt Richtung Weiss statt past Saettigung zu clippen
     * und dabei die Hue zu verschieben. */
    const float t = lightness - 1.f > 1.f ? 1.f : lightness - 1.f;
    return ImVec4(accent.x + (1.f - accent.x) * t,
                  accent.y + (1.f - accent.y) * t,
                  accent.z + (1.f - accent.z) * t,
                  accent.w * alpha);
}

void DrawWindowShadow(ImDrawList* dl, const ImVec2& min, const ImVec2& max,
                      float radius, float alpha) {
    if (!dl || alpha <= 0.005f) return;
    /* 5 Schichten wie in der Referenz — weit/weich draussen, eng/dicht
     * drinnen. Primitive AddRectFilled-Gauss via Uebergreifung. */
    struct Layer { float spread; float a; };
    static const Layer layers[5] = {
        { 30.f,  3.f / 255.f },
        { 20.f,  6.f / 255.f },
        { 12.f, 12.f / 255.f },
        {  6.f, 24.f / 255.f },
        {  2.f, 48.f / 255.f },
    };
    for (const Layer& l : layers) {
        const float s = l.spread;
        dl->AddRectFilled(ImVec2(min.x - s, min.y - s * 0.6f),
                          ImVec2(max.x + s, max.y + s * 0.9f),
                          IM_COL32(0, 0, 0, (int)(l.a * alpha * 255.f)), radius + s);
    }
}

}  // namespace ui
