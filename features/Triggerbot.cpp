#include "pch.h"
#include "Triggerbot.h"
#include "Cache.h"
#include "Offsets.h"
#include "Weapons.h"
#include "Reader.h"
#include "MapCollision.h"
#include "MouseSmooth.h"
#include "../core/Globals.h"
#include "../core/Input.h"
#include "../core/SigScan.h"

#include <cstdint>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstring>

// Diagnose-Spiegel ins Log (Remote-Diagnose).
extern FILE* g_logFile;
#undef printf
#define printf(...) do { ::printf(__VA_ARGS__); \
    if (g_logFile) { ::fprintf(g_logFile, __VA_ARGS__); ::fflush(g_logFile); } } while (0)

// ─────────────────────────────────────────────────────────────────────────────
// features/Triggerbot.cpp — Hybrid Triggerbot (UC Seed-Style + Legacy)
//
// Modus 0 = Legacy Pixel-Radius (WorldToScreen Brust, wie bisher)
// Modus 1 = Crosshair-ID (UnknownCheats "Simple External Triggerbot"):
//           Server-Trace m_iIDEntIndex — kein Projektionsfehler, keine Wand-
//           schüsse, exakt was das Fadenkreuz wirklich trifft.
// Modus 2 = Seed-Predict (empfohlen, UC "Perfect External Seed Trigger"):
//           Crosshair-ID + echte Spread-Vorhersage über Usercmd-Winkel und
//           Render-Tick (SHA1 -> Valve-RNG -> Inaccuracy/Spread -> Strahl).
//           Es wird nur geklickt, wenn der simulierte Schuss das Ziel trifft.
//           Kein Penalty-/Speed-Hard-Gate mehr: auch im Lauf/Springen wird
//           geschossen, sobald der vorhergesagte Strahl trifft.
//
// Externes Seed-Prinzip (intern wäre SHA1(viewangles,tick)+Valve-RNG):
//   Extern lesen wir die echten Usercmd-Winkel + Tick, rekonstruieren die
//   Inaccuracy aus CCSWeaponBaseVData (Movement/Jump/Turning/Penalty) und
//   prüfen beide kommenden Seed-Ticks gegen die Ziel-Knochen (2-Tick-Regel).
//
// UC-Fund 16.10.2026 — WARUM der Trigger "sehr oft" fehlschlug:
// CS2 hat auf dem Pawn zwei CountdownTimer:
//   m_delayTargetIDTimer — setzt m_iIDEntIndex erst nach kurzer Verzögerung
//   m_holdTargetIDTimer  — hält die ID nach dem Verlassen des Ziels weiter
//                          (Name flackert nicht) — die ID ist also kurz
//                          "veraltet", während das Fadenkreuz schon weg ist.
// Wer blind auf die ID feuert, schießt genau dann ins Leere. Fix hier:
//   1) Ray-Check (Default an): Ziel-Knochen FRISCH lesen; nur feuern wenn
//      der Fadenkreuz-Strahl (Augenposition + dwViewAngles, jeden Frame
//      frisch) wirklich noch auf dem Modell liegt.
//   2) Stand-Gate: max. triggerbotMaxSpeed (Default 60 u/s). Die alten
//      160 u/s ließen Shift-Walk durch — der ist NICHT genau (sichere Misses).
// Die Timer-Timestamps gehen ins Debug-Log (Semantik kalibrieren).
//
// Wallbang (NEU): Fehlt die Crosshair-ID (Gegner hinter einer Wand), sucht
// ein eigener Pfad das Ziel per Knochen-Ray + Wandstaerke-Messung entlang
// des Strahls (Kollisions-Bins, MapCollision::PointInWall). Gefeuert wird
// nur, wenn eine Wand im Weg und deren Dicke <= MaxDicke ist.
// ─────────────────────────────────────────────────────────────────────────────

namespace {
    constexpr uintptr_t kEntStridePrimary = 0x70; // wie Reader.cpp
    constexpr uintptr_t kEntStrideFallback = 0x78; // UC-Srcs nutzen 120

    // Trigger-State (nur Render-Thread)
    static DWORD s_firstSeen = 0;
    static DWORD s_lastShot = 0;
    static DWORD s_lastValid = 0;
    static int   s_jitterMs = 0;
    static bool  s_tracking = false;
    static bool  s_randInit = false;
    static DWORD s_lastDbg = 0;
    static int   s_consec = 0; // aufeinanderfolgende gültige Frames (Ghost-Filter)
    static DWORD s_lastWarn = 0;
    static bool  s_clickHeld = false; // Maustaste unten? (non-blocking 30ms-Hold)
    static DWORD s_clickUpAt = 0;
    // Seed-Watchdog: falls die Praediktion (falsche Cmd-Winkel/VData) dauerhaft
    // "Miss" sagt, nach 15 Ticks ~1s fail-open feuern statt ewig zu halten.
    static int   s_seedMissStreak = 0;
    static int   s_lastSeedEvalTick = 0;
    static DWORD s_seedFallbackUntil = 0;

    void ResetTrack() {
        s_tracking = false;
        s_firstSeen = 0;
        s_jitterMs = 0;
        s_consec = 0;
        s_seedMissStreak = 0;
        s_lastSeedEvalTick = 0;
        s_seedFallbackUntil = 0;
    }

    // Offenen Klick schließen (fällt nach 15ms). Läuft am Funktionsanfang,
    // damit nie ein DOWN hängen bleibt — auch bei Loslassen/Zielverlust.
    // HINWEIS: kein Sleep hier! Sleep(15) im Render-Thread hat jeden Schuss
    // den Frame um 15ms gestoppt (sichtbares Stottern beim Testen).
    void TickClickUp(DWORD now) {
        if (s_clickHeld && (int32_t)(now - s_clickUpAt) >= 0) {
            INPUT up{};
            up.type = INPUT_MOUSE;
            up.mi.dwFlags = MOUSEEVENTF_LEFTUP;
            SendInput(1, &up, sizeof(INPUT));
            s_clickHeld = false;
        }
    }

    // Schuss auslösen: DOWN sofort + UP nach 30ms (non-blocking).
    // 15ms lag exakt auf der Tick-Grenze (64 Tick = 15.6ms): je nach Phase
    // konnte der DOWN zwischen zwei Input-Samples liegen -> Schuss ging
    // verloren ("Trigger feuert fast nie"). 30ms garantiert mindestens
    // einen Tick mit gedrueckter Taste, ohne die Feuerrate zu begrenzen
    // (BurstGap liegt ohnehin bei >=120ms).
    void FireClick(DWORD now) {
        if (s_clickHeld) return; // UP steht noch aus — kein Doppel-DOWN
        INPUT dn{};
        dn.type = INPUT_MOUSE;
        dn.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        SendInput(1, &dn, sizeof(INPUT));
        s_clickHeld = true;
        s_clickUpAt = now + 30;
    }

    uintptr_t ResolveEntIndex(uintptr_t entitySystem, int32_t index) {
        if (!entitySystem || index <= 0 || index >= 2048) return 0;
        for (int attempt = 0; attempt < 2; attempt++) {
            uintptr_t stride = (attempt == 0) ? kEntStridePrimary : kEntStrideFallback;
            uintptr_t list = g_mem.Read<uintptr_t>(entitySystem + 0x10 + 8 * (index >> 9));
            if (!list) continue;
            uintptr_t ent = g_mem.Read<uintptr_t>(list + stride * (index & 0x1FF));
            if (ent) return ent;
        }
        return 0;
    }

    bool IsBadWeapon(int wid) {
        if (wid <= 0) return false; // unbekannt -> fail-open (nicht blocken)
        if (weapons::IsGrenade(wid)) return true;
        if (wid == weapons::WEAPON_C4) return true;
        if (wid == weapons::WEAPON_ZEUS) return true;
        if (wid == weapons::WEAPON_KNIFE || wid == weapons::WEAPON_KNIFE_T) return true;
        if (wid >= 500 && wid <= 526) return true; // Messer-Skins
        return false;
    }

    bool NeedsScope(int wid) {
        return wid == weapons::WEAPON_AWP || wid == weapons::WEAPON_SSG08 ||
               wid == weapons::WEAPON_G3SG1 || wid == weapons::WEAPON_SCAR20;
    }

    // ── Ray-Check: ist das Fadenkreuz WIRKLICH (noch) auf dem Modell? ──────
    // CS2-Target-ID-Timer (UC-Fund): Die ID erscheint verzögert und bleibt
    // nach dem Verlassen des Ziels kurz gesetzt ("Hold") — wer blind auf die
    // ID feuert, schießt in der Hold-Phase ins Leere. Deshalb prüfen wir den
    // Fadenkreuz-Strahl live gegen die Knochen des Ziels. Radien sind bewusst
    // grobzügig (Interp-Lag ~30ms + Knochen-Lesen): Der Check verwirft nur
    // "klar daneben", er ist keine pixelgenaue Hitbox-Prüfung.
    struct RaySeg { int a; int b; float r; };
    static constexpr RaySeg kRaySegs[] = {
        { 6,  6,  8.0f},                     // Kopf
        { 5,  6,  6.5f}, { 4,  5,  6.5f},    // Hals / Brust->Hals
        { 2,  4, 10.0f}, { 0,  2, 10.0f},    // Torso (Wirbelsäule)
        {22, 23,  8.5f}, {23, 24,  7.5f},    // Bein L
        {25, 26,  8.5f}, {26, 27,  7.5f},    // Bein R
        { 4,  8,  7.5f}, { 8,  9,  6.5f},    // Arm L
        { 4, 13,  7.5f}, {13, 14,  6.5f},    // Arm R
    };

