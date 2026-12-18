#include "pch.h"
#include "Bhop.h"
#include "Offsets.h"
#include "Reader.h"
#include "../core/Globals.h"
#include "../core/Input.h"
#include "../core/SDK.h"
#include <cstdint>
#include <cmath>
#include <cstdio>

// Diagnose-Spiegel ins Log (wie ESP.cpp/RadarMap.cpp).
extern FILE* g_logFile;
#undef printf
#define printf(...) do { ::printf(__VA_ARGS__); \
    if (g_logFile) { ::fprintf(g_logFile, __VA_ARGS__); ::fflush(g_logFile); } } while (0)

// ─────────────────────────────────────────────────────────────────────────────
// features/Bhop.cpp — Auto-Bhop (ForceJump) + Auto-Strafe (v2.5)
//
// JUMP (bewährt, UC-Standard): client.dll + buttons::jump ← 65537 (+jump) am
// Boden, 256 (-jump) in der Luft; Gating über m_fFlags FL_ONGROUND. ~1-kHz-
// Poll (timeBeginPeriod(1) läuft global, siehe App.cpp) — die +jump-Flanke
// liegt damit garantiert vor dem ersten Boden-Tick an (kein Friction-Verlust).
//
// AUTO-STRAFE v2.5 — ARBEITSPUNKT STATT ZICKZACK:
// v2.4 hielt die Blickdrehung auf der Rate der Velocity (20626/|v|) und wählte
// die Seite per ψ-Hysterese. Genau da lag der Fehler: es wurde nur der
// IST-Zustand gehalten. Startet man mit ψ ≈ 0 (geradeaus gelaufen), bleibt
// ψ ≈ 0 — und bei ψ = 0 steht die Wishdir 90° zur Velocity, der Speed-Gewinn
// ist ~0. Ergebnis: man sieht nur Links/Rechts-Wiebe, kein Vortrieb.
//
// Physik (Source-Air-Accel, sv_airaccelerate a, wishspd-Cap 30):
//   accelspeed   = a * 30 * dt            (pro Tick, ~5.6 u/s bei a=12, 64 Tick)
//   addspeed     = 30 − |v|·cos(θ)        (θ = Winkel Wishdir↔Velocity)
//   Speed-Gewinn = accelspeed · cos(θ)  → maximal, wenn addspeed == accelspeed
//                  ⇒ cos(θ) = (30 − a·30·dt) / |v|
// Bei |v| = 400 und a = 12 ist das θ ≈ 86.5°. Die Wishdir ist aber immer
// 90° neben dem Blick → der Blick muss um ψ = 90° − θ ≈ 3.5° NACHGEZOGEN
// werden, nicht auf der Velocity kleben. Genau das macht v2.5: der Blick
// fährt auf die Soll-Lage (velYaw − ψsoll) und hält sie, während die
// Velocity durch die Air-Accel mitwächst. Der Winkel ψ ist damit der
// Arbeitspunkt, nicht der Zufall des Sprungstarts.
//
//  • Seite wird EINMAL pro Luftphase aus ψ gewählt und dann gehalten — kein
//    Flackern mehr zwischen A und D (das war der Links/Rechts-Effekt).
//    Nur ein harter Sprung (> 60° Fehler, z.B. Boost/Explosion) wählt neu.
//  • Keine px-Kalibrierung mehr: Grad/Count = 0.022 · Sensitivität (CS2-
//    Standard m_yaw 0.022, Sensitivität live aus dwSensitivity).
//  • Eigene A/D-Eingaben haben Vorrang: hältst du selbst A/D, pausiert der
//    Helfer (dein Strafe bleibt unangetastet).
//  • Eigenes W in der Luft: physikalisch kein Gain (Wishdir diagonalisiert,
//    addspeed < 0). Der Helfer pausiert NICHT mehr — er hält die Soll-Lage,
//    damit der Gain in dem Moment startet, in dem du W loslässt.
//  • Am Boden / tot / Menü / Feature aus: kein Move + alles sauber released.
//  • Telemetrie: pro Landung eine "[bhop] Sprung ..."-Zeile (Start->End-Speed).
// ─────────────────────────────────────────────────────────────────────────────

