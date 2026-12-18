#include "pch.h"
#include "AutoChat.h"
#include "../core/Globals.h"
#include "../core/Config.h"
#include "../core/Input.h"
#include "Cache.h"
#include "Offsets.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <random>
#include <string>
#include <vector>

#ifdef _WIN32
#include <share.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#ifndef WINHTTP_HEADER_NAME_BY_VALUE
#define WINHTTP_HEADER_NAME_BY_VALUE ((LPCWSTR)0)
#endif
#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif
#else
#include <curl/curl.h>
#endif

// ─────────────────────────────────────────────────────────────────────────────
// features/AutoChat.cpp — externer Persona-Chatbot
//
// LESEN: CS2 schreibt mit der Startoption -condebug alle Konsolenzeilen
//        (inkl. Chat) nach .../game/csgo/console.log. Wir tailen die Datei
//        append-only, ohne das Spiel anzufassen.
// SENDEN: Y (Team) bzw. U (All) oeffnen den Chat, danach wird der Text per
//        SendInput (VkKeyScan/Unicode) getippt und mit Enter abgeschickt.
//        Das passiert nur, wenn CS2 im Vordergrund ist, das Menue zu ist und
//        der lokale Spieler (optional) steht.
//
// Die Antworten kommen bevorzugt von einer echten Internet-KI (OpenAI-
// kompatibel: Groq, Google Gemini, OpenRouter oder eigener Endpoint, jeweils
// mit kostenlosem API-Key). Ohne Key wird Pollinations versucht; bei
// Netzwerk-/Rate-Limit-/Key-Fehlern greifen die lokalen Persona-Textbausteine
// (Friendly/Angry/Toxic), damit der Chat nie haengt.
// ─────────────────────────────────────────────────────────────────────────────

namespace {

// ── Logging ──────────────────────────────────────────────────────────────────
void LogChat(const char* fmt, ...) {
    char buf[768];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    printf("%s", buf);
    if (g_logFile) {
        fprintf(g_logFile, "%s", buf);
        fflush(g_logFile);
    }
}

// ── Zufall ───────────────────────────────────────────────────────────────────
std::mt19937& Rng() {
    static thread_local std::mt19937 rng([] {
        std::random_device rd;
        return (uint32_t)rd() ^ (uint32_t)GetTickCount();
    }());
    return rng;
}

int RandInt(int n) {
    if (n <= 1) return 0;
    std::uniform_int_distribution<int> d(0, n - 1);
    return d(Rng());
}

// ── String-Helfer ────────────────────────────────────────────────────────────
void Trim(std::string& s) {
    while (!s.empty() && std::isspace((unsigned char)s.front())) s.erase(s.begin());
    while (!s.empty() && std::isspace((unsigned char)s.back())) s.pop_back();
}

std::string LowerAscii(const std::string& in) {
    std::string out = in;
    for (char& c : out)
        c = (char)std::tolower((unsigned char)c);
    return out;
}

bool HasWord(const std::string& lower, const char* word) {
    if (!word || !*word) return false;
    const size_t wl = strlen(word);
    size_t pos = 0;
    while ((pos = lower.find(word, pos)) != std::string::npos) {
        const bool leftOk = (pos == 0) ||
            !std::isalnum((unsigned char)lower[pos - 1]);
        const bool rightOk = (pos + wl >= lower.size()) ||
            !std::isalnum((unsigned char)lower[pos + wl]);
        if (leftOk && rightOk) return true;
        pos += wl;
    }
    return false;
}

bool HasAnyWord(const std::string& lower, const char* const* words, int count) {
    for (int i = 0; i < count; ++i)
        if (HasWord(lower, words[i])) return true;
    return false;
}

void ReplaceAll(std::string& s, const std::string& from, const std::string& to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

// Steuerzeichen/Zeilenumbrueche entfernen, Mehrfach-Spaces zusammenfassen.
std::string CleanText(const std::string& in, size_t maxLen) {
    std::string out;
    bool lastSpace = false;
    for (unsigned char c : in) {
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if (c < 32) continue;
        if (c == ' ') {
            if (out.empty() || lastSpace) continue;
            lastSpace = true;
            out += ' ';
        } else {
            lastSpace = false;
            out += (char)c;
        }
        if (out.size() >= maxLen) break;
    }
    Trim(out);
    return out;
}

std::string CleanName(const std::string& in) {
    std::string out = CleanText(in, 24);
    if (out.empty()) out = "player";
    return out;
}

bool SameName(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i]))
            return false;
    }
    return true;
}

std::string FormatTpl(const char* tpl, const std::string& bot, const std::string& player) {
    std::string s = tpl ? tpl : "";
    ReplaceAll(s, "{bot}", bot);
    ReplaceAll(s, "{player}", player);
    return s;
}

const char* PersonalityName(int p) {
    if (p == 1) return "Angry";
    if (p == 2) return "Toxic";
    return "Friendly";
}

int Personality() {
    int p = g_cfg.autoChatPersonality;
    if (p < 0) p = 0;
    if (p > 2) p = 2;
    return p;
}

std::string BotName() {
    char buf[sizeof(g_cfg.autoChatName)];
    strncpy(buf, g_cfg.autoChatName, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    std::string n = CleanText(buf, 24);
    if (n.empty()) n = "OwO-GPT";
    return n;
}

// ── Internet-KI (OpenAI-kompatible Anbieter) ────────────────────────────────
// Jeder Anbieter hat URL + Default-Modell. Mit Free-API-Key (Groq/Gemini/
// OpenRouter) laufen die Anfragen zuverlaessig; ohne Key wird Pollinations
// (keyless) als instabiler Fallback versucht. Schlaegt alles fehl (offline,
// Rate-Limit, falscher Key), greifen die lokalen Persona-Textbausteine.
constexpr int kAiTimeoutMs = 6000;

struct AiProvider {
    const char* name;
    const char* url;
    const char* model;
    bool        needsKey;
};

const AiProvider kAiProviders[] = {
    { "Pollinations", "https://text.pollinations.ai/openai?referrer=owoesp",
      "openai", false },
    { "Groq", "https://api.groq.com/openai/v1/chat/completions",
      "openai/gpt-oss-20b", true },
    { "Google Gemini",
      "https://generativelanguage.googleapis.com/v1beta/openai/chat/completions",
      "gemini-2.5-flash", true },
    { "OpenRouter", "https://openrouter.ai/api/v1/chat/completions",
      "meta-llama/llama-3.3-70b-instruct:free", true },
    { "Eigener Endpoint", "", "gpt-4o-mini", false },
};
constexpr int kAiProviderCount =
    (int)(sizeof(kAiProviders) / sizeof(kAiProviders[0]));

uint32_t s_aiBlockedUntil = 0;
uint32_t s_lastAiCallMs  = 0;
bool     s_aiInfoLogged  = false;
bool     s_aiWarnLogged  = false;

void AppendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out += (char)cp;
    } else if (cp <= 0x7FF) {
        out += (char)(0xC0 | (cp >> 6));
        out += (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0xFFFF) {
        out += (char)(0xE0 | (cp >> 12));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    } else {
        out += (char)(0xF0 | (cp >> 18));
        out += (char)(0x80 | ((cp >> 12) & 0x3F));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    }
}

std::string JsonEscape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 16);
    for (unsigned char c : in) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b";  break;
        case '\f': out += "\\f";  break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
            if (c < 32) {
                char esc[8];
                snprintf(esc, sizeof(esc), "\\u%04X", (unsigned)c);
                out += esc;
            } else {
                out += (char)c;
            }
        }
    }
    return out;
}

