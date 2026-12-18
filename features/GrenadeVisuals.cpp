#include "pch.h"
#include "ESP.h"
#include "Offsets.h"
#include "Weapons.h"
#include "MapCollision.h"
#include "../core/Globals.h"
#include <cstdio>
#include <cfloat>

// ─────────────────────────────────────────────────────────────────────────────
// features/GrenadeVisuals.cpp — Granaten-Visuals (aus ESP.cpp ausgelagert)
//
//  • DrawThrowPreview : Landepunkt/Explosions-Marker der gehaltenen Nade +
//    In-Flight-Fortsetzung aus ECHTEN Projektil-Daten (m_vInitialPosition/
//    Velocity, m_flDetonateTime, m_nBounces) + Ghost nach dem Wurf. Die
//    Blickrichtung kommt aus der ViewMatrix (dreht garantiert mit).
//    Bodenhöhe aus der ECHTEN Map-Kollision (MapCollision — eingebettetes
//    Höhen-/Wandraster der aktuellen Map; Fallback: g_groundGrid-Proben der
//    Partie). Punktspur mit Abprall-Ringen zeigt die komplette Bahn; ohne
//    Bodenprobe gibt es KEINEN geratenen Marker.
//  • DrawGrenadeTracks : passives Live-Tracking (Molo-Bruch-Heuristik „FIRE“)
//  • DrawUtilRadius   : Smoke-/Feuer-Sperrflächen + Restzeit-Countdown;
//    Flächen folgen dem BODEN (Terrain-Ringe, gefüllte Smoke-Scheibe,
//    Flammen-Konvexhülle).
//
// Läuft ausschliesslich im Render-Thread.
// ─────────────────────────────────────────────────────────────────────────────

// ── Basis-Helfer ─────────────────────────────────────────────────────────────

static inline ImU32 ApplyAlpha(ImU32 col, int a) {
    if (a < 0) a = 0; else if (a > 255) a = 255;
    return (col & ~IM_COL32_A_MASK) | ((ImU32)a << IM_COL32_A_SHIFT);
}

// Pulsierender Faktor (lo..hi) für Marker/Glow
static inline float Pulse(float speed, float lo, float hi) {
    float s = 0.5f + 0.5f * sinf((float)ImGui::GetTime() * speed * 6.2831853f);
    return lo + (hi - lo) * s;
}

// HUD.css Tokens — dieselbe Panel-Sprache wie die ESP-Widgets.
static constexpr ImU32 kChipPanel  = IM_COL32(0x19, 0x19, 0x1C, 255);
static constexpr ImU32 kChipBorder = IM_COL32(0x33, 0x33, 0x37, 255);
static constexpr ImU32 kChipText   = IM_COL32(0xE5, 0xE5, 0xE8, 255);
static constexpr ImU32 kChipSub    = IM_COL32(0x99, 0x99, 0x9F, 255);

// Blickrichtung aus der ViewMatrix (Zeile 3 = Forward-Achse der Kamera).
// Das ist die EXAKTE blickende Richtung dieses Frames — dieselbe Matrix, die
// alle ESP-Elemente projiziert. Damit dreht die Vorschau immer mit, selbst
// wenn Schema-Offsets (m_angEyeAngles) stale/garbage wären.
static bool ViewDirFromMatrix(const Matrix4x4& vm, Vector3& fwd, float& pitchDeg, float& yawDeg) {
    Vector3 f{ vm.m[3][0], vm.m[3][1], vm.m[3][2] };
    float len2 = f.x*f.x + f.y*f.y + f.z*f.z;
    if (!(len2 > 0.25f) || !isfinite(len2)) return false;
    float len = sqrtf(len2);
    f.x /= len; f.y /= len; f.z /= len;
    float z = f.z;
    if (z > 1.f) z = 1.f; else if (z < -1.f) z = -1.f;
    float pitch = -asinf(z) * kRad2Deg;
    float yaw   = atan2f(f.y, f.x) * kRad2Deg;
    if (!isfinite(pitch) || !isfinite(yaw)) return false;
    fwd = f; pitchDeg = pitch; yawDeg = yaw;
    return true;
}

// CS2-Angles → Richtungsvektor (pitch + = nach unten)
static Vector3 DirFromAngles(float pitchDeg, float yawDeg) {
    float p = pitchDeg * kDeg2Rad, y = yawDeg * kDeg2Rad;
    float cp = cosf(p), sp = sinf(p);
    float cy = cosf(y), sy = sinf(y);
    return { cp * cy, cp * sy, -sp };
}

// ── Lande-Platte im HUD.css-Look ────────────────────────────────────────────
// Flache Scheibe am Ereignispunkt: Füllung #19191C (dezent), 1px Rand #333337,
// vier Akzent-Ticks an den Diagonalen. Kein Neon-Ring — dieselbe Sprache wie
// die HUD-Panels.
static void DrawGroundPlate(ImDrawList* dl, const Matrix4x4& vm, int scrW, int scrH,
                            const Vector3& c, float radius, ImU32 accent, float alpha) {
    if (alpha <= 0.02f) return;
    const int N = 40;
    ImVec2 pts[N];
    bool   okp[N];
    for (int k = 0; k < N; ++k) {
        const float a = (float)k / (float)N * 6.2831853f;
        const Vector3 p{ c.x + cosf(a) * radius, c.y + sinf(a) * radius, c.z };
        Vector2 s{};
        okp[k] = WorldToScreen(p, s, vm, scrW, scrH);
        if (okp[k]) pts[k] = ImVec2(s.x, s.y);
    }
    Vector2 sc{};
    if (WorldToScreen(c, sc, vm, scrW, scrH)) {
        for (int k = 0; k < N; ++k) {
            const int k2 = (k + 1) % N;
            if (!okp[k] || !okp[k2]) continue;
            dl->AddTriangleFilled(ImVec2(sc.x, sc.y), pts[k], pts[k2],
                                  ApplyAlpha(kChipPanel, (int)(120 * alpha)));
        }
    }
    for (int k = 0; k < N; ++k) {
        const int k2 = (k + 1) % N;
        if (!okp[k] || !okp[k2]) continue;
        dl->AddLine(pts[k], pts[k2], ApplyAlpha(kChipBorder, (int)(225 * alpha)), 1.f);
    }
    for (int k = 0; k < 4; ++k) {
        const float a = (float)k * 1.5707963f + 0.7853981f;
        const Vector3 p0{ c.x + cosf(a) * radius * 0.84f, c.y + sinf(a) * radius * 0.84f, c.z };
        const Vector3 p1{ c.x + cosf(a) * radius,        c.y + sinf(a) * radius,        c.z };
        Vector2 s0{}, s1{};
        if (WorldToScreen(p0, s0, vm, scrW, scrH) && WorldToScreen(p1, s1, vm, scrW, scrH))
            dl->AddLine(ImVec2(s0.x, s0.y), ImVec2(s1.x, s1.y),
                        ApplyAlpha(accent, (int)(210 * alpha)), 1.6f);
    }
}

// Zweizeiliges Info-Chip im HUD.css-Panel-Look: #19191C, 1px #333337, r5,
// Akzentbalken links, Titel 11/500 #E5E5E8, Sub 9/400 #99999F.
// cx = horizontale Mitte, y = Oberkante. l2 darf nullptr/leer sein.
static void DrawChipCentered(ImDrawList* dl, float cx, float y,
                             const char* l1, const char* l2,
                             ImU32 accent, float alpha) {
    if (alpha <= 0.02f) return;
    ImFont* font = ImGui::GetFont();
    const float fs1 = 11.f, fs2 = 9.f;
    const ImVec2 s1 = font->CalcTextSizeA(fs1, FLT_MAX, 0.f, l1);
    ImVec2 s2(0.f, 0.f);
    if (l2 && l2[0]) s2 = font->CalcTextSizeA(fs2, FLT_MAX, 0.f, l2);
    const float padX = 14.f, padY = 4.f, gap = 2.f;
    const float w = (s2.x > s1.x ? s2.x : s1.x) + padX * 2.f;
    const float h = s1.y + (s2.y > 0.f ? gap + s2.y : 0.f) + padY * 2.f;
    const float x = cx - w * 0.5f;

    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h),
                      ApplyAlpha(kChipPanel, (int)(235 * alpha)), 5.f);
    dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h),
                ApplyAlpha(kChipBorder, (int)(255 * alpha)), 5.f, 0, 1.f);
    dl->AddRectFilled(ImVec2(x + 8.f, y + (h - 8.f) * 0.5f),
                      ImVec2(x + 11.f, y + (h + 8.f) * 0.5f),
                      ApplyAlpha(accent, (int)(255 * alpha)), 1.f);

    float ty = y + padY;
    float tx1 = x + (w - s1.x) * 0.5f;
    dl->AddText(font, fs1, ImVec2(tx1 + 1.f, ty + 1.f),
                IM_COL32(0, 0, 0, (int)(160 * alpha)), l1);
    dl->AddText(font, fs1, ImVec2(tx1, ty),
                ApplyAlpha(kChipText, (int)(255 * alpha)), l1);
    if (s2.y > 0.f) {
        float ty2 = ty + s1.y + gap;
        float tx2 = x + (w - s2.x) * 0.5f;
        dl->AddText(font, fs2, ImVec2(tx2 + 1.f, ty2 + 1.f),
                    IM_COL32(0, 0, 0, (int)(150 * alpha)), l2);
        dl->AddText(font, fs2, ImVec2(tx2, ty2),
                    ApplyAlpha(kChipSub, (int)(245 * alpha)), l2);
    }
}

