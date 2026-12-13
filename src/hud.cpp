#include "hud.hpp"

#include <Geode/loader/Log.hpp>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  define NOMINMAX
#  include <windows.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace hud {

std::atomic<bool>  inLevel{false};
std::atomic<bool>  paused{false};
std::atomic<bool>  visible{true};
std::atomic<float> levelTime{0.f};

Config config;
std::mutex configMutex;

std::string macroName;
std::vector<Note> notes;
std::mutex macroMutex;

#ifdef _WIN32

namespace {

constexpr wchar_t kWindowClass[] = L"GdStreamLaneWindow";
constexpr DWORD   kWdaExcludeFromCapture = 0x00000011u;
constexpr int     kLaneHeight = 420;   // px at 96 dpi
constexpr int     kPanelAlpha = 84;
constexpr int     kLevels = 12;        // brightness steps for notes

HWND  g_window     = nullptr;
HWND  g_gameWindow = nullptr;
HWND  g_tray       = nullptr;
bool  g_trayHidden = false;
int   g_ticks      = 0;

HDC     g_screenDC = nullptr;
HDC     g_maskDC   = nullptr;
HDC     g_outDC    = nullptr;
void*   g_maskBits = nullptr;
void*   g_outBits  = nullptr;
HBITMAP g_maskBmp  = nullptr;
HBITMAP g_outBmp   = nullptr;
HFONT   g_font     = nullptr;
HFONT   g_smallFont = nullptr;

HBRUSH g_p1[kLevels] = {};
HBRUSH g_p2[kLevels] = {};
HBRUSH g_neutral     = nullptr;   // full brightness white
HBRUSH g_neutralDim  = nullptr;   // border
HBRUSH g_glow        = nullptr;   // soft glow around the hit line
HPEN   g_nullPen     = nullptr;

int g_dpi    = 96;
int g_width  = 0;
int g_height = 0;

BOOL CALLBACK enumWindowsProc(HWND hwnd, LPARAM param) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    if (!IsWindowVisible(hwnd)) return TRUE;
    if (hwnd == g_window) return TRUE;

    wchar_t cls[128] = {};
    GetClassNameW(hwnd, cls, 128);
    if (wcscmp(cls, kWindowClass) == 0) return TRUE;

    RECT rc{};
    GetClientRect(hwnd, &rc);
    if (rc.right - rc.left < 320 || rc.bottom - rc.top < 240) return TRUE;

    *reinterpret_cast<HWND*>(param) = hwnd;
    return FALSE;
}

HWND findGameWindow() {
    HWND found = nullptr;
    EnumWindows(enumWindowsProc, reinterpret_cast<LPARAM>(&found));
    return found;
}

std::wstring widen(std::string const& utf8) {
    if (utf8.empty()) return L"";
    int size = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), (int)utf8.size(), nullptr, 0);
    if (size <= 0) return L"";
    std::wstring out((size_t)size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), (int)utf8.size(), out.data(), size);
    return out;
}

bool ensureBuffers(int width, int height) {
    if (g_maskDC && g_width == width && g_height == height) {
        return true;
    }

    if (g_maskDC) { DeleteDC(g_maskDC); g_maskDC = nullptr; }
    if (g_outDC)  { DeleteDC(g_outDC);  g_outDC = nullptr; }
    if (g_maskBmp) { DeleteObject(g_maskBmp); g_maskBmp = nullptr; }
    if (g_outBmp)  { DeleteObject(g_outBmp);  g_outBmp = nullptr; }

    g_width = width;
    g_height = height;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = width;
    bi.bmiHeader.biHeight      = -height;
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    g_maskDC = CreateCompatibleDC(g_screenDC);
    g_maskBmp = CreateDIBSection(g_maskDC, &bi, DIB_RGB_COLORS, &g_maskBits, nullptr, 0);
    if (!g_maskBmp) return false;
    SelectObject(g_maskDC, g_maskBmp);

    g_outDC = CreateCompatibleDC(g_screenDC);
    g_outBmp = CreateDIBSection(g_outDC, &bi, DIB_RGB_COLORS, &g_outBits, nullptr, 0);
    if (!g_outBmp) return false;
    SelectObject(g_outDC, g_outBmp);

    return true;
}