    // Welt-Knochen des Ziels FRISCH lesen (ein Bulk-Read, Render-Thread).
    // Rückgabe = Bitmaske gültiger Bones (0..29), 0 = nicht lesbar.
    static uint32_t ReadTargetBoneWorld(uintptr_t node, const Vector3& origin, Vector3 out[30]) {
        if (!node) return 0;
        static constexpr int kRaw = 30, kStride = 32;
        uintptr_t cands[2];
        cands[0] = g_mem.Read<uintptr_t>(node + schemas::m_modelState + schemas::kBoneArrayInModelState);
        cands[1] = g_mem.Read<uintptr_t>(node + 0x1E0); // Legacy-Kandidat wie Reader
        for (uintptr_t arr : cands) {
            if (!arr || arr < 0x10000) continue;
            uint8_t raw[kRaw * kStride]{};
            if (!g_mem.ReadBuffer(arr, raw, sizeof(raw))) continue;
            uint32_t mask = 0;
            for (int i = 0; i < kRaw; i++) {
                float x, y, z;
                memcpy(&x, raw + (size_t)i * kStride + 0, 4);
                memcpy(&y, raw + (size_t)i * kStride + 4, 4);
                memcpy(&z, raw + (size_t)i * kStride + 8, 4);
                if (x == 0.f && y == 0.f && z == 0.f) {
                    memcpy(&x, raw + (size_t)i * kStride + 16, 4);
                    memcpy(&y, raw + (size_t)i * kStride + 20, 4);
                    memcpy(&z, raw + (size_t)i * kStride + 24, 4);
                    if (x == 0.f && y == 0.f && z == 0.f) continue;
                }
                if (!isfinite(x) || !isfinite(y) || !isfinite(z)) continue;
                if (fabsf(x) > 20000.f || fabsf(y) > 20000.f) continue;
                float dx = x - origin.x, dy = y - origin.y, dz = z - origin.z;
                if (dx * dx + dy * dy > 150.f * 150.f) continue;
                if (dz < -30.f || dz > 130.f) continue;
                out[i] = Vector3{ x, y, z };
                mask |= (1u << i);
            }
            if (mask) {
                // Härtung: erst als brauchbar ansehen, wenn genug Knochen da
                // sind UND Kern-Knochen (Becken/Wirbel/Brust/Hals/Kopf) dabei
                // sind — sonst lieber Fallback-Kandidat / fail-open.
                uint32_t core = (1u << 0) | (1u << 2) | (1u << 4) | (1u << 5) | (1u << 6);
                int total = 0, coreCnt = 0;
                for (uint32_t m = mask; m; m &= m - 1) total++;
                for (uint32_t m = mask & core; m; m &= m - 1) coreCnt++;
                if (total >= 6 && coreCnt >= 2) return mask;
            }
        }
        return 0;
    }

    // Abstand² zwischen Segment A->B und Halbstrahl E + t*d (|d|=1, t>=0).
    // outT (optional): Distanz entlang des Strahls zum naechsten Punkt.
    static float SegmentRayDistSq(const Vector3& A, const Vector3& B,
                                  const Vector3& E, const Vector3& d,
                                  float* outT = nullptr) {
        float ux = B.x - A.x, uy = B.y - A.y, uz = B.z - A.z;
        float wx = A.x - E.x, wy = A.y - E.y, wz = A.z - E.z;
        float a = ux * ux + uy * uy + uz * uz;
        float b = ux * d.x + uy * d.y + uz * d.z;
        float e = wx * d.x + wy * d.y + wz * d.z;
        float f = wx * ux + wy * uy + wz * uz;
        float s = 0.f, t = 0.f;
        if (a < 1e-6f) {          // degeneriertes Segment: Punkt vs. Strahl
            t = -e; if (t < 0.f) t = 0.f;
        } else {
            float denom = a - b * b;
            t = (denom > 1e-6f) ? (a * e - b * f) / denom : 0.f;
            s = (t * b - f) / a;
            if (s < 0.f) s = 0.f; else if (s > 1.f) s = 1.f;
            t = e + s * b;         // exaktes t für geclampetes s
            if (t < 0.f) {         // Strahl "hinter" dem Segment-Anfang
                t = 0.f;
                s = -f / a;        // Projektion der Augenposition aufs Segment
                if (s < 0.f) s = 0.f; else if (s > 1.f) s = 1.f;
            }
        }
        float px = E.x + d.x * t - (A.x + ux * s);
        float py = E.y + d.y * t - (A.y + uy * s);
        float pz = E.z + d.z * t - (A.z + uz * s);
        if (outT) *outT = t;
        return px * px + py * py + pz * pz;
    }

    // Fadenkreuz auf dem Modell? (fail-open nur wenn keine Knochen lesbar)
    // outT (optional): Distanz entlang des Strahls zum NAECHSTEN Treffer
    // (fuer die Wallbang-Wandmessung, die nur bis zum Modell samplen darf).
    static bool CrosshairOnBones(const Vector3& eye, const Vector3& ang,
                                 const Vector3 bones[30], uint32_t mask,
                                 float* outT = nullptr) {
        if (!mask) return true;
        float p = ang.x * (3.14159265f / 180.f);
        float y = ang.y * (3.14159265f / 180.f);
        float cp = cosf(p);
        Vector3 d{ cp * cosf(y), cp * sinf(y), -sinf(p) };
        bool hit = false;
        float best = 1e30f;
        for (const RaySeg& seg : kRaySegs) {
            if (!(mask & (1u << seg.a)) || !(mask & (1u << seg.b))) continue;
            float t = 0.f;
            if (SegmentRayDistSq(bones[seg.a], bones[seg.b], eye, d, &t) <= seg.r * seg.r) {
                if (!outT) return true;   // altes Verhalten: erster Treffer reicht
                hit = true;
                if (t < best) best = t;
            }
        }
        if (hit) *outT = best;
        return hit;
    }

    // Augenposition + Blickrichtung frisch lesen (Ray-Check + Wallbang).
    // Rueckgabe false = Werte unplausibel -> keine Strahlpruefung.
    static bool ReadEyeAngles(const GameCache& cache, uintptr_t localPawn,
                              Vector3& eye, Vector3& va) {
        eye = cache.localEyePos;
        if (localPawn) {
            uintptr_t lNode = g_mem.Read<uintptr_t>(localPawn + schemas::m_pGameSceneNode);
            if (lNode) {
                Vector3 lo = g_mem.Read<Vector3>(lNode + schemas::m_vecAbsOrigin);
                if (isfinite(lo.x) && isfinite(lo.y) && isfinite(lo.z)) {
                    uint32_t lf = g_mem.Read<uint32_t>(localPawn + schemas::m_fFlags);
                    eye = Vector3{ lo.x, lo.y, lo.z + ((lf & 2) ? 48.f : 64.f) };
                }
            }
        }
        if (!ReadViewAngles(va))
            va = cache.localViewAngles;
        return isfinite(eye.x) && isfinite(eye.y) && isfinite(eye.z) &&
               isfinite(va.x) && isfinite(va.y) && isfinite(va.z);
    }

    // ═════════════════════════════════════════════════════════════════════
    // ECHTE SEED-/SPREAD-PRAEDIKTION (UC "Perfect External Seed Trigger")
    //
    // CS2 wuerfelt die Streuung deterministisch:
    //   seed = SHA1(quantize(pitch), quantize(yaw), renderTick)[0..3]
    //   rng  = Valve-LCG mit seed+1
    //   dir  = forward + right * -sv.x + up * sv.y
    // Wir lesen die echten Usercmd-Winkel (NICHT dwViewAngles), rechnen die
    // aktuelle Inaccuracy aus der Waffen-VData und pruefen den vorhergesagten
    // Strahl gegen die Ziel-Knochen. Nur wenn zwei aufeinanderfolgende Ticks
    // treffen, wird geklickt. Das ersetzt das alte Penalty-/Speed-Hard-Gate:
    // auch im Lauf/Springen wird geschossen, sobald der simulierte Schuss
    // wirklich trifft. Fehlt eine Voraussetzung (Pattern/VData/Knochen), wird
    // bewusst fail-open gefeuert (Crosshair-ID ist ein Server-Trace).
    // ═════════════════════════════════════════════════════════════════════

    struct FiringModeFloat { float first, second; };

    static float FmValue(const FiringModeFloat& v, int mode) {
        return mode ? v.second : v.first;
    }

