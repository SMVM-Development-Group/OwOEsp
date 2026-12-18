// Standalone UI preview â€” shows the modular menu (ui/) without CS2.
// Run OwOEspPreview.exe -> menu opens on INSERT, ESC exits.
#include "pch.h"
#include "ui/Menu.h"
#include "ui/MenuShared.h"
#include "ui/MenuAssets.h"
#include "features/ESP.h"
#include "core/Config.h"
#include "core/Globals.h"

#ifdef _WIN32

// â”€â”€ D3D11 plumbing â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
static ID3D11Device*           g_dev    = nullptr;
static ID3D11DeviceContext*    g_ctx    = nullptr;
static IDXGISwapChain*         g_swap   = nullptr;
static ID3D11RenderTargetView* g_rtv    = nullptr;
static HWND                    g_hwnd   = nullptr;
static int                     g_prevW   = 1440;
static int                     g_prevH   = 960;

extern LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) return 0;
    switch (msg) {
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

static bool CreateDeviceD3D() {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = g_prevW;
    sd.BufferDesc.Height = g_prevH;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = g_hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2,
        D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, nullptr, &g_ctx);
    if (FAILED(hr)) return false;

    ID3D11Texture2D* back = nullptr;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&back));
    g_dev->CreateRenderTargetView(back, nullptr, &g_rtv);
    back->Release();
    return g_rtv != nullptr;
}

static void CleanupDeviceD3D() {
    if (g_rtv)  { g_rtv->Release();  g_rtv  = nullptr; }
    if (g_swap) { g_swap->Release(); g_swap = nullptr; }
    if (g_ctx)  { g_ctx->Release();  g_ctx  = nullptr; }
    if (g_dev)  { g_dev->Release();  g_dev  = nullptr; }
}

// Ganzkarten-Radar braucht die eingebetteten Map-Assets aus der Overlay-EXE.
// Die Demo nutzt nur den lokalen Relativ-Radar, deshalb hier ein Stub.
bool RadarMapDrawFull(const GameCache&, float, float, float) { return false; }

// ── HUD-Demo ─────────────────────────────────────────────────────────────────
// Synthetischer Snapshot, damit die Overlay-Widgets ohne laufendes CS2
// sichtbar werden: Watermark, Bomben-Timer (alle drei Zustaende im Wechsel),
// Item-Pillen, Zuschauer-Liste und Radar. Die echten Draw-Funktionen aus
// features/ESP.cpp laufen unveraendert — geprueft wird das, was im Spiel
// gezeichnet wird, nicht eine Nachbildung.
static GameCache   s_hudCache;
static GroundCache s_hudGround;
static bool        s_hudDemo   = false;
static bool        s_hudDemoUsed = false;

static void PlacePlayer(int idx, float wx, float wy, const char* name,
                        int team, int hp, bool alive, bool visible) {
    PlayerData& p = s_hudCache.players[idx];
    p = PlayerData{};
    p.worldOrigin = { wx, wy, 0.f };
    p.health      = hp;
    p.team        = team;
    p.alive       = alive;
    p.visible     = visible;
    p.radarSpotted = visible;
    snprintf(p.name, sizeof(p.name), "%s", name);
    p.pawnAddr = 0x2000u + (uintptr_t)idx;
}