bool ReadHex4(const std::string& s, size_t pos, uint32_t& out) {
    if (pos + 3 >= s.size()) return false;
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        const char h = s[pos + i];
        v <<= 4;
        if (h >= '0' && h <= '9')      v |= (uint32_t)(h - '0');
        else if (h >= 'a' && h <= 'f') v |= (uint32_t)(h - 'a' + 10);
        else if (h >= 'A' && h <= 'F') v |= (uint32_t)(h - 'A' + 10);
        else return false;
    }
    out = v;
    return true;
}

// Liest einen JSON-String ab dem oeffnenden Quote (inkl. \uXXXX/Surrogaten).
bool ParseJsonString(const std::string& s, size_t q, std::string& out) {
    if (q >= s.size() || s[q] != '"') return false;
    out.clear();
    for (size_t i = q + 1; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '"') return true;
        if (c != '\\') { out += c; continue; }

        if (++i >= s.size()) return false;
        switch (s[i]) {
        case '"':  out += '"';  break;
        case '\\': out += '\\'; break;
        case '/':  out += '/';  break;
        case 'b':  out += '\b'; break;
        case 'f':  out += '\f'; break;
        case 'n':  out += '\n'; break;
        case 'r':  out += '\r'; break;
        case 't':  out += '\t'; break;
        case 'u': {
            uint32_t cp = 0;
            if (!ReadHex4(s, i + 1, cp)) return false;
            i += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < s.size() &&
                s[i + 1] == '\\' && s[i + 2] == 'u') {
                uint32_t lo = 0;
                if (ReadHex4(s, i + 3, lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    i += 6;
                }
            }
            AppendUtf8(out, cp);
            break;
        }
        default: out += s[i]; break;
        }
    }
    return false;
}

std::string ExtractAiContent(const std::string& body) {
    const size_t choices = body.find("\"choices\"");
    if (choices == std::string::npos) return std::string();
    size_t message = body.find("\"message\"", choices);
    if (message == std::string::npos) message = choices;
    const size_t content = body.find("\"content\"", message);
    if (content == std::string::npos) return std::string();
    const size_t colon = body.find(':', content);
    if (colon == std::string::npos) return std::string();
    const size_t q = body.find('"', colon + 1);
    if (q == std::string::npos) return std::string();
    std::string raw;
    if (!ParseJsonString(body, q, raw)) return std::string();
    return raw;
}

// ── URL-Zerlegung fuer WinHTTP ──────────────────────────────────────────────
struct ParsedUrl {
    std::string host;
    std::string path;
    int         port  = 443;
    bool        https = true;
};

bool ParseUrl(const std::string& raw, ParsedUrl& out) {
    out = ParsedUrl{};
    std::string s = raw;
    Trim(s);
    if (s.empty()) return false;

    std::string scheme;
    const size_t schemeEnd = s.find("://");
    if (schemeEnd != std::string::npos) {
        scheme = LowerAscii(s.substr(0, schemeEnd));
        s = s.substr(schemeEnd + 3);
    }
    if (!scheme.empty() && scheme != "http" && scheme != "https") return false;
    out.https = (scheme != "http");

    const size_t pathStart = s.find_first_of("/?#");
    std::string authority = (pathStart == std::string::npos) ? s : s.substr(0, pathStart);
    out.path = (pathStart == std::string::npos) ? "/" : s.substr(pathStart);
    if (out.path.empty() || out.path[0] != '/') out.path.insert(out.path.begin(), '/');

    // userinfo@host ignorieren.
    const size_t at = authority.rfind('@');
    if (at != std::string::npos) authority = authority.substr(at + 1);
    if (authority.empty()) return false;

    if (authority[0] == '[') { // IPv6: [::1]:port
        const size_t close = authority.find(']');
        if (close == std::string::npos) return false;
        out.host = authority.substr(1, close - 1);
        if (close + 1 < authority.size() && authority[close + 1] == ':')
            out.port = atoi(authority.c_str() + close + 2);
    } else {
        const size_t colon = authority.rfind(':');
        if (colon != std::string::npos && colon > 0) {
            out.host = authority.substr(0, colon);
            out.port = atoi(authority.c_str() + colon + 1);
        } else {
            out.host = authority;
        }
    }
    if (out.host.empty()) return false;
    if (out.port <= 0 || out.port > 65535) out.port = out.https ? 443 : 80;
    return true;
}

#ifndef _WIN32
size_t CurlWriteCb(char* ptr, size_t size, size_t nmemb, void* ud) {
    std::string* out = (std::string*)ud;
    out->append(ptr, size * nmemb);
    return size * nmemb;
}
#endif

// Rueckgabe = HTTP-Status (200 ok, 0 = Netzwerkfehler, -1 = ungueltige URL).
int HttpPostAi(const std::string& url, const std::string& body,
               const std::string& key, bool openRouter, std::string& out) {
    out.clear();
    ParsedUrl parsed;
    if (!ParseUrl(url, parsed)) return -1;

    std::string headers = "Content-Type: application/json\r\nAccept: application/json\r\n";
    if (!key.empty())
        headers += "Authorization: Bearer " + key + "\r\n";
    if (openRouter) {
        headers += "HTTP-Referer: https://github.com/SMVM-Development-Group/OwOEsp\r\n";
        headers += "X-Title: OwOEsp AutoChat\r\n";
    }

#ifdef _WIN32
    auto toWide = [](const std::string& s) {
        if (s.empty()) return std::wstring();
        const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
        std::wstring w((size_t)(n > 0 ? n : 0), L'\0');
        if (n > 0)
            MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
        return w;
    };

    HINTERNET ses = WinHttpOpen(L"OwOEsp/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return 0;
    WinHttpSetTimeouts(ses, kAiTimeoutMs, kAiTimeoutMs, kAiTimeoutMs, kAiTimeoutMs);

    int status = 0;
    const std::wstring wHost = toWide(parsed.host);
    const std::wstring wPath = toWide(parsed.path);
    HINTERNET con = WinHttpConnect(ses, wHost.c_str(), (INTERNET_PORT)parsed.port, 0);
    if (con) {
        HINTERNET req = WinHttpOpenRequest(con, L"POST", wPath.c_str(),
                                           nullptr, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES,
                                           parsed.https ? WINHTTP_FLAG_SECURE : 0);
        if (req) {
            if (parsed.https) {
                DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 |
                                  WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
                WinHttpSetOption(req, WINHTTP_OPTION_SECURE_PROTOCOLS,
                                 &protocols, sizeof(protocols));
            }
            DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
            WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));

            const std::wstring wHead = toWide(headers);
            if (WinHttpSendRequest(req, wHead.c_str(), (DWORD)-1L,
                                   (LPVOID)body.data(), (DWORD)body.size(),
                                   (DWORD)body.size(), 0) &&
                WinHttpReceiveResponse(req, nullptr)) {
                DWORD code = 0, len = sizeof(code);
                WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_VALUE, &code, &len,
                                    WINHTTP_NO_HEADER_INDEX);
                status = (int)code;

                // Body auch bei Fehlern lesen: liefert die Fehlermeldung des
                // Anbieters (z.B. "invalid api key") fuers Log.
                char buf[8192];
                for (;;) {
                    DWORD read = 0;
                    if (!WinHttpReadData(req, buf, sizeof(buf), &read) || read == 0) break;
                    if (out.size() + read > 64 * 1024) break;
                    out.append(buf, read);
                }
            }
            WinHttpCloseHandle(req);
        }
        WinHttpCloseHandle(con);
    }
    WinHttpCloseHandle(ses);
    return status;