    // Valve-RNG (LCG + shuffle table) — exakt wie im Engine-Code.
    class ValveRng {
    public:
        void Seed(int s) {
            if (s == INT32_MIN) s = INT32_MAX;
            m_state = -std::abs(s);
            m_index = 0;
            m_seeded = false;
        }
        int Generate() {
            if (!m_seeded) {
                int v = -m_state;
                if (v < 1) v = 1;
                for (int j = 39; j >= 0; --j) {
                    v = Lcg(v);
                    if (j < 32) m_table[j] = v;
                }
                m_state = v;
                m_index = m_table[0];
                m_seeded = true;
            }
            m_state = Lcg(m_state);
            int idx = m_index / 0x4000000;
            if (idx < 0) idx = 0;
            if (idx > 31) idx = 31;
            m_index = m_table[idx];
            m_table[idx] = m_state;
            return m_index;
        }
        float RandomFloat(float mn = 0.f, float mx = 1.f) {
            const int raw = Generate();
            const float norm = fminf(0.99999988f, (float)raw * 4.6566129e-10f);
            return mn + norm * (mx - mn);
        }
    private:
        static int Lcg(int state) {
            const int k = state / 127773;
            int result = 16807 * (state - k * 127773) - 2836 * k;
            if (result < 0) result += 2147483647;
            return result;
        }
        int  m_state = 0;
        int  m_index = 0;
        int  m_table[32]{};
        bool m_seeded = false;
    };

    // Kompakter SHA1 (nur fuer 12-Byte-Seed noetig).
    class Sha1Hash {
    public:
        void Reset() {
            m_state[0] = 0x67452301; m_state[1] = 0xEFCDAB89;
            m_state[2] = 0x98BADCFE; m_state[3] = 0x10325476;
            m_state[4] = 0xC3D2E1F0;
            m_count = 0;
        }
        void Update(const void* data, size_t len) {
            const uint8_t* bytes = (const uint8_t*)data;
            size_t index = (size_t)(m_count & 63);
            m_count += len;
            size_t i = 0;
            if (index) {
                const size_t part = 64 - index;
                if (len >= part) {
                    memcpy(m_buf + index, bytes, part);
                    Transform(m_buf);
                    i = part;
                } else {
                    memcpy(m_buf + index, bytes, len);
                    return;
                }
            }
            for (; i + 64 <= len; i += 64)
                Transform(bytes + i);
            if (i < len)
                memcpy(m_buf, bytes + i, len - i);
        }
        void Final() {
            uint8_t pad[64]{};
            pad[0] = 0x80;
            const size_t index = (size_t)(m_count & 63);
            const size_t padLen = (index < 56) ? (56 - index) : (120 - index);
            const uint64_t bits = m_count * 8;
            Update(pad, padLen);
            uint8_t b[8]{};
            for (int i = 0; i < 8; ++i)
                b[7 - i] = (uint8_t)(bits >> (i * 8));
            Update(b, 8);
            for (int i = 0; i < 5; ++i) {
                m_digest[i * 4 + 0] = (uint8_t)(m_state[i] >> 24);
                m_digest[i * 4 + 1] = (uint8_t)(m_state[i] >> 16);
                m_digest[i * 4 + 2] = (uint8_t)(m_state[i] >> 8);
                m_digest[i * 4 + 3] = (uint8_t)(m_state[i]);
            }
        }
        uint32_t FirstU32() const {
            uint32_t r = 0;
            memcpy(&r, m_digest, sizeof(r));
            return r;
        }
    private:
        static uint32_t Rotl(uint32_t v, int n) {
            return (v << n) | (v >> (32 - n));
        }
        void Transform(const uint8_t* block) {
            uint32_t w[80]{};
            for (int i = 0; i < 16; ++i) {
                w[i] = ((uint32_t)block[i * 4] << 24) |
                       ((uint32_t)block[i * 4 + 1] << 16) |
                       ((uint32_t)block[i * 4 + 2] << 8) |
                       ((uint32_t)block[i * 4 + 3]);
            }
            for (int i = 16; i < 80; ++i)
                w[i] = Rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
            uint32_t a = m_state[0], b = m_state[1], c = m_state[2],
                     d = m_state[3], e = m_state[4];
            for (int i = 0; i < 80; ++i) {
                uint32_t f, k;
                if (i < 20)      { f = (b & c) | (~b & d);          k = 0x5A827999; }
                else if (i < 40) { f = b ^ c ^ d;                   k = 0x6ED9EBA1; }
                else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
                else             { f = b ^ c ^ d;                   k = 0xCA62C1D6; }
                const uint32_t tmp = Rotl(a, 5) + f + e + k + w[i];
                e = d; d = c; c = Rotl(b, 30); b = a; a = tmp;
            }
            m_state[0] += a; m_state[1] += b; m_state[2] += c;
            m_state[3] += d; m_state[4] += e;
        }
        uint32_t m_state[5]{};
        uint64_t m_count = 0;
        uint8_t  m_buf[64]{};
        uint8_t  m_digest[20]{};
    };

    static float NormalizeAngle(float a) {
        return a - floorf(a * 0.0027777778f + 0.5f) * 360.0f;
    }
    static float QuantizeAngle(float a) {
        return floorf(NormalizeAngle(a) * 2.0f) * 0.5f;
    }

    static uint32_t GetSpreadSeed(const Vector3& angles, int tick) {
        struct SeedBlob { float pitch; float yaw; int tick; } blob{};
        blob.pitch = QuantizeAngle(angles.x);
        blob.yaw   = QuantizeAngle(angles.y);
        blob.tick  = tick;
        Sha1Hash h;
        h.Reset();
        h.Update(&blob, sizeof(blob));
        h.Final();
        return h.FirstU32();
    }

    struct SeedShotData {
        float inaccuracy   = 0.f;
        float spread       = 0.f;
        float recoilIndex  = 0.f;
        int   itemDef      = 0;
        int   numBullets   = 0;
        int   weaponMode   = 0;
        bool  isWalking    = false;
    };

    // Vorhergesagte Streuung (UC premium_calculate_spread_rebuild, inkl. der
    // UC-Korrekturen: Revolver nur im Secondary-Mode, Negev-Ramp).
    static void CalculateSpread(int seed, const SeedShotData& d, float& outX, float& outY) {
        constexpr int kRevolver = 64;
        constexpr int kNegev    = 28;
        constexpr float kTwoPi  = 6.28318530718f;

        ValveRng rng;
        rng.Seed(seed);

        float inacR = rng.RandomFloat(0.f, 1.f);
        float inacA = rng.RandomFloat(0.f, kTwoPi);
        const bool revolverSecondary = (d.itemDef == kRevolver && d.weaponMode == 1);
        if (revolverSecondary) {
            inacR = 1.0f - (inacR * inacR);
        } else if (d.itemDef == kNegev && d.recoilIndex < 3.0f) {
            float v = inacR; int c = 3;
            do { --c; v *= v; } while ((float)c > d.recoilIndex);
            inacR = 1.0f - v;
        }
        inacR *= d.inaccuracy;

        float sprR = rng.RandomFloat(0.f, 1.f);
        float sprA = rng.RandomFloat(0.f, kTwoPi);
        if (revolverSecondary) {
            sprR = 1.0f - (sprR * sprR);
        } else if (d.itemDef == kNegev && d.recoilIndex < 3.0f) {
            float v = sprR; int c = 3;
            do { --c; v *= v; } while ((float)c > d.recoilIndex);
            sprR = 1.0f - v;
        }
        sprR *= d.spread;

        outX = cosf(sprA) * sprR + cosf(inacA) * inacR;
        outY = sinf(sprA) * sprR + sinf(inacA) * inacR;
    }

    static bool ValidFm(const FiringModeFloat& v, float lo, float hi) {
        return isfinite(v.first) && isfinite(v.second) &&
               v.first >= lo && v.first <= hi &&
               v.second >= lo && v.second <= hi;
    }

