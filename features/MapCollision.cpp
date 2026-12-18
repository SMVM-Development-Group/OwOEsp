#include "pch.h"
#include "MapCollision.h"
#include <cstdio>
#include <cstring>
#include <cctype>
#include <cmath>
#include <cfloat>
#include <string>
#include <vector>

// -----------------------------------------------------------------------------
// features/MapCollision.cpp - Loader + Abfragen fuer das Map-Kollisionsraster.
//
// Dateiformat (tools/glb2collide.cs, Version 2, little-endian):
//   u32 magic 'OWCL' | u16 ver=2 | u16 cell | u16 nx | u16 ny | u16 pad
//   f32 orgX, orgY                     (Weltkoordinate der Zell-Ecke 0,0)
//   u32 floorsTotal, u32 wallsTotal    (Statistik)
//   u8  counts[nx*ny]                  (nF << 4 | nW)
//   Payload je Zelle in Raster-Reihenfolge (row-major, r=0 ist orgY):
//     u8 nF, i16 floorZ[nF]            (absteigend sortiert)
//     u8 nW, [ u8 wallMask(4x4 Bits), i16 wall[2][nW] ]  (nur wenn nW > 0)
//   wallMask-Bit (sy*4+sx): Unterzelle (16u) mit Wandgeometrie.
//
// Laedt aus RCDATA "coll_" + <map> + ".bin" (Lookup uppercase + Quoting wie
// RadarAssets) oder als Datei collision/<map>.bin neben der EXE.
// -----------------------------------------------------------------------------

namespace {

struct CollGrid {
    std::string          name;        // aktuell geladene Map (Basisname)
    bool                 ok = false;
    uint16_t             cell = 64;
    uint16_t             nx = 0, ny = 0;
    float                orgX = 0.f, orgY = 0.f;
    uint32_t             tryMs = 0;   // Drossel fuer Fehlversuche
    std::vector<uint8_t> counts;      // nx*ny (nF<<4 | nW)
    std::vector<uint8_t> payload;     // Zell-Records
    std::vector<uint32_t> ofs;        // Offset je Zelle in payload
};
CollGrid g_coll;

inline uint16_t RdU16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return v; }
inline int16_t  RdI16(const uint8_t* p) { int16_t v;  memcpy(&v, p, 2); return v; }
inline float    RdF32(const uint8_t* p) { float v;    memcpy(&v, p, 4); return v; }

#ifdef _WIN32
// RCDATA aus der eigenen EXE - identische Regel wie RadarMap: rc.exe (v145)
// speichert String-Namen MIT Anfuehrungszeichen und in Grossschrift.
const char* EmbeddedAsset(const std::string& name, DWORD& outSize) {
    char key[136];
    const size_t n = name.size();
    if (n == 0 || n + 3 > sizeof(key)) return nullptr;
    key[0] = '"';
    for (size_t i = 0; i < n; ++i) key[1 + i] = (char)toupper((unsigned char)name[i]);
    key[1 + n] = '"';
    key[2 + n] = '\0';
    HRSRC hRes = FindResourceA(nullptr, key, MAKEINTRESOURCEA(10)); // RT_RCDATA
    if (!hRes) return nullptr;
    HGLOBAL hGlob = LoadResource(nullptr, hRes);
    if (!hGlob) return nullptr;
    const DWORD size = SizeofResource(nullptr, hRes);
    const char* data = (const char*)LockResource(hGlob);
    if (!data || size == 0) return nullptr;
    outSize = size;
    return data;
}
#endif

std::string ExeDir() {
#ifdef _WIN32
    char buf[MAX_PATH]{};
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    std::string p(buf);
    size_t slash = p.find_last_of("\\/");
    if (slash == std::string::npos) return std::string("./");
    p.resize(slash + 1);
    return p;
#else
    return OwO_ExeDir(); // mit trailing '/'
#endif
}

bool ReadFileBytes(const std::string& path, std::string& out) {
    FILE* f = nullptr;
#ifdef _WIN32
    if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) return false;
#else
    f = fopen(path.c_str(), "rb");
    if (!f) return false;
#endif
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 8 * 1024 * 1024) { fclose(f); return false; }
    out.resize((size_t)sz);
    size_t rd = fread(&out[0], 1, (size_t)sz, f);
    fclose(f);
    out.resize(rd);
    return rd != 0;
}

// Asset laden: erst eingebettet (Windows), dann Datei neben der EXE (collision/).
bool ReadAsset(const std::string& resName, const std::string& filePath,
               std::string& out, bool* embedded) {
#ifdef _WIN32
    DWORD sz = 0;
    if (const char* p = EmbeddedAsset(resName, sz)) {
        out.assign(p, (size_t)sz);
        if (embedded) *embedded = true;
        return true;
    }
#endif
    if (embedded) *embedded = false;
    return ReadFileBytes(filePath, out);
}