static void InitHudDemo() {
    s_hudCache  = GameCache{};
    s_hudGround = GroundCache{};

    // Kamera im Ursprung, Blick +X: clipW = x, clipX = -y, clipY = z.
    s_hudCache.vm.m[0][1] = -1.f;
    s_hudCache.vm.m[1][2] =  1.f;
    s_hudCache.vm.m[3][0] =  1.f;

    s_hudCache.valid        = true;
    s_hudCache.localTeam    = 2;
    s_hudCache.localPawnAddr = 0x1000;
    s_hudCache.localOrigin  = { 0.f, 0.f, 0.f };
    s_hudCache.localEyePos  = { 0.f, 0.f, 64.f };
    s_hudCache.localViewAngles = { 0.f, 0.f, 0.f };
    s_hudCache.stampMs      = GetTickCount();
    snprintf(s_hudCache.mapName, sizeof(s_hudCache.mapName), "%s", "de_dust2");

    PlacePlayer(0,  520.f, -180.f, "yuki",     3, 100, true,  true);
    PlacePlayer(1,  640.f,  150.f, "aleksandr", 3,  74, true,  false);
    PlacePlayer(2,  900.f,  -40.f, "marco",    3, 100, true,  true);
    PlacePlayer(3,  380.f,   60.f, "sven",     2,  38, true,  false);
    PlacePlayer(4,  700.f, -260.f, "dmitri",   3,   0, false, false);
    PlacePlayer(5,  700.f,  240.f, "kenji",    3,   0, false, false);
    PlacePlayer(6,  560.f,  -90.f, "ines",     2,   0, false, false);
    s_hudCache.playerCount = 7;

    s_hudCache.players[4].specPawn = s_hudCache.localPawnAddr; s_hudCache.players[4].specMode = 2;
    s_hudCache.players[5].specPawn = s_hudCache.localPawnAddr; s_hudCache.players[5].specMode = 3;
    s_hudCache.players[6].specPawn = s_hudCache.localPawnAddr; s_hudCache.players[6].specMode = 4;

    struct DemoItem { float sx, sy; float distU; int type; const char* name; };
    const DemoItem items[] = {
        { 470.f, 640.f,  520.f, 0, "AK-47" },
        { 760.f, 690.f,  930.f, 0, "AWP"   },
        { 610.f, 600.f,  760.f, 1, "C4"    },
        { 330.f, 700.f,  380.f, 2, "SMOKE" },
    };
    s_hudGround.count = (int)(sizeof(items) / sizeof(items[0]));
    s_hudGround.valid = true;
    for (int i = 0; i < s_hudGround.count; i++) {
        GroundItem& it = s_hudGround.items[i];
        it.screen  = { items[i].sx, items[i].sy };
        it.onScreen = true;
        it.type    = items[i].type;
        it.slot    = i;
        it.entAddr = 0x3000u + (uintptr_t)i;
        it.origin  = { items[i].distU, 0.f, 0.f };
        snprintf(it.name, sizeof(it.name), "%s", items[i].name);
    }
}

// Drei Bomben-Zustaende im 12-s-Wechsel: Countdown -> Defusing -> Zu spaet.
static void HudDemoBomb() {
    const float t = fmodf((float)ImGui::GetTime(), 12.f);
    BombData& b = s_hudCache.bomb;
    b = BombData{};
    b.active      = true;
    b.timerLength = 40.f;
    b.blowTime    = 1000.f;
    b.bombSite    = 0;
    b.defuserKnown = true;
    b.defuserHasKit = true;
    b.defuseLength  = 5.f;

    float remain = 18.f, defRem = 0.f;
    if (t < 4.f) {
        remain = 18.f;
    } else if (t < 8.f) {
        remain = 12.6f;
        defRem = 3.2f;
        b.beingDefused = true;
    } else {
        remain = 4.2f;
        defRem = 9.8f;
        b.beingDefused = true;
    }
    b.curTime = b.blowTime - remain;
    if (b.beingDefused) b.defuseCountDown = b.curTime + defRem;
}

static void RenderHudDemo(int w, int h) {
    HudDemoBomb();
    DrawESP(s_hudCache, w, h);
    DrawItemESP(s_hudGround, &s_hudCache, w, h);
    DrawSpecList(s_hudCache, w);
    if (g_cfg.bombTimer) DrawBombTimer(s_hudCache.bomb, w, h);
    if (g_cfg.radarEnable) DrawRadar(s_hudCache, w, h);
}