    // Liest VData/Weapon/Pawn und rekonstruiert Inaccuracy + Spread.
    static bool ReadSeedShotData(uintptr_t pawn, uintptr_t weapon, uintptr_t vdata,
                                 int wid, SeedShotData& d) {
        FiringModeFloat inacMove{}, maxSpeed{}, spreadFm{};
        if (!g_mem.Read(vdata + schemas::m_flInaccuracyMove, inacMove)) return false;
        if (!g_mem.Read(vdata + schemas::m_flMaxSpeed, maxSpeed)) return false;
        if (!g_mem.Read(vdata + schemas::m_flSpread, spreadFm)) return false;
        // Weite Bereiche: LMG/Negev haben legitime Move-Inaccuracy > 5.
        // Ein zu enger Check wuerde die Praediktion unnoetig abschalten.
        if (!ValidFm(inacMove, 0.f, 100.f) || !ValidFm(maxSpeed, 1.f, 1000.f) ||
            !ValidFm(spreadFm, 0.f, 1.f)) return false;

        const float jumpInitial = g_mem.Read<float>(vdata + schemas::m_flInaccuracyJumpInitial);
        const float jumpApex    = g_mem.Read<float>(vdata + schemas::m_flInaccuracyJumpApex);
        d.numBullets  = g_mem.Read<int32_t>(vdata + schemas::m_nNumBullets);
        d.weaponMode  = g_mem.Read<int32_t>(weapon + schemas::m_weaponMode);
        const float turning = g_mem.Read<float>(weapon + schemas::m_flTurningInaccuracy);
        const float penalty = g_mem.Read<float>(weapon + schemas::m_fAccuracyPenalty);
        d.recoilIndex = g_mem.Read<float>(weapon + schemas::m_flRecoilIndex);
        d.itemDef     = wid;
        d.isWalking   = g_mem.Read<uint8_t>(pawn + schemas::m_bIsWalking) != 0;

        if (d.weaponMode < 0 || d.weaponMode > 1) return false;
        if (!isfinite(jumpInitial) || jumpInitial < 0.f || jumpInitial > 100.f) return false;
        if (!isfinite(jumpApex) || jumpApex < 0.f || jumpApex > 100.f) return false;
        if (!isfinite(turning) || turning < 0.f || turning > 100.f) return false;
        if (!isfinite(penalty) || penalty < 0.f || penalty > 100.f) return false;
        if (!isfinite(d.recoilIndex) || d.recoilIndex < 0.f || d.recoilIndex > 10000.f) return false;
        if (d.numBullets < 0 || d.numBullets > 64) d.numBullets = 0;

        const float maxSpd = FmValue(maxSpeed, d.weaponMode);
        const uint32_t flags = g_mem.Read<uint32_t>(pawn + schemas::m_fFlags);
        const bool onGround  = (flags & 1) != 0;
        const uint8_t moveType = g_mem.Read<uint8_t>(pawn + schemas::m_MoveType);

        Vector3 vel = g_mem.Read<Vector3>(pawn + schemas::m_vecVelocity);
        float speed = sqrtf(vel.x * vel.x + vel.y * vel.y);
        if (!isfinite(speed) || speed > 2000.f) {
            vel = g_mem.Read<Vector3>(pawn + schemas::m_vecAbsVelocity);
            speed = sqrtf(vel.x * vel.x + vel.y * vel.y);
        }
        if (!isfinite(speed) || speed < 0.f || speed > 2000.f) speed = 0.f;

        const float edge0 = maxSpd * 0.34f;
        const float edge1 = maxSpd * 0.95f;
        float moveFactor;
        if (edge0 == edge1) {
            moveFactor = (speed - edge1 >= 0.f) ? 1.f : 0.f;
        } else {
            moveFactor = (speed - edge0) / (edge1 - edge0);
            if (moveFactor < 0.f) moveFactor = 0.f;
            if (moveFactor > 1.f) moveFactor = 1.f;
        }

        float moveInc = 0.f;
        if (moveFactor > 0.f) {
            // UC-Korrektur: 0.25er-Kurve nur wenn NICHT walking.
            if (!d.isWalking) moveFactor = powf(moveFactor, 0.25f);
            moveInc = moveFactor * FmValue(inacMove, d.weaponMode);
        }

        float total = turning + moveInc;

        if (moveType != 9 && !onGround) {
            const float jumpVel = sqrtf(301.993f);   // sv_jump_impulse Default
            const float curVel  = sqrtf(fabsf(vel.z));
            const float lo      = jumpVel * 0.25f;
            float air;
            if (lo == jumpVel) {
                air = (curVel - jumpVel >= 0.f) ? jumpInitial : jumpApex;
            } else {
                const float frac = (curVel - lo) / (jumpVel - lo);
                air = jumpApex + frac * (jumpInitial - jumpApex);
            }
            if (air < 0.f) air = 0.f;
            else air = fminf(jumpInitial * 2.0f, air);
            total += air;
        }

        total += penalty;
        if (!isfinite(total)) return false;
        if (total < 0.f) total = 0.f;
        if (total > 1.f) total = 1.f;

        d.inaccuracy = total;
        d.spread     = FmValue(spreadFm, d.weaponMode);
        return isfinite(d.spread) && d.spread >= 0.f && d.spread <= 1.f;
    }

    // Usercmd-Winkel + Sequenz (UC-Pattern 4C 8B 35 ..., Sequence @ +0x5910,
    // Stride 152, Angle-Ptr @ cmd+0x40 -> base_pb+0x40 -> +0x18/+0x1C).
    struct CmdSample { Vector3 angles{}; int sequence = 0; };

    static bool ReadCmdAngles(CmdSample& out) {
        out = {};
        const uintptr_t rva = SigScanUsercmdArrayRva();
        if (!rva || !g_client) return false;
        const uintptr_t arr = g_mem.Read<uintptr_t>(g_client + rva);
        if (arr < 0x10000) return false;
        const uintptr_t base = g_mem.Read<uintptr_t>(arr);
        if (base < 0x10000) return false;

        const int32_t seq = g_mem.Read<int32_t>(base + 0x5910);
        if (seq <= 0 || seq > 100000000) return false;
        const uintptr_t cmd = base + (uintptr_t)152 * (uint32_t)(seq % 150);
        if (g_mem.Read<int32_t>(cmd + 8) != seq) return false;

        const uintptr_t pb = g_mem.Read<uintptr_t>(cmd + 0x40);
        if (pb < 0x10000) return false;
        const uintptr_t ang = g_mem.Read<uintptr_t>(pb + 0x40);
        if (ang < 0x10000) return false;

        const float px = g_mem.Read<float>(ang + 0x18);
        const float py = g_mem.Read<float>(ang + 0x1c);
        if (!isfinite(px) || !isfinite(py)) return false;
        if (px < -90.f || px > 90.f || py < -180.f || py > 180.f) return false;
        if (px == 0.f && py == 0.f) return false;

        out.angles   = Vector3{ px, py, 0.f };
        out.sequence = (int)seq;
        return true;
    }

    static bool ReadGlobalTick(int& tick) {
        if (!g_client) return false;
        // UC-Fix: m_nTickBase des lokalen Controllers ist der Tick, den der
        // Client fuer den naechsten Usercmd praediziert. globalvars+0x44 ist
        // nur Fallback (kann zwischen Ticks stehenbleiben -> falscher Seed).
        const uintptr_t ctrl = g_mem.Read<uintptr_t>(g_client + offsets::dwLocalPlayerController);
        if (ctrl >= 0x10000) {
            const int tc = g_mem.Read<int32_t>(ctrl + schemas::m_nTickBase);
            if (tc > 0 && tc < 100000000) {
                tick = tc;
                return true;
            }
        }
        const uintptr_t gv = g_mem.Read<uintptr_t>(g_client + offsets::dwGlobalVars);
        if (gv < 0x10000) return false;
        const int t = g_mem.Read<int32_t>(gv + 0x44);
        if (t <= 0 || t > 100000000) return false;
        tick = t;
        return true;
    }

    // Zweite Tick-Quelle (GlobalVars), falls m_nTickBase um 1 versetzt ist.
    // Der Seed ist tick-sensitiv — ein Tick Unterschied = anderer Zufall.
    static bool ReadAltTick(int primary, int& alt) {
        if (!g_client) return false;
        const uintptr_t gv = g_mem.Read<uintptr_t>(g_client + offsets::dwGlobalVars);
        if (gv < 0x10000) return false;
        const int t = g_mem.Read<int32_t>(gv + 0x44);
        if (t <= 0 || t > 100000000 || t == primary) return false;
        alt = t;
        return true;
    }

    static Vector3 ReadViewPunch(uintptr_t pawn) {
        // UC-Referenz nutzt m_aimPunchAngle (Richtung des Geschosses). In CS2
        // liegt der Punch in CCSPlayer_AimPunchServices (m_predictableBaseAngle,
        // +0x50). Kamera-Punch (+0x48) ist nur ein visueller Fallback.
        const uintptr_t aim = g_mem.Read<uintptr_t>(pawn + schemas::m_pAimPunchServices);
        if (aim >= 0x10000) {
            Vector3 p = g_mem.Read<Vector3>(aim + schemas::m_predictableBaseAngle);
            if (isfinite(p.x) && isfinite(p.y) && fabsf(p.x) < 45.f && fabsf(p.y) < 45.f &&
                (p.x != 0.f || p.y != 0.f))
                return p;
        }
        const uintptr_t cam = g_mem.Read<uintptr_t>(pawn + schemas::m_pCameraServices);
        if (cam >= 0x10000) {
            Vector3 p = g_mem.Read<Vector3>(cam + schemas::m_vecCsViewPunchAngle);
            if (isfinite(p.x) && isfinite(p.y) && fabsf(p.x) < 45.f && fabsf(p.y) < 45.f)
                return p;
        }
        return Vector3{};
    }

    // Seed-Trefferpruefung: Capsules an den Modell-Knochen. Radien bewusst
    // etwas groesser als reine Hitboxen (Interp-Lag ~1 Tick), aber deutlich
    // kleiner als der alte grosszuegige Ray-Check.
    struct SeedCapSeg { int a; int b; float r; };
    static constexpr SeedCapSeg kSeedCaps[] = {
        { 6,  6, 4.8f},                    // Kopf
        { 5,  6, 4.2f}, { 4,  5, 4.6f},    // Hals / Brust
        { 2,  4, 5.8f}, { 0,  2, 6.2f},    // Torso / Bauch
        {22, 23, 4.2f}, {23, 24, 3.8f},    // Bein L
        {25, 26, 4.2f}, {26, 27, 3.8f},    // Bein R
        { 4,  8, 3.6f}, { 8,  9, 3.2f},    // Arm L
        { 4, 13, 3.6f}, {13, 14, 3.2f},    // Arm R
    };