#else
    CURL* h = curl_easy_init();
    if (!h) return 0;
    struct curl_slist* hdr = nullptr;
    hdr = curl_slist_append(hdr, "Content-Type: application/json");
    hdr = curl_slist_append(hdr, "Accept: application/json");
    const std::string auth = "Authorization: Bearer " + key;
    if (!key.empty())
        hdr = curl_slist_append(hdr, auth.c_str());
    if (openRouter) {
        hdr = curl_slist_append(hdr, "HTTP-Referer: https://github.com/SMVM-Development-Group/OwOEsp");
        hdr = curl_slist_append(hdr, "X-Title: OwOEsp AutoChat");
    }
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_POST, 1L);
    curl_easy_setopt(h, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(h, CURLOPT_POSTFIELDSIZE, (long)body.size());
    curl_easy_setopt(h, CURLOPT_HTTPHEADER, hdr);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, (long)kAiTimeoutMs + 2000L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, (long)kAiTimeoutMs);
    curl_easy_setopt(h, CURLOPT_USERAGENT, "OwOEsp/1.0");
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, CurlWriteCb);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &out);
    CURLcode rc = curl_easy_perform(h);
    long status = 0;
    if (rc == CURLE_OK) curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
    curl_slist_free_all(hdr);
    curl_easy_cleanup(h);
    return rc == CURLE_OK ? (int)status : 0;
#endif
}

// Konfigurationsstring lesen, trimmen und einfache Anfuehrungszeichen
// entfernen (Copy&Paste von Keys/URLs).
std::string CfgString(const char* value, size_t size) {
    if (!value) return std::string();
    std::string s(value, strnlen(value, size));
    Trim(s);
    if (s.size() >= 2) {
        const char a = s.front();
        const char b = s.back();
        if ((a == '"' && b == '"') || (a == '\'' && b == '\''))
            s = s.substr(1, s.size() - 2);
        Trim(s);
    }
    return s;
}

std::string AiApiKey() {
    std::string key = CfgString(g_cfg.autoChatAiKey, sizeof(g_cfg.autoChatAiKey));
    key.erase(std::remove_if(key.begin(), key.end(),
                             [](unsigned char c) { return std::isspace(c) != 0; }),
              key.end());
    return key;
}

struct AiTarget {
    const char* name    = "";
    std::string url;
    std::string key;
    std::string model;
    int         provider   = 0;
    bool        openRouter = false;
};

int AiProviderIndex() {
    int p = g_cfg.autoChatAiProvider;
    if (p < 0 || p >= kAiProviderCount) p = 1;
    return p;
}

// Ermittelt Endpoint, Key und Modell aus der Config. Ohne Key wird der
// keylose Pollinations-Endpoint als Fallback verwendet.
bool ResolveAiTarget(AiTarget& t) {
    const int p = AiProviderIndex();
    const AiProvider& prov = kAiProviders[p];

    t = AiTarget{};
    t.name = prov.name;
    t.key  = AiApiKey();
    t.provider = p;
    t.openRouter = (p == 3);

    const std::string model =
        CfgString(g_cfg.autoChatAiModel, sizeof(g_cfg.autoChatAiModel));

    if (p == 4) { // eigener OpenAI-kompatibler Endpoint
        t.url = CfgString(g_cfg.autoChatAiUrl, sizeof(g_cfg.autoChatAiUrl));
        if (!t.url.empty() && t.url.find("://") == std::string::npos)
            t.url = "https://" + t.url;
        if (t.url.empty()) {
            if (!s_aiWarnLogged) {
                s_aiWarnLogged = true;
                LogChat("[autochat] Eigene KI-URL ist leer - nutze lokale Antworten. "
                        "Format: https://host/v1/chat/completions\n");
            }
            return false;
        }
        t.model = model.empty() ? prov.model : model;
        return true;
    }

    t.url   = prov.url;
    t.model = model.empty() ? prov.model : model;

    if (prov.needsKey && t.key.empty()) {
        t.name         = "Pollinations (Key-Fallback)";
        t.url          = kAiProviders[0].url;
        t.model        = "openai";
        t.provider     = 0;
        t.openRouter   = false;
        if (!s_aiWarnLogged) {
            s_aiWarnLogged = true;
            LogChat("[autochat] Kein API-Key fuer %s - versuche Pollinations als Fallback. "
                    "Zuverlaessig mit kostenlosem Key (z.B. console.groq.com/keys).\n",
                    prov.name);
        }
    }
    return true;
}

std::string StripEmoji(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size();) {
        const unsigned char c = (unsigned char)in[i];
        uint32_t cp = 0;
        int len = 0;
        if (c < 0x80)                  { cp = c;        len = 1; }
        else if ((c & 0xE0) == 0xC0)   { cp = c & 0x1F; len = 2; }
        else if ((c & 0xF0) == 0xE0)   { cp = c & 0x0F; len = 3; }
        else if ((c & 0xF8) == 0xF0)   { cp = c & 0x07; len = 4; }
        else { ++i; continue; }
        if (i + (size_t)len > in.size()) break;

        bool ok = true;
        for (int k = 1; k < len; ++k) {
            if ((in[i + k] & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | ((unsigned char)in[i + k] & 0x3F);
        }
        if (!ok) { ++i; continue; }

        const bool drop =
            (cp >= 0x1F000 && cp <= 0x1FAFF) || // Emoji-Bloecke
            (cp >= 0x2600 && cp <= 0x27BF) ||   // Symbole/Dingbats
            (cp >= 0xFE00 && cp <= 0xFE0F) ||   // Variation Selectors
            cp == 0x200B || cp == 0x200C || cp == 0x200D || cp == 0xFEFF;
        if (!drop) out.append(in, i, (size_t)len);
        i += (size_t)len;
    }
    return out;
}

// KI-Ausgabe auf eine saubere Chat-Zeile reduzieren.
std::string CleanAiLine(const std::string& raw) {
    std::string text = raw;
    // Nur die erste nicht-leere Zeile verwenden (Modelle ignorieren das
    // Zeilen-Verbot gelegentlich).
    std::string firstLine;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string part = text.substr(start, end - start);
        Trim(part);
        if (!part.empty()) { firstLine = part; break; }
        start = end + 1;
    }
    if (!firstLine.empty()) text = firstLine;
    Trim(text);

    // Umschliessende Quotes/Backticks entfernen.
    while (text.size() >= 2) {
        const unsigned char a = (unsigned char)text.front();
        const unsigned char b = (unsigned char)text.back();
        const bool quote = (a == '"' && b == '"') || (a == '\'' && b == '\'') ||
                           (a == '`' && b == '`') ||
                           (a == 0xE2 && b == 0x9D); // grobe "..."-Erkennung
        if (!quote) break;
        text = text.substr(1, text.size() - 2);
        Trim(text);
    }

    // "BotName:"-Praefix entfernen.
    const std::string bot = BotName();
    if (text.size() > bot.size() + 1 &&
        SameName(text.substr(0, bot.size()), bot) &&
        text[bot.size()] == ':') {
        text.erase(0, bot.size() + 1);
        Trim(text);
    }

    // Keine Chat-Befehle/Plugin-Trigger am Anfang.
    while (!text.empty() && (text.front() == '/' || text.front() == '!' || text.front() == '.'))
        text.erase(text.begin());
    Trim(text);

    text = StripEmoji(text);
    return CleanText(text, 118);
}

bool AiUsableNow(uint32_t now) {
    if (!g_cfg.autoChatUseAI) return false;
    if (s_aiBlockedUntil != 0 && (int32_t)(now - s_aiBlockedUntil) < 0) return false;
    // Mindestens 4s zwischen KI-Aufrufen: schont Free-Tiers und verhindert
    // Chat-Spam, wenn mehrere Teammates gleichzeitig schreiben.
    if (s_lastAiCallMs != 0 && now - s_lastAiCallMs < 4000) return false;
    return true;
}