// â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
int APIENTRY wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    g_menuOpen = true; // Preview startet mit offenem Menue
    const bool wantHudDemo = wcsstr(GetCommandLineW(), L"--hud") != nullptr;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"OwOEspPreview";
    RegisterClassExW(&wc);
    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"OwOEsp - UI Preview (INSERT = Menue, ESC = Ende)",
                             WS_OVERLAPPEDWINDOW, 200, 100, g_prevW, g_prevH, nullptr, nullptr, inst, nullptr);
    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);

    if (!CreateDeviceD3D()) { MessageBoxA(g_hwnd, "D3D11 Fehler!", "Preview", MB_ICONERROR); return 1; }
    g_d3dDev = g_dev; // HUD-Demo laedt Item-Icons ueber dieselbe Device

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    InitMenu(g_dev);                 // style + fonts + assets (before backend init)
    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);

    LoadConfig();
    printf("[*] Preview: INSERT = Menue offen/zu, H = HUD-Demo, ESC = Ende\n");

    auto enableHudDemo = []() {
        InitHudDemo();
        g_cfg.enabled       = true;
        g_cfg.box           = true;
        g_cfg.health        = true;
        g_cfg.name          = true;
        g_cfg.espDistance   = true;
        g_cfg.showWeapon    = true;
        g_cfg.itemEsp       = true;
        g_cfg.itemEspBomb   = true;
        g_cfg.itemEspWeapons = true;
        g_cfg.itemEspUtil   = true;
        g_cfg.specListEnable = true;
        g_cfg.bombTimer     = true;
        g_cfg.radarEnable   = true;
        g_cfg.radarUseRealPos = false;
        g_cfg.radarFull     = false;
        g_cfg.radarShowEnemies = true;
        g_cfg.radarShowTeam    = true;
        g_cfg.radarShape    = 0;
        g_cfg.radarSize     = 210.f;
        g_cfg.radarPosX     = (float)g_prevW - 240.f;
        g_cfg.radarPosY     = (float)g_prevH - 240.f;
        s_hudDemo = true;
        s_hudDemoUsed = true;
    };
    if (wantHudDemo) { g_menuOpen = false; enableHudDemo(); }

    // Preview-Argumente: --cat N / --mod N / --view N waehlen direkt.
    {
        int wantCat = -1, wantMod = -1, wantView = -1;
        const wchar_t* cmd = GetCommandLineW();
        if (const wchar_t* p = wcsstr(cmd, L"--cat "))
            wantCat = _wtoi(p + 6);
        if (const wchar_t* p = wcsstr(cmd, L"--mod "))
            wantMod = _wtoi(p + 6);
        if (const wchar_t* p = wcsstr(cmd, L"--view "))
            wantView = _wtoi(p + 7);
        if (wantCat >= 0) PreviewSelectCategory(wantCat);
        if (wantMod >= 0) PreviewSelectModule(wantMod);
        if (wantView >= 0) PreviewSelectView(wantView);
    }

    bool running = true;
    while (running) {
        MSG msg;
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) running = false;
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        if (!running) break;

        ImGui_ImplWin32_NewFrame();
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();

        if (ImGui::IsKeyPressed(ImGuiKey_Insert)) g_menuOpen = !g_menuOpen;
        if (ImGui::IsKeyPressed(ImGuiKey_H)) {
            if (!s_hudDemo) enableHudDemo();
            else s_hudDemo = false;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) running = false;

        if (s_hudDemo) RenderHudDemo(g_prevW, g_prevH);
        else if (g_menuOpen) RenderMenu();

        ImGui::Render();
        float clear[4] = { 0.10f, 0.10f, 0.12f, 1.f };
        if (s_hudDemo) { clear[0] = 0.063f; clear[1] = 0.063f; clear[2] = 0.071f; } // #101012
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_ctx->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_swap->Present(1, 0);
    }

    if (!s_hudDemoUsed) SaveConfig();
    ReleaseMenuAssets();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDeviceD3D();
    DestroyWindow(g_hwnd);
    CoUninitialize();
    return 0;
}

#else // ── Linux: GLFW + OpenGL3 ──────────────────────────────────────────────
#include <GLFW/glfw3.h>
#include <GL/gl.h>
#include "imgui/backends/imgui_impl_glfw.h"
#include "imgui/backends/imgui_impl_opengl3.h"

int main() {
    g_menuOpen = true;

    if (!glfwInit()) {
        fprintf(stderr, "[Preview] glfwInit fehlgeschlagen\n");
        return 1;
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    GLFWwindow* win = glfwCreateWindow(1440, 960,
        "OwOEsp - UI Preview (INSERT = Menue, ESC = Ende)", nullptr, nullptr);
    if (!win) {
        fprintf(stderr, "[Preview] Fenster fehlgeschlagen\n");
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(win);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui_ImplGlfw_InitForOpenGL(win, true);
    ImGui_ImplOpenGL3_Init("#version 130");
    InitMenu(); // style + fonts + assets (Kontext ist current)

    LoadConfig();
    printf("[*] Preview: INSERT = Menue offen/zu, ESC = Ende\n");

    bool running = true;
    while (running) {
        if (glfwWindowShouldClose(win)) running = false;
        glfwPollEvents();

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        if (ImGui::IsKeyPressed(ImGuiKey_Insert)) g_menuOpen = !g_menuOpen;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) running = false;

        if (g_menuOpen) RenderMenu();

        ImGui::Render();
        int w = 0, h = 0;
        glfwGetFramebufferSize(win, &w, &h);
        glViewport(0, 0, w, h);
        glClearColor(0.10f, 0.10f, 0.12f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(win);
    }

    SaveConfig();
    ReleaseMenuAssets();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    return 0;
}
#endif // _WIN32