    static bool SeedRayHitsBones(const Vector3& eye, const Vector3& dir,
                                 const Vector3 bones[30], uint32_t mask) {
        for (const SeedCapSeg& seg : kSeedCaps) {
            if (!(mask & (1u << seg.a)) || !(mask & (1u << seg.b))) continue;
            if (SegmentRayDistSq(bones[seg.a], bones[seg.b], eye, dir) <= seg.r * seg.r)
                return true;
        }
        return false;
    }

    static bool BuildShotDir(const Vector3& view, const Vector3& spread, Vector3& out) {
        constexpr float kDeg = 3.14159265f / 180.f;
        const float sp = sinf(view.x * kDeg), cp = cosf(view.x * kDeg);
        const float sy = sinf(view.y * kDeg), cy = cosf(view.y * kDeg);
        const float fx = cp * cy, fy = cp * sy, fz = -sp;
        const float rx = -sy,    ry = cy,     rz = 0.f;
        const float ux = sp * cy, uy = sp * sy, uz = cp;
        float dx = fx + rx * (-spread.x) + ux * spread.y;
        float dy = fy + ry * (-spread.x) + uy * spread.y;
        float dz = fz + rz * (-spread.x) + uz * spread.y;
        const float len = sqrtf(dx * dx + dy * dy + dz * dz);
        if (!isfinite(len) || len < 1e-6f) return false;
        out = Vector3{ dx / len, dy / len, dz / len };
        return true;
    }

    enum class SeedResult { Unavailable, Hit, Miss };

    // Grund des letzten Unavailable-Ergebnisses (Diagnose im Log).
    static const char* s_seedReason = "?";

    static SeedResult CheckSeedPrediction(const GameCache& cache, uintptr_t localPawn,
                                          uintptr_t weapon, uintptr_t targetPawn, int wid,
                                          int& outTick, int& outSeq, bool verbose) {
        outTick = 0; outSeq = 0;
        if (!localPawn || !weapon || !targetPawn) {
            s_seedReason = "Pawn/Weapon/Target fehlt";
            return SeedResult::Unavailable;
        }

        const uintptr_t vdata = g_mem.Read<uintptr_t>(weapon + schemas::m_nSubclassID + 8);
        if (vdata < 0x10000) {
            s_seedReason = "VData-Pointer";
            return SeedResult::Unavailable;
        }

        int tick = 0;
        if (!ReadGlobalTick(tick)) {
            s_seedReason = "Tick (m_nTickBase/GlobalVars)";
            return SeedResult::Unavailable;
        }
        int altTick = 0;
        const bool hasAltTick = ReadAltTick(tick, altTick);

        CmdSample cmd;
        if (!ReadCmdAngles(cmd)) {
            s_seedReason = "Usercmd-Array/Winkel";
            return SeedResult::Unavailable;
        }

        SeedShotData shot;
        if (!ReadSeedShotData(localPawn, weapon, vdata, wid, shot)) {
            s_seedReason = "VData-Werte (Spread/Inaccuracy)";
            return SeedResult::Unavailable;
        }

        const uintptr_t node = g_mem.Read<uintptr_t>(targetPawn + schemas::m_pGameSceneNode);
        if (!node) {
            s_seedReason = "Target-SceneNode";
            return SeedResult::Unavailable;
        }
        const Vector3 tOrg = g_mem.Read<Vector3>(node + schemas::m_vecAbsOrigin);
        if (!isfinite(tOrg.x) || !isfinite(tOrg.y) || !isfinite(tOrg.z)) {
            s_seedReason = "Target-Origin";
            return SeedResult::Unavailable;
        }
        Vector3 bones[30]{};
        const uint32_t mask = ReadTargetBoneWorld(node, tOrg, bones);
        if (!mask) {
            s_seedReason = "Target-Bones";
            return SeedResult::Unavailable;
        }

        // Augenposition: Origin + m_vecViewOffset (Fallback: Stand/Crouch-Hoehe).
        Vector3 eye{};
        bool eyeOk = false;
        const uintptr_t lNode = g_mem.Read<uintptr_t>(localPawn + schemas::m_pGameSceneNode);
        if (lNode) {
            const Vector3 lo = g_mem.Read<Vector3>(lNode + schemas::m_vecAbsOrigin);
            if (isfinite(lo.x) && isfinite(lo.y) && isfinite(lo.z)) {
                eye = lo;
                const Vector3 vo = g_mem.Read<Vector3>(localPawn + schemas::m_vecViewOffset);
                if (isfinite(vo.x) && isfinite(vo.y) && isfinite(vo.z) &&
                    fabsf(vo.z) > 1.f && fabsf(vo.z) < 100.f) {
                    eye.x += vo.x; eye.y += vo.y; eye.z += vo.z;
                } else {
                    const uint32_t flags = g_mem.Read<uint32_t>(localPawn + schemas::m_fFlags);
                    eye.z += (flags & 2) ? 48.f : 64.f;
                }
                eyeOk = true;
            }
        }
        if (!eyeOk && isfinite(cache.localEyePos.x)) eye = cache.localEyePos;
        if (!isfinite(eye.x) || !isfinite(eye.y) || !isfinite(eye.z)) {
            s_seedReason = "Eye-Position";
            return SeedResult::Unavailable;
        }

        // Seed nutzt die ROHEN Usercmd-Winkel; der Strahl die Kamera-Sicht.
        // Zwei plausible Sicht-Varianten: Usercmd+Punch (UC-Referenz) und
        // dwViewAngles (visuelles Fadenkreuz). Je nach Build enthaelt eine
        // davon den Punch — wir akzeptieren den Tick, wenn eine Variante
        // trifft (verhindert systematisches Halten durch Punch-Drift).
        const Vector3 punch = ReadViewPunch(localPawn);
        Vector3 views[2] = {
            Vector3{ cmd.angles.x + punch.x, cmd.angles.y + punch.y, 0.f },
            Vector3{ cmd.angles.x, cmd.angles.y, 0.f },
        };
        int viewCount = 1;
        Vector3 va{};
        if (ReadViewAngles(va) && isfinite(va.x) && isfinite(va.y)) {
            const float d = fabsf(va.x - views[0].x) + fabsf(va.y - views[0].y);
            if (d > 0.01f && d < 30.f) {
                views[1] = Vector3{ va.x, va.y, 0.f };
                viewCount = 2;
            }
        }

        // Kandidaten-Ticks: Der 30ms-Klick kann auf dem aktuellen ODER dem
        // naechsten Tick verarbeitet werden. Zusaetzlich kann m_nTickBase
        // gegenueber GlobalVars um 1 versetzt sein. Wir pruefen alle
        // Kombinationen und feuern, wenn MINDESTENS EINE trifft (Union).
        // Ein Schnitt (alle muessen treffen) hat den Trigger beim ersten
        // Test fast dauerhaft gehalten — die Tick-Seeds sind unabhaengig.
        constexpr int kCandidateTicks = 2;
        int tickSrc[2] = { tick, altTick };
        const int tickSrcCount = hasAltTick ? 2 : 1;
        bool anyHit = false;
        int  hitTick = 0;
        float lastSx = 0.f, lastSy = 0.f;
        for (int ti = 0; ti < tickSrcCount && !anyHit; ++ti) {
            for (int off = 0; off < kCandidateTicks && !anyHit; ++off) {
                const int candTick = tickSrc[ti] - 1 + off;
                const uint32_t seed = GetSpreadSeed(cmd.angles, candTick);
                float sx = 0.f, sy = 0.f;
                CalculateSpread((int)(seed + 1u), shot, sx, sy);
                lastSx = sx; lastSy = sy;
                for (int vi = 0; vi < viewCount && !anyHit; ++vi) {
                    Vector3 dir{};
                    if (!BuildShotDir(views[vi], Vector3{ sx, sy, 0.f }, dir))
                        return SeedResult::Unavailable;
                    if (SeedRayHitsBones(eye, dir, bones, mask)) {
                        anyHit = true;
                        hitTick = candTick;
                    }
                }
            }
        }
        if (!anyHit) {
            if (verbose) {
                printf("[trigger] seed-miss tick=%d/%d alt=%d seq=%d cmd=(%.1f,%.1f) inac=%.3f spread=%.3f rec=%.2f sv=(%.3f,%.3f)\n",
                       tick, tick + 1, hasAltTick ? altTick : 0, cmd.sequence,
                       cmd.angles.x, cmd.angles.y, shot.inaccuracy,
                       shot.spread, shot.recoilIndex, lastSx, lastSy);
            }
            outTick = tick;
            outSeq  = cmd.sequence;
            return SeedResult::Miss;
        }

        // Tick waehrend der Rechnung gewechselt -> Ergebnis ist stale.
        int tick2 = 0;
        if (!ReadGlobalTick(tick2) || tick2 != tick)
            return SeedResult::Unavailable;

        outTick = hitTick;
        outSeq  = cmd.sequence;
        if (verbose) {
            printf("[trigger] seed-HIT  tick=%d seq=%d cmd=(%.1f,%.1f) inac=%.3f spread=%.3f rec=%.2f\n",
                   outTick, outSeq, cmd.angles.x, cmd.angles.y,
                   shot.inaccuracy, shot.spread, shot.recoilIndex);
        }
        return SeedResult::Hit;
    }