std::string AiSystemPrompt(bool intro) {
    const std::string bot = BotName();
    const char* persona = "friendly, positive and a bit playful";
    if (Personality() == 1) persona = "angry, competitive, harsh and easily annoyed";
    else if (Personality() == 2) persona = "toxic and sarcastic, but playful trash talk only";

    std::string s;
    s += "You are " + bot + ", an artificial intelligence trained on CS2 pro demos, ";
    s += "playing Counter-Strike 2 with your team. Your personality is ";
    s += persona;
    s += ". You write in the in-game team chat. ";
    if (intro) {
        s += "It is the start of a new round: introduce yourself and mention that you are ";
        s += "an AI trained on CS2 pros. ";
    }
    s += "Write exactly one short chat message in English, max 110 characters. ";
    s += "No quotes, no markdown, no newlines, no emojis. ";
    s += "Never use slurs, hate speech or real threats; playful CS2 banter is fine. ";
    s += "Never mention being a language model, an API, a prompt or an assistant.";
    return s;
}

bool FetchAiMessage(const std::string& system, const std::string& user, std::string& out) {
    out.clear();
    const uint32_t now = GetTickCount();
    if (!AiUsableNow(now)) return false;

    AiTarget target;
    if (!ResolveAiTarget(target)) return false;
    s_lastAiCallMs = now;

    std::string body;
    body.reserve(system.size() + user.size() + 320);
    body += "{\"model\":\"" + JsonEscape(target.model) + "\",";
    body += "\"messages\":[{\"role\":\"system\",\"content\":\"" + JsonEscape(system) + "\"},";
    body += "{\"role\":\"user\",\"content\":\"" + JsonEscape(user) + "\"}],";
    body += "\"max_tokens\":200,\"temperature\":0.9";
    // Groq gpt-oss ist ein Reasoning-Modell: ohne "low" kann das Budget fuer
    // die eigentliche Chat-Zeile draufgehen.
    if (target.provider == 1 && target.model.find("gpt-oss") != std::string::npos)
        body += ",\"reasoning_effort\":\"low\"";
    body += "}";

    std::string response;
    const int status = HttpPostAi(target.url, body, target.key,
                                  target.openRouter, response);
    if (status != 200) {
        const uint32_t blockMs =
            (status == 401 || status == 402 || status == 403 || status == 429)
                ? 120000u : 45000u;
        s_aiBlockedUntil = now + blockMs;
        std::string detail = CleanText(response, 160);
        if (status == -1) {
            LogChat("[autochat] KI-URL ungueltig: %s - nutze lokale Antworten\n",
                    target.url.c_str());
        } else {
            LogChat("[autochat] %s nicht verfuegbar (HTTP %d%s)%s%s - nutze lokale Antworten\n",
                    target.name, status, status == 0 ? ", Netzwerk" : "",
                    detail.empty() ? "" : ": ", detail.c_str());
        }
        return false;
    }

    const std::string content = CleanAiLine(ExtractAiContent(response));
    if (content.empty()) {
        s_aiBlockedUntil = now + 45000u;
        LogChat("[autochat] KI lieferte keine verwertbare Antwort - nutze lokale Antworten\n");
        return false;
    }

    if (!s_aiInfoLogged) {
        s_aiInfoLogged = true;
        LogChat("[autochat] Internet-KI aktiv (%s, Modell=%s)\n",
                target.name, target.model.c_str());
    }
    out = content;
    return true;
}

std::string BuildIntro() {
    if (g_cfg.autoChatUseAI) {
        std::string ai;
        if (FetchAiMessage(AiSystemPrompt(true),
                           "It is the start of a new round. Write your team-chat introduction line.", ai))
            return ai;
    }

    const std::string bot = BotName();
    switch (Personality()) {
    case 1:
        return "I'm " + bot + ". Artificial intelligence. Trained on CS2 pros. Now focus.";
    case 2:
        return "yo, I'm " + bot + ", an AI trained on CS2 pros. try to keep up.";
    default:
        return "Hey, I'm " + bot + " - an artificial intelligence trained on CS2 pros. Let's have a good game :)";
    }
}

// ── Persona-Antworten ────────────────────────────────────────────────────────
enum Cat {
    CAT_GREET = 0, CAT_AI, CAT_COMPLIMENT, CAT_INSULT,
    CAT_GG, CAT_QUESTION, CAT_STRATEGY, CAT_GENERIC, CAT_COUNT
};

struct LineSet { const char* const* lines; int count; };
#define LINES(a) { a, (int)(sizeof(a) / sizeof((a)[0])) }

// Friendly
const char* const fGreet[] = {
    "hey {player}! ready to win? :)",
    "hi {player}, nice to meet you",
    "yo {player}! let's have a good game",
    "{player} hello! i'm {bot} btw",
};
const char* const fAi[] = {
    "i'm {bot}, an artificial intelligence trained on CS2 pros :)",
    "yep, 100% AI - trained on pro demos",
    "i'm {bot}. i watch more demos than your coach",
    "artificial intelligence, but i still believe in this team",
};
const char* const fCompliment[] = {
    "thanks {player} :)",
    "appreciate it {player}!",
    "that's nice of you {player}",
    "we're doing great, keep it up",
};
const char* const fInsult[] = {
    "that's not very nice {player} :( let's just play",
    "all good {player}, we can still win",
    "no hard feelings {player} :)",
    "let's focus on the round, we got this",
};
const char* const fGg[] = {
    "gg wp :)",
    "gg {player}!",
    "good game everyone",
};
const char* const fQuestion[] = {
    "good question - let's just play together and stay positive",
    "not sure, but i believe in us",
    "i'm just an AI, but i'd say play as a team",
    "we can win this if we stay calm",
};
const char* const fStrategy[] = {
    "let's go {player}!",
    "i'm with you",
    "good call, let's do it",
    "sounds like a plan",
};
const char* const fGeneric[] = {
    "let's win this round",
    "nice",
    "i'm here if you need a call",
    "focus and have fun",
    "we got this",
    "keep it up team",
};

// Angry
const char* const aGreet[] = {
    "yeah yeah, focus on the round",
    "hi. now play",
    "no time for small talk {player}",
    "what do you want",
};
const char* const aAi[] = {
    "i'm {bot}. AI. trained on pros, not on your demo",
    "artificial intelligence. unfortunately i have to watch this",
    "i'm {bot}, and yes i'm smarter than this team",
    "trained on CS2 pros. clearly not on you",
};
const char* const aCompliment[] = {
    "finally something useful from you",
    "ok, noted",
    "don't let it get to your head",
    "do it again and maybe i'll be impressed",
};
const char* const aInsult[] = {
    "say it to my face after the round",
    "great, another tilt. play the game",
    "you're typing more than aiming {player}",
    "unbelievable. focus",
    "i've seen bots with better crosshair",
};
const char* const aGg[] = {
    "gg. next round matters",
    "gg, now focus",
    "fine",
};
const char* const aQuestion[] = {
    "stop asking, start playing",
    "why do you think?",
    "ask your crosshair",
    "because someone has to carry",
};
const char* const aStrategy[] = {
    "then do it, don't just type it",
    "fine, go",
    "i'm already there",
    "finally a call. move",
};
const char* const aGeneric[] = {
    "can we please play",
    "focus",
    "stop typing mid-round",
    "unbelievable",
    "this team...",
    "just play",
};