// Billboard-Marker am Ereignispunkt im HUD.css-Look: dunkle Scheibe (#19191C)
// mit 1px #333337, innerer Akzent-Ring, Kern + vier Achsen-Ticks. Ersetzt den
// alten Halo/Pulsring-Look.
static void DrawEventMarker(ImDrawList* dl, const Vector2& s, ImU32 accent, float alpha) {
    if (alpha <= 0.02f) return;
    const float pulse = Pulse(1.8f, 0.55f, 1.f);
    const float r = 9.f + 1.4f * pulse;
    dl->AddCircleFilled(ImVec2(s.x, s.y), r * 2.2f,
                        ApplyAlpha(accent, (int)(24 * alpha * pulse)), 20);
    dl->AddCircleFilled(ImVec2(s.x, s.y), r,
                        ApplyAlpha(kChipPanel, (int)(235 * alpha)), 24);
    dl->AddCircle(ImVec2(s.x, s.y), r,
                  ApplyAlpha(kChipBorder, (int)(255 * alpha)), 24, 1.f);
    dl->AddCircle(ImVec2(s.x, s.y), r * 0.52f,
                  ApplyAlpha(accent, (int)(225 * alpha * pulse)), 18, 1.4f);
    dl->AddCircleFilled(ImVec2(s.x, s.y), 1.8f, ApplyAlpha(kChipText, (int)(240 * alpha)), 8);
    for (int k = 0; k < 4; k++) {
        const float a = (float)k * 1.5707963f;
        const float c = cosf(a), sn = sinf(a);
        dl->AddLine(ImVec2(s.x + c * (r + 3.f), s.y + sn * (r + 3.f)),
                    ImVec2(s.x + c * (r + 7.f), s.y + sn * (r + 7.f)),
                    ApplyAlpha(accent, (int)(190 * alpha)), 1.4f);
    }
}

// ── Nade-Stile ───────────────────────────────────────────────────────────────

struct NadeStyle {
    const char* name  = "NADE";
    ImU32       color = IM_COL32(220, 220, 220, 255);
};

static NadeStyle StyleForKind(int kind) {
    switch (kind) {
        case NADEK_SMOKE:   return { "SMOKE",       IM_COL32(205, 210, 225, 255) };
        case NADEK_MOLOTOV: return { "MOLOTOV",     IM_COL32(255, 150,  60, 255) };
        case NADEK_INCG:    return { "INCENDIARY",  IM_COL32(255, 120,  50, 255) };
        case NADEK_HE:      return { "HE",          IM_COL32(255,  90,  85, 255) };
        case NADEK_FLASH:   return { "FLASH",       IM_COL32(255, 232, 120, 255) };
        case NADEK_DECOY:   return { "DECOY",       IM_COL32(130, 220, 200, 255) };
        default:            return { "NADE",        IM_COL32(220, 220, 220, 255) };
    }
}

static inline bool IsImpactKind(int kind) {
    return kind == NADEK_SMOKE || kind == NADEK_MOLOTOV || kind == NADEK_INCG;
}
static inline bool IsFuseKind(int kind) {
    return kind == NADEK_HE || kind == NADEK_FLASH;
}

static float SpeedK() {
    return g_nadeSpeedK.load(std::memory_order_relaxed);
}

static float FuseForKind(int kind) {
    if (kind < 0 || kind >= NADEK_COUNT) return 0.f;
    return g_nadeFuseS[kind].load(std::memory_order_relaxed);
}

// ── Granaten-Physik — ENGINE-FAITHFUL (24.10.2026) ──────────────────────────
// Bodenhöhe unter der Flugbahn: 1) MapCollision — das eingebettete Höhenraster
// der AKTUELLEN Map (Böden/Dächer/Etagen aus den CS2-Physikdaten); 2) Fallback
// Partie-Raster (g_groundGrid — Spielerfüße/Items/Zonen/Nade-Kontakte).
// Wände: MapCollision::TraceWall — Entry-Face-Trace (1u-Feinmarsch +
// Bisektion): ERSTER Übergang Freiraum→Wand mit Auftreffpunkt AUF der 16u-
// Unterzellen-Face + echter Flächennormale (X-/Y-Face-Kreuzung, z-Face bei
// Band-Eintritt von oben/unten). Reflexion = BounceReflect an DIESER Normale —
// nie mehr im Wandkörper spiegeln oder die Achse raten. Ohne Kollisionsdaten
// bleibt die Geländefront-Heuristik (probe == 2, absorbiert).
// Ohne jegliche Bodenprobe gibt es KEINEN geratenen Landepunkt.
//
// Konstanten nach CS2-Engine-Nachbau (UC-Internal-Port 05/2026 + 2026
// gemessene Bounce-Daten, passt zu Build ~14192):
//   Gravitation 320 (sv_gravity 800 * 0.4), Tick dt = 1/64, z-Trapez-Integration
//   Bounce auf JEDER Fläche: v⁺ = 0.45 · reflect(v⁻, n) — kein Tangential-Faktor
//   Steil-Dämpfer: n.z>0.7 && |v⁺|²>96000 && l=dot(v⁺,n)/|v⁺|>0.5 → *(1.5−l)
//   Ruhe-Nullung nahe Boden: n.z>0.7 && |v⁺|²<2036 → v = 0
//   Stopp am Boden: |vx|<45 && |vy|<45 && |v|²<2036
//   Wurf-Setup: eye + z(str·12−12), Hull-Marsch 22u vor, 6u zurück
//   Stärke-Snap (Underhand unstetig): |str−0.5|<0.1 → 0.5  + playerVel·1.25
//   Basis-Speed: m_flThrowVelocity·0.9 (glampft 15..750), sonst gelerntes K
// Detonationsregeln: Smoke/Decoy = RUHE; HE/Flash = Zünder (fuseS, Luft ok);
// Molo/Inc = Bruch bei flachem Aufprall (n.z ≥ cos30°) ODER Ruhe.
// atAgeS = „jetzt" auf der Sim-Zeitachse (In-Flight: bereits geflogene Zeit →
// posNow). trail/bounces: Flugbahn ab „jetzt" für die Punktspur im Preview.
struct SimResult {
    Vector3 impactPos{}; float tImpact = 0.f;   // erster Bodenkontakt
    Vector3 restPos{};   float tRest   = 0.f;   // Ruhelage
    bool    rested   = false;
    Vector3 eventPos{};  float tEvent  = 0.f;   // Detonation/Anzeige-Ereignis
    bool    airEvent = false;                   // Ereignis in der Luft
    bool    hitGround = false;                  // in der Sim gab es Bodenkontakt
    bool    noFloor  = false;                   // nie Bodenproben → keine Landeprobe
    bool    wallHit  = false;                   // erster Kontakt war eine Wand
    Vector3 posNow{};    bool  hasNow = false;  // Position zu atAgeS
    float   tNow     = 0.f;

    // Flugbahn ab „jetzt" (Punktspur) + Kontakt-Punkte — nur fürs Zeichnen.
    static constexpr int MAX_TRAIL  = 160;
    static constexpr int MAX_BOUNCE = 4;
    Vector3 trail[MAX_TRAIL];    int trailCount  = 0;
    Vector3 bounces[MAX_BOUNCE]; int bounceCount = 0;
};

// Bodenhöhe unter (x,y) inkl. Nutzer-Offset. Rückgabe wie
// GroundGrid::ProbeFloor: 1 = Fläche (outZ gesetzt), 2 = Geländefront
// (outZ = Wand-/Hanghöhe), 0 = keine Daten in Reichweite (dann gibt es
// keinen geratenen Marker).
static int ProbeFloorAt(float x, float y, float aboveZ, uint32_t now, float& outZ) {
    // 1) Echte Map-Kollision (Höhenraster der aktuellen Map): höchster Boden
    //    unter der Nade — Etagen, Dächer, Plattformen sitzen exakt.
    if (MapCollision::Ready() && MapCollision::FloorAt(x, y, aboveZ, outZ)) {
        outZ += g_cfg.throwGroundOffset;
        return 1;
    }
    // 2) Fallback: Boden-Raster der laufenden Partie (Spielerfüße/Items/…).
    float gz = 0.f;
    const int r = g_groundGrid.ProbeFloor(x, y, gz, now, aboveZ);
    if (r != 0) outZ = gz + g_cfg.throwGroundOffset;
    return r;
}

// ── Engine-Bounce: v⁺ = 0.45 · reflect(v⁻, n), Sub-0.1-Jitter töten ─────────
static void BounceReflect(Vector3& v, const Vector3& n, float e = 0.45f) {
    const float d = v.x * n.x + v.y * n.y + v.z * n.z;
    v.x -= n.x * d * 2.f;
    v.y -= n.y * d * 2.f;
    v.z -= n.z * d * 2.f;
    if (fabsf(v.x) < 0.1f) v.x = 0.f;
    if (fabsf(v.y) < 0.1f) v.y = 0.f;
    if (fabsf(v.z) < 0.1f) v.z = 0.f;
    if (e != 1.f) { v.x *= e; v.y *= e; v.z *= e; }
}

