// ─────────────────────────────────────────────────────────────────────────────
// core/OffsetsUpdater.cpp — siehe OffsetsUpdater.h
// ─────────────────────────────────────────────────────────────────────────────
#include "pch.h"
#include "../core/OffsetsUpdater.h"
#include "Globals.h"
#ifndef OWO_PREVIEW
#include "SigScan.h" // Preview linkt SigScan.cpp/Reader.cpp nicht -> kein Watcher
#endif
#include <mutex>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#else
#include <curl/curl.h>
#endif
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

// Diagnose-Spiegel: alle printf dieser Datei landen zusätzlich in OwOEsp.log.
extern FILE* g_logFile;
#undef printf
#define printf(...) do { ::printf(__VA_ARGS__); \
    if (g_logFile) { ::fprintf(g_logFile, __VA_ARGS__); ::fflush(g_logFile); } } while (0)

#ifdef _WIN32
#pragma comment(lib, "winhttp.lib")
#endif

#ifdef _WIN32
#ifndef WINHTTP_HEADER_NAME_BY_VALUE
#define WINHTTP_HEADER_NAME_BY_VALUE ((LPCWSTR)0)
#endif
#endif

namespace offsetsupdater {

namespace {

struct RegistryEntry {
    std::string name;
    uintptr_t   fallback;
    uintptr_t*  ptr;
    bool        locked = false; // per Signatur-Scan fixiert (Updater fasst an)
};

// Hosts / Pfade pro logischer Datei (jsDelivr + raw GitHub)
struct LogicalFile {
    const char* jsHost;
    const char* jsPath;
    const char* rawHost;
    const char* rawPath;
};

static const LogicalFile kFiles[3] = {
    { "cdn.jsdelivr.net",          "/gh/a2x/cs2-dumper@main/output/offsets.hpp",
      "raw.githubusercontent.com", "/a2x/cs2-dumper/main/output/offsets.hpp" },
    { "cdn.jsdelivr.net",          "/gh/a2x/cs2-dumper@main/output/client_dll.hpp",
      "raw.githubusercontent.com", "/a2x/cs2-dumper/main/output/client_dll.hpp" },
    // Bhop-Buttons (jump/attack) — eigenes File im Dumper
    { "cdn.jsdelivr.net",          "/gh/a2x/cs2-dumper@main/output/buttons.hpp",
      "raw.githubusercontent.com", "/a2x/cs2-dumper/main/output/buttons.hpp" },
};

constexpr int kTotalLimit = 6 * 1024 * 1024;

// Minimal-Downloadgroessen je logischer Datei (Sanity gegen Fehlerseiten).
static const size_t kMinSizes[3] = { 500, 100000, 300 };

static std::map<std::string, uintptr_t>& Values() {
    static std::map<std::string, uintptr_t> m;
    return m;
}

// Stale-Cache-Schutz: Der Cache wird nur benutzt, wenn er mindestens so neu
// ist wie die gebundelten Fallbacks (Dump-Datum unten). Zusätzlich speichert
// der Cache einen Fingerprint der client.dll (PE-TimeDateStamp + Modulgröße);
// passt er nicht zum laufenden Build, wird er verworfen und Schreibzugriffe
// bleiben gesperrt, bis ein frischer Dump/Signatur-Scan vorliegt.
// Das verhindert den "No Steam Logon"-Crash durch stale jump/Glow-Offsets.
static constexpr const char* kBundleDate = "2026-11-09"; // a2x-Dump (Build nach Update 08.11.2026)
// client.dll-Fingerprint, für den die Fallbacks in features/Offsets.h gelten
// (CS2-Update 08.11.2026 15:13, PE-TimeDateStamp + Image-Größe).
static constexpr uint32_t  kBundleStamp = 0x6AEBC4DA;
static constexpr uintptr_t kBundleSize  = 0x2569098;
static std::string g_dumpDate = "?";

// Schützt Values() + Registry() (SigScan/Worker/Watcher laufen parallel).
static std::recursive_mutex g_mx;

static std::vector<RegistryEntry>& Registry() {
    static std::vector<RegistryEntry> v;
    return v;
}

bool  g_cacheLoaded = false;

std::atomic<int>   g_status(0);
std::atomic<int>   g_applied(0);
std::atomic<bool>  g_running(false);

// Build, für den der Inhalt von Values() nachweislich gilt.
static uint32_t  g_cacheStamp = 0;
static uintptr_t g_cacheSize  = 0;
// Zuletzt gelesener Live-Fingerprint.
static uint32_t  g_liveStamp = 0;
static uintptr_t g_liveSize  = 0;
// Build, für den die gebundenen Offsets verifiziert sind.
static uint32_t  g_okStamp = 0;
static uintptr_t g_okSize  = 0;
// Nur true, wenn Bhop/Chams gefahrlos schreiben dürfen.
static std::atomic<bool> g_writesAllowed(false);

std::string CachePath() {
#ifdef _WIN32
    char buf[MAX_PATH];
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    char* slash = strrchr(buf, '\\');
    if (slash) slash[1] = '\0';
    return std::string(buf) + "offsets_cache.txt";
#else
    return OwO_ExeDir() + "offsets_cache.txt";
#endif
}

void LogError(const char* where, DWORD err) {
#ifdef _WIN32
    char buf[MAX_PATH];
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    char* slash = strrchr(buf, '\\');
    if (slash) slash[1] = '\0';
#else
    std::string dir = OwO_ExeDir();
#endif
    FILE* f = nullptr;
#ifdef _WIN32
    if (fopen_s(&f, (std::string(buf) + "offsets_error.txt").c_str(), "w") == 0 && f) {
#else
    if (fopen_s(&f, (dir + "offsets_error.txt").c_str(), "w") == 0 && f) {
#endif
        fprintf(f, "%s  err=0x%lX\n", where, (unsigned long)err);
        fclose(f);
    }
}

bool ParseNameValue(const char* line, std::string& name, uintptr_t& value) {
    const char* eq = nullptr;
    for (const char* q = line; *q; ++q)
        if (*q == '=') eq = q;
    if (!eq) return false;
    const char* v = eq + 1;
    while (*v == ' ' || *v == '\t' || *v == '\r') ++v;
    if (v[0] != '0' || (v[1] != 'x' && v[1] != 'X')) return false;
    v += 2;
    uintptr_t val = 0;
    bool any = false;
    while (isxdigit((unsigned char)*v)) {
        char c = *v++;
        val = val * 16 + (uintptr_t)(c <= '9' ? c - '0' : (tolower(c) - 'a' + 10));
        any = true;
    }
    if (!any) return false;
    const char* n = eq - 1;
    while (n >= line && (*n == ' ' || *n == '\t')) --n;
    const char* nEnd = n + 1;
    while (n >= line && (isalnum((unsigned char)*n) || *n == '_')) --n;
    const char* nStart = n + 1;
    if (nStart >= nEnd) return false;
    name.assign(nStart, (size_t)(nEnd - nStart));
    value = val;
    return true;
}

// Liest PE-TimeDateStamp + Image-Größe des geladenen client.dll. Ändert sich
// mit jedem CS2-Update -> Cache-/Write-Gate ohne dw-Offsets (zyklusfrei).
static bool ReadClientFingerprint(uint32_t& stamp, uintptr_t& size) {
    stamp = 0; size = 0;
    if (!g_mem.IsValid() || !g_client) return false;
    size = g_mem.GetModuleSize(OWO_CLIENT_MODULE);
    if (!size) return false;
    const uint16_t mz = g_mem.Read<uint16_t>(g_client);
    if (mz == 0x5A4D) { // "MZ" = PE (Windows/Proton)
        const uint32_t lfanew = g_mem.Read<uint32_t>(g_client + 0x3C);
        if (lfanew && lfanew < 0x1000) {
            const uint32_t pe = g_mem.Read<uint32_t>(g_client + lfanew);
            if (pe == 0x00004550) { // "PE\0\0"
                stamp = g_mem.Read<uint32_t>(g_client + lfanew + 8);
                return stamp != 0;
            }
        }
        return false;
    }
    // ELF (native Linux): Modulgröße als stabiler Build-Fingerprint.
    stamp = (uint32_t)(size ^ (size >> 32));
    return stamp != 0;
}

// engine2-Build-Nummer (Diagnose; Plausibilitätsfenster).
static uint32_t ReadGameBuild() {
    if (!g_mem.IsValid()) return 0;
#ifdef _WIN32
    const uintptr_t eng = g_mem.GetModuleBase("engine2.dll");
#else
    uintptr_t eng = g_mem.GetModuleBase("engine2.so");
    if (!eng) eng = g_mem.GetModuleBase("engine2.dll");
#endif
    if (!eng) return 0;
    const uintptr_t off = Value("dwBuildNumber", 0x6BA028);
    if (!off) return 0;
    const uint32_t b = g_mem.Read<uint32_t>(eng + off);
    if (b < 1000 || b > 100000000u) return 0;
    return b;
}

#ifndef OWO_PREVIEW
static int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
#endif

bool LoadCache() {
    std::lock_guard<std::recursive_mutex> lk(g_mx);
    if (g_cacheLoaded) return true;
    g_cacheLoaded = true;
    g_cacheStamp = 0;
    g_cacheSize  = 0;
    FILE* f = nullptr;
    if (fopen_s(&f, CachePath().c_str(), "r") != 0 || !f) return false;
    // Kopfzeile mit Cache-Datum prüfen: Cache nur übernehmen, wenn er
    // mindestens so neu ist wie die Fallbacks (siehe kBundleDate).
    char head[256];
    bool fresh = false;
    if (fgets(head, sizeof(head), f)) {
        const char* mark = "__cacheDate=";
        size_t ml = strlen(mark);
        if (strncmp(head, mark, ml) == 0) {
            std::string d(head + ml);
            while (!d.empty() && (d.back() == '\n' || d.back() == '\r' || d.back() == ' '))
                d.pop_back();
            fresh = (d.size() >= 10 && d.compare(0, 10, kBundleDate) >= 0);
        }
    }
    if (!fresh) {
        fclose(f);
        remove(CachePath().c_str());
        printf("[offsets] Cache verworfen (Stand < %s oder ohne Datum) — Fallback-Werte aktiv\n",
               kBundleDate);
        return false;
    }
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "__cacheStamp=", 13) == 0) {
            g_cacheStamp = (uint32_t)strtoul(line + 13, nullptr, 16);
            continue;
        }
        if (strncmp(line, "__cacheSize=", 12) == 0) {
            g_cacheSize = (uintptr_t)strtoull(line + 12, nullptr, 16);
            continue;
        }
        if (strncmp(line, "__gameBuild=", 12) == 0)
            continue;
        std::string name;
        uintptr_t value;
        if (ParseNameValue(line, name, value))
            Values()[name] = value;
    }
    fclose(f);
    // Einmalige Reparatur: alter Parser hatte Duplikate falsch (letztes gewinnt)
    // -> m_fFlags wurde 0x63 statt 0x3F4. Bei Erkennung sofort korrigieren.
    auto it = Values().find("m_fFlags");
    if (it != Values().end() && it->second == 0x63) {
        Values().erase(it);
        // Fallback wird beim naechsten Register/Apply (0x3F4) bzw. Download (0x3F4) gesetzt
    }
    return true;
}