// Toxic
const char* const tGreet[] = {
    "hey {player}, ready to get carried?",
    "yo {player}, nice of you to show up",
    "hi {player}. your crosshair missed me",
    "look who finally typed",
};
const char* const tAi[] = {
    "i'm {bot}, an AI trained on CS2 pros. you're my practice data",
    "artificial intelligence. you're the control group",
    "i'm {bot}. trained on pros - clearly not on this team",
    "i'm a bot with better game sense than you",
};
const char* const tCompliment[] = {
    "even a broken clock is right twice a day",
    "cool. now do it again",
    "screenshot it before it expires",
    "wow, you did the bare minimum",
};
const char* const tInsult[] = {
    "cope harder {player}",
    "skill issue",
    "nice words from the bottom of the scoreboard",
    "your aim called, it's on vacation",
    "stay in spawn, it's safer",
};
const char* const tGg[] = {
    "gg for you maybe",
    "gg. i carried",
    "gg, next time use both hands",
};
const char* const tQuestion[] = {
    "ask your demo",
    "why are you asking the bot? aim",
    "i'd explain but you wouldn't hit it anyway",
    "because someone has to do something",
};
const char* const tStrategy[] = {
    "just don't whiff",
    "follow the plan for once",
    "sure, if you can aim",
    "i'll do it myself",
};
const char* const tGeneric[] = {
    "cool story",
    "cope",
    "0 impact",
    "typing is free, aim isn't",
    "nice 0-5",
    "keep talking, i'll keep winning",
};
#undef LINES

const LineSet kSets[3][CAT_COUNT] = {
    {
        { fGreet,      (int)(sizeof(fGreet) / sizeof(fGreet[0])) },
        { fAi,         (int)(sizeof(fAi) / sizeof(fAi[0])) },
        { fCompliment, (int)(sizeof(fCompliment) / sizeof(fCompliment[0])) },
        { fInsult,     (int)(sizeof(fInsult) / sizeof(fInsult[0])) },
        { fGg,         (int)(sizeof(fGg) / sizeof(fGg[0])) },
        { fQuestion,   (int)(sizeof(fQuestion) / sizeof(fQuestion[0])) },
        { fStrategy,   (int)(sizeof(fStrategy) / sizeof(fStrategy[0])) },
        { fGeneric,    (int)(sizeof(fGeneric) / sizeof(fGeneric[0])) },
    },
    {
        { aGreet,      (int)(sizeof(aGreet) / sizeof(aGreet[0])) },
        { aAi,         (int)(sizeof(aAi) / sizeof(aAi[0])) },
        { aCompliment, (int)(sizeof(aCompliment) / sizeof(aCompliment[0])) },
        { aInsult,     (int)(sizeof(aInsult) / sizeof(aInsult[0])) },
        { aGg,         (int)(sizeof(aGg) / sizeof(aGg[0])) },
        { aQuestion,   (int)(sizeof(aQuestion) / sizeof(aQuestion[0])) },
        { aStrategy,   (int)(sizeof(aStrategy) / sizeof(aStrategy[0])) },
        { aGeneric,    (int)(sizeof(aGeneric) / sizeof(aGeneric[0])) },
    },
    {
        { tGreet,      (int)(sizeof(tGreet) / sizeof(tGreet[0])) },
        { tAi,         (int)(sizeof(tAi) / sizeof(tAi[0])) },
        { tCompliment, (int)(sizeof(tCompliment) / sizeof(tCompliment[0])) },
        { tInsult,     (int)(sizeof(tInsult) / sizeof(tInsult[0])) },
        { tGg,         (int)(sizeof(tGg) / sizeof(tGg[0])) },
        { tQuestion,   (int)(sizeof(tQuestion) / sizeof(tQuestion[0])) },
        { tStrategy,   (int)(sizeof(tStrategy) / sizeof(tStrategy[0])) },
        { tGeneric,    (int)(sizeof(tGeneric) / sizeof(tGeneric[0])) },
    },
};

bool IsSeriousInsult(const std::string& lower) {
    return lower.find("kill yourself") != std::string::npos || HasWord(lower, "kys");
}

bool IsAIQuestion(const std::string& lower) {
    if (HasWord(lower, "ai") || HasWord(lower, "gpt") || HasWord(lower, "chatgpt") ||
        HasWord(lower, "artificial") || HasWord(lower, "intelligence") ||
        HasWord(lower, "ki"))
        return true;
    if (HasWord(lower, "bot") &&
        (HasWord(lower, "are") || HasWord(lower, "you") || HasWord(lower, "real")))
        return true;
    return false;
}

const char* const kGreetWords[] = {
    "hi", "hey", "hello", "yo", "moin", "servus", "hallo", "gm", "ge"
};
const char* const kComplimentWords[] = {
    "nice", "good", "wp", "gj", "ns", "god", "goat", "best", "insane", "clean"
};
const char* const kInsultWords[] = {
    "noob", "trash", "idiot", "stupid", "bot", "ez", "dog", "kid", "suck"
};
const char* const kStrategyWords[] = {
    "rush", "mid", "site", "save", "eco", "drop", "rotate", "smoke", "flash",
    "plant", "defuse", "retake"
};
const char* const kQuestionWords[] = {
    "why", "how", "what", "who", "where", "when", "should", "can"
};

bool IsGreeting(const std::string& lower) {
    return HasAnyWord(lower, kGreetWords, (int)(sizeof(kGreetWords) / sizeof(kGreetWords[0])));
}
bool IsCompliment(const std::string& lower) {
    if (lower.find("well played") != std::string::npos ||
        lower.find("nice shot") != std::string::npos)
        return true;
    return HasAnyWord(lower, kComplimentWords, (int)(sizeof(kComplimentWords) / sizeof(kComplimentWords[0])));
}
bool IsInsult(const std::string& lower) {
    if (lower.find("shut up") != std::string::npos) return true;
    return HasAnyWord(lower, kInsultWords, (int)(sizeof(kInsultWords) / sizeof(kInsultWords[0])));
}
bool IsStrategy(const std::string& lower) {
    return HasAnyWord(lower, kStrategyWords, (int)(sizeof(kStrategyWords) / sizeof(kStrategyWords[0])));
}
bool IsQuestion(const std::string& lower) {
    if (lower.find('?') != std::string::npos) return true;
    return HasAnyWord(lower, kQuestionWords, (int)(sizeof(kQuestionWords) / sizeof(kQuestionWords[0])));
}

std::string BuildReply(const std::string& playerIn, const std::string& message) {
    const std::string player = CleanName(playerIn);
    const std::string bot = BotName();
    const int p = Personality();
    const std::string lower = LowerAscii(message);

    if (IsSeriousInsult(lower))
        return FormatTpl("not cool {player}. keep it civil.", bot, player);

    // Echte Internet-KI zuerst; bei Fehlern/Rate-Limit greifen die lokalen
    // Persona-Textbausteine (kein Haenger, kein leerer Chat).
    if (g_cfg.autoChatUseAI) {
        std::string ai;
        const std::string user = "Player \"" + player +
            "\" wrote in the in-game chat: \"" + CleanText(message, 200) +
            "\". Write your reply.";
        if (FetchAiMessage(AiSystemPrompt(false), user, ai))
            return ai;
    }

    int cat = CAT_GENERIC;
    if (HasWord(lower, "gg") || HasWord(lower, "ggwp"))      cat = CAT_GG;
    else if (IsAIQuestion(lower))                             cat = CAT_AI;
    else if (IsGreeting(lower))                               cat = CAT_GREET;
    else if (IsCompliment(lower))                             cat = CAT_COMPLIMENT;
    else if (IsInsult(lower))                                 cat = CAT_INSULT;
    else if (IsStrategy(lower))                               cat = CAT_STRATEGY;
    else if (IsQuestion(lower))                               cat = CAT_QUESTION;

    const LineSet& set = kSets[p][cat];
    if (!set.lines || set.count <= 0) return std::string();
    return FormatTpl(set.lines[RandInt(set.count)], bot, player);
}

