#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// features/RadarMap.h — Ganzkarten-Radar mit echten CS2-Map-Bildern.
//
// Assets (Quelle: boltobserv-Projekt; Transform res/offx/offy je Map) sind
// als RCDATA in der EXE eingebettet; Fallback: radar/<map>.png + maps.json
// neben der EXE. Zeichnet in das Radar-Rechteck des Overlays; gibt false
// zurück, wenn Bild/Meta fehlen — der Aufrufer fällt dann auf den lokalen
// Relativ-Radar zurück.
// Läuft ausschließlich im Render-Thread.
// ─────────────────────────────────────────────────────────────────────────────
struct GameCache;

// true = Ganzkarte gezeichnet (oder Meta vorhanden). false = Aufrufer soll
// den lokalen Radar zeichnen (Assets fehlen / Map unbekannt).
bool RadarMapDrawFull(const GameCache& cache, float x, float y, float size);