// Detonations-Modus je Nade (Engine-Regeln):
//   REST     Smoke/Decoy — Detonation bei Ruhe
//   FUSE     HE/Flash    — Zünder (fuseS, Luft erlaubt)
//   SHATTER  Molo/Inc    — Bruch bei flachem Aufprall ODER Ruhe
enum NDetMode { ND_REST = 0, ND_FUSE = 1, ND_SHATTER = 2 };
static inline NDetMode DetModeForKind(int kind) {
    if (kind == NADEK_HE || kind == NADEK_FLASH)     return ND_FUSE;
    if (kind == NADEK_MOLOTOV || kind == NADEK_INCG) return ND_SHATTER;
    return ND_REST;
}

// Startpunkt des Wurfs wie die ENGINE: der z-Offset (strength*12−12) wurde
// schon angewendet; jetzt Hull-Marsch 22u entlang Forward (2u-Schritte,
// erster Wand-Punkt stoppt), dann 6u zurück. Ohne Kollisionsdaten: 16u nach
// vorn (alter Fallback — praktisch nie nötig, Map-Kollision lädt im Menü-Frame).
static void ResolveThrowStart(Vector3& src, const Vector3& fwd) {
    if (!MapCollision::Ready()) {
        src.x += fwd.x * 16.f;
        src.y += fwd.y * 16.f;
        src.z += fwd.z * 16.f;
        return;
    }
    Vector3 last = src;
    bool hit = false;
    for (int i = 1; i <= 11; ++i) {                    // 11 × 2u = 22u
        Vector3 probeP{ src.x + fwd.x * (2.f * (float)i),
                        src.y + fwd.y * (2.f * (float)i),
                        src.z + fwd.z * (2.f * (float)i) };
        if (MapCollision::PointInWall(probeP.x, probeP.y, probeP.z)) { hit = true; break; }
        last = probeP;
    }
    src = last;
    if (hit) {
        Vector3 back{ src.x - fwd.x * 6.f, src.y - fwd.y * 6.f, src.z - fwd.z * 6.f };
        for (int i = 0; i < 6 && MapCollision::PointInWall(back.x, back.y, back.z); ++i) {
            back.x += fwd.x * 1.f;                     // wieder zurück zum Freiraum
            back.y += fwd.y * 1.f;
            back.z += fwd.z * 1.f;
        }
        src = back;
    }
}

static void SimulateNade(const Vector3& start, const Vector3& vel,
                         int kind, float fuseS, float atAgeS,
                         int maxBounces, SimResult& out) {
    (void)maxBounces;                                  // Ruhe übernehmen die Regeln
    const float dt = 1.f / 64.f, g = 320.f;            // sv_gravity 800 * 0.4
    const float e  = 0.45f;                            // Bounce-Faktor auf JEDER Fläche
    const uint32_t now = (uint32_t)GetTickCount();
    out = SimResult{};
    const NDetMode mode = DetModeForKind(kind);
    Vector3 p = start, v = vel;
    float t = 0.f;
    bool hitGround = false, rested = false, eventSet = false;
    int  bounces = 0;
    int  missRun = 0;                      // Schritte ohne Bodenprobe in Folge
    const bool collReady = MapCollision::Ready();
    out.posNow = start; out.tNow = 0.f;
    if (atAgeS <= 0.f) out.hasNow = true;

    const float maxT = mode == ND_FUSE ? fuseS + 3.f : 8.f;
    const int steps = (int)(maxT / dt) + 2;
    for (int i = 0; i < steps; ++i) {
        Vector3 prev = p;
        // z-Trapez (wie Engine-AddGravityMove): Movement mit MITTEL der vz.
        const float vzNew = v.z - g * dt;
        p.x += v.x * dt;
        p.y += v.y * dt;
        p.z += (v.z + vzNew) * 0.5f * dt;
        v.z = vzNew;
        t += dt;

        // Bodenhöhe unter der aktuellen Position (Map-Kollision → Partie-Raster).
        // aboveZ = höchster der beiden Schritte → Flächen, die die Nade im
        // Schritt passiert hat (z.B. Dach während des Sinkens), zählen mit.
        float floorZ = 0.f;
        const float aboveZ = (prev.z > p.z) ? prev.z : p.z;
        const int  probe = ProbeFloorAt(p.x, p.y, aboveZ, now, floorZ);
        const bool haveFloor = (probe == 1);
        const bool nearFloor = haveFloor && (p.z - floorZ) < 4.f;

        // Wandkontakt über die ECHTE Map-Kollision: TraceWall meldet den ERSTEN
        // Freiraum→Wand-Übergang EXAKT auf der Fläche + echte Flächennormale.
        // (Der alte WallHit meldete das Segment-ENDE ~10u HINTER der Wand-
        // gesicht und riet die Normale aus der Velocity → durch-die-Wand/
        // falsche-Wand-Bounces.)  Langsam-Rollen (< 10 u/s) bleibt ausgenommen.
        Vector3 wPos{}, wN{};
        bool hitWall = collReady && MapCollision::TraceWall(prev, p, wPos, wN);
        bool slide   = false;              // Streifer: gleiten statt prallen
        if (hitWall) {
            // (1) Wurf direkt an einer Wand: der Spieler steht oft keine 20u
            //     von einer Fläche entfernt, der Trace meldet dann in den
            //     ersten Schritten einen "Aufprall", den es nie gab.
            const float ox = wPos.x - start.x;
            const float oy = wPos.y - start.y;
            const float oz = wPos.z - start.z;
            if (bounces == 0 && (ox*ox + oy*oy + oz*oz) < 16.f * 16.f) {
                hitWall = false;
            } else {
                // (2) Streifflug: Bewegungsrichtung fast parallel zur Fläche
                //     (|v̂·n| klein) ist KEIN Aufprall. Reflektieren würde die
                //     Bahn sichtbar umlenken — genau die "dazuerfundene Wand".
                const float sp2 = v.x*v.x + v.y*v.y + v.z*v.z;
                if (sp2 > 1.f) {
                    const float dn = fabsf(v.x*wN.x + v.y*wN.y + v.z*wN.z) / sqrtf(sp2);
                    if (dn < 0.22f) { slide = true; hitWall = false; }
                }
            }
        }

        if (slide) {
            // Tangential weiterlaufen: Position auf das Face, Normalanteil der
            // Velocity raus, 0.4u Abstand — kein Bounce-Marker, keine Zählung.
            p = wPos;
            const float vn = v.x*wN.x + v.y*wN.y + v.z*wN.z;
            v.x -= wN.x * vn;
            v.y -= wN.y * vn;
            v.z -= wN.z * vn;
            p.x += wN.x * 0.4f; p.y += wN.y * 0.4f; p.z += wN.z * 0.4f;
        } else if (hitWall) {
            p = wPos;                          // Kontakt ZURÜCK an die Fläche
            hitGround = true;
            out.wallHit = true;
            out.impactPos = p;
            out.tImpact = t;
            // (3) Flattern: derselbe Kontaktpunkt mehrfach (Reflexion + 0.5u
            //     Auswurf reichen an Kanten nicht) → nicht erneut zählen und
            //     nicht als zweite Wand zeichnen.
            bool chatter = false;
            if (out.bounceCount > 0) {
                const Vector3& lb = out.bounces[out.bounceCount - 1];
                if (fabsf(p.x - lb.x) < 3.f && fabsf(p.y - lb.y) < 3.f &&
                    fabsf(p.z - lb.z) < 3.f)
                    chatter = true;
            }
            if (!chatter) {
                if (out.bounceCount < SimResult::MAX_BOUNCE)
                    out.bounces[out.bounceCount++] = p;
                ++bounces;
            }
            // REFLEXION an der echten Faced-Normale — Molo platzt an der Wand
            // NICHT (nur flach), HE/Flash prallen sichtbar ab (wie CS2).
            BounceReflect(v, wN, e);
            // 0.5u heraus entlang der Normalen: prev im nächsten Schritt wieder
            // frei (der prev-in-Wand-Check würde sonst den Trace verriegeln).
            p.x += wN.x * 0.5f; p.y += wN.y * 0.5f; p.z += wN.z * 0.5f;
            if (mode == ND_SHATTER && !eventSet && wN.z >= 0.866f) {
                // Molo/Inc: FLACHER Aufprall (Band-Top aus der Luft) = Bruch.
                out.eventPos = p; out.tEvent = t; out.airEvent = false;
                eventSet = true;
            }
        } else if (haveFloor && !hitGround && v.z < 0.f && p.z <= floorZ && prev.z > floorZ) {
            float denom = prev.z - p.z;
            float a = denom > 0.0001f ? (prev.z - floorZ) / denom : 1.f;
            if (a < 0.f) a = 0.f; else if (a > 1.f) a = 1.f;
            p.x = prev.x + (p.x - prev.x) * a;
            p.y = prev.y + (p.y - prev.y) * a;
            p.z = floorZ;
            hitGround = true;
            out.impactPos = p;
            out.tImpact = t;
            if (out.bounceCount < SimResult::MAX_BOUNCE)
                out.bounces[out.bounceCount++] = p;
            ++bounces;
            const Vector3 n{ 0.f, 0.f, 1.f };
            BounceReflect(v, n, e);
            if (mode == ND_SHATTER && !eventSet) {     // Molo/Inc: Bruch am Boden
                out.eventPos = p; out.tEvent = t; out.airEvent = false;
                eventSet = true;
            }
        } else if (haveFloor && hitGround && v.z <= 0.f && p.z <= floorZ) {
            p.z = floorZ;
            const Vector3 n{ 0.f, 0.f, 1.f };
            BounceReflect(v, n, e);
            ++bounces;
            if (out.bounceCount < SimResult::MAX_BOUNCE)
                out.bounces[out.bounceCount++] = p;
        } else if (probe == 2) {
            // Geländefront (Hang/Mauer im Partie-Raster-Zellbereich, ohne
            // Kollisionsdaten): Kontakt HIER annehmen statt durch das Gelände
            // zu fliegen. Impact-Nades detonieren am Gesicht; Fuse-Nades
            // stoppen ab und fallen am Fuß weiter.
            hitGround = true;
            out.wallHit = true;
            out.impactPos = p;
            out.tImpact = t;
            if (out.bounceCount < SimResult::MAX_BOUNCE)
                out.bounces[out.bounceCount++] = p;
            if (mode == ND_SHATTER && !eventSet) {     // Front-aufprall → Bruch
                out.eventPos = p; out.tEvent = t; out.airEvent = false;
                eventSet = true;
            }
            v = { v.x * 0.3f, v.y * 0.3f, v.z * 0.45f };
        }

        // ── Ruhe (Engine): Nähe-Boden-Nullung + Stopp-Regel ────────────────
        if (!rested && nearFloor) {
            const float sp2 = v.x*v.x + v.y*v.y + v.z*v.z;
            const bool stopped = fabsf(v.x) < 45.f && fabsf(v.y) < 45.f && sp2 < 2036.f;
            if (sp2 < 2036.f || stopped) {
                rested = true;
                out.rested = true;
                out.restPos = p;
                out.tRest = t;
                v = { 0.f, 0.f, 0.f };
                if (out.bounceCount < SimResult::MAX_BOUNCE)
                    out.bounces[out.bounceCount++] = p;
                if (mode != ND_FUSE && !eventSet) {    // Smoke/Decoy/Molo: Ruhe = Event
                    out.eventPos = p; out.tEvent = t; out.airEvent = false;
                    eventSet = true;
                }
            }
        }

        // Punktspur (ab „jetzt", gedrosselt ~32/s). Nach ~0,15 s ohne
        // Bodenproben einfrieren — die Bahn soll nicht sichtbar ins Leere
        // laufen (kein geratener Verlauf).
        if (!haveFloor && probe == 0) ++missRun; else missRun = 0;
        if ((i & 1) == 0 && out.hasNow && missRun < 8 &&
            out.trailCount < SimResult::MAX_TRAIL)
            out.trail[out.trailCount++] = p;

        if (!out.hasNow && t >= atAgeS) {
            out.posNow = p; out.tNow = t; out.hasNow = true;
        }

        if (!eventSet && mode == ND_FUSE && t >= fuseS) {
            out.eventPos = p; out.tEvent = fuseS;
            out.airEvent = !haveFloor || (p.z > floorZ + 1.f);
            eventSet = true;
        }

        if (eventSet) break;                  // Vorhersage-Ereignis = Ende
        if (rested && mode != ND_FUSE) break; // Ruhe = Ende (Event gesetzt)
        if (bounces > 24) break;              // Endlosschleifen-Schutz
        if (p.z < -2600.f) break;             // aus der Welt gefallen → Sim-Ende
    }
    if (!out.hasNow) { out.posNow = p; out.tNow = t; out.hasNow = true; }
    if (!eventSet) { // Fallback: Ereignis = Ruhelage bzw. Sim-Ende
        out.eventPos = rested ? out.restPos : p;
        out.tEvent  = rested ? out.tRest   : t;
        out.airEvent = false;
    }
    if (!rested) { out.rested = false; out.restPos = p; out.tRest = t; }
    if (!hitGround) { out.impactPos = p; out.tImpact = t; }
    out.hitGround = hitGround;
    out.noFloor   = !hitGround;
}