    // Wandstrecken entlang des Strahls eye + d*t (0..tEnd) messen: 4u-Sampling
    // ueber MapCollision::PointInWall; zusammenhaengende Treffer = eine Wand.
    // outMax = dickste Wand, outSum = alle zusammen, outRuns = Anzahl Waende.
    // Rueckgabe: true = mindestens eine Wand durchquert.
    static bool RayWallStats(const Vector3& eye, const Vector3& d, float tEnd,
                             float& outMax, float& outSum, int& outRuns) {
        outMax = 0.f; outSum = 0.f; outRuns = 0;
        if (tEnd <= 0.f) return false;
        if (tEnd > 6000.f) tEnd = 6000.f; // Sicherheitskappe
        const float step = 4.f;
        float cur = 0.f;
        for (float t = step * 0.5f; t <= tEnd; t += step) {
            const float px = eye.x + d.x * t;
            const float py = eye.y + d.y * t;
            const float pz = eye.z + d.z * t;
            if (MapCollision::PointInWall(px, py, pz)) {
                cur += step;
            } else if (cur > 0.f) {
                if (cur > outMax) outMax = cur;
                outSum += cur;
                outRuns++;
                cur = 0.f;
            }
        }
        if (cur > 0.f) {
            if (cur > outMax) outMax = cur;
            outSum += cur;
            outRuns++;
        }
        return outRuns > 0;
    }

    struct WallbangTarget { uintptr_t pawn = 0; int team = 0; float thick = 0.f; float tHit = 0.f; };

    // Wallbang-Ziel suchen: Fadenkreuz-Strahl auf einem Gegner-Modell UND
    // dazwischen eine Wand mit Dicke <= triggerbotWallbangMaxThick. Der
    // billige Vor-Filter (Abstand des Ursprungs vom Strahl) haelt die
    // Knochen-Reads bei ~0-2 pro Frame. Kein Map-Grid -> kein Wallbang.
    static bool AcquireWallbangTarget(const GameCache& cache, uintptr_t localPawn,
                                      WallbangTarget& out) {
        if (!MapCollision::Ready() || !g_cfg.triggerbotWallbang) return false;
        if (cache.playerCount <= 0) return false;
        int maxThick = g_cfg.triggerbotWallbangMaxThick;
        if (maxThick < 4) maxThick = 4;
        Vector3 eye, va;
        if (!ReadEyeAngles(cache, localPawn, eye, va)) return false;
        const float p = va.x * (3.14159265f / 180.f);
        const float y = va.y * (3.14159265f / 180.f);
        const float cp = cosf(p);
        const Vector3 d{ cp * cosf(y), cp * sinf(y), -sinf(p) };

        bool found = false;
        float bestT = 0.f;
        for (int i = 0; i < cache.playerCount; i++) {
            const PlayerData& pl = cache.players[i];
            if (!pl.alive || !pl.pawnAddr) continue;
            if (pl.team < 2 || pl.team > 3) continue;
            if (g_cfg.triggerbotCheckTeam && pl.team == cache.localTeam) continue;
            // Vor-Filter: Ursprung grob am Strahl? (Knochen liegen laut
            // ReadTargetBoneWorld-Filter <150u um den Ursprung.)
            const float wx = pl.worldOrigin.x - eye.x;
            const float wy = pl.worldOrigin.y - eye.y;
            const float wz = pl.worldOrigin.z - eye.z;
            const float wd = wx * d.x + wy * d.y + wz * d.z;
            if (wd < 64.f) continue;                       // zu nah/hinter uns
            const float perp2 = (wx * wx + wy * wy + wz * wz) - wd * wd;
            if (perp2 > 200.f * 200.f) continue;           // neben dem Strahl
            uintptr_t node = g_mem.Read<uintptr_t>(pl.pawnAddr + schemas::m_pGameSceneNode);
            if (!node) continue;
            Vector3 org = g_mem.Read<Vector3>(node + schemas::m_vecAbsOrigin);
            Vector3 bones[30]{};
            uint32_t mask = ReadTargetBoneWorld(node, org, bones);
            if (!mask) continue;                           // nicht pruefbar -> kein Wallbang
            float tHit = 0.f;
            if (!CrosshairOnBones(eye, va, bones, mask, &tHit)) continue;
            float wmax = 0.f, wsum = 0.f;
            int wruns = 0;
            if (!RayWallStats(eye, d, tHit, wmax, wsum, wruns)) continue; // keine Wand -> normaler Weg
            if (wmax > (float)maxThick) continue;          // zu dick -> nicht moeglich
            if (!found || tHit < bestT) {
                found  = true;
                bestT  = tHit;
                out.pawn  = pl.pawnAddr;
                out.team  = pl.team;
                out.thick = wmax;
                out.tHit  = tHit;
            }
        }
        return found;
    }

    // Ziel-ID-Timer als Debug-Werte (Semantik kalibrieren).
    static float IdTimerTs(uintptr_t pawn, uintptr_t timerOff) {
        if (!pawn || !timerOff) return 0.f;
        return g_mem.Read<float>(pawn + timerOff + 0x4);
    }

    // Waffen-ID robust lesen (AttributeManager driftet je nach Dump-Klasse).
    int ReadWeaponId(uintptr_t weapon) {
        if (!weapon) return 0;
        uintptr_t tryMgr[] = {
            schemas::m_AttributeManager,
            (uintptr_t)0x1290, // C_EconEntity (Waffen, aktuell)
            (uintptr_t)0x11A8, // alter Fallback
            (uintptr_t)0x13D0, // alter Cache-Wert
            (uintptr_t)0x14C8, // C_Chicken (falls Updater falsch liegt)
        };
        for (uintptr_t mgr : tryMgr) {
            if (!mgr) continue;
            uintptr_t eiv = weapon + mgr + schemas::m_Item;
            int16_t id = g_mem.Read<int16_t>(eiv + schemas::m_iItemDefinitionIndex);
            if (id > 0 && id < 1000) return (int)id;
        }
        return 0;
    }

    uintptr_t ReadActiveWeapon(uintptr_t localPawn) {
        uintptr_t ws = g_mem.Read<uintptr_t>(localPawn + schemas::m_pWeaponServices);
        if (!ws) return 0;
        int32_t handle = g_mem.Read<int32_t>(ws + 0x60); // m_hActiveWeapon
        if (handle <= 0) return 0;
        uintptr_t entitySystem = g_mem.Read<uintptr_t>(g_client + offsets::dwEntityList);
        if (!entitySystem) return 0;
        int idx = handle & 0x7FFF;
        uintptr_t list = g_mem.Read<uintptr_t>(entitySystem + 0x10 + 8 * (idx >> 9));
        if (!list) return 0;
        return g_mem.Read<uintptr_t>(list + kEntStridePrimary * (idx & 0x1FF));
    }

    void RunLegacy(const GameCache& cache, int scrW, int scrH) {
        const float cx = scrW * 0.5f, cy = scrH * 0.5f;
        const float trigPx = g_cfg.triggerbotPx;
        const float radiusSq = trigPx * trigPx;
        DWORD ageMs = GetTickCount() - cache.stampMs;

        bool fired = false;
        for (int ti = 0; ti < cache.playerCount; ti++) {
            const auto& p = cache.players[ti];
            if (!p.alive) continue;
            if (g_cfg.triggerbotCheckTeam && p.team == cache.localTeam) continue;
            if (g_cfg.triggerbotCheckVis && !p.visible) continue;

            // Brusthohe als Trefferpunkt (vorhergesagt)
            Vector3 pred = PredictPos(p.worldOrigin, p.velocity, ageMs);
            Vector3 chestPos{ pred.x, pred.y,
                              pred.z + (p.crouching ? 48.f : 64.f) };
            Vector2 scr;
            if (!WorldToScreen(chestPos, scr, cache.vm, scrW, scrH)) continue;

            float dx = scr.x - cx, dy = scr.y - cy;
            if (dx * dx + dy * dy > radiusSq) continue;

            DWORD now = GetTickCount();
            if (now - s_lastShot >= (DWORD)g_cfg.triggerbotDelay) {
                FireClick(now);
                if (g_cfg.triggerbotRecoil > 0.f)
                    SimulateMouseMoveExternal(0, (int)g_cfg.triggerbotRecoil);
                s_lastShot = now;
                fired = true;
            }
            break;
        }

        // Wallbang-Fallback (kein sichtbares Ziel im Pixel-Radius): Ziel kommt
        // aus Knochen-Ray + Wandstaerke-Check, gleiche Delay-Logik.
        if (!fired && g_cfg.triggerbotWallbang) {
            uintptr_t localPawn = GetLocalPawn();
            WallbangTarget wb;
            if (localPawn && AcquireWallbangTarget(cache, localPawn, wb)) {
                DWORD now2 = GetTickCount();
                if (now2 - s_lastShot >= (DWORD)g_cfg.triggerbotDelay) {
                    FireClick(now2);
                    if (g_cfg.triggerbotRecoil > 0.f)
                        SimulateMouseMoveExternal(0, (int)g_cfg.triggerbotRecoil);
                    s_lastShot = now2;
                }
            }
        }
    }
} // namespace