// R = player 1 coverage, G = player 2 coverage, B = neutral (text / lines).
void compose(Config const& cfg) {
    uint32_t* src = static_cast<uint32_t*>(g_maskBits);
    uint32_t* dst = static_cast<uint32_t*>(g_outBits);
    if (!src || !dst) return;

    int p1r = (cfg.color >> 16) & 0xFF, p1g = (cfg.color >> 8) & 0xFF, p1b = cfg.color & 0xFF;
    int p2r = (cfg.color2 >> 16) & 0xFF, p2g = (cfg.color2 >> 8) & 0xFF, p2b = cfg.color2 & 0xFF;
    int under = cfg.background ? kPanelAlpha : 0;

    for (int y = 0; y < g_height; ++y) {
        for (int x = 0; x < g_width; ++x) {
            int i = y * g_width + x;
            uint32_t px = src[i];
            int c1 = (int)((px >> 16) & 0xFF);
            int c2 = (int)((px >> 8) & 0xFF);
            int cn = (int)(px & 0xFF);

            int cov = std::max(c1, std::max(c2, cn));
            int alpha = cov + under * (255 - cov) / 255;
            if (alpha <= 0) {
                dst[i] = 0;
                continue;
            }

            uint32_t r = (uint32_t)((p1r * c1 + p2r * c2 + 255 * cn) / 255);
            uint32_t g = (uint32_t)((p1g * c1 + p2g * c2 + 255 * cn) / 255);
            uint32_t b = (uint32_t)((p1b * c1 + p2b * c2 + 255 * cn) / 255);

            r = std::min<uint32_t>(r, (uint32_t)alpha);
            g = std::min<uint32_t>(g, (uint32_t)alpha);
            b = std::min<uint32_t>(b, (uint32_t)alpha);

            dst[i] = ((uint32_t)alpha << 24) | (r << 16) | (g << 8) | b;
        }
    }
}