// ── Punktspur der Simulation (Premium-Vorschau) ──────────────────────────────
// Dünne Akzentlinie (Alpha steigt zum Ende), Handle-Punkte im Panel-Look,
// Panel-Scheiben an den Abprallern, kleiner Kern am Ereignispunkt. Segmente
// mit zu großem Screen-Abstand werden übersprungen (Perspektive/Abrisse).
static void DrawSimTrail(ImDrawList* dl, const Matrix4x4& vm, int scrW, int scrH,
                         const SimResult& sim, ImU32 accent, float alpha) {
    if (alpha <= 0.02f) return;
    const int n = sim.trailCount;
    if (n >= 2) {
        Vector2 prev{};
        bool havePrev = false;
        for (int i = 0; i < n; ++i) {
            Vector2 s{};
            if (!WorldToScreen(sim.trail[i], s, vm, scrW, scrH)) { havePrev = false; continue; }
            const float f = (float)i / (float)(n - 1);   // 0 = Start … 1 = Ende
            if (havePrev) {
                const float dx = s.x - prev.x, dy = s.y - prev.y;
                if (dx * dx + dy * dy < 240.f * 240.f) {
                    const int a = (int)((26.f + 120.f * f) * alpha);
                    dl->AddLine(ImVec2(prev.x, prev.y), ImVec2(s.x, s.y),
                                ApplyAlpha(accent, a), 1.3f);
                }
            }
            if ((i % 3) == 0) {
                // Handle-Punkte im Panel-Look: dunkler Kern, Akzent-Rand.
                const int a = (int)((90.f + 150.f * f) * alpha);
                const ImVec2 p0(s.x - 1.9f, s.y - 1.9f), p1(s.x + 1.9f, s.y + 1.9f);
                dl->AddRectFilled(p0, p1, ApplyAlpha(kChipPanel, a));
                dl->AddRect(p0, p1, ApplyAlpha(accent, a), 0.f, 0, 1.f);
            }
            prev = s; havePrev = true;
        }
    }
    // Abpraller/Kontakte: kleine Panel-Scheiben mit Akzent-Ader.
    for (int k = 0; k < sim.bounceCount; ++k) {
        Vector2 s{};
        if (!WorldToScreen(sim.bounces[k], s, vm, scrW, scrH)) continue;
        const int a = (int)(215 * alpha);
        dl->AddCircleFilled(ImVec2(s.x, s.y), 4.6f, ApplyAlpha(kChipPanel, a), 14);
        dl->AddCircle(ImVec2(s.x, s.y), 4.6f, ApplyAlpha(kChipBorder, a), 14, 1.f);
        dl->AddCircleFilled(ImVec2(s.x, s.y), 1.5f, ApplyAlpha(accent, a), 8);
    }
    // End-Glow am Ereignispunkt (dezent, kein Halo).
    Vector2 se{};
    if (WorldToScreen(sim.eventPos, se, vm, scrW, scrH))
        dl->AddCircleFilled(ImVec2(se.x, se.y), 3.4f,
                            ApplyAlpha(accent, (int)(120 * alpha)), 12);
}

// ── Terrain-Ring: Kreis, dessen Punkte dem BODEN folgen ──────────────────────
// (Map-Kollision → Partie-Raster → flach auf center.z). Für bodenfolgende
// Smoke-Ränder, Feuer-Ringe usw.
struct TerrainRing {
    static constexpr int N = 64;           // feiner: Treppen/Hänge ohne Ecken
    Vector2 s[N]{};
    Vector3 w[N]{};
    Vector3 center{};                      // echter Bodenpunkt unter der Mitte
    Vector2 sCenter{ -1e9f, -1e9f };       // projizierte Mitte (für den Fan)
    inline bool ok(int k) const { return s[k].x > -1e8f; }
};

// Bodenhöhe an (x,y) oder false. above = Suchfenster (Höhe, ab der nach unten
// gesucht wird). Kette: Map-Kollision → Partie-Raster.
static bool SoilAt(float x, float y, float above, float& outZ) {
    if (MapCollision::Ready() && MapCollision::FloorAt(x, y, above, outZ)) return true;
    const uint32_t now = (uint32_t)GetTickCount();
    return g_groundGrid.ProbeFloor(x, y, outZ, now, above) == 1;
}

