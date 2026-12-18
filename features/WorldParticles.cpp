#include "pch.h"
#include "WorldParticles.h"
#include "../core/Globals.h"

// ─────────────────────────────────────────────────────────────────────────────
// features/WorldParticles.cpp — Welt-Partikel (Schnee / Glow-Bubbles / Regen)
//
// Reines Render-Feature: keine Memory-Reads, kein Thread. Jedes Partikel hat
// eine STABILE Weltposition aus einem Integer-Hash (Index → Offset im Schwarm),
// damit die Flocken nicht pro Frame neu wuerfeln. Horizontal liegt der Schwarm
// in einem Quadrat der Kantenlaenge 2·radius um den Spieler und wickelt an den
// Raendern um — dadurch steht das Wetter in der Map, statt mitzulaufen.
// Vertikal laeuft es in einer 900u-Saeule: Schnee/Regen fallen, Bubbles steigen.
// ─────────────────────────────────────────────────────────────────────────────

namespace {

// xorshift-artiger Integer-Hash → [0,1). Stabil pro Index, kein State, kein RNG.
inline float Hash01(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16;
    return (float)(x & 0x00FFFFFFu) * (1.f / 16777216.f);
}

constexpr float kTwoPi = 6.28318530718f;
constexpr float kSpanZ = 900.f;   // vertikale Spanne des Schwarms in Weltunits

// Wickelt v in [-period/2, +period/2) — macht den Schwarm weltfest.
inline float WrapTo(float v, float period) {
    v = fmodf(v + period * 0.5f, period);
    if (v < 0.f) v += period;
    return v - period * 0.5f;
}

inline ImU32 WithA(ImU32 c, float a) {
    if (a < 0.f) a = 0.f;
    if (a > 1.f) a = 1.f;
    return (c & 0x00FFFFFFu) | ((ImU32)(a * 255.f) << 24);
}

inline float ClampF(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

} // namespace

void DrawWorldParticles(const GameCache& cache, int scrW, int scrH) {
    if (!g_cfg.worldParticlesEnable || !cache.valid) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (!dl) return;

    int count = g_cfg.worldParticlesDensity;
    if (count < 10)  count = 10;
    if (count > 300) count = 300;

    const float radius = ClampF(g_cfg.worldParticlesRadius, 150.f, 2500.f);
    const float period = radius * 2.f;
    const float speed  = ClampF(g_cfg.worldParticlesSpeed, 0.1f, 4.f);
    const float drift  = ClampF(g_cfg.worldParticlesDrift, 0.f, 4.f);
    const float sizeBase = ClampF(g_cfg.worldParticlesSize, 0.5f, 12.f);

    const int  mode = g_cfg.worldParticlesMode;   // 0 Schnee, 1 Bubbles, 2 Regen
    const bool glow = g_cfg.worldParticlesGlow;

    const float* cc = g_cfg.worldParticlesColor;
    const ImU32 base = IM_COL32((int)(ClampF(cc[0], 0.f, 1.f) * 255.f + 0.5f),
                                (int)(ClampF(cc[1], 0.f, 1.f) * 255.f + 0.5f),
                                (int)(ClampF(cc[2], 0.f, 1.f) * 255.f + 0.5f),
                                255);

    const float t = (float)GetTickCount() * 0.001f;
    const Vector3 o   = cache.localOrigin;
    const Vector3 eye = cache.localEyePos;
    const float maxDistSq = radius * 1.35f * radius * 1.35f;

    for (int i = 0; i < count; ++i) {
        const uint32_t s = (uint32_t)i;
        const float bx = Hash01(s * 3u + 1u) * period;
        const float by = Hash01(s * 3u + 2u) * period;
        const float fall = 0.6f + Hash01(s * 5u + 3u) * 1.2f;       // 0.6..1.8
        const float phase = Hash01(s * 7u + 5u) * kTwoPi;
        const float swayAmp = (6.f + Hash01(s * 11u + 7u) * 26.f) * drift;
        const float offZ = Hash01(s * 13u + 11u) * kSpanZ;

        // Horizontal: weltfeste Basis + Wickel um den Spieler + Wind-Wiege.
        const float px = o.x + WrapTo(bx - o.x, period) + sinf(t * 0.7f + phase) * swayAmp;
        const float py = o.y + WrapTo(by - o.y, period) + cosf(t * 0.5f + phase * 1.7f) * swayAmp * 0.6f;

        // Vertikal: Regen faellt schnell, Schnee langsam, Bubbles steigen.
        float z;
        if (mode == 1) {
            z = o.z - 140.f + fmodf(t * 70.f * fall * speed + offZ, kSpanZ);
        } else {
            const float vFall = (mode == 2 ? 900.f : 210.f) * fall * speed;
            z = o.z + 430.f - fmodf(t * vFall + offZ, kSpanZ);
        }

        const Vector3 p{ px, py, z };
        Vector2 sp{};
        if (!WorldToScreen(p, sp, cache.vm, scrW, scrH)) continue;
        if (sp.x < -64.f || sp.y < -64.f ||
            sp.x > (float)scrW + 64.f || sp.y > (float)scrH + 64.f) continue;

        const float dx = px - eye.x, dy = py - eye.y, dz = z - eye.z;
        const float distSq = dx * dx + dy * dy + dz * dz;
        if (distSq > maxDistSq) continue;
        const float dist = sqrtf(distSq);

        // Perspektivische Groesse: 380u Referenzdistanz, gedeckelt.
        const float k = ClampF(380.f / (dist < 90.f ? 90.f : dist), 0.30f, 3.2f);
        const float a = ClampF(1.15f - dist / (radius * 1.2f), 0.12f, 1.f);
        const float rp = ClampF(sizeBase * k, 0.6f, 9.f);

        if (mode == 2) {
            // Regen: kurzer Strich in Fallrichtung (Laenge waechst mit Speed).
            const Vector3 tp{ px, py, z - (60.f + 40.f * fall) * speed };
            Vector2 tps{};
            if (!WorldToScreen(tp, tps, cache.vm, scrW, scrH)) continue;
            dl->AddLine(ImVec2(sp.x, sp.y), ImVec2(tps.x, tps.y),
                        WithA(base, a * 0.80f), rp * 0.55f + 0.6f);
            continue;
        }

        if (glow)
            dl->AddCircleFilled(ImVec2(sp.x, sp.y), rp * 2.6f, WithA(base, a * 0.10f), 10);

        if (mode == 1) {
            // Bubble: weicher Kern + heller Rand (Glas-Look).
            dl->AddCircleFilled(ImVec2(sp.x, sp.y), rp, WithA(base, a * 0.28f), 12);
            dl->AddCircle(ImVec2(sp.x, sp.y), rp, WithA(base, a * 0.85f), 12, 1.0f);
        } else {
            dl->AddCircleFilled(ImVec2(sp.x, sp.y), rp, WithA(base, a * 0.92f), 8);
        }
    }
}
