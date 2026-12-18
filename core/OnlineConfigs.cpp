#include "pch.h"
#include "OnlineConfigs.h"

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#else
#include <curl/curl.h>
#endif

#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#pragma comment(lib, "winhttp.lib")
#ifndef WINHTTP_HEADER_NAME_BY_VALUE
#define WINHTTP_HEADER_NAME_BY_VALUE ((LPCWSTR)0)
#endif
#endif

// Diagnose-Spiegel ins Log (wie Triggerbot/OffsetsUpdater).
extern FILE* g_logFile;
#undef printf
#define printf(...) do { ::printf(__VA_ARGS__); \
    if (g_logFile) { ::fprintf(g_logFile, __VA_ARGS__); ::fflush(g_logFile); } } while (0)

namespace {

// Repo-Quelle der Online-Configs (hier umstellen, falls noetig).
constexpr const char* kOwner    = "SMVM-Development-Group";
constexpr const char* kRepo     = "OwOEsp";
constexpr const char* kBranch   = "main";
constexpr const char* kFolder   = "configs";
constexpr const char* kApiHost  = "api.github.com";
constexpr const char* kRawHost  = "raw.githubusercontent.com";
constexpr size_t      kMaxBytes = 4 * 1024 * 1024;

struct State {
    std::mutex mx;
    int  listState = 0;   // 0 idle, 1 laedt, 2 fertig, 3 Fehler
    std::shared_ptr<const std::vector<std::string>> list;
    std::string status = "Bereit";
    bool dlRunning = false;
    std::string dlName;
    int  dlResult = 0;    // 0 nichts, 1 ok, 2 Fehler
    std::string dlResultInfo;
};

// Heap + nie freigegeben: Worker-Threads duerfen beim Prozess-Exit nicht in
// zerstoerte Statics schreiben (gleiches Muster wie andere Module).
State& S() { static State* s = new State(); return *s; }

std::string ExeDir() {
#ifdef _WIN32
    char buf[MAX_PATH]{};
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    char* slash = strrchr(buf, '\\');
    if (slash) slash[1] = '\0';
    return std::string(buf);
#else
    return OwO_ExeDir(); // mit trailing '/'
#endif
}

// Dateiname wie core/Config.cpp SanitizeName (nur alnum + _ - space, max 32).
std::string SanitizeStem(const std::string& in) {
    std::string out;
    for (char ch : in) {
        if (out.size() >= 32) break;
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' || ch == ' ')
            out += ch;
    }
    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// Prozent-Kodierung fuer Pfad-Segmente (Leerzeichen -> %20 usw.).
std::string UrlEncode(const std::string& in) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(in.size() * 3);
    for (unsigned char ch : in) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
            out += (char)ch;
        } else {
            out += '%';
            out += hex[ch >> 4];
            out += hex[ch & 0x0F];
        }
    }
    return out;
}

// HTTP GET https://host/path; headers = "Zeile\r\nZeile\r\n" (ASCII, optional).
// statusOut = HTTP-Status (0 = Netzwerkfehler).
bool HttpGet(const std::string& host, const std::string& path,
             const std::string& headers, std::string& out, int* statusOut) {
    if (statusOut) *statusOut = 0;
    out.clear();
#ifdef _WIN32
    HINTERNET hSession = WinHttpOpen(L"OwOEsp/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;
    wchar_t wHost[256] = {};
    wchar_t wPath[1024] = {};
    wchar_t wHead[512] = {};
    MultiByteToWideChar(CP_UTF8, 0, host.c_str(), -1, wHost, 256);
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wPath, 1024);
    if (!headers.empty())
        MultiByteToWideChar(CP_UTF8, 0, headers.c_str(), -1, wHead, 512);
    bool ok = false;
    HINTERNET hConnect = WinHttpConnect(hSession, wHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (hConnect) {
        HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET", wPath, nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (hReq) {
            DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
            WinHttpSetOption(hReq, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
            DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
            WinHttpSetOption(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));
            WinHttpSetTimeouts(hReq, 8000, 8000, 8000, 8000);
            LPCWSTR hdr = headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : wHead;
            DWORD hdrLen = headers.empty() ? 0 : (DWORD)-1L;
            if (WinHttpSendRequest(hReq, hdr, hdrLen, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hReq, nullptr)) {
                DWORD status = 0;
                DWORD len = sizeof(status);
                WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_VALUE, &status, &len, WINHTTP_NO_HEADER_INDEX);
                if (statusOut) *statusOut = (int)status;
                if (status == 200) {
                    char buf[16384];
                    for (;;) {
                        DWORD read = 0;
                        if (!WinHttpReadData(hReq, buf, sizeof(buf), &read) || read == 0) break;
                        if (out.size() + read > kMaxBytes) break; // Sicherheitslimit
                        out.append(buf, read);
                    }
                    ok = !out.empty();
                }
            }
            WinHttpCloseHandle(hReq);
        }
        WinHttpCloseHandle(hConnect);
    }
    WinHttpCloseHandle(hSession);
    return ok;