// Ring, dessen Punkte dem ECHTEN Boden folgen.
//
// Die Mitte wird zuerst auf den Boden gesetzt (ring.center). Das ist der
// Anker: eine Nade liegt als origin oft leicht über dem Boden (m_flHandshake
// / Ruheposition), und jede Fläche der Füllung hing vorher an dieser
// Flughöhe — dadurch stand die Scheibe sichtbar über dem Boden.
//
// Pro Randpunkt läuft dieselbe Kette; ein Höhenunterschied > radius*1.5 zum
// Anker ist ein Ausreisser (Decke/Etage über der Nade, Map-Fehldaten) und
// wird verworfen. Lücken übernehmen die Höhe des nächsten gültigen Nachbarn
// — nie eine geratene Ebene.
static void BuildTerrainRing(const Matrix4x4& vm, int scrW, int scrH,
                             const Vector3& c, float radius, TerrainRing& out) {
    const float win     = c.z + 220.f;
    const float maxStep = radius * 1.5f;

    float cz = c.z;
    {
        float fz = 0.f;
        if (SoilAt(c.x, c.y, win, fz) && fabsf(fz - c.z) <= maxStep) cz = fz;
    }
    out.center = Vector3{ c.x, c.y, cz };

    bool have[TerrainRing::N]{};
    for (int k = 0; k < TerrainRing::N; ++k) {
        const float a = (float)k / (float)TerrainRing::N * 6.2831853f;
        const float px = c.x + cosf(a) * radius;
        const float py = c.y + sinf(a) * radius;
        float fz = 0.f;
        have[k] = SoilAt(px, py, win, fz) && fabsf(fz - cz) <= maxStep;
        out.w[k] = Vector3{ px, py, have[k] ? fz : cz };
    }

    // Lücken: Höhe des nächsten gültigen Nachbarn (max. 6 Schritte je Seite).
    for (int k = 0; k < TerrainRing::N; ++k) {
        if (have[k]) continue;
        bool found = false;
        float nz = cz;
        for (int d = 1; d <= 6 && !found; ++d) {
            const int a = (k - d + TerrainRing::N) % TerrainRing::N;
            if (have[a]) { nz = out.w[a].z; found = true; }
        }
        for (int d = 1; d <= 6 && !found; ++d) {
            const int b = (k + d) % TerrainRing::N;
            if (have[b]) { nz = out.w[b].z; found = true; }
        }
        out.w[k].z = nz;
    }

    out.sCenter = { -1e9f, -1e9f };
    Vector2 sc{};
    if (WorldToScreen(out.center, sc, vm, scrW, scrH)) out.sCenter = sc;
    for (int k = 0; k < TerrainRing::N; ++k) {
        Vector2 s{};
        if (WorldToScreen(out.w[k], s, vm, scrW, scrH)) out.s[k] = s;
        else out.s[k] = { -1e9f, -1e9f };
    }
}

// Terrain-Ring als Linienzug (wie DrawGroundRing, aber bodenfolgend).
static void DrawTerrainRingLine(ImDrawList* dl, const Matrix4x4& vm, int scrW, int scrH,
                                const Vector3& c, float radius, ImU32 col, float thick) {
    TerrainRing ring;
    BuildTerrainRing(vm, scrW, scrH, c, radius, ring);
    for (int k = 0; k < TerrainRing::N; ++k) {
        const int k2 = (k + 1) % TerrainRing::N;
        if (!ring.ok(k) || !ring.ok(k2)) continue;
        dl->AddLine(ImVec2(ring.s[k].x, ring.s[k].y), ImVec2(ring.s[k2].x, ring.s[k2].y),
                    col, thick);
    }
}

// Konvexe Hülle (Andrew Monotone Chain) für die Feuer-Fläche. In-place,
// Rückgabe = Anzahl Punkte in pts (CCW).
static int ConvexHull2D(ImVec2* pts, int n) {
    if (n < 3) return n;
    for (int i = 1; i < n; ++i) {              // Insertion-Sort (x, dann y)
        const ImVec2 key = pts[i];
        int j = i - 1;
        while (j >= 0 && (pts[j].x > key.x || (pts[j].x == key.x && pts[j].y > key.y))) {
            pts[j + 1] = pts[j]; --j;
        }
        pts[j + 1] = key;
    }
    ImVec2 hull[2 * MAX_UTIL_FLAMES + 4];
    int k = 0;
    for (int i = 0; i < n; ++i) {              // untere Kette
        while (k >= 2 &&
               (hull[k-1].x - hull[k-2].x) * (pts[i].y - hull[k-2].y) -
               (hull[k-1].y - hull[k-2].y) * (pts[i].x - hull[k-2].x) <= 0.f) --k;
        hull[k++] = pts[i];
    }
    const int lower = k + 1;
    for (int i = n - 2; i >= 0; --i) {         // obere Kette
        while (k >= lower &&
               (hull[k-1].x - hull[k-2].x) * (pts[i].y - hull[k-2].y) -
               (hull[k-1].y - hull[k-2].y) * (pts[i].x - hull[k-2].x) <= 0.f) --k;
        hull[k++] = pts[i];
    }
    const int hn = k - 1;                      // letzter Punkt == erster
    for (int i = 0; i < hn; ++i) pts[i] = hull[i];
    return hn;
}

// ── In-Flight-Schätzung: echte Reader-Daten → Ereignispunkt + Restzeit ──────
// Für eigene UND fremde Projektile. Parabel (m_vInitialPosition/-Velocity) ist
// exakt; nach Wandkontakt (m_nBounces ≥ 1) stattdessen Live-Position/-Velocity.
// Ist der ECHTE Kontakt da (Impact-Nade oder ruhende Fuse-Nade), wird die
// Live-Position als Wahrheit übernommen (kein geratener Landepunkt mehr).
// Zünder (HE/Flash) aus m_flDetonateTime, sonst kalibrierter Wert.
struct InFlightEst {
    bool      ok      = false;
    bool      active  = false;   // Marker gerade sinnvoll?
    bool      real    = false;   // Ort stammt aus echtem Kontakt (m_nBounces)
    int       kind    = -1;
    SimResult sim{};
    float     remain  = 0.f;
    float     distM   = 0.f;
};

static InFlightEst EstimateInFlight(const GroundItem& it, const GameCache& cache, DWORD nowMs) {
    InFlightEst est;
    est.kind = NadeKindFromProjName(it.name);
    float wallDt = (float)(nowMs - it.stampMs) / 1000.f;
    if (wallDt < 0.f) wallDt = 0.f; else if (wallDt > 1.f) wallDt = 1.f;
    const float ageNow = it.ageAtRead + wallDt;

    const bool fuseK  = IsFuseKind(est.kind);

    auto len2 = [](const Vector3& v) { return v.x*v.x + v.y*v.y + v.z*v.z; };

    // ── ECHTER Kontakt (m_nBounces ≥ 1) + Ruhe: Live-Position = Wahrheit ─────
    // Achtung: m_nBounces zählt auch WAND-Abpraller (Nade fliegt weiter) —
    // deshalb NICHT beim ersten Bounce snappen, sondern erst bei echter Ruhe
    // (Restgeschwindigkeit klein) — oder weiter unten mit Live-Pos/Vel aus
    // dem post-Bounce-Zustand simulieren (folgt der echten Flugbahn).
    if (it.bounces >= 1) {
        const float sp2 = it.velOk ? len2(it.vel) : 0.f;
        if (it.velOk && sp2 < 60.f * 60.f) {
            est.sim.eventPos  = it.origin;
            est.sim.airEvent  = false;
            est.sim.hitGround = true;
            est.sim.rested    = true;
            est.sim.restPos   = it.origin;
            est.sim.hasNow    = true;
            est.sim.posNow    = it.origin;
            est.real = true;
            float remain = 0.f;
            if (it.detonateIn > -0.05f) remain = it.detonateIn - wallDt;
            est.remain = remain > 0.f ? remain : 0.f;
            est.active = true;
            Vector3 d = VecSub(it.origin, cache.localOrigin);
            est.distM = sqrtf(d.x*d.x + d.y*d.y) / 40.f;
            est.ok = true;
            return est;
        }
    }

    const bool haveParabola = (len2(it.p0) > 1.f && len2(it.v0) > 100.f * 100.f);
    const bool haveLiveVel  = (it.velOk && len2(it.vel) > 100.f * 100.f);

    Vector3 start{}, vel{};
    float atAge = 0.f;
    bool  useAbs = false, ok = false;
    if (it.bounces == 0 && haveParabola) {
        start = it.p0; vel = it.v0; atAge = ageNow; useAbs = true; ok = true;
    } else if (haveLiveVel) {
        start = it.origin; vel = it.vel; atAge = 0.f; useAbs = false; ok = true;
    } else if (haveParabola) {
        start = it.p0; vel = it.v0; atAge = ageNow; useAbs = true; ok = true;
    }
    if (!ok) return est;

    float fuse = 0.f;
    if (fuseK) {
        if (it.detonateIn > -0.05f)
            fuse = useAbs ? (ageNow + it.detonateIn) : it.detonateIn;
        else { float f = FuseForKind(est.kind); fuse = f > 0.f ? f : 1.5f; }
    }

    SimulateNade(start, vel, est.kind, fuse, atAge, 3, est.sim);

    float remain = (useAbs ? est.sim.tEvent - atAge : est.sim.tEvent);
    if (fuseK && it.detonateIn >= 0.f) remain = it.detonateIn - wallDt; // exakt aus m_flDetonateTime
    if (remain < 0.f) remain = 0.f;
    est.remain = remain;
    est.active = useAbs ? (atAge < est.sim.tEvent + 0.35f) : (est.sim.tEvent > 0.05f);
    // Ruhe-Nades (Smoke/Decoy) brauchen ECHTE Ruhe; Bruch-Nades (Molo/Inc)
    // einen flachen Aufprall in der Sim — sonst KEIN geratener Landepunkt
    // (genau die alte Schwäche: Projektion auf eine flache Ebene).
    if (est.kind == NADEK_SMOKE || est.kind == NADEK_DECOY) {
        if (!est.sim.rested) est.active = false;
    } else if (est.kind == NADEK_MOLOTOV || est.kind == NADEK_INCG) {
        if (!est.sim.hitGround) est.active = false;
    }

    Vector3 d = VecSub(est.sim.eventPos, start);
    est.distM = sqrtf(d.x*d.x + d.y*d.y) / 40.f;
    est.ok = true;
    return est;
}