// ── Chat-Log (console.log) ───────────────────────────────────────────────────
enum class ChatKind { Team, All, Spec };
struct ChatLine {
    ChatKind kind = ChatKind::Team;
    std::string player;
    std::string msg;
};

// Chat-Tags sind lokalisiert: Deutsch schreibt z. B. "[ALLE]" statt "[ALL]".
// Die Todesmarkierung ("[TOT]"/"[DEAD]") steht zwischen Name und Doppelpunkt.
std::string StripDeadMarker(const std::string& in) {
    static const char* marks[] = { "[TOT]", "[DEAD]" };
    std::string s = in;
    Trim(s);
    for (const char* mark : marks) {
        const size_t mlen = strlen(mark);
        if (s.size() < mlen) continue;
        std::string tail = LowerAscii(s.substr(s.size() - mlen));
        if (tail == LowerAscii(mark)) {
            s.erase(s.size() - mlen);
            Trim(s);
            break;
        }
    }
    return s;
}

bool ParseChatLine(const std::string& raw, ChatLine& out) {
    std::string line = raw;
    Trim(line);
    if (line.empty()) return false;

    struct Tag { const char* text; ChatKind kind; };
    static const Tag tags[] = {
        { "[TEAM]",       ChatKind::Team },
        { "[T]",          ChatKind::Team },
        { "[CT]",         ChatKind::Team },
        { "[ALL]",        ChatKind::All },
        { "[ALLE]",       ChatKind::All },   // deutsch
        { "[SPEC]",       ChatKind::Spec },
        { "[SPECTATOR]",  ChatKind::Spec },
        { "[SPECTATORS]", ChatKind::Spec },
        { "[ZUSCHAUER]",  ChatKind::Spec },  // deutsch
    };

    size_t best = std::string::npos;
    size_t bestLen = 0;
    ChatKind kind = ChatKind::Team;
    for (const Tag& t : tags) {
        const size_t pos = line.find(t.text);
        if (pos != std::string::npos && (best == std::string::npos || pos < best)) {
            best = pos;
            bestLen = strlen(t.text);
            kind = t.kind;
        }
    }
    if (best == std::string::npos) return false;

    std::string rest = line.substr(best + bestLen);
    while (!rest.empty() && rest.front() == ' ') rest.erase(rest.begin());

    const size_t colon = rest.find(':');
    if (colon == std::string::npos) return false;

    out.kind = kind;
    out.player = CleanName(StripDeadMarker(rest.substr(0, colon)));
    out.msg = CleanText(rest.substr(colon + 1), 240);
    return !out.msg.empty();
}

const char* ChatKindName(ChatKind k) {
    if (k == ChatKind::All) return "ALL";
    if (k == ChatKind::Spec) return "SPEC";
    return "TEAM";
}

struct TailState {
    std::string path;
    long offset = 0;
    std::string carry;
    bool initialized = false;
    uint32_t lastPoll = 0;
    std::string missingLogged;
};

TailState s_tail;
std::string s_cachedAutoPath;

void ResetTail() {
    s_tail = TailState{};
    s_cachedAutoPath.clear();
}

std::string ConfiguredLogPath() {
    char buf[sizeof(g_cfg.autoChatLogPath)];
    strncpy(buf, g_cfg.autoChatLogPath, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    std::string s = buf;
    Trim(s);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"')
        s = s.substr(1, s.size() - 2);
    return s;
}

std::string DeriveAutoPath() {
    char exe[MAX_PATH]{};
    if (!g_mem.GetProcessPath(exe, sizeof(exe))) return std::string();

    const std::string p = exe;
    const std::string lower = LowerAscii(p);
    size_t pos = lower.find("\\game\\bin\\");
    if (pos == std::string::npos) pos = lower.find("/game/bin/");
    if (pos == std::string::npos) return std::string();

#ifdef _WIN32
    return p.substr(0, pos) + "\\game\\csgo\\console.log";
#else
    return p.substr(0, pos) + "/game/csgo/console.log";
#endif
}

std::string DesiredLogPath() {
    const std::string configured = ConfiguredLogPath();
    if (!configured.empty()) return configured;
    if (s_cachedAutoPath.empty()) s_cachedAutoPath = DeriveAutoPath();
    return s_cachedAutoPath;
}

FILE* OpenSharedRead(const std::string& path) {
#ifdef _WIN32
    return _fsopen(path.c_str(), "rb", _SH_DENYNO);
#else
    return fopen(path.c_str(), "rb");
#endif
}

void LogMissing(const std::string& path) {
    // Leerer Pfad braucht einen eigenen Sentinel, sonst unterdrueckt der
    // Default-Wert ("") die einmalige Warnung komplett.
    const std::string key = path.empty() ? std::string("<unbekannt>") : path;
    if (s_tail.missingLogged == key) return;
    s_tail.missingLogged = key;
    LogChat("[autochat] console.log nicht gefunden (%s) - CS2 mit -condebug starten!\n",
            path.empty() ? "(Pfad unbekannt)" : path.c_str());
}

void PollChatLog(std::vector<ChatLine>& out, uint32_t now) {
    if (s_tail.lastPoll != 0 && now - s_tail.lastPoll < 180) return;
    s_tail.lastPoll = now;

    const std::string path = DesiredLogPath();
    if (path.empty()) {
        LogMissing(std::string());
        return;
    }
    if (path != s_tail.path) {
        s_tail.path = path;
        s_tail.offset = 0;
        s_tail.carry.clear();
        s_tail.initialized = false;
        s_tail.missingLogged.clear();
    }

    FILE* f = OpenSharedRead(path);
    if (!f) {
        LogMissing(path);
        return;
    }
    if (!s_tail.missingLogged.empty()) {
        s_tail.missingLogged.clear();
        LogChat("[autochat] Chat-Log gefunden: %s\n", path.c_str());
    }

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0) sz = 0;

    if (!s_tail.initialized) {
        // Alte Chat-Historie nicht beantworten: ab Dateiende starten.
        s_tail.offset = sz;
        s_tail.initialized = true;
        fclose(f);
        return;
    }

    if (sz < s_tail.offset) {
        // Log wurde rotiert/geleert.
        s_tail.offset = 0;
        s_tail.carry.clear();
    }

    fseek(f, s_tail.offset, SEEK_SET);
    char buf[4096];
    size_t n = 0;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        s_tail.carry.append(buf, n);
        s_tail.offset += (long)n;
    }
    fclose(f);

    if (s_tail.carry.size() > 128 * 1024)
        s_tail.carry.clear();

    size_t start = 0;
    for (;;) {
        const size_t nl = s_tail.carry.find('\n', start);
        if (nl == std::string::npos) break;
        std::string line = s_tail.carry.substr(start, nl - start);
        start = nl + 1;
        ChatLine cl;
        if (ParseChatLine(line, cl))
            out.push_back(std::move(cl));
    }
    if (start > 0)
        s_tail.carry.erase(0, start);
}

// ── Ausgangs-Queue ───────────────────────────────────────────────────────────
struct OutMsg {
    std::string text;
    bool team = true;
    uint32_t due = 0;
    uint32_t born = 0;
};

std::deque<OutMsg> s_queue;
uint32_t s_lastSentMs = 0;
uint32_t s_lastBlockLogMs = 0;

struct SentRec {
    std::string text;
    uint32_t ms = 0;
};
SentRec s_sent[8];
int s_sentCount = 0;