#else
    // Linux: libcurl (Redirects + Timeouts wie die WinHTTP-Seite).
    std::string url = "https://" + host + path;
    CURL* h = curl_easy_init();
    if (!h) return false;
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, 8000L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, 8000L);
    struct curl_slist* sl = nullptr;
    if (!headers.empty()) {
        size_t pos = 0;
        while (pos < headers.size()) {
            size_t e = headers.find("\r\n", pos);
            std::string line = headers.substr(pos, (e == std::string::npos ? headers.size() : e) - pos);
            if (!line.empty()) sl = curl_slist_append(sl, line.c_str());
            if (e == std::string::npos) break;
            pos = e + 2;
        }
        if (sl) curl_easy_setopt(h, CURLOPT_HTTPHEADER, sl);
    }
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION,
        +[](char* p, size_t s, size_t n, void* u) -> size_t {
            auto* v = (std::string*)u;
            size_t add = s * n;
            if (v->size() + add > kMaxBytes) return 0; // Abbruch bei Limit
            v->append(p, add);
            return add;
        });
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &out);
    CURLcode rc = curl_easy_perform(h);
    long status = 0;
    if (rc == CURLE_OK) curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
    if (statusOut) *statusOut = (int)status;
    curl_easy_cleanup(h);
    if (sl) curl_slist_free_all(sl);
    if (rc != CURLE_OK) return false;
    return status == 200 && !out.empty();
#endif
}

// "name": "..." aus der GitHub-Contents-Antwort ziehen; nur *.cfg behalten.
void ParseNames(const std::string& json, std::vector<std::string>& out) {
    size_t pos = 0;
    for (;;) {
        pos = json.find("\"name\"", pos);
        if (pos == std::string::npos) break;
        pos += 6;
        size_t colon = json.find(':', pos);
        if (colon == std::string::npos) break;
        size_t q1 = json.find('"', colon + 1);
        if (q1 == std::string::npos) break;
        size_t q2 = json.find('"', q1 + 1);
        if (q2 == std::string::npos) break;
        std::string val = json.substr(q1 + 1, q2 - q1 - 1);
        pos = q2 + 1;
        if (val.size() > 4) {
            std::string ext = val.substr(val.size() - 4);
            for (auto& c : ext) c = (char)tolower((unsigned char)c);
            if (ext == ".cfg") out.push_back(val);
        }
    }
}

void FetchListWorker() {
    const std::string path = std::string("/repos/") + kOwner + "/" + kRepo +
                             "/contents/" + kFolder;
    std::string body;
    int status = 0;
    const bool ok = HttpGet(kApiHost, path,
                            "User-Agent: OwOEsp\r\nAccept: application/vnd.github+json\r\n",
                            body, &status);
    std::vector<std::string> names;
    if (ok) ParseNames(body, names);
    State& s = S();
    std::lock_guard<std::mutex> lk(s.mx);
    if (ok && !names.empty()) {
        s.list = std::make_shared<const std::vector<std::string>>(std::move(names));
        s.listState = 2; // Ready
        s.status = "Online";
        printf("[cfg] Online-Liste: %zu Configs geladen\n", s.list->size());
    } else {
        s.listState = 3; // Error
        if (!ok && status)      s.status = "HTTP " + std::to_string(status) + " (GitHub)";
        else if (!ok)           s.status = "GitHub nicht erreichbar";
        else                    s.status = "keine .cfg-Dateien gefunden";
        printf("[cfg] Online-Liste fehlgeschlagen: %s\n", s.status.c_str());
    }
}

