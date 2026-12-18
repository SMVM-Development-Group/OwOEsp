#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// features/WorldParticles.h — Welt-Partikel (Schnee / Glow-Bubbles / Regen)
//
// Zeichnet Partikel als echte WELTobjekte: Positionen liegen in Weltkoordinaten,
// werden pro Frame ueber die aktuelle ViewMatrix projiziert und mit der Distanz
// skaliert. Der Schwarm ist um den Spieler zentriert und wickelt an den Raendern
// um (Wrap), damit er beim Laufen nicht mitwandert, sondern wie Wetter in der
// Map steht.
//
// Render-Thread only (ImGui Background-DrawList). Keine Memory-Reads.
// ─────────────────────────────────────────────────────────────────────────────
#include "Cache.h"

// Zeichnet die Partikel fuer diesen Frame. No-op wenn das Modul aus ist oder
// kein gueltiger Snapshot (ViewMatrix/Spielerposition) vorliegt.
void DrawWorldParticles(const GameCache& cache, int scrW, int scrH);
