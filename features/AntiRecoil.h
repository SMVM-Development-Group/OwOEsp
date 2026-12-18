#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// features/AntiRecoil.h — echte, waffen-spezifische Spray-Muster
//
// Anders als das alte Recoil-Modul (features/Recoil.cpp, generische
// pitchPerShot-Konstanten) arbeitet dieses Modul mit echten, pro Waffe
// hinterlegten Mustern (AntiRecoilData.h). Pro Schuss wird genau das Delta
// des Musters angewendet, das zur aktuell gehaltenen Waffe passt.
//
// Wird im Render-Thread aufgerufen (Maus-Eingabe via SendInput).
// ─────────────────────────────────────────────────────────────────────────────
struct GameCache;

// Fuehrt die Anti-Recoil-Kompensation + optionalen Indikator aus.
void RunAntiRecoil(const GameCache& cache, int scrH);