void RunTriggerbot(const GameCache& cache, const UtilCache& utilCache, int scrW, int scrH) {
    DWORD nowT = GetTickCount();
    TickClickUp(nowT); // offenes DOWN immer schließen (nie hängen lassen)
    if (!g_cfg.triggerbotEnable || !cache.valid) return;
    if (g_menuOpen) { ResetTrack(); return; }
    if (!GameKeyDown(g_cfg.triggerbotKey)) { ResetTrack(); return; }

    int mode = g_cfg.triggerbotMode;
    if (mode < 0 || mode > 2) mode = 2;
    if (mode == 0) { RunLegacy(cache, scrW, scrH); return; }

    if (!s_randInit) { srand(GetTickCount()); s_randInit = true; }

    DWORD now = GetTickCount();

    uintptr_t localPawn = GetLocalPawn(); // Controller-Handle (kein dw nötig)
    if (!localPawn) { ResetTrack(); return; }

    // Tot? -> nichts tun
    {
        uint8_t life = g_mem.Read<uint8_t>(localPawn + schemas::m_lifeState);
        int32_t hp = g_mem.Read<int32_t>(localPawn + schemas::m_iHealth);
        if (life != 0 || hp <= 0) { ResetTrack(); return; }
    }

    // ── 1) UC Crosshair-ID (Server-Trace) ─────────────────────────────────
    int32_t crossId = g_mem.Read<int32_t>(localPawn + schemas::m_iIDEntIndex);
    bool targetValid = false;
    uintptr_t targetPawn = 0;
    int targetTeam = 0;

    if (crossId > 0 && crossId < 2048) {
        uintptr_t entitySystem = g_mem.Read<uintptr_t>(g_client + offsets::dwEntityList);
        targetPawn = ResolveEntIndex(entitySystem, crossId);
        if (targetPawn) {
            uint8_t tLife = g_mem.Read<uint8_t>(targetPawn + schemas::m_lifeState);
            int32_t tHp = g_mem.Read<int32_t>(targetPawn + schemas::m_iHealth);
            uint8_t tTeam = g_mem.Read<uint8_t>(targetPawn + schemas::m_iTeamNum);
            if (tLife == 0 && tHp > 0 && tHp <= 100 && tTeam >= 2 && tTeam <= 3) {
                targetTeam = (int)tTeam;
                if (g_cfg.triggerbotCheckTeam && targetTeam == cache.localTeam) {
                    targetValid = false; // Teammate
                } else {
                    targetValid = true;
                    // Optionaler Gegencheck. Die Crosshair-ID kommt vom
                    // Server-Trace und trifft per Definition nur Sichtbares —
                    // der frueher hier stehende Naeherungs-Check (<50u ueber
                    // Cache-Origins) hat bei stale Cache JEDEN Schuss
                    // verworfen. Jetzt exakter Pawn-Vergleich, und ohne Match
                    // fail-open (ID bleibt der Beweis).
                    if (g_cfg.triggerbotCheckVis) {
                        int hit = -1;
                        for (int i = 0; i < cache.playerCount; i++) {
                            if (cache.players[i].pawnAddr == targetPawn) { hit = i; break; }
                        }
                        if (hit >= 0 && !cache.players[hit].visible) targetValid = false;
                    }
                }
            }
        }
    }

    // Diagnose (max. 1x/2s, nur solange der Trigger-Key gehalten wird).
    {
        static DWORD s_lastTrigDbg = 0;
        DWORD nd = GetTickCount();
        if (nd - s_lastTrigDbg > 2000) {
            s_lastTrigDbg = nd;
            printf("[trigger] crossId=%d target=%d valid=%d team=%d cache=%d key=0x%X mode=%d visCheck=%d\n",
                   (int)crossId, targetPawn != 0, (int)targetValid, targetTeam,
                   cache.playerCount, g_cfg.triggerbotKey, g_cfg.triggerbotMode,
                   (int)g_cfg.triggerbotCheckVis);
        }
    }

    // ── 1b) Smoke-Check: Crosshair-Trace geht DURCH Smoke — halten! ───────
    // (Server liefert ID auch hinterm Nebel; Schuss wäre blind.)
    if (targetValid && g_cfg.triggerSmokeCheck) {
        uintptr_t tNode = g_mem.Read<uintptr_t>(targetPawn + schemas::m_pGameSceneNode);
        if (tNode) {
            Vector3 tOrg = g_mem.Read<Vector3>(tNode + schemas::m_vecAbsOrigin);
            if (SmokeBlocksShot(cache.localEyePos, tOrg, utilCache.zones, utilCache.count))
                targetValid = false;
        }
    }

    // ── 1c) Wallbang: Crosshair-ID fehlt (Gegner hinter duenner Wand) ──────
    // Eigener Knochen-Ray + Wandstaerke aus den Kollisions-Bins. Nur hier
    // wird auf Ziele OHNE Server-ID geschossen — und nur, wenn WIRKLICH eine
    // Wand im Weg ist und ihre Dicke <= MaxDicke. Ohne Map-Grid: kein Wallbang.
    bool wallbangShot = false;
    float wallbangThick = 0.f;
    if (!targetValid && g_cfg.triggerbotWallbang) {
        WallbangTarget wb;
        if (AcquireWallbangTarget(cache, localPawn, wb)) {
            targetValid   = true;
            targetPawn    = wb.pawn;
            targetTeam    = wb.team;
            wallbangShot  = true;
            wallbangThick = wb.thick;
        }
    }

    // ── 2) Flick-Latch (Omnis). Frueher waren 2 aufeinanderfolgende
    // ID-Frames Pflicht — bei hoher FPS / Interp-Flackern fuehrte das zu
    // "feuert fast nie". Ghost-/Hold-Frames werden jetzt stattdessen vom
    // Seed- bzw. Ray-Check verworfen, darum reicht 1 gueltiger Frame.
    if (targetValid) {
        s_lastValid = now;
        s_consec++;
        if (!s_tracking && s_consec >= 1) {
            s_tracking = true;
            s_firstSeen = now;
            int j = g_cfg.triggerbotJitter;
            if (j < 0) j = 0; if (j > 200) j = 200;
            s_jitterMs = (j > 0) ? (rand() % (j + 1)) : 0;
        }
    } else {
        if (s_tracking && (now - s_lastValid) <= (DWORD)(g_cfg.triggerbotLatchMs < 0 ? 0 : g_cfg.triggerbotLatchMs)) {
            // Fadenkreuz flackert über Kante — Delay NICHT zurücksetzen,
            // aber nicht in die Luft schiessen.
            return;
        }
        ResetTrack();
        return;
    }

    // ── 3) Reaktions-Delay + Jitter (humanized, UC trigger_delay) ──────────
    {
        DWORD need = (DWORD)g_cfg.triggerbotDelay + (DWORD)s_jitterMs;
        if (now - s_firstSeen < need) return;
    }

    // ── 4) Burst-Gap (min. Abstand zwischen Schüssen) ──────────────────────
    {
        int gap = g_cfg.triggerbotBurstGap;
        if (gap < 0) gap = 0;
        if (gap > 0 && (now - s_lastShot) < (DWORD)gap) return;
    }

    // ── 5) Waffen-Checks + ECHTE Seed-/Spread-Praediktion ──────────────────
    // Altes Penalty-/Speed-Gate ist ersetzt: es hat den Trigger fast dauerhaft
    // gehalten (Penalty nach jedem Schuss, Shift-Walk > 60 u/s). Jetzt wird
    // der naechste Schuss deterministisch simuliert und nur gefeuert, wenn
    // der vorhergesagte Strahl das Ziel wirklich trifft.
    float penalty = 0.f;
    float speed2d = 0.f;
    int wid = 0;
    bool scoped = true;
    SeedResult seedRes = SeedResult::Unavailable;
    int seedTick = 0, seedSeq = 0;
    {
        uintptr_t weapon = ReadActiveWeapon(localPawn);
        bool wantSeed = (mode == 2 && g_cfg.triggerbotSeedGate);
        // LAUTE Diagnose: ohne Weapon-Handle ist keine Praediktion moeglich.
        if (!weapon && wantSeed && now - s_lastWarn > 5000) {
            s_lastWarn = now;
            printf("[trigger] WARN: kein Weapon-Handle (Seed aus, fail-open) — dwEntityList/m_pWeaponServices prüfen!\n");
        }
        if (weapon && g_cfg.triggerbotBlockBadWeapons) {
            wid = ReadWeaponId(weapon);
            if (IsBadWeapon(wid)) return; // Nade/C4/Messer/Zeus halten, Delay behalten
            int32_t clip = g_mem.Read<int32_t>(weapon + schemas::m_iClip1);
            // clip==0 nur blocken wenn Feld plausibel (sonst Offset-Drift)
            if (clip == 0) {
                // Gegenprobe: Reload-Flag — nur wenn wirklich leer/nachladend
                uint8_t rel = schemas::m_bInReload ? g_mem.Read<uint8_t>(weapon + schemas::m_bInReload) : 0;
                if (rel) return;
                // Ohne Reload-Flag trotzdem bei AWP/SSG mit clip 0 nicht schiessen
                if (wid == weapons::WEAPON_AWP || wid == weapons::WEAPON_SSG08) return;
            }
            uint8_t rel2 = schemas::m_bInReload ? g_mem.Read<uint8_t>(weapon + schemas::m_bInReload) : 0;
            if (rel2) return;
        } else if (weapon) {
            wid = ReadWeaponId(weapon);
        }
        // Fallback: Cache-Waffe wenn direkter Read 0 (Offset-Drift) — nur für
        // Bad-Weapon-Block, nie um zu feuern verhindern wenn unbekannt.
        if (wid == 0 && g_cfg.triggerbotBlockBadWeapons)
            wid = cache.currentWeaponId;

        if (g_cfg.triggerbotBlockBadWeapons && IsBadWeapon(wid)) return;

        if (g_cfg.triggerbotScopeCheck && NeedsScope(wid)) {
            scoped = g_mem.Read<uint8_t>(localPawn + schemas::m_bIsScoped) != 0;
            if (!scoped) return; // unscoped Sniper halten
        }

        if (weapon) {
            penalty = g_mem.Read<float>(weapon + schemas::m_fAccuracyPenalty);
            if (!(penalty >= 0.f && penalty < 5.f)) penalty = 0.f;
        }

        const bool melee = (wid == weapons::WEAPON_KNIFE || wid == weapons::WEAPON_KNIFE_T ||
                            (wid >= 500 && wid <= 526) || wid == weapons::WEAPON_ZEUS);

        if (wantSeed && weapon && !melee) {
            seedRes = CheckSeedPrediction(cache, localPawn, weapon, targetPawn, wid,
                                          seedTick, seedSeq,
                                          g_cfg.triggerbotShowDebug && now - s_lastDbg > 900);
            if (seedRes == SeedResult::Hit) {
                s_seedMissStreak = 0;
                s_seedFallbackUntil = 0;
            } else if (seedRes == SeedResult::Miss) {
                // Nur einmal pro Tick zaehlen (Render laeuft mehrere Frames/Tick).
                if (seedTick != s_lastSeedEvalTick) {
                    s_lastSeedEvalTick = seedTick;
                    s_seedMissStreak++;
                    if (s_seedMissStreak >= 15) {
                        s_seedMissStreak = 0;
                        s_seedFallbackUntil = now + 1000;
                        printf("[trigger] Seed-Miss-Serie -> 1s Fail-open per Crosshair-ID\n");
                    }
                }
                const bool fallback = s_seedFallbackUntil &&
                                      (int32_t)(now - s_seedFallbackUntil) < 0;
                if (!fallback) {
                    if (g_cfg.triggerbotShowDebug && now - s_lastDbg > 900) {
                        s_lastDbg = now;
                        printf("[trigger] HOLD seed-miss (vorhergesagter Schuss verfehlt) wid=%d pen=%.3f\n",
                               wid, penalty);
                    }
                    return; // dieser Tick wuerde daneben gehen -> naechster Seed
                }
            }
            if (seedRes == SeedResult::Unavailable && now - s_lastWarn > 5000) {
                s_lastWarn = now;
                printf("[trigger] WARN: Seed-Praediktion nicht verfuegbar (%s) — fail-open per Crosshair-ID\n",
                       s_seedReason);
            }
        } else if (mode == 2 && weapon && !g_cfg.triggerbotSeedGate && !melee) {
            // Legacy-Gate NUR wenn Seed-Predict bewusst deaktiviert wurde.
            if (penalty > g_cfg.triggerbotMaxPenalty) {
                if (g_cfg.triggerbotShowDebug && now - s_lastDbg > 1000) {
                    s_lastDbg = now;
                    printf("[trigger] HOLD penalty=%.3f > %.2f wid=%d\n",
                           penalty, g_cfg.triggerbotMaxPenalty, wid);
                }
                return;
            }
            Vector3 vel = g_mem.Read<Vector3>(localPawn + schemas::m_vecAbsVelocity);
            if (vel.x > -500.f && vel.x < 500.f) {
                speed2d = sqrtf(vel.x * vel.x + vel.y * vel.y);
                int maxSpd = g_cfg.triggerbotMaxSpeed;
                if (maxSpd > 0 && speed2d > (float)maxSpd) {
                    if (g_cfg.triggerbotShowDebug && now - s_lastDbg > 1000) {
                        s_lastDbg = now;
                        printf("[trigger] HOLD speed=%.0f > %d wid=%d\n", speed2d, maxSpd, wid);
                    }
                    return;
                }
            }
        }
    }

    // ── 5b) Ray-Check (UC-Fund: CS2 Target-ID-Delay/Hold) ───────────────────
    // m_iIDEntIndex bleibt nach dem Verlassen des Ziels kurz gültig und wird
    // bei neuem Ziel verzögert gesetzt (m_delay/m_holdTargetIDTimer). Ohne
    // Gegenprüfung feuert der Trigger in der Hold-Phase ins Leere. Läuft
    // erst nach den günstigen Gates (weniger Bone-Reads). Beim Wallbang-Ziel
    // wurde der Knochen-Ray gerade eben schon geprüft (1c) — überspringen.
    // Bei erfolgreicher Seed-Praediktion ist der Strahl schon strenger
    // geprueft -> losen Ray-Check ueberspringen (er nutzt dwViewAngles und
    // kann durch Punch/Interp falsch verwerfen).
    if (g_cfg.triggerbotRayCheck && !wallbangShot && seedRes != SeedResult::Hit) {
        uintptr_t tNode = g_mem.Read<uintptr_t>(targetPawn + schemas::m_pGameSceneNode);
        Vector3 tOrig = tNode ? g_mem.Read<Vector3>(tNode + schemas::m_vecAbsOrigin) : Vector3{};
        Vector3 tBones[30]{};
        uint32_t boneMask = ReadTargetBoneWorld(tNode, tOrig, tBones);
        if (boneMask) {
            // Augenposition + Blickrichtung frisch (wie Renderer; Cache ist
            // bis ~10ms alt, im Lauf bis ~3u daneben). Unlesbar -> Check
            // ueberspringen (fail-open wie bisher).
            Vector3 eye, va;
            if (ReadEyeAngles(cache, localPawn, eye, va) &&
                !CrosshairOnBones(eye, va, tBones, boneMask)) {
                if (g_cfg.triggerbotShowDebug && now - s_lastDbg > 500) {
                    s_lastDbg = now;
                    printf("[trigger] RAY-Reject id=%d (Fadenkreuz real nicht auf Modell; idTs d=%.2f h=%.2f)\n",
                           (int)crossId,
                           IdTimerTs(localPawn, schemas::m_delayTargetIDTimer),
                           IdTimerTs(localPawn, schemas::m_holdTargetIDTimer));
                }
                return; // ID noch "gültig" — real daneben: nicht feuern
            }
        }
        // boneMask == 0 -> fail-open (Knochen nicht lesbar, altes Verhalten)
    }

    // ── 6) Feuer: DOWN sofort, UP nach 30ms (non-blocking, tick-sicher) ────
    // CS2 sampelt Input pro Tick (64-Tick = 15.6ms) — down+up im selben
    // virtuellen Moment kann im Tick untergehen (fühlt sich wie Miss an).
    FireClick(now);
    if (g_cfg.triggerbotRecoil > 0.f)
        SimulateMouseMoveExternal(0, (int)g_cfg.triggerbotRecoil);
    s_lastShot = now;

    if (g_cfg.triggerbotShowDebug && now - s_lastDbg > 1000) {
        s_lastDbg = now;
        printf("[trigger] SHOT id=%d team=%d wid=%d pen=%.3f seed=%s t=%d seq=%d delay=%d+%d wb=%d th=%.0f | idTs d=%.2f h=%.2f\n",
               (int)crossId, targetTeam, wid, penalty,
               seedRes == SeedResult::Hit ? "HIT" : "n/a", seedTick, seedSeq,
               g_cfg.triggerbotDelay, s_jitterMs,
               wallbangShot ? 1 : 0, wallbangThick,
               IdTimerTs(localPawn, schemas::m_delayTargetIDTimer),
               IdTimerTs(localPawn, schemas::m_holdTargetIDTimer));
    }
    // Tracking behalten (weiter auf gleichem Ziel ohne Re-Delay), BurstGap
    // verhindert Dauerfeuer bei Semis. Neuer Jitter erst bei neuem Ziel.
}