namespace {
// Yaw-Wrap auf (-180, 180].
inline float Wrap180(float d) {
    while (d >  180.f) d -= 360.f;
    while (d < -180.f) d += 360.f;
    return d;
}

// µs-Uhr (QPC; Linux-Shim = steady_clock) für die zeitbasierte Drehrate.
long long BhopNowUs() {
    static long long freq = 0;
    LARGE_INTEGER f{}, c{};
    if (!freq) {
        QueryPerformanceFrequency(&f);
        freq = f.QuadPart > 0 ? f.QuadPart : 1;
    }
    QueryPerformanceCounter(&c);
    return (long long)((double)c.QuadPart / (double)freq * 1000000.0);
}

// cs_air_accel: accelspeed pro Tick relativ zum 30er-Wishspd-Cap.
// 12 * 30 / 64 = 5.625  ⇒  addspeed-Grenze = 30 − 5.625 = 24.375.
constexpr float kAirAccelGain   = 5.625f;  // u/s pro Tick bei sv_airaccelerate 12
constexpr float kWishSpeedCap   = 30.f;
constexpr float kAirAccelLimit  = kWishSpeedCap - kAirAccelGain; // 24.375
constexpr float kMaxTurnRate    = 240.f;   // °/s Deckel gegen 180°-Spins
constexpr float kYawPerCount    = 0.022f;  // CS2 m_yaw
} // namespace

