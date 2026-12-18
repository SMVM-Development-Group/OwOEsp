#pragma once
#include <cstdint>
// ─────────────────────────────────────────────────────────────────────────────
// core/SigScan.h — Update-resistente dw-Offsets per Signatur-Scan.
//
// a2x/cs2-dumper findet seine dw-Offsets per Pattern-Scan in client.dll —
// dieselben Muster scannt der Client beim Start selbst (einmalig, .text).
// Gefundene Werte werden per LockValue() fixiert (Updater fasst sie nicht
// mehr an). Fehlschlag -> Updater-/Fallback-Wert bleibt (graceful).
// Schemas (m_*) sind relativ und überleben Updates meist — bleiben beim Updater.
// ─────────────────────────────────────────────────────────────────────────────
void SigScanOffsets();

// Setzt die internen "schon gefunden"-Marker zurück. Nach einem CS2-Update
// müssen alle Muster (inkl. Buttons) gegen das neue client.dll neu laufen.
void SigScanReset();

// Nachscan der Fehlstellen (30s/90s/150s): ViewMatrix ist im Menü noch Null
// und trifft erst mit geladener Map. Bereits fixierte bleiben unangetastet.
void SigScanRetryDelayed();

// Usercmd-Array (RVA in client.dll) fuer die Seed-Vorhersage des Triggerbots.
// Pattern: 4C 8B 35 ?? ?? ?? ?? 4C 63 F8 (UC "Perfect External Seed Trigger").
// 0 = noch nicht gefunden / Pattern tot -> Triggerbot faellt auf ViewAngles zurueck.
uintptr_t SigScanUsercmdArrayRva();

// ViewMatrix-Jäger: findet die Matrix per Bewegungstest (Maus), wenn Pattern
// und Dump versagen. Lockt NUR bei eindeutiger Bewegung (sicherer Default).
void ViewMatrixHunter();
