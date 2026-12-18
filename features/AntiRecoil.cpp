#include "pch.h"
#include "AntiRecoil.h"
#include "AntiRecoilData.h"
#include "Aimbot.h"
#include "Cache.h"
#include "../core/Globals.h"
#include "../core/Input.h"
#include <cmath>
#include <cstdio>

// ─────────────────────────────────────────────────────────────────────────────
// features/AntiRecoil.cpp — echte, waffen-spezifische Recoil-Muster
//
// Ablauf pro Frame:
//   1. Aktuelle Waffe aus dem Snapshot -> passendes Muster (AntiRecoilData.h)
//   2. m_iShotsFired vergleichen: jeder NEUE Schuss zieht genau EIN Delta
//      aus dem Muster (kein "jeden Frame die ganze Distanz"-Bug wie im alten
//      Recoil-Modul).
//   3. Delta in Maus-Counts umrechnen:
//        counts = patternCounts * (refSens / gameSens) * strength * scale
//      (Maus-Counts sind umgekehrt proportional zur In-Game-Sensitivitaet.)
//   4. Stärke/Humanize + Subpixel-Carry, dann SendInput.
//
// Reset bei: Waffe wechseln, Schusszahl sinkt (Reload/Waffenwechsel),
// LMB loslassen, kein Muster fuer die Waffe oder veralteter Snapshot.
// ─────────────────────────────────────────────────────────────────────────────

namespace {

struct AntiRecoilState {
    int   weaponId   = 0;
    int   lastShots  = 0;
    float carryX     = 0.f;
    float carryY     = 0.f;
    DWORD lastLog    = 0;
    DWORD lastActive = 0;
};

AntiRecoilState s_ar;
uint32_t s_rng = 0x9E3779B9u;

float RandFloat(float lo, float hi) {
    // xorshift32 — reicht fuer Mikro-Jitter, kein std::random-Overhead.
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    float t = (float)(s_rng & 0x00FFFFFFu) / 16777216.f;
    return lo + (hi - lo) * t;
}

void ResetBurst() {
    s_ar.lastShots = 0;
    s_ar.carryX = 0.f;
    s_ar.carryY = 0.f;
}

void ResetAll() {
    ResetBurst();
    s_ar.weaponId = 0;
}

// Bewegt die Maus um die (bereits skalierten) Counts inkl. Subpixel-Carry.
void ApplyMouseDelta(float mx, float my) {
    // Schutz gegen Ausreisser, wenn der Reader mehrere Schuesse auf einmal
    // nachliefert (Fenster-Sweep). 100 Counts pro Frame sind schon viel.
    if (mx >  100.f) mx =  100.f;
    if (mx < -100.f) mx = -100.f;
    if (my >  100.f) my =  100.f;
    if (my < -100.f) my = -100.f;

    float fx = mx + s_ar.carryX;
    float fy = my + s_ar.carryY;
    int ix = (int)fx;
    int iy = (int)fy;
    s_ar.carryX = fx - (float)ix;
    s_ar.carryY = fy - (float)iy;

    if (ix != 0 || iy != 0)
        SimulateMouseMoveExternal(ix, iy);
}

void DrawIndicator(const GameCache& cache,
                   const anti_recoil_data::Pattern* pat,
                   int scrH, bool active) {
    if (!g_cfg.antiRecoilShowIndicator || cache.currentWeaponId <= 0) return;

    char info[96]{};
    if (pat) {
        if (cache.shotsFired > 0)
            snprintf(info, sizeof(info), "AR  %s  [%d]  %.0f%%",
                     pat->name, cache.shotsFired, g_cfg.antiRecoilStrength);
        else
            snprintf(info, sizeof(info), "AR  %s  %.0f%%",
                     pat->name, g_cfg.antiRecoilStrength);
    } else {
        snprintf(info, sizeof(info), "AR  kein Muster  (Waffe %d)",
                 cache.currentWeaponId);
    }

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    float textW = ImGui::GetFont()->CalcTextSizeA(12.f, FLT_MAX, 0.f, info).x;
    const float pillH = 22.f;
    ImVec2 p0(12.f, (float)scrH - 60.f);
    ImVec2 p1(p0.x + textW + 16.f, p0.y + pillH);

    dl->AddRectFilled(p0, p1, IM_COL32(14, 16, 22, 225), 4.f);
    dl->AddRect(ImVec2(p0.x - 1.f, p0.y - 1.f),
                ImVec2(p1.x + 1.f, p1.y + 1.f),
                IM_COL32(0, 0, 0, 160), 4.f, 0, 1.5f);
    dl->AddRect(p0, p1,
                active ? IM_COL32(80, 190, 120, 200) : IM_COL32(65, 75, 95, 180),
                4.f, 0, 1.0f);

    ImU32 textCol = active ? IM_COL32(110, 230, 140, 255)
                           : IM_COL32(215, 222, 235, 235);
    ImVec2 textPos(p0.x + 8.f, p0.y + 4.f);
    if (g_cfg.espShadow)
        dl->AddText(nullptr, 12.f, ImVec2(textPos.x + 1.f, textPos.y + 1.f),
                    IM_COL32(0, 0, 0, 180), info);
    dl->AddText(nullptr, 12.f, textPos, textCol, info);
}

} // namespace