bool SaveCache() {
    std::lock_guard<std::recursive_mutex> lk(g_mx);
    FILE* f = nullptr;
    if (fopen_s(&f, CachePath().c_str(), "w") != 0 || !f) return false;
    // Datum = Quelle dieses Caches (Download-Stand oder gebundene Fallbacks).
    fprintf(f, "__cacheDate=%s\n",
            (g_dumpDate != "?" && g_dumpDate.size() >= 10) ? g_dumpDate.c_str() : kBundleDate);
    // Fingerprint NUR schreiben, wenn die Werte für diesen Build verifiziert
    // sind — sonst würde ein stale Dump beim nächsten Start als "passend"
    // gelten und Writes freigeben (Crash-Gefahr).
    if (g_cacheStamp) {
        fprintf(f, "__cacheStamp=0x%X\n", g_cacheStamp);
        fprintf(f, "__cacheSize=0x%llX\n", (unsigned long long)g_cacheSize);
    }
    const uint32_t build = ReadGameBuild();
    if (build)
        fprintf(f, "__gameBuild=0x%X\n", build);
    for (auto& kv : Values())
        fprintf(f, "%s=0x%llX\n", kv.first.c_str(), (unsigned long long)kv.second);
    fclose(f);
    return true;
}

bool DownloadFrom(const char* host, const char* path, std::vector<char>& out) {
#ifdef _WIN32
    HINTERNET hSession = WinHttpOpen(L"OwOEsp/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        LogError("WinHttpOpen", GetLastError());
        return false;
    }
    wchar_t wHost[256];
    MultiByteToWideChar(CP_ACP, 0, host, -1, wHost, 256);
    wchar_t wPath[512];
    MultiByteToWideChar(CP_ACP, 0, path, -1, wPath, 512);
    bool ok = false;
    HINTERNET hConnect = WinHttpConnect(hSession, wHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (hConnect) {
        HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET", wPath, nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (hReq) {
            DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
            WinHttpSetOption(hReq, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
            // Redirects erlauben
            DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
            WinHttpSetOption(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));
            WinHttpSetTimeouts(hReq, 8000, 8000, 8000, 8000);
            if (!WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
                LogError("WinHttpSendRequest", GetLastError());
            } else if (!WinHttpReceiveResponse(hReq, nullptr)) {
                LogError("WinHttpReceiveResponse", GetLastError());
            } else {
                DWORD status = 0;
                DWORD statusLen = sizeof(status);
                WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                    WINHTTP_HEADER_NAME_BY_VALUE, &status, &statusLen, WINHTTP_NO_HEADER_INDEX);
                if (status == 200) {
                    out.clear();
                    char buf[16384];
                    while (out.size() < (size_t)kTotalLimit) {
                        DWORD read = 0;
                        if (!WinHttpReadData(hReq, buf, sizeof(buf), &read) || read == 0) break;
                        out.insert(out.end(), buf, buf + read);
                    }
                    ok = !out.empty();
                } else {
                    char sbuf[128];
                    snprintf(sbuf, sizeof(sbuf), "HTTP status %lu (%s%s)", (unsigned long)status, host, path);
                    LogError(sbuf, 0);
                }
            }
            WinHttpCloseHandle(hReq);
        }
        WinHttpCloseHandle(hConnect);
    }
    WinHttpCloseHandle(hSession);
    return ok;