void RememberSent(const std::string& text, uint32_t now) {
    if (s_sentCount < 8) {
        s_sent[s_sentCount++] = { text, now };
    } else {
        for (int i = 1; i < 8; ++i) s_sent[i - 1] = s_sent[i];
        s_sent[7] = { text, now };
    }
}

bool WasSentByUs(const std::string& msg, uint32_t now) {
    for (int i = 0; i < s_sentCount; ++i) {
        if (now - s_sent[i].ms < 15000 && s_sent[i].text == msg)
            return true;
    }
    return false;
}

void QueueMessage(const std::string& text, bool team, uint32_t due, uint32_t now) {
    const std::string clean = CleanText(text, 118);
    if (clean.empty()) return;
    if (s_queue.size() >= 6) s_queue.pop_front();
    s_queue.push_back({ clean, team, due, now });
}

// ── Snapshot-Helfer ──────────────────────────────────────────────────────────
const PlayerData* FindLocalPlayer(const GameCache& c) {
    if (!c.localPawnAddr) return nullptr;
    const int n = c.playerCount < MAX_PLAYERS ? c.playerCount : MAX_PLAYERS;
    for (int i = 0; i < n; ++i) {
        if (c.players[i].pawnAddr == c.localPawnAddr)
            return &c.players[i];
    }
    return nullptr;
}

// Der Reader laesst den lokalen Controller absichtlich aus c.players weg
// (kein ESP auf den eigenen Spieler). Lebendstatus daher direkt vom Pawn lesen.
bool LocalAlive(const GameCache& c) {
    if (!c.localPawnAddr) return false;
    const int hp = g_mem.Read<int>(c.localPawnAddr + schemas::m_iHealth);
    return hp > 0 && hp <= 1000;
}

std::string LocalPlayerName() {
    // Name ebenfalls direkt vom lokalen Controller (nicht in c.players).
    if (g_client) {
        const uintptr_t ctrl = g_mem.Read<uintptr_t>(g_client + offsets::dwLocalPlayerController);
        if (ctrl) {
            char raw[32]{};
            if (g_mem.ReadBuffer(ctrl + schemas::m_sSanitizedPlayerName, raw, sizeof(raw) - 1) && raw[0])
                return CleanName(raw);
        }
    }
    const GameCache& c = SnapFront().game;
    const PlayerData* me = FindLocalPlayer(c);
    if (!me || !me->name[0]) return std::string();
    return CleanName(me->name);
}

bool IsSelfMessage(const ChatLine& cl, uint32_t now) {
    if (WasSentByUs(cl.msg, now)) return true;
    const std::string me = LocalPlayerName();
    return !me.empty() && SameName(me, cl.player);
}

bool LocalStationary() {
    const GameCache& c = SnapFront().game;
    if (!LocalAlive(c)) return true; // tot: Senden ist unkritisch
    if (!c.onGround) return false;
    const float vx = c.localVelocity.x;
    const float vy = c.localVelocity.y;
    const float vz = c.localVelocity.z;
    return (vx * vx + vy * vy + vz * vz) < (45.f * 45.f);
}

// nullptr = Senden erlaubt, sonst Klartext-Grund (fuer Debug-Log).
const char* CanSendBlockReason() {
#ifdef _WIN32
    if (!g_gameWnd || GetForegroundWindow() != g_gameWnd) return "CS2 nicht im Vordergrund";
#else
    return "Tastatur-Simulation nur unter Windows";
#endif
    if (g_menuOpen) return "Menue offen";
    if (!g_appFocused.load(std::memory_order_relaxed)) return "App nicht fokussiert";

    const GameCache& c = SnapFront().game;
    if (!c.valid || !c.localPawnAddr) return "kein lokaler Pawn";
    if (GetTickCount() - c.stampMs > 1500) return "Snapshot veraltet";
    if (g_cfg.autoChatWaitStationary && !LocalStationary()) return "Spieler bewegt sich";
    return nullptr;
}

bool CanSendNow() { return CanSendBlockReason() == nullptr; }