void paint(HWND game, Config const& cfg, std::string const& name, std::vector<Note> const& list, float now) {
    int margin = MulDiv(10, g_dpi, 96);
    int width  = MulDiv(cfg.laneWidth, g_dpi, 96);
    int height = MulDiv(kLaneHeight, g_dpi, 96);

    RECT client{};
    GetClientRect(game, &client);
    int clientW = client.right - client.left;
    int clientH = client.bottom - client.top;

    width  = std::max(MulDiv(90, g_dpi, 96), std::min(width, clientW / 3));
    height = std::max(MulDiv(200, g_dpi, 96), std::min(height, clientH - MulDiv(40, g_dpi, 96)));

    if (width <= 0 || height <= 0) {
        ShowWindow(g_window, SW_HIDE);
        return;
    }

    if (!ensureBuffers(width, height)) {
        return;
    }

    int pad    = MulDiv(10, g_dpi, 96);
    int hitY   = height - MulDiv(44, g_dpi, 96);
    int top    = MulDiv(26, g_dpi, 96);
    float span = std::max(0.4f, cfg.window);
    float pxPerSecond = (float)(hitY - top) / span;

    RECT full{0, 0, g_width, g_height};
    FillRect(g_maskDC, &full, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));

    // panel border
    SelectObject(g_maskDC, g_nullPen);
    FrameRect(g_maskDC, &full, g_neutralDim);

    // soft glow + hit line
    RECT glow{pad, hitY - MulDiv(4, g_dpi, 96), g_width - pad, hitY + MulDiv(4, g_dpi, 96)};
    FillRect(g_maskDC, &glow, g_glow);

    // flash when a click is happening right now
    float flash = 999.f;
    for (auto const& note : list) {
        float age = now - note.time;
        if (age >= 0.f && age < 0.07f) flash = std::min(flash, age);
    }

    RECT line{pad, hitY - 1, g_width - pad, hitY + 2};
    FillRect(g_maskDC, &line, g_neutral);

    if (flash < 0.07f) {
        RECT hot{pad, hitY - 2, g_width - pad, hitY + 3};
        FillRect(g_maskDC, &hot, g_p1[kLevels - 1]);
    }

    // macro name
    if (cfg.showName && !name.empty()) {
        SelectObject(g_maskDC, g_smallFont);
        SetBkMode(g_maskDC, TRANSPARENT);
        SetTextColor(g_maskDC, RGB(0, 0, 170));
        RECT box{pad, pad, g_width - pad, pad + MulDiv(20, g_dpi, 96)};
        auto wide = widen(name);
        DrawTextW(g_maskDC, wide.c_str(), (int)wide.size(), &box,
                  DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

    // notes
    SelectObject(g_maskDC, g_nullPen);
    int noteW = g_width - pad * 2;
    int noteH = MulDiv(7, g_dpi, 96);

    for (auto const& note : list) {
        float dt = note.time - now;
        if (dt < -0.06f || dt > span) continue;

        int y = hitY - (int)std::lround(dt * pxPerSecond);
        if (y < top - noteH || y > g_height) continue;

        float frac = std::min(1.f, std::max(0.f, dt / span));
        int index = (int)((1.f - frac) * (kLevels - 1));
        index = std::max(0, std::min(kLevels - 1, index));

        HBRUSH brush = note.player2 ? g_p2[index] : g_p1[index];
        SelectObject(g_maskDC, brush);

        int half = noteH / 2 + (note.player2 ? 0 : 1);
        RoundRect(g_maskDC, pad, y - half, pad + noteW, y + half,
                  MulDiv(8, g_dpi, 96), MulDiv(8, g_dpi, 96));
    }

    GdiFlush();
    compose(cfg);

    POINT origin{0, 0};
    ClientToScreen(game, &origin);

    int x = origin.x + (cfg.laneSide == 0 ? margin : clientW - g_width - margin);
    int y = origin.y + clientH - g_height - MulDiv(70, g_dpi, 96);

    BLENDFUNCTION blend{};
    blend.BlendOp             = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat         = AC_SRC_ALPHA;

    POINT dst{x, y};
    SIZE  size{g_width, g_height};
    POINT srcPt{0, 0};

    UpdateLayeredWindow(g_window, g_screenDC, &dst, &size, g_outDC, &srcPt, 0, &blend, ULW_ALPHA);
    ShowWindow(g_window, SW_SHOWNOACTIVATE);

    static bool logged = false;
    if (!logged) {
        logged = true;
        geode::log::info("Stream Lane: first paint {}x{} at {},{} ({} notes)", g_width, g_height, x, y, (int)list.size());
    }
}

// Borderless fullscreen looks wrong with a taskbar on top of it: hide it while
// a level is running and bring it back when we leave.
void updateTaskbar(bool hide) {
    if (!g_tray) {
        g_tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    }
    if (!g_tray) return;

    if (hide && !g_trayHidden) {
        ShowWindow(g_tray, SW_HIDE);
        g_trayHidden = true;
    } else if (!hide && g_trayHidden) {
        ShowWindow(g_tray, SW_SHOW);
        g_trayHidden = false;
    }
}

void tick() {
    if ((g_ticks++ % 60) == 0) {
        g_gameWindow = findGameWindow();
    }

    Config cfg;
    {
        std::lock_guard<std::mutex> lock(configMutex);
        cfg = config;
    }

    if (!g_gameWindow || (!inLevel.load() && !paused.load()) || !visible.load()) {
        ShowWindow(g_window, SW_HIDE);
        updateTaskbar(false);
        return;
    }

    updateTaskbar(cfg.borderless && cfg.hideTaskbar);

    // Fullscreen games can re-activate their own topmost window, pushing the
    // overlay behind it. Strip that flag from the game and re-assert our own
    // topmost window once a second: cheap and fixes the fullscreen case.
    if ((g_ticks % 30) == 0) {
        LONG ex = GetWindowLongW(g_gameWindow, GWL_EXSTYLE);
        if (ex & WS_EX_TOPMOST) {
            SetWindowLongW(g_gameWindow, GWL_EXSTYLE, ex & ~WS_EX_TOPMOST);
            SetWindowPos(g_gameWindow, HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

            static bool loggedOnce = false;
            if (!loggedOnce) {
                loggedOnce = true;
                geode::log::info("Stream Lane: removed WS_EX_TOPMOST from the game window");
            }
        }
        SetWindowPos(g_window, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    std::string name;
    std::vector<Note> list;
    {
        std::lock_guard<std::mutex> lock(macroMutex);
        name = macroName;
        list = notes;
    }

    if (list.empty()) {
        ShowWindow(g_window, SW_HIDE);
        return;
    }

    paint(g_gameWindow, cfg, name, list, levelTime.load());
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
        case WM_TIMER:
            tick();
            return 0;
        case WM_HOTKEY:
            visible.store(!visible.load());
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

void threadProc() {
    g_screenDC = GetDC(nullptr);
    g_dpi = GetDeviceCaps(g_screenDC, LOGPIXELSY);
    if (g_dpi <= 0) g_dpi = 96;

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = wndProc;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc)) {
        geode::log::error("Stream Lane: RegisterClassExW failed ({})", (int)GetLastError());
        return;
    }

    g_window = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kWindowClass, L"Stream Lane", WS_POPUP, 0, 0, 1, 1,
        nullptr, nullptr, wc.hInstance, nullptr
    );
    if (!g_window) {
        geode::log::error("Stream Lane: CreateWindowExW failed ({})", (int)GetLastError());
        return;
    }

    SetWindowDisplayAffinity(g_window, kWdaExcludeFromCapture);

    for (int i = 0; i < kLevels; ++i) {
        int level = 40 + i * 18;
        g_p1[i] = CreateSolidBrush(RGB(level, 0, 0));
        g_p2[i] = CreateSolidBrush(RGB(0, level, 0));
    }
    g_neutral    = CreateSolidBrush(RGB(0, 0, 255));
    g_neutralDim = CreateSolidBrush(RGB(0, 0, 70));
    g_glow       = CreateSolidBrush(RGB(0, 0, 55));
    g_nullPen    = static_cast<HPEN>(GetStockObject(NULL_PEN));

    g_font = CreateFontW(-MulDiv(20, g_dpi, 96), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    g_smallFont = CreateFontW(-MulDiv(14, g_dpi, 96), 0, 0, 0, FW_DONTCARE, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    RegisterHotKey(g_window, 1, MOD_CONTROL, VK_F8);
    SetTimer(g_window, 1, 33, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

} // namespace

void start() {
    std::thread(threadProc).detach();
}

void setMacro(std::string const& name, std::vector<Note> const& list) {
    std::lock_guard<std::mutex> lock(macroMutex);
    macroName = name;
    notes = list;
}

void applyBorderless() {
    HWND game = findGameWindow();
    if (!game) return;

    HMONITOR monitor = MonitorFromWindow(game, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(MONITORINFO);
    if (!GetMonitorInfoW(monitor, &info)) return;

    int width  = info.rcMonitor.right - info.rcMonitor.left;
    int height = info.rcMonitor.bottom - info.rcMonitor.top;

    SetWindowLongW(game, GWL_STYLE, WS_POPUP | WS_VISIBLE);
    SetWindowPos(game, HWND_TOP, info.rcMonitor.left, info.rcMonitor.top, width, height,
                 SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);

    geode::log::info("Stream Lane: borderless window {}x{} at {},{}",
        width, height, info.rcMonitor.left, info.rcMonitor.top);
}

#else

void start() {}
void setMacro(std::string const&, std::vector<Note> const&) {}
void applyBorderless() {}

#endif

} // namespace hud
