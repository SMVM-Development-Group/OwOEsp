#pragma once
#include "../core/SDK.h"   // Vector3
#include <cstdint>

// -----------------------------------------------------------------------------
// features/MapCollision.h - echtes Map-Kollisionsraster (2.5D + Waende).
//
// Quelle: tools/gen_collision_assets.ps1. Die Physik-Modelle der CS2-Karten
// (maps/<map>/world_physics.vmdl_c in den Map-VPKs) werden per VRF-CLI als
// glTF exportiert und von tools/glb2collide.cs in ein kompaktes Raster
// gerastert:
//   * Boeden/Daecher (|nz| >= 0.35): bis zu 8 Hoehen-Layer je 64u-Zelle
//   * Waende (steil): 4x4-Unterzellen-Maske (16u) + bis zu 2 z-Intervalle
//     je Zelle (blockieren den Flug)
// Assets liegen als RCDATA "COLL_<MAP>.BIN" in der EXE; Fallback: Datei
// collision/<map>.bin neben der EXE (gleiche Quote-Lookup-Regel wie
// RadarAssets - rc.exe speichert die Anfuehrungszeichen des Namens mit).
//
// Threading: NUR Render-Thread (laden + abfragen, kein Lock).
// -----------------------------------------------------------------------------
namespace MapCollision {

// Karte sicherstellen ("de_dust2"; Workshop-Prefix wird abgeschnitten).
// Idempotent, pro Frame aufrufbar; fehlgeschlagene Versuche werden gedrosselt.
bool EnsureLoaded(const char* mapName);
bool Ready();
const char* MapName();
int  CellCount();     // Diagnose (0 = nicht geladen)
int  PayloadBytes();

// Hoechster Boden-Layer <= aboveZ (+2u Toleranz) an (x,y).
// false = keine Daten an dieser Stelle (Aufrufer faellt aufs Boden-Raster
// der laufenden Partie zurueck).
bool FloorAt(float x, float y, float aboveZ, float& outZ);

// Punkt-in-Wand (2.5D): true wenn (x,y,z) in einem Wand-Intervall der
// 16u-Unterzelle liegt. Fuer die Wallbang-Dickenmessung (Triggerbot):
// Strahl sampeln und zusammenhaengende Trefferstrecken messen.
bool PointInWall(float x, float y, float z);

// Wandtest Segment prev -> p (Samples): true = blockiert, outZ = Trefferhoehe.
// Sehr langsame Bewegung (< ~40 u/s) wird ignoriert, damit ruhende Nades am
// Wandfuss keine Phantom-Treffer erzeugen.
bool WallHit(const Vector3& prev, const Vector3& p, float& outZ);

// Wand-Entrance-Trace (NEU 24.10.2026, Throw Preview): prueft Segment prev -> p
// mit 1u-Feinmarsch + Bisektion gegen PointInWall (VOLLER z-Intervall, kein
// Trimming) und sucht den ERSTEN Uebergang Freiraum -> Wand SUBZELLENGRENZE.
// Liefert den exakten Auftreffpunkt + die echte Normale (X-/Y-Face bei Kreuzung,
// z-Face bei Band-Eintritt von oben/unten) —_kein_ Weiterfliegen im Wandkoerper,
// kein irrationales Rate-Achsen-Abprallen. Prev-in-Wand = "Freigabe" (False),
// damit Nades, die am Start/Wurf nahe Wand im Band stehen, sauber entkommen.
bool TraceWall(const Vector3& prev, const Vector3& p, Vector3& outPos, Vector3& outNormal);

} // namespace MapCollision