void DownloadWorker(std::string fileName, std::string stem) {
    const std::string path = std::string("/") + kOwner + "/" + kRepo + "/" + kBranch +
                             "/" + kFolder + "/" + UrlEncode(fileName);
    std::string body;
    int status = 0;
    const bool ok = HttpGet(kRawHost, path, "User-Agent: OwOEsp\r\n", body, &status);
    bool wrote = false;
    std::string err = "Download fehlgeschlagen";
    // Sanity: echte Config-Datei (kein HTML/Leerantwort).
    if (ok && body.size() >= 16 && body[0] != '<') {
        std::error_code ec;
        std::filesystem::create_directories(ExeDir() + "configs", ec);
        const std::string file = ExeDir() + "configs/" + stem + ".cfg";
        FILE* f = nullptr;
#ifdef _WIN32
        if (fopen_s(&f, file.c_str(), "wb") == 0 && f) {
#else
        f = fopen(file.c_str(), "wb");
        if (f) {
#endif
            const size_t wr = fwrite(body.data(), 1, body.size(), f);
            fclose(f);
            wrote = (wr == body.size());
            if (!wrote) err = "Schreiben fehlgeschlagen";
            else printf("[cfg] Online-Config gespeichert: %s (%zu B)\n", file.c_str(), body.size());
        } else {
            err = "Datei nicht schreibbar";
        }
    } else if (ok) {
        err = "Antwort ungueltig";
    } else if (status) {
        err = "HTTP " + std::to_string(status);
    }
    State& s = S();
    std::lock_guard<std::mutex> lk(s.mx);
    s.dlRunning = false;
    s.dlResult = wrote ? 1 : 2;
    s.dlResultInfo = wrote ? stem : err;
}

} // namespace

namespace OnlineConfigs {

void EnsureStarted(bool force) {
    State& s = S();
    std::lock_guard<std::mutex> lk(s.mx);
    if (s.listState == 1) return;            // laeuft schon
    if (!force && s.listState != 0) return;  // fertig/Fehler: nur manuell erneut
    s.listState = 1;                         // Loading
    s.status = "Lade Liste ...";
    std::thread(FetchListWorker).detach();
}

int GetState() {
    State& s = S();
    std::lock_guard<std::mutex> lk(s.mx);
    return s.listState;
}

std::vector<std::string> List() {
    State& s = S();
    std::lock_guard<std::mutex> lk(s.mx);
    if (!s.list) return {};
    return *s.list;
}

std::string StatusText() {
    State& s = S();
    std::lock_guard<std::mutex> lk(s.mx);
    return s.status;
}

bool StartDownload(const char* fileName) {
    if (!fileName || !fileName[0]) return false;
    std::string fn = fileName;
    if (fn.find('/') != std::string::npos || fn.find('\\') != std::string::npos)
        return false; // nur Basisnamen (keine Pfade)
    std::string stem = fn;
    if (stem.size() > 4) {
        std::string ext = stem.substr(stem.size() - 4);
        for (auto& c : ext) c = (char)tolower((unsigned char)c);
        if (ext == ".cfg") stem.resize(stem.size() - 4);
    }
    stem = SanitizeStem(stem);
    if (stem.empty()) return false;
    State& s = S();
    std::lock_guard<std::mutex> lk(s.mx);
    if (s.dlRunning) return false;
    s.dlRunning = true;
    s.dlName = fn;
    s.dlResult = 0;
    s.dlResultInfo.clear();
    std::thread(DownloadWorker, fn, stem).detach();
    return true;
}

bool DownloadRunning() {
    State& s = S();
    std::lock_guard<std::mutex> lk(s.mx);
    return s.dlRunning;
}

std::string DownloadFileName() {
    State& s = S();
    std::lock_guard<std::mutex> lk(s.mx);
    return s.dlName;
}

int TakeDownloadResult(std::string& out) {
    State& s = S();
    std::lock_guard<std::mutex> lk(s.mx);
    const int r = s.dlResult;
    if (r) {
        out = s.dlResultInfo;
        s.dlResult = 0;
        s.dlResultInfo.clear();
    }
    return r;
}

} // namespace OnlineConfigs