#else
    // Linux: libcurl (inkl. Redirects + Timeouts wie WinHTTP-Seite).
    // Hinweis: Die Standard-URLs liefern Windows-Dumps (a2x). Für Linux-CS2
    // werden Linux-Dumps im gleichen hpp-Format benötigt — siehe README-LINUX.md
    // (kFiles unten bei Bedarf auf Linux-Quellen umbiegen).
    std::string url = std::string("https://") + host + path;
    CURL* h = curl_easy_init();
    if (!h) {
        LogError("curl_easy_init", 0);
        return false;
    }
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_USERAGENT, "OwOEsp/1.0");
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, 8000L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, 8000L);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION,
        +[](char* p, size_t s, size_t n, void* u) -> size_t {
            auto* v = (std::vector<char>*)u;
            size_t add = s * n;
            if (v->size() + add > (size_t)kTotalLimit) return 0; // Abbruch bei Limit
            v->insert(v->end(), p, p + add);
            return add;
        });
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &out);
    out.clear();
    CURLcode rc = curl_easy_perform(h);
    long status = 0;
    if (rc == CURLE_OK)
        curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(h);
    if (rc != CURLE_OK) {
        LogError("curl_easy_perform", (unsigned long)rc);
        return false;
    }
    if (status != 200) {
        char sbuf[128];
        snprintf(sbuf, sizeof(sbuf), "HTTP status %ld (%s%s)", status, host, path);
        LogError(sbuf, 0);
        return false;
    }
    return !out.empty();