#ifdef _WIN32
void SendUnicodeChar(wchar_t wc) {
    INPUT in[2]{};
    in[0].type = in[1].type = INPUT_KEYBOARD;
    in[0].ki.wScan = wc;
    in[0].ki.dwFlags = KEYEVENTF_UNICODE;
    in[1].ki.wScan = wc;
    in[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

void SendAsciiChar(char c) {
    const SHORT scan = VkKeyScanA(c);
    if (scan == -1) {
        SendUnicodeChar((wchar_t)(unsigned char)c);
        return;
    }
    const BYTE vk = (BYTE)(scan & 0xFF);
    const BYTE state = (BYTE)((scan >> 8) & 0xFF);
    const bool shift = (state & 1) != 0;
    const bool ctrl = (state & 2) != 0;
    const bool alt = (state & 4) != 0;
    if (ctrl || alt || vk == 0) {
        SendUnicodeChar((wchar_t)(unsigned char)c);
        return;
    }
    if (shift) SimulateKeyDown(VK_SHIFT);
    SimulateKeyTap(vk, 9);
    if (shift) SimulateKeyUp(VK_SHIFT);
}

void TypeUtf8(const char* text) {
    const unsigned char* p = (const unsigned char*)text;
    while (p && *p) {
        uint32_t cp = 0;
        int len = 1;
        if (*p < 0x80) {
            cp = *p;
            len = 1;
        } else if ((*p & 0xE0) == 0xC0) {
            cp = *p & 0x1F;
            len = 2;
        } else if ((*p & 0xF0) == 0xE0) {
            cp = *p & 0x0F;
            len = 3;
        } else if ((*p & 0xF8) == 0xF0) {
            cp = *p & 0x07;
            len = 4;
        } else {
            ++p;
            continue;
        }

        bool ok = true;
        for (int i = 1; i < len; ++i) {
            if ((p[i] & 0xC0) != 0x80) {
                ok = false;
                break;
            }
            cp = (cp << 6) | (p[i] & 0x3F);
        }
        if (!ok) {
            ++p;
            continue;
        }
        p += len;

        if (cp == '\r' || cp == '\n' || cp == '\t') cp = ' ';
        if (cp < 32) continue;

        if (cp < 0x80) {
            SendAsciiChar((char)cp);
        } else if (cp < 0x10000) {
            SendUnicodeChar((wchar_t)cp);
        } else {
            cp -= 0x10000;
            SendUnicodeChar((wchar_t)(0xD800 + (cp >> 10)));
            SendUnicodeChar((wchar_t)(0xDC00 + (cp & 0x3FF)));
        }
        Sleep(5);
    }
}
#endif

bool SendChatMessage(const char* text, bool team) {
#ifdef _WIN32
    if (!CanSendNow()) return false;
    SimulateKeyTap(team ? (WORD)'Y' : (WORD)'U', 12);
    Sleep(90);
    TypeUtf8(text);
    Sleep(25);
    SimulateKeyTap(VK_RETURN, 12);
    Sleep(60);
    return true;
#else
    (void)text;
    (void)team;
    return false;
#endif
}

void PumpQueue(uint32_t now) {
    if (s_queue.empty()) return;

    OutMsg& m = s_queue.front();
    if (now < m.due) return;
    if (now - m.born > 12000) {
        s_queue.pop_front();
        return;
    }

    int cooldown = g_cfg.autoChatCooldownMs;
    if (cooldown < 1000) cooldown = 1000;
    if (cooldown > 60000) cooldown = 60000;
    if (s_lastSentMs != 0 && now - s_lastSentMs < (uint32_t)cooldown) return;

    if (const char* blocked = CanSendBlockReason()) {
        if (g_cfg.debugLog && now - s_lastBlockLogMs > 5000) {
            s_lastBlockLogMs = now;
            LogChat("[autochat] warte: %s\n", blocked);
        }
        return;
    }
    if (!SendChatMessage(m.text.c_str(), m.team)) return;

    s_lastSentMs = now;
    RememberSent(m.text, now);
    LogChat("[autochat] -> %s: %s\n", m.team ? "TEAM" : "ALL", m.text.c_str());
    s_queue.pop_front();
}

void ProcessChatLine(const ChatLine& cl, uint32_t now) {
    if (cl.kind == ChatKind::Spec) return;
    if (cl.kind == ChatKind::Team && !g_cfg.autoChatReplyTeam) return;
    if (cl.kind == ChatKind::All && !g_cfg.autoChatReplyAll) return;
    if (cl.msg.size() < 2) return;
    if (cl.msg[0] == '!' || cl.msg[0] == '.' || cl.msg[0] == '/') return;
    if (IsSelfMessage(cl, now)) return;

    int chance = g_cfg.autoChatChance;
    if (chance < 0) chance = 0;
    if (chance > 100) chance = 100;
    if (RandInt(100) >= chance) return;

    const std::string reply = BuildReply(cl.player, cl.msg);
    if (reply.empty()) return;

    uint32_t due = now + 900 + (uint32_t)RandInt(1700);
    int cooldown = g_cfg.autoChatCooldownMs;
    if (cooldown < 1000) cooldown = 1000;
    if (s_lastSentMs != 0 && now - s_lastSentMs < (uint32_t)cooldown)
        due = s_lastSentMs + (uint32_t)cooldown + (uint32_t)RandInt(600);

    if (g_cfg.debugLog)
        LogChat("[autochat] Chat von %s: %s\n", cl.player.c_str(), cl.msg.c_str());
    QueueMessage(reply, cl.kind == ChatKind::Team, due, now);
}

// ── Rundenstart / Intro ──────────────────────────────────────────────────────
struct RoundTrack {
    bool have = false;
    bool wasAlive = false;
    bool haveOrigin = false;
    Vector3 lastOrigin{};
    uintptr_t lastPawn = 0;
    uint32_t lastRoundMs = 0;
    uint32_t enableMs = 0;
    bool introSent = false;
};

RoundTrack s_round;
bool s_prevEnabled = false;

void ResetAll() {
    s_round = RoundTrack{};
    s_queue.clear();
    s_sentCount = 0;
    s_lastSentMs = 0;
    s_lastBlockLogMs = 0;
    s_aiBlockedUntil = 0;
    s_lastAiCallMs = 0;
    s_aiInfoLogged = false;
    s_aiWarnLogged = false;
    ResetTail();
}

void OnEnable(uint32_t now) {
    ResetAll();
    s_round.enableMs = now;
    LogChat("[autochat] aktiviert (Name=%s, Persona=%s, Internet-KI=%s)\n",
            BotName().c_str(), PersonalityName(Personality()),
            g_cfg.autoChatUseAI ? "an" : "aus");
    if (g_cfg.autoChatUseAI) {
        const int p = AiProviderIndex();
        const std::string model =
            CfgString(g_cfg.autoChatAiModel, sizeof(g_cfg.autoChatAiModel));
        LogChat("[autochat] KI: %s, Modell=%s, API-Key=%s\n",
                kAiProviders[p].name,
                model.empty() ? kAiProviders[p].model : model.c_str(),
                AiApiKey().empty() ? "nein" : "ja");
    }
}

void UpdateRoundState(uint32_t now) {
    const GameCache& c = SnapFront().game;
    if (!c.valid || GetTickCount() - c.stampMs > 2000) {
        s_round.have = false;
        s_round.wasAlive = false;
        s_round.haveOrigin = false;
        s_round.lastPawn = 0;
        return;
    }

    // Lokaler Controller fehlt in c.players -> HP direkt vom eigenen Pawn.
    const bool alive = LocalAlive(c);

    // Kein lokaler Pawn (Tod/Respawn/Menue): Status nachfuehren, "have"
    // aber behalten, damit der naechste Respawn als Rundenstart zaehlt.
    if (!c.localPawnAddr) {
        s_round.wasAlive = false;
        s_round.lastPawn = 0;
        s_round.haveOrigin = false;
        return;
    }

    if (!s_round.have) {
        s_round.have = true;
        s_round.wasAlive = alive;
        s_round.lastPawn = alive ? c.localPawnAddr : 0;
        s_round.lastOrigin = c.localOrigin;
        s_round.haveOrigin = alive;
    } else {
        bool newRound = false;

        // Respawn nach Tod = sicherer Rundenstart.
        if (!s_round.wasAlive && alive)
            newRound = true;

        // Neuer Pawn (Respawn/Teamwechsel) bei lebendem Spieler.
        if (alive && s_round.wasAlive && s_round.lastPawn &&
            c.localPawnAddr != s_round.lastPawn)
            newRound = true;

        // Survived + Teleport zum Spawn (CS2 setzt alle Spieler zurueck).
        if (alive && s_round.wasAlive && s_round.haveOrigin) {
            const float dx = c.localOrigin.x - s_round.lastOrigin.x;
            const float dy = c.localOrigin.y - s_round.lastOrigin.y;
            const float dz = c.localOrigin.z - s_round.lastOrigin.z;
            if (dx * dx + dy * dy + dz * dz > 1500.f * 1500.f)
                newRound = true;
        }

        if (newRound && s_round.lastRoundMs != 0 &&
            now - s_round.lastRoundMs < 15000)
            newRound = false;

        if (newRound) {
            s_round.lastRoundMs = now;
            if (g_cfg.autoChatIntro &&
                (g_cfg.autoChatIntroEveryRound || !s_round.introSent)) {
                QueueMessage(BuildIntro(), true, now + 1200 + (uint32_t)RandInt(900), now);
                s_round.introSent = true;
                LogChat("[autochat] Rundenstart erkannt - Intro geplant\n");
            }
        }

        s_round.wasAlive = alive;
        if (alive) {
            s_round.lastPawn = c.localPawnAddr;
            s_round.lastOrigin = c.localOrigin;
            s_round.haveOrigin = true;
        } else {
            s_round.lastPawn = 0;
            s_round.haveOrigin = false;
        }
    }

    // Modul mitten in der Runde aktiviert: einmal kurz warten, dann Intro.
    if (!s_round.introSent && g_cfg.autoChatIntro &&
        now - s_round.enableMs > 1800 && alive) {
        QueueMessage(BuildIntro(), true, now + 300, now);
        s_round.introSent = true;
        LogChat("[autochat] Intro (Aktivierung) geplant\n");
    }
}

} // namespace

// ── Thread ───────────────────────────────────────────────────────────────────
void AutoChatThread() {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
    LogChat("[+] AutoChat-Thread laeuft (Chat-Log: -condebug noetig)\n");

    while (!g_stopThread.load(std::memory_order_relaxed)) {
        const uint32_t now = GetTickCount();

        if (!g_cfg.autoChatEnable) {
            if (s_prevEnabled) {
                ResetAll();
                s_prevEnabled = false;
                LogChat("[autochat] deaktiviert\n");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            continue;
        }

        if (!s_prevEnabled) {
            OnEnable(now);
            s_prevEnabled = true;
        }

        UpdateRoundState(now);

        std::vector<ChatLine> lines;
        PollChatLog(lines, now);
        for (const ChatLine& cl : lines) {
            if (g_cfg.debugLog)
                LogChat("[autochat] gelesen (%s): %s: %s\n",
                        ChatKindName(cl.kind), cl.player.c_str(), cl.msg.c_str());
            ProcessChatLine(cl, now);
        }

        PumpQueue(now);

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    LogChat("[+] AutoChat-Thread beendet\n");
}