// Binaerformat parsen und ins CollGrid uebernehmen.
bool ParseGrid(const std::string& bytes, const std::string& mapName) {
    const uint8_t* p = (const uint8_t*)bytes.data();
    const size_t sz = bytes.size();
    if (sz < 30) return false;
    if (p[0] != 'O' || p[1] != 'W' || p[2] != 'C' || p[3] != 'L') return false;
    if (RdU16(p + 4) < 1) return false;               // Version >= 1 akzeptieren
    const uint16_t cell = RdU16(p + 6);
    const uint16_t nx = RdU16(p + 8);
    const uint16_t ny = RdU16(p + 10);
    const float orgX = RdF32(p + 14);
    const float orgY = RdF32(p + 18);
    if (cell < 8 || nx == 0 || ny == 0 || nx > 2048 || ny > 2048) return false;
    const size_t nCells = (size_t)nx * ny;
    if (sz < 30 + nCells) return false;

    std::vector<uint8_t> counts(nCells);
    memcpy(counts.data(), p + 30, nCells);

    std::vector<uint32_t> ofs(nCells);
    std::vector<uint8_t>  payload;
    payload.reserve(sz - 30 - nCells);
    size_t walk = 0;
    for (size_t i = 0; i < nCells; ++i) {
        const uint8_t n = counts[i];
        const int nF = n >> 4;
        const int nW = n & 0x0F;
        if (walk > sz - 30 - nCells) return false;
        ofs[i] = (uint32_t)walk;
        size_t rec = 2 + (size_t)nF * 2;              // nF-Byte + Floors + nW-Byte
        if (nW > 0) rec += 1 + (size_t)nW * 4;        // Maske + Intervalle
        if (30 + nCells + walk + rec > sz) return false;
        walk += rec;
    }
    payload.assign(p + 30 + nCells, p + 30 + nCells + walk);

    CollGrid g;
    g.name    = mapName;
    g.ok      = true;
    g.cell    = cell;
    g.nx      = nx;
    g.ny      = ny;
    g.orgX    = orgX;
    g.orgY    = orgY;
    g.counts.swap(counts);
    g.payload.swap(payload);
    g.ofs.swap(ofs);
    g_coll = std::move(g);
    return true;
}

} // namespace