// ── Ghost: letzte Vorhersage (überlebt den Wurf, zählt runter & blendet) ────
struct ThrowGhost {
    bool    active   = false;
    int     kind     = -1;
    Vector3 eventPos{};
    float   eventIn  = 0.f;   // Sekunden bis Ereignis ab setMs
    float   distM    = 0.f;
    DWORD   setMs    = 0;
    bool    airEvent = false;
};
static ThrowGhost s_ghost;

// Marker + Chip für ein Vorhersage-Ereignis zeichnen
static void DrawPredictionAt(const GameCache& cache, int scrW, int scrH, int kind,
                             const Vector3& eventPos, bool airEvent,
                             float remainS, float distM, float alpha,
                             const char* l1Override) {
    Vector2 s{};
    if (!WorldToScreen(eventPos, s, cache.vm, scrW, scrH)) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    NadeStyle st = StyleForKind(kind);

    if (!airEvent)
        DrawGroundPlate(dl, cache.vm, scrW, scrH, eventPos, 34.f, st.color, alpha);
    DrawEventMarker(dl, s, st.color, alpha);

    char l2[64];
    if (remainS > 0.05f) snprintf(l2, sizeof(l2), "%.1fs · %.0fm", remainS, distM);
    else                 snprintf(l2, sizeof(l2), "%.0fm", distM);
    float chipY = s.y - 46.f;
    if (chipY < 4.f) chipY = s.y + 24.f;
    DrawChipCentered(dl, s.x, chipY, l1Override ? l1Override : st.name, l2, st.color, alpha);
}

