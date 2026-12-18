// ─────────────────────────────────────────────────────────────────────────────
// ui/Icons.cpp — Stroke-Geometrie im 24x24-Raster.
// Jeder Eintrag ist eine Liste aus M/L/C/A/E/S/O/R/D-Kommandos; gezeichnet wird
// über eine Polyline, damit Strichstärke = 1.75/24 * Icongröße exakt skaliert.
// ─────────────────────────────────────────────────────────────────────────────
#include "pch.h"
#include "Icons.h"

namespace ui {
namespace icons {

namespace {

struct Cmd {
    char  op;   // M L C A E S O R D
    float a, b, c, d, e, f;
};

// M/L: a,b = Punkt (L: Ziel).  C: a..f = x1,y1,x2,y2,x3,y3.
// A: a,b = Mitte, c = r, d,e = Grad von/bis.  E: a,b = Mitte, c,d = rx,ry,
// e,f = Grad von/bis.  S: a,b = p0, c,d = p1.  O: a,b = Mitte, c = r.
// R: a,b = min, c,d = w,h, e = r.  D: a,b = Mitte, c = r (gefüllt).
constexpr float kDeg = 3.14159265358979323846f / 180.f;

static const Cmd kGrid[] = {
    {'R', 3.f, 3.f, 7.f, 7.f, 1.f, 0.f},
    {'R', 14.f, 3.f, 7.f, 7.f, 1.f, 0.f},
    {'R', 3.f, 14.f, 7.f, 7.f, 1.f, 0.f},
    {'R', 14.f, 14.f, 7.f, 7.f, 1.f, 0.f},
};

static const Cmd kFrame[] = {
    {'R', 3.f, 3.f, 18.f, 18.f, 3.f, 0.f},
    {'S', 3.f, 9.f, 21.f, 9.f, 0.f, 0.f},
    {'S', 9.f, 9.f, 9.f, 21.f, 0.f, 0.f},
};

static const Cmd kCrosshair[] = {
    {'O', 12.f, 12.f, 6.2f, 0.f, 0.f, 0.f},
    {'S', 12.f, 0.9f, 12.f, 5.8f, 0.f, 0.f},
    {'S', 12.f, 18.2f, 12.f, 23.1f, 0.f, 0.f},
    {'S', 0.9f, 12.f, 5.8f, 12.f, 0.f, 0.f},
    {'S', 18.2f, 12.f, 23.1f, 12.f, 0.f, 0.f},
};

static const Cmd kTarget[] = {
    {'O', 12.f, 12.f, 10.f, 0.f, 0.f, 0.f},
    {'O', 12.f, 12.f, 6.f, 0.f, 0.f, 0.f},
    {'O', 12.f, 12.f, 2.f, 0.f, 0.f, 0.f},
};

static const Cmd kEye[] = {
    {'M', 2.5f, 12.f, 0.f, 0.f, 0.f, 0.f},
    {'E', 12.f, 12.f, 9.5f, 6.6f, 180.f, 360.f},
    {'E', 12.f, 12.f, 9.5f, 6.6f, 0.f, 180.f},
    {'O', 12.f, 12.f, 2.9f, 0.f, 0.f, 0.f},
};

static const Cmd kGlobe[] = {
    {'O', 12.f, 12.f, 8.6f, 0.f, 0.f, 0.f},
    {'S', 3.4f, 12.f, 20.6f, 12.f, 0.f, 0.f},
    {'M', 12.f, 3.4f, 0.f, 0.f, 0.f, 0.f},
    {'E', 12.f, 12.f, 4.2f, 8.6f, -90.f, 90.f},
    {'M', 12.f, 3.4f, 0.f, 0.f, 0.f, 0.f},
    {'E', 12.f, 12.f, 4.2f, 8.6f, 90.f, 270.f},
};

static const Cmd kMove[] = {
    {'S', 12.f, 2.4f, 12.f, 21.6f, 0.f, 0.f},
    {'S', 2.4f, 12.f, 21.6f, 12.f, 0.f, 0.f},
    {'S', 8.6f, 5.8f, 12.f, 2.4f, 0.f, 0.f},
    {'S', 12.f, 2.4f, 15.4f, 5.8f, 0.f, 0.f},
    {'S', 8.6f, 18.2f, 12.f, 21.6f, 0.f, 0.f},
    {'S', 12.f, 21.6f, 15.4f, 18.2f, 0.f, 0.f},
    {'S', 5.8f, 8.6f, 2.4f, 12.f, 0.f, 0.f},
    {'S', 2.4f, 12.f, 5.8f, 15.4f, 0.f, 0.f},
    {'S', 18.2f, 8.6f, 21.6f, 12.f, 0.f, 0.f},
    {'S', 21.6f, 12.f, 18.2f, 15.4f, 0.f, 0.f},
};

static const Cmd kBackpack[] = {
    {'R', 4.f, 10.f, 16.f, 12.f, 2.f, 0.f},
    {'M', 8.f, 6.f, 0.f, 0.f, 0.f, 0.f},
    {'E', 12.f, 6.f, 4.f, 4.f, 180.f, 360.f},
    {'S', 8.f, 6.f, 8.f, 9.5f, 0.f, 0.f},
    {'S', 16.f, 6.f, 16.f, 9.5f, 0.f, 0.f},
    {'S', 8.f, 10.f, 16.f, 10.f, 0.f, 0.f},
    {'S', 8.f, 18.f, 8.f, 14.f, 0.f, 0.f},
    {'S', 16.f, 18.f, 16.f, 14.f, 0.f, 0.f},
};

static const Cmd kSliders[] = {
    {'S', 21.f, 4.f, 14.f, 4.f, 0.f, 0.f},
    {'S', 10.f, 4.f, 3.f, 4.f, 0.f, 0.f},
    {'S', 21.f, 12.f, 12.f, 12.f, 0.f, 0.f},
    {'S', 8.f, 12.f, 3.f, 12.f, 0.f, 0.f},
    {'S', 21.f, 20.f, 16.f, 20.f, 0.f, 0.f},
    {'S', 12.f, 20.f, 3.f, 20.f, 0.f, 0.f},
    {'S', 14.f, 2.f, 14.f, 6.f, 0.f, 0.f},
    {'S', 8.f, 10.f, 8.f, 14.f, 0.f, 0.f},
    {'S', 16.f, 18.f, 16.f, 22.f, 0.f, 0.f},
};

static const Cmd kGear[] = {
    {'O', 12.f, 12.f, 7.2f, 0.f, 0.f, 0.f},
    {'O', 12.f, 12.f, 3.f, 0.f, 0.f, 0.f},
    {'S', 19.8f, 12.f, 21.4f, 12.f, 0.f, 0.f},
    {'S', 12.f, 19.8f, 12.f, 21.4f, 0.f, 0.f},
    {'S', 4.2f, 12.f, 2.6f, 12.f, 0.f, 0.f},
    {'S', 12.f, 4.2f, 12.f, 2.6f, 0.f, 0.f},
    {'S', 17.52f, 17.52f, 18.65f, 18.65f, 0.f, 0.f},
    {'S', 6.48f, 6.48f, 5.35f, 5.35f, 0.f, 0.f},
    {'S', 17.52f, 6.48f, 18.65f, 5.35f, 0.f, 0.f},
    {'S', 6.48f, 17.52f, 5.35f, 18.65f, 0.f, 0.f},
};

static const Cmd kSearch[] = {
    {'O', 11.f, 11.f, 7.2f, 0.f, 0.f, 0.f},
    {'S', 16.1f, 16.1f, 20.5f, 20.5f, 0.f, 0.f},
};

static const Cmd kFile[] = {
    {'R', 5.f, 3.f, 14.f, 18.f, 2.f, 0.f},
    {'S', 9.f, 9.f, 15.f, 9.f, 0.f, 0.f},
    {'S', 9.f, 13.f, 15.f, 13.f, 0.f, 0.f},
    {'S', 9.f, 17.f, 13.f, 17.f, 0.f, 0.f},
};

static const Cmd kActivity[] = {
    {'M', 2.f, 12.f, 0.f, 0.f, 0.f, 0.f},
    {'L', 6.f, 12.f, 0.f, 0.f, 0.f, 0.f},
    {'L', 9.f, 5.5f, 0.f, 0.f, 0.f, 0.f},
    {'L', 13.f, 18.5f, 0.f, 0.f, 0.f, 0.f},
    {'L', 16.f, 12.f, 0.f, 0.f, 0.f, 0.f},
    {'L', 22.f, 12.f, 0.f, 0.f, 0.f, 0.f},
};

static const Cmd kBomb[] = {
    {'O', 10.5f, 13.5f, 7.5f, 0.f, 0.f, 0.f},
    {'S', 15.4f, 8.6f, 18.f, 6.f, 0.f, 0.f},
    {'D', 19.2f, 4.8f, 1.3f, 0.f, 0.f, 0.f},
    {'S', 18.f, 1.6f, 18.f, 3.4f, 0.f, 0.f},
    {'S', 21.4f, 5.f, 23.f, 5.f, 0.f, 0.f},
};

static const Cmd kScissors[] = {
    {'O', 6.f, 6.f, 2.8f, 0.f, 0.f, 0.f},
    {'O', 6.f, 18.f, 2.8f, 0.f, 0.f, 0.f},
    {'S', 20.f, 4.f, 8.1f, 15.9f, 0.f, 0.f},
    {'S', 14.5f, 14.5f, 20.f, 20.f, 0.f, 0.f},
    {'S', 8.1f, 8.1f, 12.f, 12.f, 0.f, 0.f},
};

static const Cmd kSpark[] = {
    {'M', 12.f, 2.5f, 0.f, 0.f, 0.f, 0.f},
    {'L', 13.9f, 9.1f, 0.f, 0.f, 0.f, 0.f},
    {'L', 20.5f, 11.f, 0.f, 0.f, 0.f, 0.f},
    {'L', 13.9f, 12.9f, 0.f, 0.f, 0.f, 0.f},
    {'L', 12.f, 19.5f, 0.f, 0.f, 0.f, 0.f},
    {'L', 10.1f, 12.9f, 0.f, 0.f, 0.f, 0.f},
    {'L', 3.5f, 11.f, 0.f, 0.f, 0.f, 0.f},
    {'L', 10.1f, 9.1f, 0.f, 0.f, 0.f, 0.f},
    {'L', 12.f, 2.5f, 0.f, 0.f, 0.f, 0.f},
};

static const Cmd kKeyboard[] = {
    {'R', 2.f, 6.f, 20.f, 12.f, 2.5f, 0.f},
    {'S', 5.f, 10.f, 6.5f, 10.f, 0.f, 0.f},
    {'S', 8.5f, 10.f, 10.f, 10.f, 0.f, 0.f},
    {'S', 12.f, 10.f, 13.5f, 10.f, 0.f, 0.f},
    {'S', 15.5f, 10.f, 17.f, 10.f, 0.f, 0.f},
    {'S', 19.f, 10.f, 19.f, 10.f, 0.f, 0.f},
    {'S', 5.f, 13.5f, 6.5f, 13.5f, 0.f, 0.f},
    {'S', 8.5f, 13.5f, 10.f, 13.5f, 0.f, 0.f},
    {'S', 12.f, 13.5f, 13.5f, 13.5f, 0.f, 0.f},
    {'S', 15.5f, 13.5f, 17.f, 13.5f, 0.f, 0.f},
    {'S', 19.f, 13.5f, 19.f, 13.5f, 0.f, 0.f},
    {'S', 8.f, 16.8f, 16.f, 16.8f, 0.f, 0.f},
};

static const Cmd kGauge[] = {
    {'M', 3.f, 14.f, 0.f, 0.f, 0.f, 0.f},
    {'E', 12.f, 14.f, 9.f, 9.f, 180.f, 360.f},
    {'S', 12.f, 14.f, 16.6f, 8.4f, 0.f, 0.f},
    {'D', 12.f, 14.f, 1.f, 0.f, 0.f, 0.f},
};

static const Cmd kFlame[] = {
    {'M', 12.f, 22.f, 0.f, 0.f, 0.f, 0.f},
    {'C', 8.1f, 22.f, 5.f, 19.f, 5.f, 15.2f},
    {'C', 5.f, 12.6f, 6.4f, 10.8f, 8.f, 9.f},
    {'C', 8.2f, 11.f, 9.f, 12.4f, 10.4f, 13.f},
    {'C', 10.2f, 10.f, 11.f, 6.5f, 13.5f, 2.5f},
    {'C', 14.f, 6.f, 15.5f, 8.5f, 17.f, 10.5f},
    {'C', 18.4f, 12.4f, 19.f, 14.f, 19.f, 15.2f},
    {'C', 19.f, 19.f, 15.9f, 22.f, 12.f, 22.f},
};

static const Cmd kZap[] = {
    {'M', 13.f, 2.f, 0.f, 0.f, 0.f, 0.f},
    {'L', 3.f, 14.f, 0.f, 0.f, 0.f, 0.f},
    {'L', 12.f, 14.f, 0.f, 0.f, 0.f, 0.f},
    {'L', 11.f, 22.f, 0.f, 0.f, 0.f, 0.f},
    {'L', 21.f, 10.f, 0.f, 0.f, 0.f, 0.f},
    {'L', 12.f, 10.f, 0.f, 0.f, 0.f, 0.f},
    {'L', 13.f, 2.f, 0.f, 0.f, 0.f, 0.f},
};

static const Cmd kUsers[] = {
    {'O', 9.f, 7.f, 3.8f, 0.f, 0.f, 0.f},
    {'M', 2.f, 21.f, 0.f, 0.f, 0.f, 0.f},
    {'L', 2.f, 19.f, 0.f, 0.f, 0.f, 0.f},
    {'C', 2.f, 16.8f, 3.6f, 15.2f, 5.8f, 15.2f},
    {'L', 12.2f, 15.2f, 0.f, 0.f, 0.f, 0.f},
    {'C', 14.4f, 15.2f, 16.f, 16.8f, 16.f, 19.f},
    {'L', 16.f, 21.f, 0.f, 0.f, 0.f, 0.f},
    {'O', 18.f, 7.f, 3.2f, 0.f, 0.f, 0.f},
    {'M', 22.f, 21.f, 0.f, 0.f, 0.f, 0.f},
    {'L', 22.f, 19.f, 0.f, 0.f, 0.f, 0.f},
    {'C', 22.f, 17.2f, 20.9f, 15.7f, 19.3f, 15.3f},
};

static const Cmd kRadar[] = {
    {'O', 12.f, 12.f, 9.2f, 0.f, 0.f, 0.f},
    {'O', 12.f, 12.f, 4.2f, 0.f, 0.f, 0.f},
    {'S', 12.f, 12.f, 18.5f, 5.5f, 0.f, 0.f},
    {'D', 12.f, 12.f, 1.f, 0.f, 0.f, 0.f},
};

static const Cmd kBell[] = {
    {'M', 18.f, 9.f, 0.f, 0.f, 0.f, 0.f},
    {'C', 18.f, 5.7f, 15.3f, 3.f, 12.f, 3.f},
    {'C', 8.7f, 3.f, 6.f, 5.7f, 6.f, 9.f},
    {'C', 6.f, 15.5f, 3.f, 17.5f, 3.f, 17.5f},
    {'L', 21.f, 17.5f, 0.f, 0.f, 0.f, 0.f},
    {'C', 21.f, 17.5f, 18.f, 15.5f, 18.f, 9.f},
    {'S', 13.7f, 21.f, 13.3f, 21.9f, 0.f, 0.f},
    {'S', 10.3f, 21.f, 10.7f, 21.9f, 0.f, 0.f},
};

static const Cmd kShield[] = {
    {'M', 12.f, 2.5f, 0.f, 0.f, 0.f, 0.f},
    {'L', 20.f, 6.f, 0.f, 0.f, 0.f, 0.f},
    {'L', 20.f, 12.f, 0.f, 0.f, 0.f, 0.f},
    {'C', 20.f, 17.4f, 16.6f, 20.8f, 12.f, 22.f},
    {'C', 7.4f, 20.8f, 4.f, 17.4f, 4.f, 12.f},
    {'L', 4.f, 6.f, 0.f, 0.f, 0.f, 0.f},
    {'L', 12.f, 2.5f, 0.f, 0.f, 0.f, 0.f},
};

static const Cmd kClock[] = {
    {'O', 12.f, 12.f, 9.2f, 0.f, 0.f, 0.f},
    {'S', 12.f, 7.f, 12.f, 12.f, 0.f, 0.f},
    {'S', 12.f, 12.f, 16.f, 14.f, 0.f, 0.f},
};

const Cmd* Def(Id id, int& n) {
    switch (id) {
        case Grid:      n = IM_ARRAYSIZE(kGrid);      return kGrid;
        case Frame:     n = IM_ARRAYSIZE(kFrame);     return kFrame;
        case Crosshair: n = IM_ARRAYSIZE(kCrosshair); return kCrosshair;
        case Target:    n = IM_ARRAYSIZE(kTarget);    return kTarget;
        case Eye:       n = IM_ARRAYSIZE(kEye);       return kEye;
        case Globe:     n = IM_ARRAYSIZE(kGlobe);     return kGlobe;
        case Move:      n = IM_ARRAYSIZE(kMove);      return kMove;
        case Backpack:  n = IM_ARRAYSIZE(kBackpack);  return kBackpack;
        case Sliders:   n = IM_ARRAYSIZE(kSliders);   return kSliders;
        case Gear:      n = IM_ARRAYSIZE(kGear);      return kGear;
        case Search:    n = IM_ARRAYSIZE(kSearch);    return kSearch;
        case File:      n = IM_ARRAYSIZE(kFile);      return kFile;
        case Activity:  n = IM_ARRAYSIZE(kActivity);  return kActivity;
        case Bomb:      n = IM_ARRAYSIZE(kBomb);      return kBomb;
        case Scissors:  n = IM_ARRAYSIZE(kScissors);  return kScissors;
        case Spark:     n = IM_ARRAYSIZE(kSpark);     return kSpark;
        case Keyboard:  n = IM_ARRAYSIZE(kKeyboard);  return kKeyboard;
        case Gauge:     n = IM_ARRAYSIZE(kGauge);     return kGauge;
        case Flame:     n = IM_ARRAYSIZE(kFlame);     return kFlame;
        case Zap:       n = IM_ARRAYSIZE(kZap);       return kZap;
        case Users:     n = IM_ARRAYSIZE(kUsers);     return kUsers;
        case Radar:     n = IM_ARRAYSIZE(kRadar);     return kRadar;
        case Bell:      n = IM_ARRAYSIZE(kBell);      return kBell;
        case Shield:    n = IM_ARRAYSIZE(kShield);    return kShield;
        case Clock:     n = IM_ARRAYSIZE(kClock);     return kClock;
        default:        n = 0;                        return nullptr;
    }
}

constexpr int kMaxPts = 640;

}  // namespace

void Draw(ImDrawList* dl, Id id, const ImVec2& center, float size, ImU32 col,
          float thickness) {
    if (!dl || size <= 0.5f) return;
    int count = 0;
    const Cmd* cmd = Def(id, count);
    if (!cmd || count == 0) return;

    const float s = size / 24.f;
    const float th = thickness > 0.f ? thickness : ImMax(1.f, size * (1.75f / 24.f));

    auto P = [&](float x, float y) {
        return ImVec2(center.x + (x - 12.f) * s, center.y + (y - 12.f) * s);
    };

    ImVec2 pts[kMaxPts];
    int    np = 0;
    float  lx = 0.f, ly = 0.f;

    auto flush = [&]() {
        if (np >= 2) dl->AddPolyline(pts, np, col, ImDrawFlags_None, th);
        np = 0;
    };
    auto push = [&](float x, float y) {
        if (np < kMaxPts) pts[np++] = P(x, y);
    };

    for (int i = 0; i < count; ++i) {
        const Cmd& k = cmd[i];
        switch (k.op) {
            case 'M':
                flush();
                lx = k.a; ly = k.b;
                push(lx, ly);
                break;
            case 'L':
                lx = k.a; ly = k.b;
                push(lx, ly);
                break;
            case 'C': {
                const int seg = 18;
                const float x0 = lx, y0 = ly;
                for (int j = 1; j <= seg; ++j) {
                    const float t = (float)j / (float)seg;
                    const float u = 1.f - t;
                    const float bx = u * u * u * x0 + 3.f * u * u * t * k.a +
                                     3.f * u * t * t * k.c + t * t * t * k.e;
                    const float by = u * u * u * y0 + 3.f * u * u * t * k.b +
                                     3.f * u * t * t * k.d + t * t * t * k.f;
                    push(bx, by);
                }
                lx = k.e; ly = k.f;
                break;
            }
            case 'A': {
                const int seg = 28;
                for (int j = 0; j <= seg; ++j) {
                    const float a = (k.d + (k.e - k.d) * ((float)j / (float)seg)) * kDeg;
                    push(k.a + ImCos(a) * k.c, k.b + ImSin(a) * k.c);
                }
                lx = k.a + ImCos(k.e * kDeg) * k.c;
                ly = k.b + ImSin(k.e * kDeg) * k.c;
                break;
            }
            case 'E': {
                const int seg = 28;
                for (int j = 0; j <= seg; ++j) {
                    const float a = (k.e + (k.f - k.e) * ((float)j / (float)seg)) * kDeg;
                    push(k.a + ImCos(a) * k.c, k.b + ImSin(a) * k.d);
                }
                lx = k.a + ImCos(k.f * kDeg) * k.c;
                ly = k.b + ImSin(k.f * kDeg) * k.d;
                break;
            }
            case 'S':
                flush();
                dl->AddLine(P(k.a, k.b), P(k.c, k.d), col, th);
                lx = k.c; ly = k.d;
                break;
            case 'O':
                flush();
                dl->AddCircle(P(k.a, k.b), k.c * s, col, 0, th);
                break;
            case 'R': {
                flush();
                const ImVec2 p0 = P(k.a, k.b);
                const ImVec2 p1 = P(k.a + k.c, k.b + k.d);
                dl->AddRect(p0, p1, col, k.e * s, ImDrawFlags_None, th);
                break;
            }
            case 'D':
                flush();
                dl->AddCircleFilled(P(k.a, k.b), k.c * s, col, 12);
                break;
            default:
                break;
        }
    }
    flush();
}

}  // namespace icons
}  // namespace ui
