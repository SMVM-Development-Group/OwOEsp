#pragma once
#include <string>
#include <vector>

// -----------------------------------------------------------------------------
// core/OnlineConfigs.h - fertige Online-Configs aus dem GitHub-Repo
// (SMVM-Development-Group/OwOEsp, Ordner configs/).
//
// Ablauf: Configs-Tab oeffnen -> EnsureStarted() holt die Dateiliste
// (asynchron im Worker-Thread). Klick auf einen Eintrag -> StartDownload()
// laedt die .cfg nach configs/<name>.cfg; TakeDownloadResult() liefert das
// Ergebnis an die UI, die dann LoadConfigByName() aufruft.
//
// Netz: Windows WinHTTP, Linux libcurl (gleiches Muster wie
// core/OffsetsUpdater.cpp). Fehler sind nicht fatal - die UI zeigt den Text.
// -----------------------------------------------------------------------------
namespace OnlineConfigs {

// Liste holen (einmal pro Session automatisch; force = neu laden, z.B. Button).
// Laeuft die Abfrage schon, ist der Aufruf ein No-Op.
void EnsureStarted(bool force = false);

// Zustand der Listen-Abfrage.
enum ListState { Idle = 0, Loading = 1, Ready = 2, Error = 3 };
int GetState();                    // ListState
std::vector<std::string> List();   // Repo-Dateinamen (*.cfg) wenn Ready, sonst leer
std::string StatusText();          // Klartext fuer die UI (Fehler etc.)

// Download + speichern nach configs/<name ohne .cfg>.cfg (asynchron).
// fileName = voller Repo-Name inkl. ".cfg" (aus List()).
// false = Download laeuft schon oder Name ungueltig.
bool StartDownload(const char* fileName);
bool DownloadRunning();
std::string DownloadFileName();    // waehrend Download, sonst leer

// Ergebnis genau einmal abholen: 0 = nichts, 1 = ok, 2 = Fehler.
// out = Slot-Name (ohne .cfg) bei ok, sonst Fehlertext.
int TakeDownloadResult(std::string& out);

} // namespace OnlineConfigs