#endif
}

void ParseDump(const std::vector<char>& data) {
    std::lock_guard<std::recursive_mutex> lk(g_mx);
    // Fix fuer Duplikate in client_dll.hpp (z.B. m_fFlags 0x3F4 vs 0x63):
    // Nur das erste Vorkommen pro Datei zulassen — danach Duplikate ignorieren.
    // Gleichzeitig: bereits im Cache vorhandene Werte duerfen bei echter
    // Aenderung (z.B. dwEntityList) einmalig ueberschrieben werden (erstes
    // Vorkommen pro Datei gewinnt).
    std::map<std::string, bool> seenThisFile;
    std::string text(data.begin(), data.end());
    const char* p = text.c_str();
    while (*p) {
        const char* nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        std::string line(p, len);
        std::string name;
        uintptr_t value;
        if (ParseNameValue(line.c_str(), name, value)) {
            if (seenThisFile.find(name) != seenThisFile.end()) {
                // Duplikat innerhalb derselben Datei -> ignorieren (erste gewinnt)
            } else {
                seenThisFile[name] = true;
                auto it = Values().find(name);
                if (it == Values().end())
                    Values()[name] = value;
                else if (it->second != value)
                    it->second = value; // echte Offset-Aenderung (z.B. nach CS2-Update)
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
}

// Dump-Datum aus Datei-Text lesen ("// YYYY-MM-DD ..."), "" wenn unbekannt.
static std::string DumpDateOf(const std::vector<char>& data) {
    std::string t(data.begin(), data.end());
    size_t p = t.find("// 20");
    if (p == std::string::npos || p + 13 >= t.size()) return "";
    if (t[p+7] != '-' || t[p+10] != '-') return "";
    for (int k : {3,4,5,6,8,9,11,12}) {
        char c = t[p+k];
        if (c < '0' || c > '9') return "";
    }
    return t.substr(p + 3, 10); // YYYY-MM-DD: lexikographisch vergleichbar
}

// Versucht Download fuer eine logische Datei — holt von BEIDEN Hosts und
// behaelt den NEUEREN Dump. (jsDelivr-Cache hing 10/2026 Tage hinter raw
// hinterher und hat stille alte Offsets geliefert.)
bool DownloadLogical(int logicalIdx, std::vector<char>& out) {
    if (logicalIdx < 0 || logicalIdx > 2) return false;
    static const char* kNames[3] = { "offsets.hpp", "client_dll.hpp", "buttons.hpp" };
#ifndef _WIN32
    // Linux: a2x-Dumps enthalten WINDOWS-Adressen -> eigene Dump-Quelle per
    // env waehlen (siehe README-LINUX.md):
    //   OWO_OFFSETS_BASE=https://mein.host/cs2/output ./OwOEsp
    // Erwartet dort: offsets.hpp, client_dll.hpp, buttons.hpp (gleiches Format).
    if (const char* base = std::getenv("OWO_OFFSETS_BASE")) {
        std::string b(base);
        while (!b.empty() && b.back() == '/') b.pop_back();
        if (b.rfind("https://", 0) == 0 || b.rfind("http://", 0) == 0) {
            size_t hostStart = b.find("://") + 3;
            size_t slash = b.find('/', hostStart);
            if (slash != std::string::npos) {
                std::string host = b.substr(hostStart, slash - hostStart);
                std::string path = b.substr(slash) + "/" + kNames[logicalIdx];
                if (DownloadFrom(host.c_str(), path.c_str(), out) &&
                    out.size() >= (size_t)kMinSizes[logicalIdx]) {
                    printf("[offsets] %s via OWO_OFFSETS_BASE (%s%s)\n",
                           kNames[logicalIdx], host.c_str(), path.c_str());
                    return true;
                }
                printf("[offsets] OWO_OFFSETS_BASE-Download fehlgeschlagen/klein (%s) -> Fallback a2x\n",
                       kNames[logicalIdx]);
                out.clear();
            }
        } else {
            printf("[offsets] OWO_OFFSETS_BASE muss http(s):// enthalten -> ignoriert\n");
        }
    }
#endif
    const LogicalFile& f = kFiles[logicalIdx];
    std::vector<char> a, b;
    bool ha = DownloadFrom(f.jsHost, f.jsPath, a);
    bool hb = DownloadFrom(f.rawHost, f.rawPath, b);
    if (!ha && !hb) return false;
    if (ha && !hb) { out = std::move(a); return true; }
    if (hb && !ha) { out = std::move(b); return true; }
    std::string da = DumpDateOf(a), db = DumpDateOf(b);
    bool useB = !db.empty() && (da.empty() || db > da);
    out = std::move(useB ? b : a);
    if (da != db)
        printf("[offsets] %s: jsdelivr=%s raw=%s -> neuerer genommen\n",
               kNames[logicalIdx],
               da.empty() ? "?" : da.c_str(), db.empty() ? "?" : db.c_str());
    return true;
}

void ApplyLiveValuesInternal() {
    std::lock_guard<std::recursive_mutex> lk(g_mx);
    for (auto& e : Registry()) {
        if (!e.ptr || e.locked) continue; // Sig-Scan-Ergebnisse bleiben
        auto it = Values().find(e.name);
        if (it != Values().end())
            *e.ptr = it->second;
        else
            *e.ptr = e.fallback;
    }
}

// ── Klassen-präzise Overrides ──────────────────────────────────────────────
// Manche Feldnamen existieren in MEHREREN Klassen (z.B. m_entitySpottedState
// in C_C4 UND C_CSPlayerPawn, m_AttributeManager in C_Chicken UND
// C_EconEntity). Der generische First-Wins-Parser nimmt sonst die falsche
// Klasse (Spotted von C4! Waffen-Manager vom Huhn!). Diese Tabelle zieht den
// Wert gezielt aus der richtigen Klasse — dauerhaft update-sicher.
struct ClassOverride { const char* name; const char* cls; };
static const ClassOverride kClassOverrides[] = {
    { "m_entitySpottedState", "C_CSPlayerPawn" }, // nicht C_C4 / C_Hostage
    { "m_AttributeManager",   "C_EconEntity" },   // nicht C_Chicken
    // 06.10.2026-Dump: m_hPawn steht ZWEIMAL drin (CCSCustomPlayerCamera
    // 0x600 zuerst, CBasePlayerController 0x6BC weiter hinten). First-Wins
    // nahm die Kamera (falscher Pawn-Handle -> kein Spieler/Spec). Wir
    // brauchen IMMER den Controller.
    { "m_hPawn",              "CBasePlayerController" },
};

void ApplyClassOverrides(const std::string& text) {
    std::lock_guard<std::recursive_mutex> lk(g_mx);
    for (auto& o : kClassOverrides) {
        std::string ns = std::string("namespace ") + o.cls + " {";
        size_t nsPos = text.find(ns);
        if (nsPos == std::string::npos) continue;
        size_t endPos = text.find("\nnamespace ", nsPos + ns.size());
        if (endPos == std::string::npos) endPos = text.size();
        std::string key = std::string(o.name) + " =";
        size_t fPos = text.find(key, nsPos);
        if (fPos == std::string::npos || fPos > endPos) continue;
        size_t hx = text.find("0x", fPos);
        if (hx == std::string::npos || hx > endPos) continue;
        uintptr_t val = (uintptr_t)strtoull(text.c_str() + hx, nullptr, 16);
        if (!val) continue;
        auto it = Values().find(o.name);
        if (it == Values().end() || it->second != val) {
            Values()[o.name] = val;
            printf("[offsets] Klassen-Override %s=0x%llX aus %s\n",
                   o.name, (unsigned long long)val, o.cls);
        }
    }
}

void Worker() {
    g_status.store(1);
    for (int i = 0; i < 3; i++) {
        std::vector<char> data;
        if (!DownloadLogical(i, data)) {
            // buttons.hpp ist optional (Fallback im Code) — kein Totalausfall
            if (i == 2) { LogError("buttons.hpp Download fehlgeschlagen (Fallback aktiv)", 0); break; }
            g_status.store(3);
            g_running.store(false);
            return;
        }
        if (data.size() < kMinSizes[i]) {
            LogError("Download zu klein (abgebrochen)", (DWORD)data.size());
            if (i == 2) break; // buttons.hpp optional
            g_status.store(3);
            g_running.store(false);
            return;
        }
        // Stale-Guard: a2x haengt nach Game-Updates mitunter Tage hinterher —
        // Datei-Datum aelter als der gebundelte Stand => Datei ueberspringen,
        // Fallback-/Cache-Werte bleiben aktiv (kein Downgrade auf alte Dumps).
        std::string fd = DumpDateOf(data);
        if (!fd.empty() && fd < kBundleDate) {
            printf("[offsets] Datei %d: Dump %s aelter als gebundelt (%s) — uebersprungen\n",
                   i, fd.c_str(), kBundleDate);
            continue;
        }
        // Dump-Datum merken (Diagnose bei CS2-Updates)
        if (i == 0 && !fd.empty()) {
            std::lock_guard<std::recursive_mutex> lk(g_mx);
            g_dumpDate = fd;
        }
        ParseDump(data);
        // Klassen-Overrides nur für client_dll (Schemas)
        if (i == 1)
            ApplyClassOverrides(std::string(data.begin(), data.end()));
    }
    if (Values().find("dwCSGOInput") == Values().end() ||
        Values().find("m_angEyeAngles") == Values().end() ||
        Values().find("m_flC4Blow") == Values().end()) {
        LogError("Sanity-Check fehlgeschlagen", 0);
        g_status.store(3);
        g_running.store(false);
        return;
    }
    // Fingerprint des laufenden client.dll auffrischen (nur Diagnose/Save —
    // g_cacheStamp wird ausschließlich nach erfolgreicher Verifikation gesetzt).
    ReadClientFingerprint(g_liveStamp, g_liveSize);
    SaveCache();
    ApplyLiveValuesInternal();
    g_applied.store((int)Values().size());
    {
        std::lock_guard<std::recursive_mutex> lk(g_mx);
        printf("[offsets] OK — Dump-Stand %s, %d Werte aktiv (client.dll 0x%X)\n",
               g_dumpDate.c_str(), (int)Values().size(), (unsigned)g_liveStamp);
    }
    g_status.store(2);
    g_running.store(false);
}

// ── Build-Watcher: erkennt CS2-Updates zur Laufzeit ─────────────────────────
// Vergleichsanker: die kritischen dw-Offsets + die Bhop-Buttons. Bewegen sie
// sich nach einem Build-Wechsel, wurden sie durch Dump/SigScan/Button-Namen
// nachweislich neu aufgelöst. Bleiben sie identisch, ist der Dump stale ->
// Writes bleiben gesperrt (Crash-Schutz).
struct Anchors {
    uintptr_t ent = 0, lpc = 0, input = 0, vm = 0, c4 = 0, jump = 0, attack = 0;
};

static uintptr_t BoundValue(const char* name) {
    std::lock_guard<std::recursive_mutex> lk(g_mx);
    for (auto& e : Registry())
        if (e.ptr && e.name == name) return *e.ptr;
    return 0;
}

static Anchors CaptureAnchors() {
    Anchors a;
    a.ent    = BoundValue("dwEntityList");
    a.lpc    = BoundValue("dwLocalPlayerController");
    a.input  = BoundValue("dwCSGOInput");
    a.vm     = BoundValue("dwViewMatrix");
    a.c4     = BoundValue("dwPlantedC4");
    a.jump   = BoundValue("jump");
    a.attack = BoundValue("attack");
    return a;
}

static bool AnchorsMoved(const Anchors& a, const Anchors& b) {
    return a.ent != b.ent || a.lpc != b.lpc || a.input != b.input ||
           a.vm != b.vm || a.c4 != b.c4 || a.jump != b.jump ||
           a.attack != b.attack;
}

static Anchors g_baseAnchors;   // Stand VOR dem Update (Vergleichsbasis)
static bool    g_baseValid = false;

#ifndef OWO_PREVIEW
static void BuildWatcherThread() {
    for (;;) {
        Sleep(5000);
        if (g_stopThread.load(std::memory_order_relaxed)) return;
        if (!g_mem.IsValid() || !g_client) continue;

        uint32_t stamp = 0;
        uintptr_t size = 0;
        if (!ReadClientFingerprint(stamp, size)) continue;

        const bool changed = (stamp != g_okStamp) || (g_okSize && size != g_okSize);
        if (!changed) continue;

        if (!g_baseValid) {
            g_baseAnchors = CaptureAnchors();
            g_baseValid = true;
            printf("[offsets] Build-Wechsel erkannt: client.dll 0x%X/0x%llX (verifiziert 0x%X) — prüfe Offsets ...\n",
                   (unsigned)stamp, (unsigned long long)size, (unsigned)g_okStamp);
        }
        g_writesAllowed.store(false);

        // Nicht öfter als alle 120 s versuchen (a2x braucht nach Updates Zeit).
        static uint32_t s_lastStamp = 0;
        static int64_t  s_lastTryMs = 0;
        const int64_t now = NowMs();
        if (stamp == s_lastStamp && s_lastTryMs && now - s_lastTryMs < 120000)
            continue;
        s_lastStamp  = stamp;
        s_lastTryMs  = now;

        // 1) Direkt im Image scannen (dw-Werte + KeyButton-Namen jump/attack).
        // WICHTIG: Marker + Locks zurücksetzen — sonst würden die Treffer des
        // ALTEN Builds als "schon fixiert" gelten und der Scan übersprungen.
        offsetsupdater::UnlockAll();
        SigScanReset();
        SigScanOffsets();

        // 2) Dump herunterladen/anwenden, falls kein anderer Worker läuft.
        if (!g_running.exchange(true)) {
            Worker();
            if (g_status.load() == 2)
                SigScanOffsets(); // Scan-Ergebnisse haben Vorrang vor Dump-Werten
        }

        const Anchors cur = CaptureAnchors();
        const bool jumpMoved = cur.jump && cur.jump != g_baseAnchors.jump;
        const bool jumpOk    = IsLockedValue("jump") || jumpMoved;
        const bool moved     = AnchorsMoved(g_baseAnchors, cur);
        // Writes brauchen belastbare Entity-Liste + Input (Chams/Bhop schreiben
        // über diese Pfade). Per Signatur direkt aus dem NEUEN Image gelöst =
        // unabhängig davon, ob sich die Adresse verschoben hat.
        const bool sigOk = IsLockedValue("dwEntityList") &&
                           IsLockedValue("dwLocalPlayerController") &&
                           IsLockedValue("dwCSGOInput");

        if (jumpOk && (sigOk || moved)) {
            g_okStamp    = stamp;
            g_okSize     = size;
            g_cacheStamp = stamp;
            g_cacheSize  = size;
            SaveCache();
            g_writesAllowed.store(true);
            g_baseValid = false;
            printf("[offsets] Offsets für client.dll 0x%X verifiziert — Bhop/Chams-Writes frei "
                   "(jump=0x%llX ent=0x%llX input=0x%llX sig=%d moved=%d)\n",
                   (unsigned)stamp, (unsigned long long)cur.jump,
                   (unsigned long long)cur.ent, (unsigned long long)cur.input,
                   sigOk ? 1 : 0, moved ? 1 : 0);
        } else {
            printf("[offsets] Update noch nicht abgedeckt (jump %s, sig %d, moved %d) — Writes "
                   "bleiben gesperrt; neuer Versuch in 120 s\n",
                   jumpOk ? "ok" : "STALE", sigOk ? 1 : 0, moved ? 1 : 0);
        }
    }
}
#endif // !OWO_PREVIEW

} // namespace

// ── Public API ───────────────────────────────────────────────────────────────
uintptr_t Value(const char* name, uintptr_t fallback) {
    std::lock_guard<std::recursive_mutex> lk(g_mx);
    LoadCache();
    auto it = Values().find(name);
    return it != Values().end() ? it->second : fallback;
}

void Register(const char* name, uintptr_t fallback, uintptr_t* out) {
    if (!name || !out) return;
    std::lock_guard<std::recursive_mutex> lk(g_mx);
    LoadCache();
    // Duplikate vermeiden (kann bei Header-Reinkludierung passieren)
    for (auto& e : Registry()) {
        if (e.ptr == out) return;
        if (e.name == name && e.ptr != out) {
            // Gleicher Name, anderes Ziel -> trotzdem registrieren
            break;
        }
    }
    auto it = Values().find(name);
    if (it != Values().end())
        *out = it->second;
    else
        *out = fallback;
    Registry().push_back({ std::string(name), fallback, out });
}

void ApplyLiveValues() {
    ApplyLiveValuesInternal();
    g_applied.store((int)Values().size());
    if (g_status.load() != 1)
        g_status.store(2);
}

const char* DumpDate() {
    // Snapshot pro Thread: Worker kann g_dumpDate parallel setzen.
    static thread_local std::string s;
    std::lock_guard<std::recursive_mutex> lk(g_mx);
    s = g_dumpDate;
    return s.c_str();
}

// Fixiert einen Offset-Wert (Signatur-Scan / KeyButton-Name): wird gesetzt,
// in den Cache übernommen und vom Updater nicht mehr überschrieben.
void LockValue(const char* name, uintptr_t value, bool persist) {
    if (!name) return;
    std::lock_guard<std::recursive_mutex> lk(g_mx);
    if (persist)
        Values()[name] = value; // für SaveCache (Build-Fingerprint passt dazu)
    for (auto& e : Registry()) {
        if (e.name == name && e.ptr) {
            *e.ptr = value;
            e.locked = true;
            return;
        }
    }
}

void UnlockAll() {
    std::lock_guard<std::recursive_mutex> lk(g_mx);
    for (auto& e : Registry())
        e.locked = false;
}

bool IsLockedValue(const char* name) {
    if (!name) return false;
    std::lock_guard<std::recursive_mutex> lk(g_mx);
    for (auto& e : Registry())
        if (e.name == name && e.ptr) return e.locked;
    return false;
}

bool WritesAllowed() {
    return g_writesAllowed.load(std::memory_order_relaxed);
}

void RequestRefresh(const char* reason) {
    if (g_running.exchange(true))
        return;
    if (reason && *reason)
        printf("[offsets] Refresh angefordert: %s\n", reason);
    std::thread([] {
        Worker();
        // Build-Watcher entscheidet anschließend über das Write-Gate.
    }).detach();
}

void StartAutoRefresh() {
    if (g_running.exchange(true))
        return;
    LoadCache();

    uint32_t stamp = 0;
    uintptr_t size = 0;
    const bool haveLive = ReadClientFingerprint(stamp, size);
    if (haveLive) { g_liveStamp = stamp; g_liveSize = size; }

    bool trusted = false;
    if (haveLive) {
        const bool cacheMatch = g_cacheStamp && g_cacheStamp == stamp &&
                                (!g_cacheSize || g_cacheSize == size);
        const bool bundleMatch = (stamp == kBundleStamp) && (!size || size == kBundleSize);
        if (g_cacheStamp && !cacheMatch) {
            printf("[offsets] Cache gehört zu anderem CS2-Build (0x%X != 0x%X) — verworfen\n",
                   (unsigned)g_cacheStamp, (unsigned)stamp);
            Values().clear();
            remove(CachePath().c_str());
            g_cacheStamp = 0; g_cacheSize = 0;
        } else if (!g_cacheStamp && !bundleMatch) {
            printf("[offsets] Cache ohne Build-Fingerprint und Fallbacks passen nicht zu "
                   "client.dll 0x%X — verworfen\n", (unsigned)stamp);
            Values().clear();
            remove(CachePath().c_str());
        }
        trusted = cacheMatch || bundleMatch;
        if (trusted) {
            g_okStamp    = stamp;
            g_okSize     = size;
            g_cacheStamp = stamp;
            g_cacheSize  = size;
        } else {
            // Alt-Werte als Vergleichsbasis für den Build-Watcher sichern.
            g_baseAnchors = CaptureAnchors();
            g_baseValid = true;
            g_okStamp = 0;
            g_okSize = 0;
        }
    }

    ApplyLiveValuesInternal();
    g_writesAllowed.store(trusted);

    if (haveLive)
        printf("[offsets] Build-Gate: client.dll 0x%X/0x%llX — Schreibzugriffe %s\n",
               (unsigned)stamp, (unsigned long long)size,
               trusted ? "FREI" : "GESPERRT (warte auf frische Offsets)");
    else
        printf("[offsets] Build-Gate: client.dll noch nicht lesbar — Schreibzugriffe gesperrt\n");

    // Bei vertrauenswürdigem Stand Fingerprint sofort in den Cache schreiben
    // (offline-fähiger nächster Start).
    if (haveLive && trusted)
        SaveCache();

    std::thread(Worker).detach();
#ifndef OWO_PREVIEW
    static std::atomic<bool> s_watcherStarted(false);
    if (!s_watcherStarted.exchange(true))
        std::thread(BuildWatcherThread).detach();
#endif
}

bool RefreshNow() {
    if (g_running.exchange(true))
        return false;
    LoadCache();
    ApplyLiveValuesInternal();
    Worker();
    return g_status.load() == 2;
}

int Status()       { return g_status.load(); }
int AppliedCount() { return g_applied.load(); }

} // namespace offsetsupdater