// ─────────────────────────────────────────────────────────────────────────────
// Throw-Preview: Marker am Lande-/Explosionspunkt der Nade — ohne Linie.
// 1) Nade in der Hand  → Formel-Vorschau mit Blickrichtung aus der ViewMatrix
// 2) Eigene Nade fliegt → ECHTE Ballistik (m_vInitialPosition/Velocity) +
//    exakte Zünderzeit (m_flDetonateTime)
// 3) Danach            → Ghost (letzte Vorhersage, zählt runter und blendet)
// ─────────────────────────────────────────────────────────────────────────────
void DrawThrowPreview(const GameCache& cache, const GroundCache& ground, int scrW, int scrH) {
    if (!g_cfg.throwPreview || !cache.valid) return;
    const DWORD nowMs = GetTickCount();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();

    // Gehaltene Util? (Fallback, falls holdingUtil-Read mal hakt)
    bool holding = false;
    int  wid = cache.utilWeaponId ? cache.utilWeaponId : cache.currentWeaponId;
    if (weapons::IsGrenade(wid) &&
        (cache.holdingUtil || weapons::IsGrenade(cache.currentWeaponId) ||
         weapons::IsGrenade(cache.utilWeaponId)))
        holding = true;
    const int holdKind = holding ? NadeKindFromWeaponId(wid) : -1;

    // Eigene Nade in der Luft? (jüngstes eigenes Projektil im GroundCache)
    const GroundItem* own = nullptr;
    if (ground.valid) {
        float bestAge = 1e30f;
        for (int i = 0; i < ground.count; ++i) {
            const GroundItem& it = ground.items[i];
            if (it.type != 2 || !it.isProj || !it.ownedByLocal) continue;
            if (it.ageAtRead < 0.f) continue;
            if (it.ageAtRead < bestAge) { bestAge = it.ageAtRead; own = &it; }
        }
    }

    bool drew = false;

    // ── Fall 1: Nade in der Hand ─────────────────────────────────────────────
    if (holding && holdKind >= 0) {
        float strength = cache.throwStrength;
        if (strength < 0.01f || strength > 1.5f) strength = 1.f; // Pin zu / Read-Fehler
        const bool pinned = cache.pinPulled || strength > 0.3f;
        // Engine: Underhand-Snap — m_flThrowStrength ist in [0.4,0.6] unstetig
        // (M2-Drop/LOB-Übergang), dort zählt exakt 0.5.
        float sThrow = strength;
        if (fabsf(sThrow - 0.5f) < 0.1f) sThrow = 0.5f;

        Vector3 fwd{}; float pitchDeg = 0.f, yawDeg = 0.f;
        if (!ViewDirFromMatrix(cache.vm, fwd, pitchDeg, yawDeg)) {
            // Fallback (sollte praktisch nie nötig sein): Pawn-ViewAngles
            pitchDeg = cache.localViewAngles.x;
            yawDeg   = cache.localViewAngles.y;
        }
        // UC-Pitch-Korrektur der Wurfrichtung (Naden fliegen etwas flacher)
        float adjPitch = pitchDeg - (90.f - fabsf(pitchDeg)) * 10.f / 90.f;
        fwd = DirFromAngles(adjPitch, yawDeg);

        NadeStyle st = StyleForKind(holdKind);
        // Basis-Wurfgeschwindigkeit: LIVE aus der Waffen-VData (m_flThrowVelocity,
        // per Waffe exakt: ~750 Flash/Smoke/HE/Decoy, ~700 Molo/Inc) — Fallback:
        // gelerntes K aus echten Projektilen. Engine-Mapping: base = clamp(
        // m_flThrowVelocity * 0.9, 15, 750); Speed = (str*0.7+0.3) * base.
        float baseVel = SpeedK();
        if (cache.throwBaseVel > 0.f) {
            baseVel = cache.throwBaseVel * 0.9f;
            if (baseVel < 15.f) baseVel = 15.f;
            else if (baseVel > 750.f) baseVel = 750.f;
        }
        const float speed = (sThrow * 0.7f + 0.3f) * baseVel;

        // Start = Engine-Setup: eye + z(str*12−12), dann 22u Hull-Marsch nach
        // vorn und 6u zurück (MapCollision-Marsch in ResolveThrowStart).
        Vector3 start{ cache.localEyePos.x,
                       cache.localEyePos.y,
                       cache.localEyePos.z + sThrow * 12.f - 12.f };
        ResolveThrowStart(start, fwd);
        Vector3 vel{ fwd.x * speed + cache.localVelocity.x * 1.25f,
                     fwd.y * speed + cache.localVelocity.y * 1.25f,
                     fwd.z * speed + cache.localVelocity.z * 1.25f };

        const bool  fuseK   = IsFuseKind(holdKind);
        float fuse = fuseK ? FuseForKind(holdKind) : 0.f;
        if (fuseK && fuse <= 0.f) fuse = 1.5f;

        SimResult sim;
        SimulateNade(start, vel, holdKind, fuse, 0.f, 3, sim);

        Vector3 d = VecSub(sim.eventPos, start);
        float distM = sqrtf(d.x*d.x + d.y*d.y) / 40.f;

        // Punktspur + Abpraller: zeigt jeden Frame die komplette Bahn
        // (boden-/wandgenau über die Map-Kollision; ohne Daten endet sie
        // einfach früher statt ins Leere zu laufen).
        DrawSimTrail(dl, cache.vm, scrW, scrH, sim, st.color, pinned ? 0.9f : 0.7f);

        // Marker nur mit echtem Ereignis: HE/Flash detonieren in der Luft
        // (Zünder — immer zeigen). Smoke/Decoy brauchen RUHE, Molo/Inc einen
        // flachen Aufprall in der Sim — ohne Daten kein geratener Landepunkt.
        const bool showMarker = fuseK
            ? true
            : (holdKind == NADEK_SMOKE || holdKind == NADEK_DECOY)
                ? sim.rested
                : (sim.hitGround || sim.rested);

        char l1[48];
        snprintf(l1, sizeof(l1), "%s", st.name);
        if (!pinned) snprintf(l1, sizeof(l1), "%s · HOLD", st.name);

        if (showMarker) {
            s_ghost = ThrowGhost{ true, holdKind, sim.eventPos, sim.tEvent, distM, (DWORD)nowMs, sim.airEvent };
            drew = true;
            DrawPredictionAt(cache, scrW, scrH, holdKind, sim.eventPos, sim.airEvent,
                             sim.tEvent, distM, pinned ? 1.f : 0.85f, l1);
        }

        // Legende unterm Fadenkreuz: Stärke + Pin-Status („?" = noch keine
        // Bodenprobe in der Wurfrichtung — Marker kommt, sobald Daten da sind)
        {
            char leg[96];
            snprintf(leg, sizeof(leg), "%s  %.0f%%  %s%s", st.name, strength * 100.f,
                     pinned ? "PIN" : "HOLD", showMarker ? "" : "  ·  ?");
            DrawChipCentered(dl, scrW * 0.5f, scrH * 0.5f + 26.f, leg, nullptr, st.color, 0.95f);
        }

        if (g_cfg.debugLog) {
            static DWORD lastDbg = 0;
            if (nowMs - lastDbg > 1500) {
                printf("[throw] wid=%d strength=%.2f pinned=%d eye=(%.0f,%.0f,%.0f) fwd=(%+.2f,%+.2f,%+.2f) "
                       "flight=%.2fs boomIn=%.2fs dist=%.0fm coll=%d wall=%d\n",
                       wid, strength, pinned ? 1 : 0,
                       cache.localEyePos.x, cache.localEyePos.y, cache.localEyePos.z,
                       fwd.x, fwd.y, fwd.z, sim.tImpact, sim.tEvent, distM,
                       MapCollision::Ready() ? 1 : 0, sim.wallHit ? 1 : 0);
                lastDbg = nowMs;
            }
        }
    }
    // ── Fall 2: eigene Nade in der Luft (echte Ballistik + Zünder) ──────────
    else if (own) {
        const InFlightEst est = EstimateInFlight(*own, cache, nowMs);
        if (est.ok && est.active) {
            const NadeStyle st = StyleForKind(est.kind);
            s_ghost = ThrowGhost{ true, est.kind, est.sim.eventPos, est.remain, est.distM, (DWORD)nowMs, est.sim.airEvent };
            drew = true;

            DrawPredictionAt(cache, scrW, scrH, est.kind, est.sim.eventPos, est.sim.airEvent,
                             est.remain, est.distM, 1.f, nullptr);

            // Punktspur der Restbahn (ab „jetzt") + echte Abpraller.
            if (!est.real) DrawSimTrail(dl, cache.vm, scrW, scrH, est.sim, st.color, 0.85f);

            // Flugpunkt: Glow an der simulierten Ist-Position — nur solange die
            // Schätzung läuft (bei echtem Kontakt steht dort schon der Marker).
            if (est.sim.hasNow && !est.real) {
                Vector2 sp{};
                if (WorldToScreen(est.sim.posNow, sp, cache.vm, scrW, scrH)) {
                    float a = Pulse(2.2f, 0.35f, 0.75f);
                    dl->AddCircleFilled(ImVec2(sp.x, sp.y), 6.f,
                                        ApplyAlpha(st.color, (int)(110 * a)), 16);
                    dl->AddCircleFilled(ImVec2(sp.x, sp.y), 2.5f,
                                        ApplyAlpha(IM_COL32(255, 255, 255, 255), (int)(200 * a)), 10);
                }
            }
        }
    }

    // ── Fall 2b: fremde (und eigene, falls gerade eine 2. Nade gehalten wird)
    //    fliegende Nades ebenfalls markieren — max 6, dezent ─────────────────
    if (ground.valid) {
        int done = 0;
        for (int i = 0; i < ground.count && done < 6; ++i) {
            const GroundItem& it = ground.items[i];
            if (it.type != 2 || !it.isProj) continue;
            if (!holding && own && it.entAddr == own->entAddr) continue; // via Fall 2
            const InFlightEst est = EstimateInFlight(it, cache, nowMs);
            if (!est.ok || !est.active) continue;
            DrawPredictionAt(cache, scrW, scrH, est.kind, est.sim.eventPos, est.sim.airEvent,
                             est.remain, est.distM, 0.85f, nullptr);
            done++;
        }
    }

    // ── Fall 3: Ghost — letzte Vorhersage zählt runter, dann Fade ───────────
    if (!drew && s_ghost.active) {
        float ageS  = (float)(nowMs - s_ghost.setMs) / 1000.f;
        float remain = s_ghost.eventIn - ageS;
        if (remain < -1.6f || (remain <= 0.f && IsImpactKind(s_ghost.kind))) {
            s_ghost.active = false; // Impact-Nade: die echte Zone übernimmt sofort
        } else {
            float alpha = remain < 0.f ? (1.f + remain / 1.6f) : 1.f;
            Vector2 s{};
            if (WorldToScreen(s_ghost.eventPos, s, cache.vm, scrW, scrH)) {
                NadeStyle st = StyleForKind(s_ghost.kind);
                if (!s_ghost.airEvent)
                    DrawGroundPlate(dl, cache.vm, scrW, scrH, s_ghost.eventPos, 34.f,
                                    st.color, alpha);
                DrawEventMarker(dl, s, st.color, alpha);
                char l2[64];
                if (remain > 0.05f) snprintf(l2, sizeof(l2), "%.1fs · %.0fm", remain, s_ghost.distM);
                else                snprintf(l2, sizeof(l2), "%.0fm", s_ghost.distM);
                float chipY = s.y - 46.f;
                if (chipY < 4.f) chipY = s.y + 24.f;
                DrawChipCentered(dl, s.x, chipY, st.name, l2, st.color, alpha);
            }
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Passives Granaten-Tracking: Molo-Bruch-Heuristik.
// Zerbrochenes Molotov-/Incendiary-Projektil (despawn) → dort brennt es
// ~7s. Die echte Inferno-Zone (DrawUtilRadius) unterdrückt das Duplikat.
// Bewusst OHNE Trail-Linie — nur der Feuer-Marker als Fallback.
// ─────────────────────────────────────────────────────────────────────────────
void DrawGrenadeTracks(const GroundCache& ground, const Matrix4x4& vm, int scrW, int scrH,
                       const UtilCache* util) {
    if (!ground.valid) return;
    const DWORD now = GetTickCount();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();

    struct MoloTrack {
        bool    used = false;
        char    name[32]{};
        Vector3 lastPos{};
        DWORD   lastSeen = 0;
        bool    counted  = false;
    };
    static MoloTrack s_mt[6];
    bool seen[6] = {};

    for (int i = 0; i < ground.count; ++i) {
        const GroundItem& it = ground.items[i];
        if (it.type != 2) continue;
        if (strcmp(it.name, "Molotov") != 0 && strcmp(it.name, "Incendiary") != 0) continue;

        int best = -1;
        float bestD = 100.f * 100.f;
        for (int t = 0; t < 6; ++t) {
            if (!s_mt[t].used || seen[t] || strcmp(s_mt[t].name, it.name) != 0) continue;
            float dx = s_mt[t].lastPos.x - it.origin.x;
            float dy = s_mt[t].lastPos.y - it.origin.y;
            float dz = s_mt[t].lastPos.z - it.origin.z;
            float d = dx*dx + dy*dy + dz*dz;
            if (d < bestD) { bestD = d; best = t; }
        }
        if (best < 0) {
            for (int t = 0; t < 6; ++t)
                if (!s_mt[t].used) { best = t; break; }
            if (best < 0) { // ältesten recyclen
                DWORD oldest = now;
                for (int t = 0; t < 6; ++t)
                    if (s_mt[t].lastSeen <= oldest) { oldest = s_mt[t].lastSeen; best = t; }
            }
            s_mt[best] = MoloTrack{};
            snprintf(s_mt[best].name, sizeof(s_mt[best].name), "%s", it.name);
        }
        s_mt[best].lastPos  = it.origin;
        s_mt[best].lastSeen = now;
        seen[best] = true;
    }

    // Verschwundene Tracks = Bruch → Feuer-Marker 7s
    struct AssumedFire { bool used = false; Vector3 pos{}; DWORD expiry = 0; };
    static AssumedFire s_fire[4];
    for (int t = 0; t < 6; ++t) {
        MoloTrack& tr = s_mt[t];
        if (!tr.used) continue;
        if (now - tr.lastSeen > 1200) { tr.used = false; continue; } // alt/Rundenwechsel
        if (seen[t] || tr.counted) continue;                          // noch da → kein Bruch
        int slot = -1;
        for (int k = 0; k < 4; ++k)
            if (!s_fire[k].used || now >= s_fire[k].expiry) { slot = k; break; }
        if (slot < 0) slot = 0;
        s_fire[slot].used   = true;
        s_fire[slot].pos    = tr.lastPos;
        s_fire[slot].expiry = now + (DWORD)(kFireDurationS * 1000.f);
        tr.counted = true;
    }

    for (int k = 0; k < 4; ++k) {
        if (!s_fire[k].used || now >= s_fire[k].expiry) continue;
        bool covered = false;
        if (util && util->valid) {
            for (int i = 0; i < util->count; ++i) {
                const UtilZone& z = util->zones[i];
                if (z.type != 1) continue;
                float dx = z.origin.x - s_fire[k].pos.x;
                float dy = z.origin.y - s_fire[k].pos.y;
                float dz = z.origin.z - s_fire[k].pos.z;
                if (dx*dx + dy*dy + dz*dz < 300.f * 300.f) { covered = true; break; }
            }
        }
        if (covered) continue;

        float remain = (float)(s_fire[k].expiry - now) / 1000.f;
        // Bodenfolgender Ring (Map-Kollision): die geschätzte Feuerfläche
        // legt sich über Treppen/Unebenheiten statt in die Luft zu schweben.
        DrawTerrainRingLine(dl, vm, scrW, scrH, s_fire[k].pos, 190.f,
                            IM_COL32(255, 140, 50, 200), 2.2f);
        Vector2 s{};
        if (WorldToScreen(s_fire[k].pos, s, vm, scrW, scrH)) {
            char l2[32];
            snprintf(l2, sizeof(l2), "~%.0fs", remain);
            float chipY = s.y - 42.f;
            if (chipY < 4.f) chipY = s.y + 20.f;
            DrawChipCentered(dl, s.x, chipY, "FIRE", l2, IM_COL32(255, 150, 60, 255), 0.95f);
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Util-Radius: Smoke-Sperrfläche + Molo-Flammen-Form am Boden,
// jeweils mit Restzeit (Reader stempelt firstSeenMs beim ersten Sichtkontakt).
// Smoke: 18s ab Detonation | Feuer: ~7s ab Brandbeginn.
// Neu: Die Flächen FOLGEN DEM BODEN (Map-Kollision → Partie-Raster):
//   • Smoke = bodenfolgende Füllscheibe + heller Terrain-Rand + rotierender
//     Innenring (Dasches) — dezent, die Sicht bleibt frei.
//   • Feuer = konvexe Hülle der ECHTEN Flammenpositionen, gefüllt, mit
//     weichem pulsierendem Rand + Flammen-Punkten.
// ─────────────────────────────────────────────────────────────────────────────
void DrawUtilRadius(const UtilCache& util, const Matrix4x4& vm, int scrW, int scrH) {
    if (!util.valid || util.count == 0) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const DWORD now = GetTickCount();

    for (int i = 0; i < util.count; ++i) {
        const UtilZone& z = util.zones[i];
        const float age = z.firstSeenMs ? (float)(now - z.firstSeenMs) / 1000.f : 0.f;

        if (z.type == 0 && g_cfg.utilRadiusSmoke) {
            float remain = kSmokeDurationS - age;
            if (remain < 0.f) remain = 0.f;
            const bool urgent = remain < 5.f;
            const float pulse = Pulse(urgent ? 3.2f : 1.2f, 0.65f, 1.f);
            const ImU32 base = urgent ? IM_COL32(255, 120, 100, 235) : IM_COL32(165, 172, 195, 225);

            // Bodenfolgender Ring für Füllung + Rand.
            TerrainRing ring;
            BuildTerrainRing(vm, scrW, scrH, z.origin, kSmokeRadius, ring);

            Vector2 sc{};
            const bool scOk = WorldToScreen(z.origin, sc, vm, scrW, scrH);

            // Fan-Apex = echter Bodenpunkt unter der Mitte (ring.center), NICHT
            // die Nade selbst: die liegt im Ruhezustand leicht über dem Boden,
            // und ein Apex dort kippt die ganze Fläche sichtbar nach oben.
            const bool haveApex = ring.sCenter.x > -1e8f;
            const ImVec2 apex = haveApex ? ImVec2(ring.sCenter.x, ring.sCenter.y)
                                         : ImVec2(sc.x, sc.y);

            // Füllung: Fan aus der projizierten Mitte — dezent (verdeckt die
            // Sicht nicht), urgent kräftiger und pulsierend.
            if (haveApex || scOk) {
                const int fa = (int)((urgent ? 66.f : 40.f) * pulse);
                for (int k = 0; k < TerrainRing::N; ++k) {
                    const int k2 = (k + 1) % TerrainRing::N;
                    if (!ring.ok(k) || !ring.ok(k2)) continue;
                    dl->AddTriangleFilled(apex,
                                          ImVec2(ring.s[k].x, ring.s[k].y),
                                          ImVec2(ring.s[k2].x, ring.s[k2].y),
                                          ApplyAlpha(base, fa));
                }
            }
            // Rand: heller Terrain-Ring (folgt Treppen/Unebenheiten).
            for (int k = 0; k < TerrainRing::N; ++k) {
                const int k2 = (k + 1) % TerrainRing::N;
                if (!ring.ok(k) || !ring.ok(k2)) continue;
                dl->AddLine(ImVec2(ring.s[k].x, ring.s[k].y), ImVec2(ring.s[k2].x, ring.s[k2].y),
                            ApplyAlpha(base, (int)(200 * pulse)), 2.f);
            }
            // Innenring: 12 langsam rotierende Dashes bei 0.62 R — ebenfalls
            // bodenfolgend (SoilAt je Endpunkt), sonst schweben sie auf
            // Rampen/Treppen neben der Fläche.
            {
                const float rot = (float)ImGui::GetTime() * 0.45f;
                for (int d = 0; d < 12; ++d) {
                    const float a0 = rot + (float)d * (6.2831853f / 12.f);
                    const float a1 = a0 + 0.30f;
                    Vector3 p0{ ring.center.x + cosf(a0) * kSmokeRadius * 0.62f,
                                ring.center.y + sinf(a0) * kSmokeRadius * 0.62f, ring.center.z };
                    Vector3 p1{ ring.center.x + cosf(a1) * kSmokeRadius * 0.62f,
                                ring.center.y + sinf(a1) * kSmokeRadius * 0.62f, ring.center.z };
                    float f0 = 0.f, f1 = 0.f;
                    if (SoilAt(p0.x, p0.y, ring.center.z + 90.f, f0)) p0.z = f0;
                    if (SoilAt(p1.x, p1.y, ring.center.z + 90.f, f1)) p1.z = f1;
                    Vector2 s0{}, s1{};
                    if (WorldToScreen(p0, s0, vm, scrW, scrH) && WorldToScreen(p1, s1, vm, scrW, scrH))
                        dl->AddLine(ImVec2(s0.x, s0.y), ImVec2(s1.x, s1.y),
                                    ApplyAlpha(base, (int)(115 * pulse)), 1.3f);
                }
            }
            if (scOk) {
                char l2[48];
                snprintf(l2, sizeof(l2), "%.1fs", remain);
                float chipY = sc.y - 42.f;
                if (chipY < 4.f) chipY = sc.y + 20.f;
                DrawChipCentered(dl, sc.x, chipY, "SMOKE", l2, base, 1.f);
            }
        } else if (z.type == 1 && g_cfg.utilRadiusFire) {
            float remain = kFireDurationS - age;
            if (remain < 0.f) remain = 0.f;
            const bool urgent = remain < 3.f;
            const float pulse = Pulse(urgent ? 3.2f : 1.6f, 0.6f, 1.f);
            const ImU32 base = urgent ? IM_COL32(255, 95, 80, 240) : IM_COL32(255, 150, 60, 240);

            // Echte Flammenpositionen projizieren (+ Screen-Radius aus 55u).
            ImVec2 fp[MAX_UTIL_FLAMES];
            float  fr[MAX_UTIL_FLAMES];
            int fn = 0;
            for (int f = 0; f < z.flameCount && f < MAX_UTIL_FLAMES; ++f) {
                Vector2 s{}, edge{};
                Vector3 ex{ z.flames[f].x + 55.f, z.flames[f].y, z.flames[f].z };
                if (!WorldToScreen(z.flames[f], s, vm, scrW, scrH)) continue;
                if (!WorldToScreen(ex, edge, vm, scrW, scrH)) continue;
                float r = sqrtf((edge.x - s.x) * (edge.x - s.x) + (edge.y - s.y) * (edge.y - s.y));
                if (r < 2.f) r = 2.f; else if (r > 60.f) r = 60.f;
                fp[fn] = ImVec2(s.x, s.y);
                fr[fn] = r;
                fn++;
            }
            // Feuer-Fläche: konvexe Hülle der Flammen, dezent gefüllt, weicher
            // pulsierender Rand. (Selten ohne Flammen: bodenfolgender Kreis.)
            if (fn >= 3) {
                ImVec2 hull[MAX_UTIL_FLAMES];
                for (int f = 0; f < fn; ++f) hull[f] = fp[f];
                const int hn = ConvexHull2D(hull, fn);
                if (hn >= 3) {
                    dl->AddConvexPolyFilled(hull, hn, IM_COL32(255, 130, 45, urgent ? 78 : 58));
                    dl->AddPolyline(hull, hn, ApplyAlpha(base, (int)(205 * pulse)),
                                    ImDrawFlags_Closed, 2.2f);
                }
            } else {
                DrawTerrainRingLine(dl, vm, scrW, scrH, z.origin, 105.f,
                                    ApplyAlpha(base, (int)(200 * pulse)), 2.f);
            }
            // Flammen selbst: weiche Doppel-Dots mit weißem Kern.
            for (int f = 0; f < fn; ++f) {
                const float r = fr[f];
                dl->AddCircleFilled(fp[f], r, IM_COL32(235, 110, 40, 60), 16);
                dl->AddCircleFilled(fp[f], r * 0.55f, IM_COL32(255, 170, 60, 90), 14);
                dl->AddCircleFilled(fp[f], 1.6f, IM_COL32(255, 235, 200, 200), 8);
            }
            Vector2 sc{};
            if (WorldToScreen(z.origin, sc, vm, scrW, scrH)) {
                char l2[48];
                snprintf(l2, sizeof(l2), "%.1fs", remain);
                float chipY = sc.y - 42.f;
                if (chipY < 4.f) chipY = sc.y + 20.f;
                DrawChipCentered(dl, sc.x, chipY, "FIRE", l2, base, 1.f);
            }
        }
    }
}