void RunAntiRecoil(const GameCache& cache, int scrH) {
    if (!g_cfg.antiRecoilEnable) {
        // Beim Ausschalten komplett vergessen, damit ein spaeteres
        // Einschalten sauber mit Schuss 1 beginnt.
        ResetAll();
        return;
    }
    if (!cache.valid) {
        ResetBurst();
        return;
    }

    const int  wid = cache.currentWeaponId;
    const auto* pat = anti_recoil_data::Find(wid);
    const bool lmb  = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    const DWORD now = GetTickCount();
    const bool fresh = cache.stampMs != 0 && (now - cache.stampMs) < 250;

    // Waffenwechsel: Muster neu waehlen, Burst vergessen.
    if (wid != s_ar.weaponId) {
        s_ar.weaponId = wid;
        ResetBurst();
        if (g_cfg.debugLog && wid > 0) {
            printf("[antirecoil] Waffe=%d Muster=%s\n",
                   wid, pat ? pat->name : "KEINS");
        }
    }

    // Kein Muster, nicht am Schiessen, keine frischen Daten oder Reload:
    // nichts bewegen. lastShots mitziehen, damit der naechste Burst bei 1
    // beginnt und kein Riesen-Delta entsteht.
    if (!pat || !lmb || cache.shotsFired <= 0 || !fresh) {
        if (!lmb || cache.shotsFired <= 0 || !pat)
            ResetBurst();
        else
            s_ar.lastShots = cache.shotsFired; // stale: nicht nachholen
        DrawIndicator(cache, pat, scrH, false);
        return;
    }

    const int shots = cache.shotsFired;

    // Aim-Modul fuehrt gerade: Muster nicht anwenden, aber die Buchhaltung
    // mitziehen (kein Rueckstands-Delta beim Loslassen).
    if (g_cfg.recoilAimComp && AimSteeringActive()) {
        s_ar.lastShots = shots;
        DrawIndicator(cache, pat, scrH, lmb && shots > 0);
        return;
    }

    // Schusszahl gesunken -> Reload / Waffenwechsel / Reset durch das Spiel.
    if (shots < s_ar.lastShots)
        ResetBurst();

    // Nur neue Schuesse kompensieren. lastShots ist der naechste Index:
    // shotsFired=1 -> Index 0 (erster Schuss = 0 Recoil), shotsFired=2 ->
    // Index 1 usw. Das passt exakt zu den Tabellen aus AntiRecoilData.h.
    if (shots > s_ar.lastShots) {
        int from = s_ar.lastShots;
        int to   = shots;
        int maxShots = g_cfg.antiRecoilMaxShots;

        float dx = 0.f, dy = 0.f;
        for (int s = from; s < to; ++s) {
            if (s < 0 || s >= pat->shotCount) break;
            if (maxShots > 0 && s >= maxShots) break;
            dx += (float)pat->shots[s].x;
            dy += (float)pat->shots[s].y;
        }

        if (dx != 0.f || dy != 0.f) {
            // Sensitivitaet: 0 = automatisch aus dem Spiel (m_flMouseSensitivity).
            float sens = g_cfg.antiRecoilSensitivity;
            if (sens < 0.05f) sens = cache.gameSensitivity;
            if (!(sens > 0.05f) || sens > 20.f) sens = 2.5f;

            float str  = g_cfg.antiRecoilStrength / 100.f;
            float sensScale = anti_recoil_data::kRefSensitivity / sens;
            float sx = str * g_cfg.antiRecoilXScale * sensScale;
            float sy = str * g_cfg.antiRecoilYScale * sensScale;

            dx *= sx;
            dy *= sy;

            // Humanize: kleiner Zufallsanteil pro Schuss, damit die Bewegung
            // nicht wie eine perfekte Gerade aussieht (UC-"Humanized"-Ansatz).
            float hum = g_cfg.antiRecoilHumanize / 100.f;
            if (hum > 0.f) {
                float jitter = hum * 1.5f;
                dx += RandFloat(-jitter, jitter);
                dy += RandFloat(-jitter, jitter);
            }

            if (g_cfg.debugLog && now - s_ar.lastLog > 1500) {
                printf("[antirecoil] %s shots=%d->%d move=(%.1f,%.1f) "
                       "sens=%.2f str=%.0f%%\n",
                       pat->name, from, to, dx, dy, sens,
                       g_cfg.antiRecoilStrength);
                s_ar.lastLog = now;
            }

            ApplyMouseDelta(dx, dy);
            s_ar.lastActive = now;
        }
    }

    s_ar.lastShots = shots;
    DrawIndicator(cache, pat, scrH,
                  lmb && cache.shotsFired > 0 && pat != nullptr);
}