namespace MapCollision {

bool EnsureLoaded(const char* mapName) {
    std::string map = mapName ? mapName : "";
    const size_t slash = map.find_last_of('/');
    if (slash != std::string::npos) map = map.substr(slash + 1);
    if (map.empty()) return false;

    const bool newMap = (g_coll.name != map);
    if (newMap) {
        g_coll = CollGrid{};
        g_coll.name = map;
        printf("[coll] Map gewechselt: %s\n", map.c_str());
    }
    if (g_coll.ok) return true;

    const uint32_t now = (uint32_t)GetTickCount();
    if (g_coll.tryMs != 0 && now - g_coll.tryMs < 5000) return false;
    g_coll.tryMs = now ? now : 1;

    const std::string resName  = "coll_" + map + ".bin";
    const std::string filePath = ExeDir() + "collision/" + map + ".bin";
    std::string bytes;
    bool emb = false;
    const bool have = ReadAsset(resName, filePath, bytes, &emb);
    // ReadAsset kann das Grid direkt setzen (Name wird in ParseGrid gesetzt).
    const bool parsed = have && ParseGrid(bytes, map);
    if (parsed) {
        printf("[coll] %s geladen (%ux%u Zellen @%uu, %zu B, %s)\n",
               map.c_str(), (unsigned)g_coll.nx, (unsigned)g_coll.ny,
               (unsigned)g_coll.cell, g_coll.payload.size(),
               emb ? "embedded" : "Datei");
        return true;
    }
    if (newMap)
        printf("[coll] %s: keine Kollisionsdaten (weder eingebettet noch collision/%s.bin)\n",
               map.c_str(), map.c_str());
    return false;
}

bool Ready() { return g_coll.ok; }
const char* MapName() { return g_coll.name.c_str(); }
int CellCount() { return (int)((size_t)g_coll.nx * g_coll.ny); }
int PayloadBytes() { return (int)g_coll.payload.size(); }

bool FloorAt(float x, float y, float aboveZ, float& outZ) {
    if (!g_coll.ok) return false;
    const float inv = 1.f / (float)g_coll.cell;
    const int c = (int)floorf((x - g_coll.orgX) * inv);
    const int r = (int)floorf((y - g_coll.orgY) * inv);
    if ((unsigned)c >= g_coll.nx || (unsigned)r >= g_coll.ny) return false;
    const size_t ci = (size_t)r * g_coll.nx + c;
    const int nF = g_coll.counts[ci] >> 4;
    if (nF == 0) return false;
    const uint8_t* rec = g_coll.payload.data() + g_coll.ofs[ci] + 1; // hinter nF-Byte
    const float lim = aboveZ + 2.f;
    float best = -1e9f;
    bool found = false;
    for (int k = 0; k < nF; ++k) {
        const float z = (float)RdI16(rec + k * 2);
        if (z <= lim && z > best) { best = z; found = true; }
    }
    if (found) outZ = best;
    return found;
}

// Punkt-in-Wand (2.5D, gleiche Unterzellen-/Intervall-Logik wie WallHit).
bool PointInWall(float x, float y, float z) {
    if (!g_coll.ok) return false;
    const float inv = 1.f / (float)g_coll.cell;
    const float subInv = 4.f * inv;
    const int c = (int)floorf((x - g_coll.orgX) * inv);
    const int r = (int)floorf((y - g_coll.orgY) * inv);
    if ((unsigned)c >= g_coll.nx || (unsigned)r >= g_coll.ny) return false;
    const size_t ci = (size_t)r * g_coll.nx + c;
    const uint8_t cnt = g_coll.counts[ci];
    const int nW = cnt & 0x0F;
    if (nW == 0) return false;
    const int nF = cnt >> 4;
    const uint8_t* rec = g_coll.payload.data() + g_coll.ofs[ci];
    rec += 1 + (size_t)nF * 2 + 1;  // nF-Byte + Floors + nW-Byte -> Maske
    const uint8_t mask = *rec++;
    const int sx = (int)floorf((x - g_coll.orgX) * subInv) & 3;
    const int sy = (int)floorf((y - g_coll.orgY) * subInv) & 3;
    if (!(mask & (1 << ((sy << 2) | sx)))) return false;
    for (int w = 0; w < nW; ++w) {
        const float z0 = (float)RdI16(rec + w * 4);
        const float z1 = (float)RdI16(rec + w * 4 + 2);
        if (z >= z0 && z <= z1) return true;
    }
    return false;
}

bool WallHit(const Vector3& prev, const Vector3& p, float& outZ) {
    if (!g_coll.ok) return false;
    const float dx = p.x - prev.x, dy = p.y - prev.y, dz = p.z - prev.z;
    // Horizontale Geschwindigkeit (Sim-Schritt = 1/64s): ruhende Nades
    // (< ~40 u/s) werden nicht geprueft (Phantomschutz am Wandfuss).
    const float hsp2 = dx * dx + dy * dy;
    if (hsp2 * (64.f * 64.f) < 40.f * 40.f) return false;

    const float inv = 1.f / (float)g_coll.cell;
    const float subInv = 4.f * inv; // Unterzelle = cell/4 (16u)
    for (int k = 1; k <= 6; ++k) {
        const float f = (float)k / 6.f;
        const float x = prev.x + dx * f;
        const float y = prev.y + dy * f;
        const float z = prev.z + dz * f;
        const int c = (int)floorf((x - g_coll.orgX) * inv);
        const int r = (int)floorf((y - g_coll.orgY) * inv);
        if ((unsigned)c >= g_coll.nx || (unsigned)r >= g_coll.ny) continue;
        const size_t ci = (size_t)r * g_coll.nx + c;
        const uint8_t cnt = g_coll.counts[ci];
        const int nF = cnt >> 4;
        const int nW = cnt & 0x0F;
        if (nW == 0) continue;
        const uint8_t* rec = g_coll.payload.data() + g_coll.ofs[ci];
        rec += 1 + (size_t)nF * 2 + 1;  // nF-Byte + Floors + nW-Byte -> Maske
        const uint8_t mask = *rec++;    // Unterzellen-Maske
        // Unterzellen-Index (auch fuer negative Koordinaten korrekt)
        const int sx = (int)floorf((x - g_coll.orgX) * subInv) & 3;
        const int sy = (int)floorf((y - g_coll.orgY) * subInv) & 3;
        if (!(mask & (1 << ((sy << 2) | sx)))) continue;
        for (int w = 0; w < nW; ++w) {
            const float z0 = (float)RdI16(rec + w * 4);
            const float z1 = (float)RdI16(rec + w * 4 + 2);
            if (z > z0 + 2.0f && z < z1 - 2.5f) { outZ = z; return true; }
        }
    }
    return false;
}

// ── Wand-Entrance-Trace (Throw-Preview-Fix, 24.10.2026) ─────────────────────
// 1u-Feinmarsch + Halbbisektion (Finale ~0.015u) fuer die ERSTE Auf-Fläche
// zwischen prev (frei) und dort (in Wand). Danach je Achse die Sicherheit,
// WELCHE Unterzellengrenze im Segment-Fenster f0..f1 gekreuzt wurde:
//   X-Face gekreuzt  → Normale −dir.x  (auch gegen Bewegung gestestet)
//   Y-Face gekreuzt  → Normale −dir.y
//   nichts gekreuzt  → Eintritt über die z-Grenze des Bands (Wandkante von
//                      oben/unten) → Normale ∓z (Wandkopf so behandelbar).
// outPos = AUF der Berührungsgrenze; prev selbst im Band = false (Freigabe).
bool TraceWall(const Vector3& prev, const Vector3& p, Vector3& outPos, Vector3& outNormal) {
    if (!g_coll.ok) return false;
    const float dx = p.x - prev.x, dy = p.y - prev.y, dz = p.z - prev.z;
    const float len = sqrtf(dx * dx + dy * dy + dz * dz);
    if (len <= 1e-5f) return false;

    // Langsame horizontale Bewegung (< ~10 u/s, Roll-Nahbereich am Wandfuss)
    // erzeugt keinen Wand-Bounce — REIN senkrechte Bewegung aber schon:
    // Fallen auf eine Wandkante/-top muss als z-Face-Eintritt meldbar sein.
    const float h = sqrtf(dx * dx + dy * dy);
    if (h > 1e-4f && h * 64.f < 10.f) return false;

    // Wer bereits im Wandband steht, kann hier nichts Sinnvolles prallen —
    // retrospektiv wird freigegeben (Wurf nahe Wand, Reflexion am Face).
    if (PointInWall(prev.x, prev.y, prev.z)) return false;

    const int steps0 = (int)ceilf(len * 1.f);          // ~1u Rasterabstand
    int steps = steps0 < 1 ? 1 : steps0;
    if (steps > 32) steps = 32;
    const float sInv = 1.f / (float)steps;

    float fWall = -1.f;
    for (int i = 1; i <= steps; ++i) {
        const float f = (float)i * sInv;
        const float x = prev.x + dx * f;
        const float y = prev.y + dy * f;
        const float z = prev.z + dz * f;
        if (!PointInWall(x, y, z)) continue;
        // Halbbereich f0 (frei) .. f1 (Wand) verfeinern → f0 = letzte freie St.
        float f0 = f - sInv;
        float f1 = f;
        for (int k = 0; k < 6; ++k) {
            const float fm = 0.5f * (f0 + f1);
            if (PointInWall(prev.x + dx * fm, prev.y + dy * fm, prev.z + dz * fm))
                f1 = fm;
            else
                f0 = fm;
        }
        fWall = f1;
        break;
    }
    if (fWall < 0.f) return false;                    // Segment bleibt frei

    // Welche Unterzellengrenze wurde im Fenster [f0-ε, fWall+ε] gekreuzt?
    const int sub = (int)g_coll.cell >> 2;             // 16u Unterzelle
    const int sxA = (int)floorf((prev.x - g_coll.orgX) / (float)sub);
    const int syA = (int)floorf((prev.y - g_coll.orgY) / (float)sub);
    const int sxB = (int)floorf((p.x    - g_coll.orgX) / (float)sub);
    const int syB = (int)floorf((p.y    - g_coll.orgY) / (float)sub);

    float first = -1.f;
    Vector3 n{};
    // X-Unterzellengrenze gekreuzt? Face liegt je Bewegungsrichtung vor/nach sxA.
    if (sxA != sxB && fabsf(dx) > 1e-6f) {
        const float bx = dx > 0.f
            ? g_coll.orgX + (float)(sxA + 1) * (float)sub
            : g_coll.orgX + (float)sxA * (float)sub;
        const float t = (bx - prev.x) / dx;
        if (t > (fWall - 0.25f) && t <= fWall + 0.05f) {
            first = t;
            n = { dx > 0.f ? -1.f : 1.f, 0.f, 0.f };
        }
    }
    // sonst Y-Unterzellengrenze
    if (first < 0.f && syA != syB && fabsf(dy) > 1e-6f) {
        const float by = dy > 0.f
            ? g_coll.orgY + (float)(syA + 1) * (float)sub
            : g_coll.orgY + (float)syA * (float)sub;
        const float t = (by - prev.y) / dy;
        if (t > (fWall - 0.25f) && t <= fWall + 0.05f) {
            first = t;
            n = { 0.f, dy > 0.f ? -1.f : 1.f, 0.f };
        }
    }
    if (first < 0.f) {
        // Kein XY-Face im Fenster: Eintritt über die z-Grenze (von oben/unten
        // auf das Band gefallen) → Normale ∓z je Bewegungsrichtung (Wandkopf).
        first = fWall;
        n = { 0.f, 0.f, dz >= 0.f ? -1.f : 1.f };
    }
    outPos = { prev.x + dx * first, prev.y + dy * first, prev.z + dz * first };
    outNormal = n;
    return true;
}

} // namespace MapCollision