void BhopThread() {
#ifdef _WIN32
    // Timing-Thread: etwas höhere Priorität gegen Scheduler-Jitter (harmlos).
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#endif

    bool  jumpHeld  = false;   // steht 65537 im Jump-Button?
    int   strafeKey = 0;       // 'A'/'D': Taste, die WIR halten (0 = keine)
    int   airSide   = 0;       // +1 = A/Links, -1 = D/Rechts (pro Luftphase)
    float pxCarry   = 0.f;     // fraktionaler Count-Übertrag (kein Rundungs-Drift)
    long long lastIterUs = 0;  // Zeitpunkt der letzten Iteration (Drehrate)

    // Sensitivität (Grad je Maus-Count) — 1×/s neu lesen, Fallback 2.5.
    float degPerCount = kYawPerCount * 2.5f;

    // Telemetrie je Luftphase (Log-Zeile bei der Landung)
    bool  airActive  = false;
    long long airStartUs = 0;
    float airStartSpeed = 0.f;
    float airLastSpeed  = 0.f;
    float airPsiMin = 999.f, airPsiMax = -999.f;
    float airPsiT   = 0.f;
    int   airFlips  = 0;
    bool  airWHinted = false;
    bool  airUserKey = false;

    auto releaseJump = [&]() {
        // Nur zurückschreiben, wenn die Offsets für diesen CS2-Build
        // verifiziert sind. Nach einem Update kann der alte Jump-Offset
        // auf ein fremdes Global zeigen — ein Write dort killt den
        // Steam-Logon-Handshake ("No Steam Logon" + Crash).
        if (jumpHeld && offsetsupdater::WritesAllowed() &&
            g_mem.IsValid() && g_client && offsets::dwJumpButton) {
            g_mem.Write<int32_t>(g_client + offsets::dwJumpButton, 256);
        }
        jumpHeld = false;
    };
    auto releaseStrafe = [&]() {
        if (strafeKey) {
            SimulateKeyUp((WORD)strafeKey);
            strafeKey = 0;
        }
        airSide = 0;
        pxCarry = 0.f;
    };

    while (!g_stopThread.load(std::memory_order_relaxed)) {
        // Build-Gate: nach einem CS2-Update bleiben Jump-Writes gesperrt, bis
        // der Offset-Updater/SigScan den Jump-Button für den neuen Build
        // verifiziert hat. Stale jump-Offsets waren die Crash-Ursache.
        const bool writesOk = offsetsupdater::WritesAllowed();
        {
            static bool s_blockLogged = false;
            if (!writesOk && g_cfg.bhopEnable && !s_blockLogged) {
                s_blockLogged = true;
                printf("[bhop] Writes gesperrt: Offsets fuer diesen CS2-Build noch nicht "
                       "verifiziert (Update laeuft?) — kein ForceJump bis dahin.\n");
            } else if (writesOk) {
                s_blockLogged = false;
            }
        }
        // SignOn-Gate: während Connect/Loading KEIN ForceJump-Write —
        // sonst "No Steam Logon" (falsche/frühe Writes in client.dll).
        bool want = g_mem.IsValid() && g_client && g_cfg.bhopEnable && !g_menuOpen &&
                    writesOk && IsFullyInGame() &&
                    (GetAsyncKeyState(VK_SPACE) & 0x8000);

        if (!want || !offsets::dwJumpButton) {
            releaseJump();
            releaseStrafe();
            airActive = false;
            // Bhop aus: kein 1-kHz-Leerlauf. 500 Wakeups/s kosten nur CPU,
            // die dem Spiel-Tick fehlt (Movement-Stutter).
            Sleep(g_cfg.bhopEnable ? 2 : 15);
            continue;
        }

        uintptr_t lp = GetLocalPawn();
        if (!lp || g_mem.Read<uint8_t>(lp + schemas::m_lifeState) != 0) {
            releaseJump();
            releaseStrafe();
            airActive = false;
            Sleep(2);
            continue;
        }

        uint32_t flags = g_mem.Read<uint32_t>(lp + schemas::m_fFlags);
        bool onGround = (flags & 1) != 0; // FL_ONGROUND

        if (onGround) {
            // Landung: Diagnose-Zeile der abgeschlossenen Luftphase
            if (airActive) {
                long long nowUs = BhopNowUs();
                float secs = (float)(nowUs - airStartUs) * 1e-6f;
                float dV   = airLastSpeed - airStartSpeed;
                printf("[bhop] Sprung %.2fs: %.0f -> %.0f (%+.0f) | seite %s psi-soll %+.1f "
                       "psi %+.1f..%+.1f | dpc %.4f flips %d%s%s\n",
                       secs, airStartSpeed, airLastSpeed, dV,
                       airSide > 0 ? "A" : (airSide < 0 ? "D" : "-"),
                       airPsiT, airPsiMin, airPsiMax, degPerCount, airFlips,
                       airUserKey ? " | eigene A/D" : "", airWHinted ? " | W gehalten" : "");
                airActive = false;
            }

            // Boden: NUR der Jump-Button. Kein Auto-Run-W — die Wunschrichtung
            // am Boden ist komplett deine eigene Eingabe.
            if (offsetsupdater::WritesAllowed()) {
                g_mem.Write<int32_t>(g_client + offsets::dwJumpButton, 65537);
                jumpHeld = true;
            }
            releaseStrafe(); // am Boden strafst du selbst
            Sleep(1);
            continue;
        }

        // ── in der Luft: -jump (Flanke sauber zurücksetzen) ──────────────────
        if (jumpHeld) {
            if (offsetsupdater::WritesAllowed())
                g_mem.Write<int32_t>(g_client + offsets::dwJumpButton, 256);
            jumpHeld = false;
        }

        if (!g_cfg.bhopAutoStrafe) {
            releaseStrafe();
            airActive = false;
            Sleep(1);
            continue;
        }

        Vector3 va{};
        if (!ReadViewAngles(va)) {
            releaseStrafe();
            airActive = false;
            Sleep(1);
            continue;
        }
        Vector3 vel = g_mem.Read<Vector3>(lp + schemas::m_vecAbsVelocity);
        float speed = sqrtf(vel.x * vel.x + vel.y * vel.y);
        if (!std::isfinite(speed) || !std::isfinite(va.y) || speed < 30.f) {
            // NaN-Schutz + quasi stehend: kein Strafe-Eingriff
            releaseStrafe();
            Sleep(1);
            continue;
        }

        // Sensitivität 1×/s (Änderung im Menü wird übernommen).
        {
            static DWORD s_sensTick = 0;
            DWORD nowS = GetTickCount();
            if (s_sensTick == 0 || nowS - s_sensTick > 1000) {
                s_sensTick = nowS;
                float sens = 0.f;
                uintptr_t sp = g_mem.Read<uintptr_t>(g_client + offsets::dwSensitivity);
                if (sp) sens = g_mem.Read<float>(sp + offsets::dwSensitivity_sensitivity);
                if (!(sens > 0.01f && sens < 20.f)) sens = 2.5f;
                degPerCount = kYawPerCount * sens;
            }
        }
        if (!(degPerCount > 0.005f)) degPerCount = kYawPerCount * 2.5f;

        long long nowUs = BhopNowUs();
        float velYaw = atan2f(vel.y, vel.x) * kRad2Deg;
        float psi    = Wrap180(velYaw - va.y); // >0 = Velocity links vom Blick

        // ── Luftphasen-Buchhaltung ───────────────────────────────────────────
        if (!airActive) {
            airActive    = true;
            airStartUs   = nowUs;
            airStartSpeed = speed;
            airPsiMin = airPsiMax = psi;
            airFlips     = 0;
            airWHinted   = false;
            airUserKey   = false;
            airSide      = (psi >= 0.f) ? +1 : -1;   // Seite EINMAL festlegen
        }
        airLastSpeed = speed;
        if (psi < airPsiMin) airPsiMin = psi;
        if (psi > airPsiMax) airPsiMax = psi;

        // Eigenes W: kein Gain möglich, aber Soll-Lage halten (kein Pause-State).
        if ((GetAsyncKeyState('W') & 0x8000) != 0) airWHinted = true;

        // Eigene A/D-Eingaben des Users? → Helfer pausiert (deine Strafes).
        {
            bool userA = (GetAsyncKeyState('A') & 0x8000) && strafeKey != 'A';
            bool userD = (GetAsyncKeyState('D') & 0x8000) && strafeKey != 'D';
            if (userA || userD) {
                airUserKey = true;
                if (strafeKey) { SimulateKeyUp((WORD)strafeKey); strafeKey = 0; }
                Sleep(1);
                continue;
            }
        }

        // ── Arbeitspunkt ψsoll = ±(90° − θsol) ──────────────────────────────
        // θsol = acos((30 − accelspeed)/|v|): Winkel Wishdir↔Velocity, bei dem
        // der Speed-Gewinn maximal ist. Wishdir liegt 90° neben dem Blick,
        // also muss der Blick ψsoll neben der Velocity stehen.
        float cosSol = kAirAccelLimit / (speed < 30.f ? 30.f : speed);
        if (cosSol > 0.98f) cosSol = 0.98f;
        if (cosSol < 0.02f) cosSol = 0.02f;
        float psiTarget = 90.f - acosf(cosSol) * kRad2Deg;
        if (psiTarget > 45.f) psiTarget = 45.f;
        if (psiTarget < 0.f)  psiTarget = 0.f;
        psiTarget *= (float)airSide;
        airPsiT = psiTarget;

        float wantViewYaw = velYaw - psiTarget;
        float dYaw = Wrap180(wantViewYaw - va.y);

        // Harter Sprung (Boost/Explosion/Spawn): Seite neu wählen statt
        // 180° zu drehen.
        if (fabsf(dYaw) > 60.f) {
            int newSide = (psi >= 0.f) ? +1 : -1;
            if (newSide != airSide) {
                airSide = newSide;
                airFlips++;
                psiTarget = fabsf(psiTarget) * (float)airSide;
                airPsiT = psiTarget;
                wantViewYaw = velYaw - psiTarget;
                dYaw = Wrap180(wantViewYaw - va.y);
            }
        }

        // Rate-Deckel (echte Zeit) + Strafe-Stärke (60..130 % ≈ weicher/härter)
        long long dIterUs = lastIterUs ? nowUs - lastIterUs : 1000;
        lastIterUs = nowUs;
        if (dIterUs < 200)  dIterUs = 200;
        if (dIterUs > 20000) dIterUs = 20000;

        float str = g_cfg.bhopStrafeStrength;
        if (str < 10.f) str = 10.f;
        if (str > 200.f) str = 200.f;
        float maxStep = kMaxTurnRate * (str / 100.f) * ((float)dIterUs * 1e-6f);
        if (maxStep < 0.02f) maxStep = 0.02f;
        if (dYaw >  maxStep) dYaw =  maxStep;
        if (dYaw < -maxStep) dYaw = -maxStep;

        // Grad → Maus-Counts (Maus rechts = Yaw kleiner)
        float px = (-dYaw / degPerCount) + pxCarry;
        int   dx = (int)px;
        pxCarry = px - (float)dx;
        if (dx >  80) dx =  80;
        if (dx < -80) dx = -80;

        int wantKey = (airSide > 0) ? 'A' : 'D';
        if (wantKey != strafeKey) {
            if (strafeKey) SimulateKeyUp((WORD)strafeKey);
            SimulateKeyDown((WORD)wantKey);
            strafeKey = wantKey;
        }
        if (dx != 0) SimulateMouseMove(dx, 0);

        Sleep(1);
    }

    // Thread-Ende: sicherheitshalber alles lösen
    releaseJump();
    if (strafeKey) SimulateKeyUp((WORD)strafeKey);
}
