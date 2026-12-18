#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// features/MouseSmooth.h — „Smooth Aim": eigener Maus-Input als weiche Fade-
// Kurve (Raw-Input-Senke + SendInput-Gegenkorrektur/Tail; siehe .cpp).
// ─────────────────────────────────────────────────────────────────────────────

// Startet die Raw-Input-Senke + den 1-ms-Fade-Loop (laeuft bis g_stopThread).
void MouseSmoothThread();

// Zustand einer PHYSISCHEN Maustaste (VK_LBUTTON/RBUTTON/MBUTTON/XBUTTON1/2)
// aus der Raw-Input-Senke. Fokusunabhaengig und — anders als
// GetAsyncKeyState — fuer die Seitentasten belastbar, waehrend das Spiel
// Raw-Input haelt. false fuer alle anderen VKs.
bool RawMouseButtonDown(int vk);

// Tastenzustand fuer Feature-Hotkeys: physische Maustasten aus der Raw-Senke,
// alles andere ueber GetAsyncKeyState. Fokusunabhaengig fuer die Seitentasten.
bool GameKeyDown(int vk);
