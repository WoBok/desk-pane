#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <string>
#include <vector>

#include "WebView2.h"
#include "overlay_js.h"

namespace {

constexpr UINT WM_TRAYICON       = WM_APP + 1;
constexpr UINT ID_TRAY_OPEN_SPOT = 1001;
constexpr UINT ID_TRAY_OPEN_FILE = 1002;
constexpr UINT ID_TRAY_LOCK      = 1003;
constexpr UINT ID_TRAY_AUTOSTART = 1004;
constexpr UINT ID_TRAY_HOME      = 1005;
constexpr UINT ID_TRAY_QUIT      = 1006;
constexpr UINT ID_TRAY_MON_BASE  = 1100;

constexpr int      HOTKEY_SPOTLIGHT       = 2001;
constexpr int      HOTKEY_LOCK            = 2002;
constexpr UINT_PTR TIMER_SLEEP            = 3001;
constexpr UINT_PTR TIMER_PILL_HIDE        = 3002;
constexpr UINT_PTR TIMER_PILL_WATCH       = 3003;
constexpr UINT_PTR TIMER_SNAPSHOT_CAPTURE = 3004;
constexpr UINT_PTR TIMER_SPLASH_HIDE      = 3005;
constexpr UINT_PTR TIMER_SPLASH_TIMEOUT   = 3006;
constexpr UINT_PTR TIMER_SNAPSHOT_PERIODIC = 3007;
constexpr UINT_PTR TIMER_PILL_ANIM         = 3008;

using PFN_CreateCoreWebView2EnvironmentWithOptions = HRESULT(STDAPICALLTYPE*)(
    PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*,
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);

struct MonitorEntry {
    int index = 0;
    bool isPrimary = false;
    RECT rcMonitor = {};
    RECT rcWork = {};
    std::wstring label;
};

struct PillButton {
    Gdiplus::RectF rect;
};

// Cached static paths (initialized once at startup)
std::wstring g_exeDir;
std::wstring g_appDataDir;
std::wstring g_configPath;
std::wstring g_welcomeUrl;
std::wstring g_snapshotPath;
std::wstring g_snapshotTmpPath;

// Core handles & COM pointers
HWND g_hwnd = nullptr;
HWND g_splashHwnd = nullptr;
HWND g_triggerHwnd = nullptr;
HWND g_pillHwnd = nullptr;
HINSTANCE g_hInst = nullptr;
ULONG_PTR g_gdiplusToken = 0;
ICoreWebView2Controller* g_controller = nullptr;
ICoreWebView2* g_webview = nullptr;
NOTIFYICONDATAW g_nid = {};

// Startup snapshot cache state (instant 0-flash first frame while live page refreshes behind)
HBITMAP g_snapshotBmp = nullptr;
int g_snapshotW = 0;
int g_snapshotH = 0;
bool g_hasLoadedOnce = false;
bool g_contentPainted = false;
bool g_showingOfflinePage = false;
DWORD g_lastCaptureTick = 0;

// Runtime state
bool g_locked = false;
bool g_autoMute = true;
bool g_lightGlass = false;
std::wstring g_sleepDelay = L"5000";
int g_sleepDelayMs = 5000; // -1 = never, 0 = instant, >0 = ms
std::wstring g_lastUrl;
std::wstring g_pillDomain = L"Desk Pane";
int g_monitorIndex = 0;
std::vector<MonitorEntry> g_monitors;

bool g_isSuspended = false;
bool g_sleepTimerActive = false;
DWORD g_unfocusedMs = 0;

// Native floating pill state (independent of webpage DOM -> 0% reload flicker)
bool g_pillVisible = false;
bool g_prefsOpen = false;
bool g_spotOpen = false;
bool g_pillTracking = false;
int  g_pillHover = -1;
int  g_pillPressed = -1;
int  g_pillW = 380;
int  g_pillH = 62;
float g_pillScale = 1.0f;
PillButton g_pillBtns[7];
HDC     g_pillMemDC = nullptr;
HBITMAP g_pillBmp = nullptr;
HGDIOBJ g_pillOldBmp = nullptr;
int     g_pillBufW = 0;
int     g_pillBufH = 0;
float   g_pillAnimVal = 0.0f;
float   g_pillAnimStart = 0.0f;
int     g_pillAnimDir = 0; // +1 entering, -1 exiting, 0 idle
DWORD   g_pillAnimStartTick = 0;
DWORD   g_pillAnimDurMs = 160;

// Forward declarations
void NavigateToInput(const std::wstring& raw);
void PickLocalHtmlFile();
void SetClickThroughLock(bool locked);
void PushStateToOverlay();
void SendOpenSpotlight(bool fromPill = false);
void TogglePrefsPopover();
void WakeWebView();
void UpdateSleepTimerState();
void RefreshMonitors();
void ApplyMonitorBounds();
void ShowPill();
void HidePill(bool immediate = false);
void RenderPill();
void PresentPill();
void FreePillBuffer();
void DismissSplash();
void CaptureSnapshot(bool force = false);
void ApplyWebViewDefaultBg();

bool IsOverlayPanelOpen() {
    return g_prefsOpen || g_spotOpen;
}

// --- Lightweight Zero-Overhead COM Base ---
template <typename Interface, const IID& InterfaceIID>
class ComObject : public Interface {
    LONG m_ref = 1;
public:
    virtual ~ComObject() = default;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == InterfaceIID) {
            *ppv = static_cast<Interface*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = InterlockedDecrement(&m_ref);
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }
};

// --- Path & URL Utilities ---
std::wstring UrlEncodePath(const std::wstring& path) {
    std::wstring out;
    out.reserve(path.size() + 16);
    for (wchar_t c : path) {
        if (c == L'\\') out += L'/';
        else if (c == L' ') out += L"%20";
        else if (c == L'#') out += L"%23";
        else if (c == L'%') out += L"%25";
        else out += c;
    }
    return out;
}

std::wstring FilePathToFileUri(const std::wstring& path) {
    std::wstring encoded = UrlEncodePath(path);
    if (encoded.size() >= 2 && encoded[0] == L'/' && encoded[1] == L'/') {
        return L"file:" + encoded;
    }
    return L"file:///" + encoded;
}

std::wstring EscapeHtml(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 16);
    for (wchar_t c : s) {
        if (c == L'&') out += L"&amp;";
        else if (c == L'<') out += L"&lt;";
        else if (c == L'>') out += L"&gt;";
        else if (c == L'"') out += L"&quot;";
        else out += c;
    }
    return out;
}

std::wstring FormatDisplayDomain(const std::wstring& uri) {
    if (uri.empty() || uri == L"about:blank") return L"Desk Pane";
    if (uri.rfind(L"file://", 0) == 0) {
        size_t pos = uri.find_last_of(L"/\\");
        std::wstring name = (pos == std::wstring::npos) ? uri : uri.substr(pos + 1);
        std::wstring out;
        out.reserve(name.size());
        for (size_t i = 0; i < name.size(); ++i) {
            if (name[i] == L'%' && i + 2 < name.size() && name[i + 1] == L'2' && name[i + 2] == L'0') {
                out += L' ';
                i += 2;
            } else {
                out += name[i];
            }
        }
        return out.empty() ? L"本地网页" : out;
    }
    size_t schemeEnd = uri.find(L"://");
    size_t hostStart = (schemeEnd == std::wstring::npos) ? 0 : schemeEnd + 3;
    size_t hostEnd = uri.find_first_of(L"/?#", hostStart);
    std::wstring host = (hostEnd == std::wstring::npos) ? uri.substr(hostStart) : uri.substr(hostStart, hostEnd - hostStart);
    return host.empty() ? uri : host;
}

void InitPaths() {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring exePath(buf);
    size_t pos = exePath.find_last_of(L"\\/");
    g_exeDir = (pos == std::wstring::npos) ? L"." : exePath.substr(0, pos);

    wchar_t appBuf[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appBuf))) {
        g_appDataDir = std::wstring(appBuf) + L"\\DeskPane";
        CreateDirectoryW(g_appDataDir.c_str(), nullptr);
    } else {
        g_appDataDir = g_exeDir;
    }

    g_configPath = g_appDataDir + L"\\config.ini";
    g_welcomeUrl = FilePathToFileUri(g_exeDir + L"\\welcome.html");
    g_snapshotPath = g_appDataDir + L"\\last_snapshot.jpg";
    g_snapshotTmpPath = g_appDataDir + L"\\last_snapshot.tmp";
}

std::wstring TrimAndUnquote(std::wstring s) {
    size_t start = 0;
    while (start < s.size() && iswspace(s[start])) ++start;
    size_t end = s.size();
    while (end > start && iswspace(s[end - 1])) --end;
    s = s.substr(start, end - start);
    if (s.size() >= 2 && ((s.front() == L'"' && s.back() == L'"') || (s.front() == L'\'' && s.back() == L'\''))) {
        s = s.substr(1, s.size() - 2);
    }
    return s;
}

std::wstring NormalizeUrlOrPath(const std::wstring& raw) {
    std::wstring s = TrimAndUnquote(raw);
    if (s.empty()) return g_welcomeUrl;

    std::wstring lower = s;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);

    if (lower.rfind(L"http://", 0) == 0 || lower.rfind(L"https://", 0) == 0) {
        return s;
    }
    if (lower.rfind(L"file://", 0) == 0) {
        std::replace(s.begin(), s.end(), L'\\', L'/');
        return s;
    }

    const bool isDrivePath = (s.size() >= 3 && iswalpha(s[0]) && s[1] == L':' && (s[2] == L'\\' || s[2] == L'/'));
    const bool isUncPath = (s.size() >= 2 && s[0] == L'\\' && s[1] == L'\\');
    if (isDrivePath || isUncPath) {
        return FilePathToFileUri(s);
    }

    DWORD attr = GetFileAttributesW(s.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        wchar_t full[MAX_PATH] = {};
        if (GetFullPathNameW(s.c_str(), MAX_PATH, full, nullptr)) {
            return FilePathToFileUri(full);
        }
    }

    if (s.find(L'.') != std::wstring::npos && s.find(L' ') == std::wstring::npos) {
        return L"https://" + s;
    }

    std::wstring q;
    q.reserve(s.size());
    for (wchar_t c : s) q += (c == L' ') ? L'+' : c;
    return L"https://www.google.com/search?q=" + q;
}

// --- Graceful Liquid Glass Offline / Timeout Page ---
std::wstring BuildOfflineHtml(const std::wstring& targetUrl, bool light) {
    const std::wstring safeUrl = EscapeHtml(targetUrl.empty() ? g_welcomeUrl : targetUrl);
    const std::wstring bg = light ? L"#f6f2eb" : L"#14161b";
    const std::wstring card = light ? L"rgba(255,254,251,0.88)" : L"rgba(26,28,35,0.86)";
    const std::wstring border = light ? L"rgba(60,48,35,0.12)" : L"rgba(255,255,255,0.12)";
    const std::wstring fg = light ? L"#1c1917" : L"#f5f5f7";
    const std::wstring muted = light ? L"rgba(68,64,60,0.68)" : L"rgba(235,235,245,0.60)";
    const std::wstring secBg = light ? L"rgba(28,25,23,0.07)" : L"rgba(255,255,255,0.09)";

    return L"<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'><style>"
           L"html,body{margin:0;height:100%;background:" + bg + L";color:" + fg +
           L";font-family:'Segoe UI Variable','Segoe UI','Microsoft YaHei UI',sans-serif;"
           L"display:flex;align-items:center;justify-content:center;user-select:none;}"
           L".card{width:min(420px,88vw);padding:28px 26px;border-radius:22px;background:" + card +
           L";border:1px solid " + border + L";box-shadow:0 24px 60px rgba(0,0,0,0.28);text-align:center;}"
           L".ic{width:44px;height:44px;margin:0 auto 14px;border-radius:14px;background:rgba(99,102,241,0.16);"
           L"color:#818cf8;display:flex;align-items:center;justify-content:center;}"
           L"h2{margin:0 0 8px;font-size:18px;font-weight:600;}"
           L".url{margin:0 0 20px;font-size:12px;color:" + muted +
           L";word-break:break-all;line-height:1.5;max-height:42px;overflow:hidden;}"
           L".acts{display:flex;gap:10px;justify-content:center;flex-wrap:wrap;}"
           L"button{border:none;border-radius:11px;padding:9px 18px;font-size:13px;font-weight:500;"
           L"font-family:inherit;cursor:pointer;transition:opacity 0.15s,transform 0.1s;}"
           L"button:active{transform:scale(0.96);}"
           L".pri{background:#6366f1;color:#fff;}.pri:hover{opacity:0.92;}"
           L".sec{background:" + secBg + L";color:" + fg + L";}.sec:hover{opacity:0.85;}"
           L".link{margin-top:14px;background:transparent;color:" + muted + L";font-size:12px;padding:4px 8px;}"
           L".link:hover{color:" + fg + L";}"
           L"</style></head><body><div class='card'>"
           L"<div class='ic'><svg width='22' height='22' viewBox='0 0 24 24' fill='none' stroke='currentColor' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
           L"<line x1='2' y1='2' x2='22' y2='22'/><path d='M8.5 16.5a5 5 0 0 1 7 0'/><path d='M2 8.82a15 15 0 0 1 4.17-2.65'/>"
           L"<path d='M10.66 5c4.01-.36 8.14.9 11.34 3.76'/><path d='M16.85 11.25a10 10 0 0 1 2.22 1.68'/>"
           L"<path d='M5 13a10 10 0 0 1 5.24-2.76'/><line x1='12' y1='20' x2='12.01' y2='20'/></svg></div>"
           L"<h2>网络暂时无法连接</h2>"
           L"<div class='url'>" + safeUrl + L"</div>"
           L"<div class='acts'>"
           L"<button class='pri' onclick=\"chrome.webview.postMessage(JSON.stringify({type:'retryLastUrl'}))\">重新加载</button>"
           L"<button class='sec' onclick=\"chrome.webview.postMessage(JSON.stringify({type:'pickLocalFile'}))\">打开本地 HTML</button>"
           L"</div>"
           L"<button class='link' onclick=\"chrome.webview.postMessage(JSON.stringify({type:'goHome'}))\">返回主页</button>"
           L"</div></body></html>";
}

// --- Startup Cached Snapshot Overlay (Zero Black/White Flash) ---
void LoadStartupSnapshot() {
    Gdiplus::Bitmap* bmp = Gdiplus::Bitmap::FromFile(g_snapshotPath.c_str());
    if (bmp) {
        if (bmp->GetLastStatus() == Gdiplus::Ok && bmp->GetWidth() > 0 && bmp->GetHeight() > 0) {
            HBITMAP hbm = nullptr;
            if (bmp->GetHBITMAP(Gdiplus::Color(255, 20, 22, 27), &hbm) == Gdiplus::Ok && hbm) {
                g_snapshotBmp = hbm;
                g_snapshotW = static_cast<int>(bmp->GetWidth());
                g_snapshotH = static_cast<int>(bmp->GetHeight());
            }
        }
        delete bmp; // Release file handle immediately
    }
}

void ReleaseStartupSnapshot() {
    if (g_snapshotBmp) {
        DeleteObject(g_snapshotBmp);
        g_snapshotBmp = nullptr;
        g_snapshotW = 0;
        g_snapshotH = 0;
    }
}

void DismissSplash() {
    if (g_hwnd) {
        KillTimer(g_hwnd, TIMER_SPLASH_HIDE);
        KillTimer(g_hwnd, TIMER_SPLASH_TIMEOUT);
    }
    if (g_splashHwnd) {
        DestroyWindow(g_splashHwnd);
        g_splashHwnd = nullptr;
    }
    ReleaseStartupSnapshot();
}

LRESULT CALLBACK SplashWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1; // Prevent white/black erase flash before painting snapshot
    case WM_PAINT: {
        PAINTSTRUCT ps = {};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc = {};
        GetClientRect(hwnd, &rc);
        if (g_snapshotBmp) {
            HDC memDC = CreateCompatibleDC(hdc);
            HGDIOBJ old = SelectObject(memDC, g_snapshotBmp);
            SetStretchBltMode(hdc, HALFTONE);
            StretchBlt(hdc, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                       memDC, 0, 0, g_snapshotW, g_snapshotH, SRCCOPY);
            SelectObject(memDC, old);
            DeleteDC(memDC);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
        if (g_contentPainted) DismissSplash();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// --- Config Persistence ---
int ParseSleepDelayMs(const std::wstring& s) {
    if (s == L"never") return -1;
    if (s == L"instant") return 0;
    if (s == L"30000") return 30000;
    return 5000;
}

void SaveConfigKey(const wchar_t* key, const wchar_t* val) {
    WritePrivateProfileStringW(L"DeskPane", key, val, g_configPath.c_str());
}

void LoadConfig() {
    wchar_t buf[2048] = {};
    GetPrivateProfileStringW(L"DeskPane", L"LastUrl", L"", buf, 2048, g_configPath.c_str());
    g_lastUrl = buf;
    g_pillDomain = FormatDisplayDomain(g_lastUrl.empty() ? g_welcomeUrl : g_lastUrl);
    g_autoMute = GetPrivateProfileIntW(L"DeskPane", L"AutoMute", 1, g_configPath.c_str()) != 0;
    g_lightGlass = GetPrivateProfileIntW(L"DeskPane", L"LightGlass", 0, g_configPath.c_str()) != 0;
    g_monitorIndex = GetPrivateProfileIntW(L"DeskPane", L"MonitorIndex", 0, g_configPath.c_str());
    GetPrivateProfileStringW(L"DeskPane", L"SleepDelay", L"5000", buf, 64, g_configPath.c_str());
    g_sleepDelay = buf;
    g_sleepDelayMs = ParseSleepDelayMs(g_sleepDelay);
}

bool IsAutoStartEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return false;
    DWORD type = 0, size = 0;
    bool exists = (RegQueryValueExW(hKey, L"DeskPane", nullptr, &type, nullptr, &size) == ERROR_SUCCESS);
    RegCloseKey(hKey);
    return exists;
}

void ToggleAutoStart() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS)
        return;
    if (IsAutoStartEnabled()) {
        RegDeleteValueW(hKey, L"DeskPane");
    } else {
        wchar_t exePath[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring val = L"\"" + std::wstring(exePath) + L"\"";
        RegSetValueExW(hKey, L"DeskPane", 0, REG_SZ, reinterpret_cast<const BYTE*>(val.c_str()),
                       static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
    }
    RegCloseKey(hKey);
}

// --- Native GDI+ Liquid Glass Floating Pill ---
float GetWindowScale(HWND hwnd) {
    HDC hdc = GetDC(hwnd);
    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSY) : 96;
    if (hdc) ReleaseDC(hwnd, hdc);
    return (dpi > 0) ? (static_cast<float>(dpi) / 96.0f) : 1.0f;
}

void AddRoundRect(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    float d = r * 2.0f;
    if (d > w) d = w;
    if (d > h) d = h;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void PositionPillWindow() {
    if (!g_pillHwnd || g_monitors.empty()) return;
    const MonitorEntry& mon = g_monitors[g_monitorIndex];
    int monW = mon.rcWork.right - mon.rcWork.left;
    int px = mon.rcWork.left + (monW - g_pillW) / 2;
    int py = mon.rcWork.top;
    SetWindowPos(g_pillHwnd, nullptr, px, py, g_pillW, g_pillH,
                 SWP_NOACTIVATE | SWP_NOZORDER | (g_pillVisible ? SWP_SHOWWINDOW : 0));
}

void RenderPill() {
    if (!g_pillHwnd || g_monitors.empty()) return;
    g_pillScale = GetWindowScale(g_hwnd);
    const float S = g_pillScale;

    HDC screenDC = GetDC(nullptr);
    Gdiplus::FontFamily uiFam(L"Segoe UI");
    Gdiplus::FontFamily monoFam(L"Consolas");
    Gdiplus::Font urlFont(&uiFam, 12.0f * S, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font kbdFont(&monoFam, 10.0f * S, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

    Gdiplus::RectF textBox;
    {
        Gdiplus::Graphics measG(screenDC);
        measG.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        measG.MeasureString(g_pillDomain.c_str(), -1, &urlFont, Gdiplus::PointF(0, 0), &textBox);
    }

    const float urlTextW = std::clamp(textBox.Width + 4.0f * S, 48.0f * S, 185.0f * S);
    const float btnSz = 28.0f * S;
    const float gap = 4.0f * S;
    const float sepPad = 6.0f * S;
    const float kbdW = 44.0f * S;
    const float kbdH = 18.0f * S;
    const float dotSz = 6.0f * S;
    const float urlBtnW = 10.0f * S + dotSz + 7.0f * S + urlTextW + 8.0f * S + kbdW + 10.0f * S;
    const float pillPadX = 8.0f * S;
    const float pillBodyW = pillPadX * 2 + btnSz * 6 + gap * 3 + (sepPad * 2 + 1.0f * S) * 3 + urlBtnW;
    const float pillBodyH = 38.0f * S;

    const float sidePad = 14.0f * S;
    const float topOffset = 10.0f * S;
    const float botPad = 14.0f * S;

    g_pillW = static_cast<int>(std::ceil(pillBodyW + sidePad * 2));
    g_pillH = static_cast<int>(std::ceil(topOffset + pillBodyH + botPad));

    if (!g_pillMemDC || g_pillBufW != g_pillW || g_pillBufH != g_pillH) {
        FreePillBuffer();
        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = g_pillW;
        bmi.bmiHeader.biHeight = -g_pillH;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        g_pillMemDC = CreateCompatibleDC(screenDC);
        g_pillBmp = CreateDIBSection(screenDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        g_pillOldBmp = SelectObject(g_pillMemDC, g_pillBmp);
        g_pillBufW = g_pillW;
        g_pillBufH = g_pillH;
    }
    ReleaseDC(nullptr, screenDC);

    {
        Gdiplus::Graphics g(g_pillMemDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        // 1/255 alpha hover bridge above the pill so mouse-down from top edge never triggers WM_MOUSELEAVE
        Gdiplus::SolidBrush bridgeBrush(Gdiplus::Color(1, 0, 0, 0));
        g.FillRectangle(&bridgeBrush, sidePad, 0.0f, pillBodyW, topOffset + 2.0f * S);

        const float px = sidePad;
        const float py = topOffset;
        const float pr = pillBodyH * 0.5f;

        for (int i = 3; i >= 1; --i) {
            float spread = static_cast<float>(i) * 2.2f * S;
            Gdiplus::GraphicsPath sp;
            AddRoundRect(sp, px - spread * 0.4f, py + static_cast<float>(i) * 1.8f * S,
                         pillBodyW + spread * 0.8f, pillBodyH + spread * 0.4f, pr + spread * 0.3f);
            BYTE alpha = g_lightGlass ? static_cast<BYTE>(14 - i * 3) : static_cast<BYTE>(34 - i * 8);
            Gdiplus::SolidBrush sb(Gdiplus::Color(alpha, 0, 0, 0));
            g.FillPath(&sb, &sp);
        }

        Gdiplus::GraphicsPath bodyPath;
        AddRoundRect(bodyPath, px, py, pillBodyW, pillBodyH, pr);

        Gdiplus::Color bgTop = g_lightGlass ? Gdiplus::Color(238, 255, 253, 249) : Gdiplus::Color(226, 28, 30, 38);
        Gdiplus::Color bgBot = g_lightGlass ? Gdiplus::Color(230, 248, 244, 238) : Gdiplus::Color(236, 18, 19, 24);
        Gdiplus::LinearGradientBrush bgBrush(
            Gdiplus::PointF(px, py), Gdiplus::PointF(px, py + pillBodyH), bgTop, bgBot);
        g.FillPath(&bgBrush, &bodyPath);

        Gdiplus::Color borderCol = g_lightGlass ? Gdiplus::Color(36, 60, 48, 35) : Gdiplus::Color(42, 255, 255, 255);
        Gdiplus::Pen borderPen(borderCol, 1.0f * S);
        g.DrawPath(&borderPen, &bodyPath);

        Gdiplus::Color fgCol = g_lightGlass ? Gdiplus::Color(245, 28, 25, 23) : Gdiplus::Color(245, 245, 245, 247);
        Gdiplus::Color mutedCol = g_lightGlass ? Gdiplus::Color(165, 68, 64, 60) : Gdiplus::Color(150, 235, 235, 245);
        Gdiplus::Color hoverCol = g_lightGlass ? Gdiplus::Color(22, 28, 25, 23) : Gdiplus::Color(32, 255, 255, 255);
        Gdiplus::Color pressCol = g_lightGlass ? Gdiplus::Color(38, 28, 25, 23) : Gdiplus::Color(52, 255, 255, 255);
        Gdiplus::Color sepCol = g_lightGlass ? Gdiplus::Color(32, 60, 48, 35) : Gdiplus::Color(36, 255, 255, 255);

        const float btnY = py + (pillBodyH - btnSz) * 0.5f;
        float cx = px + pillPadX;

        g_pillBtns[0].rect = Gdiplus::RectF(cx, btnY, btnSz, btnSz); cx += btnSz + gap;
        g_pillBtns[1].rect = Gdiplus::RectF(cx, btnY, btnSz, btnSz); cx += btnSz + gap;
        g_pillBtns[2].rect = Gdiplus::RectF(cx, btnY, btnSz, btnSz); cx += btnSz + sepPad;

        float sep1X = cx;
        cx += 1.0f * S + sepPad;

        g_pillBtns[3].rect = Gdiplus::RectF(cx, btnY, urlBtnW, btnSz); cx += urlBtnW + sepPad;

        float sep2X = cx;
        cx += 1.0f * S + sepPad;

        g_pillBtns[4].rect = Gdiplus::RectF(cx, btnY, btnSz, btnSz); cx += btnSz + gap;
        g_pillBtns[5].rect = Gdiplus::RectF(cx, btnY, btnSz, btnSz); cx += btnSz + sepPad;

        float sep3X = cx;
        cx += 1.0f * S + sepPad;

        g_pillBtns[6].rect = Gdiplus::RectF(cx, btnY, btnSz, btnSz);

        for (int i = 0; i < 7; ++i) {
            bool active = (i == 3 && g_spotOpen) || (i == 6 && g_prefsOpen);
            if (g_pillHover == i || g_pillPressed == i || active) {
                Gdiplus::GraphicsPath hp;
                AddRoundRect(hp, g_pillBtns[i].rect.X, g_pillBtns[i].rect.Y,
                             g_pillBtns[i].rect.Width, g_pillBtns[i].rect.Height, btnSz * 0.5f);
                Gdiplus::SolidBrush hb((g_pillPressed == i || active) ? pressCol : hoverCol);
                g.FillPath(&hb, &hp);
            }
        }

        Gdiplus::Pen sepPen(sepCol, 1.0f * S);
        g.DrawLine(&sepPen, sep1X, py + 12.0f * S, sep1X, py + pillBodyH - 12.0f * S);
        g.DrawLine(&sepPen, sep2X, py + 12.0f * S, sep2X, py + pillBodyH - 12.0f * S);
        g.DrawLine(&sepPen, sep3X, py + 12.0f * S, sep3X, py + pillBodyH - 12.0f * S);

        Gdiplus::Pen iconPen(fgCol, 1.55f * S);
        iconPen.SetStartCap(Gdiplus::LineCapRound);
        iconPen.SetEndCap(Gdiplus::LineCapRound);
        iconPen.SetLineJoin(Gdiplus::LineJoinRound);

        // Back (<)
        {
            float mx = g_pillBtns[0].rect.X + btnSz * 0.5f;
            float my = g_pillBtns[0].rect.Y + btnSz * 0.5f;
            Gdiplus::PointF pts[3] = {
                { mx + 2.4f * S, my - 4.4f * S },
                { mx - 2.4f * S, my },
                { mx + 2.4f * S, my + 4.4f * S }
            };
            g.DrawLines(&iconPen, pts, 3);
        }

        // Forward (>)
        {
            float mx = g_pillBtns[1].rect.X + btnSz * 0.5f;
            float my = g_pillBtns[1].rect.Y + btnSz * 0.5f;
            Gdiplus::PointF pts[3] = {
                { mx - 2.4f * S, my - 4.4f * S },
                { mx + 2.4f * S, my },
                { mx - 2.4f * S, my + 4.4f * S }
            };
            g.DrawLines(&iconPen, pts, 3);
        }

        // Exact user-specified 24x24 SVG Reload icon:
        // <path d="M18.55 16.59A8 8 0 1 1 17.66 6.34L20.5 9.18"/>
        // <polyline points="20.5 3.5 20.5 9.18 14.82 9.18"/>
        {
            float ox = g_pillBtns[2].rect.X + btnSz * 0.5f;
            float oy = g_pillBtns[2].rect.Y + btnSz * 0.5f;
            float k = (16.0f / 24.0f) * S; // map 24x24 viewBox cleanly to 16px
            auto sx = [&](float vx) { return ox + (vx - 12.0f) * k; };
            auto sy = [&](float vy) { return oy + (vy - 12.0f) * k; };

            float r = 8.0f * k;
            Gdiplus::GraphicsPath rp;
            rp.AddArc(sx(12.0f) - r, sy(12.0f) - r, r * 2.0f, r * 2.0f, 35.02f, 279.98f);
            rp.AddLine(sx(17.66f), sy(6.34f), sx(20.5f), sy(9.18f));
            g.DrawPath(&iconPen, &rp);

            Gdiplus::PointF poly[3] = {
                { sx(20.5f),  sy(3.5f)  },
                { sx(20.5f),  sy(9.18f) },
                { sx(14.82f), sy(9.18f) }
            };
            g.DrawLines(&iconPen, poly, 3);
        }

        // Live dot + Domain + Ctrl+K badge
        {
            const auto& r = g_pillBtns[3].rect;
            float dx = r.X + 10.0f * S;
            float dy = r.Y + (r.Height - dotSz) * 0.5f;

            Gdiplus::SolidBrush glowBrush(Gdiplus::Color(70, 16, 185, 129));
            g.FillEllipse(&glowBrush, dx - 2.0f * S, dy - 2.0f * S, dotSz + 4.0f * S, dotSz + 4.0f * S);
            Gdiplus::SolidBrush dotBrush(Gdiplus::Color(255, 16, 185, 129));
            g.FillEllipse(&dotBrush, dx, dy, dotSz, dotSz);

            float tx = dx + dotSz + 7.0f * S;
            Gdiplus::RectF textRect(tx, r.Y, urlTextW, r.Height);
            Gdiplus::StringFormat sf;
            sf.SetAlignment(Gdiplus::StringAlignmentNear);
            sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
            sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
            Gdiplus::SolidBrush textBrush(fgCol);
            g.DrawString(g_pillDomain.c_str(), -1, &urlFont, textRect, &sf, &textBrush);

            float kx = tx + urlTextW + 8.0f * S;
            float ky = r.Y + (r.Height - kbdH) * 0.5f;
            Gdiplus::GraphicsPath kp;
            AddRoundRect(kp, kx, ky, kbdW, kbdH, 5.0f * S);
            Gdiplus::SolidBrush kbg(g_lightGlass ? Gdiplus::Color(18, 28, 25, 23) : Gdiplus::Color(76, 0, 0, 0));
            g.FillPath(&kbg, &kp);
            g.DrawPath(&borderPen, &kp);

            Gdiplus::StringFormat ksf;
            ksf.SetAlignment(Gdiplus::StringAlignmentCenter);
            ksf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            Gdiplus::SolidBrush kTextBrush(mutedCol);
            g.DrawString(L"Ctrl+K", -1, &kbdFont, Gdiplus::RectF(kx, ky, kbdW, kbdH), &ksf, &kTextBrush);
        }

        // Home icon (house)
        {
            float ox = g_pillBtns[4].rect.X + btnSz * 0.5f;
            float oy = g_pillBtns[4].rect.Y + btnSz * 0.5f;
            float k = (16.0f / 24.0f) * S;
            auto sx = [&](float vx) { return ox + (vx - 12.0f) * k; };
            auto sy = [&](float vy) { return oy + (vy - 12.0f) * k; };

            Gdiplus::PointF roof[3] = {
                { sx(3.0f),  sy(9.8f) },
                { sx(12.0f), sy(2.8f) },
                { sx(21.0f), sy(9.8f) }
            };
            g.DrawLines(&iconPen, roof, 3);

            Gdiplus::PointF walls[4] = {
                { sx(5.5f),  sy(9.0f)  },
                { sx(5.5f),  sy(20.5f) },
                { sx(18.5f), sy(20.5f) },
                { sx(18.5f), sy(9.0f)  }
            };
            g.DrawLines(&iconPen, walls, 4);
        }

        // WeRead icon (open book)
        {
            float ox = g_pillBtns[5].rect.X + btnSz * 0.5f;
            float oy = g_pillBtns[5].rect.Y + btnSz * 0.5f;
            float k = (16.0f / 24.0f) * S;
            auto sx = [&](float vx) { return ox + (vx - 12.0f) * k; };
            auto sy = [&](float vy) { return oy + (vy - 12.0f) * k; };

            Gdiplus::GraphicsPath leftPage;
            leftPage.StartFigure();
            leftPage.AddBezier(sx(12.0f), sy(6.0f), sx(10.0f), sy(4.4f), sx(7.0f), sy(3.8f), sx(3.6f), sy(4.0f));
            leftPage.AddLine(sx(3.6f), sy(4.0f), sx(3.6f), sy(18.8f));
            leftPage.AddBezier(sx(3.6f), sy(18.8f), sx(7.0f), sy(18.6f), sx(10.0f), sy(19.4f), sx(12.0f), sy(20.8f));
            g.DrawPath(&iconPen, &leftPage);

            Gdiplus::GraphicsPath rightPage;
            rightPage.StartFigure();
            rightPage.AddBezier(sx(12.0f), sy(6.0f), sx(14.0f), sy(4.4f), sx(17.0f), sy(3.8f), sx(20.4f), sy(4.0f));
            rightPage.AddLine(sx(20.4f), sy(4.0f), sx(20.4f), sy(18.8f));
            rightPage.AddBezier(sx(20.4f), sy(18.8f), sx(17.0f), sy(18.6f), sx(14.0f), sy(19.4f), sx(12.0f), sy(20.8f));
            g.DrawPath(&iconPen, &rightPage);
        }

        // Preferences sliders icon
        {
            float mx = g_pillBtns[6].rect.X + btnSz * 0.5f;
            float my = g_pillBtns[6].rect.Y + btnSz * 0.5f;
            float hw = 5.5f * S;
            float ys[3] = { my - 4.2f * S, my, my + 4.2f * S };
            float kx[3] = { mx + 2.0f * S, mx - 2.2f * S, mx + 1.5f * S };
            for (int i = 0; i < 3; ++i) {
                g.DrawLine(&iconPen, mx - hw, ys[i], mx + hw, ys[i]);
                g.DrawLine(&iconPen, kx[i], ys[i] - 1.6f * S, kx[i], ys[i] + 1.6f * S);
            }
        }
    }

    PresentPill();
}

void FreePillBuffer() {
    if (g_pillMemDC) {
        if (g_pillOldBmp) SelectObject(g_pillMemDC, g_pillOldBmp);
        if (g_pillBmp) DeleteObject(g_pillBmp);
        DeleteDC(g_pillMemDC);
    }
    g_pillMemDC = nullptr;
    g_pillBmp = nullptr;
    g_pillOldBmp = nullptr;
    g_pillBufW = 0;
    g_pillBufH = 0;
}

void PresentPill() {
    if (!g_pillHwnd || !g_pillMemDC || g_monitors.empty()) return;
    const MonitorEntry& mon = g_monitors[g_monitorIndex];
    int monW = mon.rcWork.right - mon.rcWork.left;
    float ease = std::clamp(g_pillAnimVal, 0.0f, 1.0f);
    float slidePx = (g_pillAnimDir < 0)
        ? (-6.0f * g_pillScale * (1.0f - ease))
        : (-8.0f * g_pillScale * (1.0f - ease));
    POINT dstPt = { mon.rcWork.left + (monW - g_pillW) / 2, mon.rcWork.top + static_cast<int>(std::round(slidePx)) };
    SIZE wndSize = { g_pillW, g_pillH };
    POINT srcPt = { 0, 0 };
    BYTE alpha = static_cast<BYTE>(std::clamp(static_cast<int>(std::round(ease * 255.0f)), 0, 255));
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA };
    HDC screenDC = GetDC(nullptr);
    UpdateLayeredWindow(g_pillHwnd, screenDC, &dstPt, &wndSize, g_pillMemDC, &srcPt, 0, &bf, ULW_ALPHA);
    ReleaseDC(nullptr, screenDC);
}

void ShowPill() {
    if (!g_pillHwnd || g_locked) return;
    KillTimer(g_pillHwnd, TIMER_PILL_HIDE);
    if (g_pillVisible && g_pillAnimDir >= 0 && g_pillAnimVal >= 0.999f) return;

    g_pillAnimDir = 1;
    g_pillAnimStart = g_pillVisible ? g_pillAnimVal : 0.0f;
    g_pillAnimStartTick = GetTickCount();
    g_pillAnimDurMs = std::max<DWORD>(30, static_cast<DWORD>(std::round(160.0f * (1.0f - g_pillAnimStart))));

    if (!g_pillVisible) {
        g_pillVisible = true;
        g_pillAnimVal = 0.0f;
        RenderPill();
        ShowWindow(g_pillHwnd, SW_SHOWNOACTIVATE);
        SetTimer(g_pillHwnd, TIMER_PILL_WATCH, 120, nullptr);
    }
    SetTimer(g_pillHwnd, TIMER_PILL_ANIM, 8, nullptr);
}

void HidePill(bool immediate) {
    if (!g_pillHwnd) return;
    KillTimer(g_pillHwnd, TIMER_PILL_HIDE);
    if (!g_pillVisible) return;

    if (immediate) {
        KillTimer(g_pillHwnd, TIMER_PILL_ANIM);
        KillTimer(g_pillHwnd, TIMER_PILL_WATCH);
        g_pillAnimDir = 0;
        g_pillAnimVal = 0.0f;
        g_pillHover = -1;
        g_pillPressed = -1;
        g_pillTracking = false;
        g_pillVisible = false;
        ShowWindow(g_pillHwnd, SW_HIDE);
        return;
    }

    if (g_pillAnimDir < 0) return;
    g_pillAnimDir = -1;
    g_pillAnimStart = g_pillAnimVal;
    g_pillAnimStartTick = GetTickCount();
    g_pillAnimDurMs = std::max<DWORD>(25, static_cast<DWORD>(std::round(110.0f * g_pillAnimStart)));
    SetTimer(g_pillHwnd, TIMER_PILL_ANIM, 8, nullptr);
}

int HitTestPillButton(int x, int y) {
    float fx = static_cast<float>(x);
    float fy = static_cast<float>(y);
    for (int i = 0; i < 7; ++i) {
        if (g_pillBtns[i].rect.Contains(fx, fy)) return i;
    }
    return -1;
}

LRESULT CALLBACK TriggerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE:
        if (!g_locked) ShowPill();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK PillWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        KillTimer(hwnd, TIMER_PILL_HIDE);
        if (g_pillAnimDir < 0) ShowPill();
        if (!g_pillTracking) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            g_pillTracking = true;
        }
        int x = static_cast<short>(LOWORD(lParam));
        int y = static_cast<short>(HIWORD(lParam));
        int hit = HitTestPillButton(x, y);
        if (hit != g_pillHover) {
            g_pillHover = hit;
            RenderPill();
        }
        SetCursor(LoadCursorW(nullptr, hit >= 0 ? IDC_HAND : IDC_ARROW));
        return 0;
    }
    case WM_MOUSELEAVE: {
        g_pillTracking = false;
        if (g_pillHover != -1 || g_pillPressed != -1) {
            g_pillHover = -1;
            g_pillPressed = -1;
            RenderPill();
        }
        if (!IsOverlayPanelOpen()) {
            SetTimer(hwnd, TIMER_PILL_HIDE, 60, nullptr);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int x = static_cast<short>(LOWORD(lParam));
        int y = static_cast<short>(HIWORD(lParam));
        g_pillPressed = HitTestPillButton(x, y);
        if (g_pillPressed >= 0) {
            SetCapture(hwnd);
            RenderPill();
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        int pressed = g_pillPressed;
        if (GetCapture() == hwnd) ReleaseCapture();
        g_pillPressed = -1;
        int x = static_cast<short>(LOWORD(lParam));
        int y = static_cast<short>(HIWORD(lParam));
        int hit = HitTestPillButton(x, y);
        g_pillHover = hit;
        RenderPill();

        if (pressed >= 0 && pressed == hit) {
            WakeWebView();
            switch (pressed) {
            case 0: if (g_webview) g_webview->GoBack(); break;
            case 1: if (g_webview) g_webview->GoForward(); break;
            case 2:
                if (g_webview) {
                    if (g_showingOfflinePage && !g_lastUrl.empty()) {
                        g_showingOfflinePage = false;
                        g_webview->Navigate(g_lastUrl.c_str());
                    } else {
                        g_webview->Reload();
                    }
                }
                break;
            case 3: DismissSplash(); SendOpenSpotlight(true); break;
            case 4: NavigateToInput(g_welcomeUrl); break;
            case 5: NavigateToInput(L"https://weread.qq.com"); break;
            case 6: DismissSplash(); TogglePrefsPopover(); break;
            }
        }
        return 0;
    }
    case WM_TIMER: {
        if (wParam == TIMER_PILL_ANIM) {
            if (g_pillAnimDir == 0 || !g_pillVisible) {
                KillTimer(hwnd, TIMER_PILL_ANIM);
                return 0;
            }
            float t = std::clamp(
                static_cast<float>(GetTickCount() - g_pillAnimStartTick) / static_cast<float>(g_pillAnimDurMs),
                0.0f, 1.0f);
            if (g_pillAnimDir > 0) {
                float inv = 1.0f - t;
                float eased = 1.0f - inv * inv * inv;
                g_pillAnimVal = g_pillAnimStart + (1.0f - g_pillAnimStart) * eased;
                PresentPill();
                if (t >= 1.0f) {
                    g_pillAnimVal = 1.0f;
                    g_pillAnimDir = 0;
                    KillTimer(hwnd, TIMER_PILL_ANIM);
                }
            } else {
                float eased = t * t;
                g_pillAnimVal = g_pillAnimStart * (1.0f - eased);
                PresentPill();
                if (t >= 1.0f) {
                    g_pillAnimVal = 0.0f;
                    g_pillAnimDir = 0;
                    g_pillVisible = false;
                    g_pillHover = -1;
                    g_pillPressed = -1;
                    g_pillTracking = false;
                    KillTimer(hwnd, TIMER_PILL_ANIM);
                    KillTimer(hwnd, TIMER_PILL_WATCH);
                    ShowWindow(hwnd, SW_HIDE);
                }
            }
            return 0;
        }
        if (wParam == TIMER_PILL_HIDE) {
            KillTimer(hwnd, TIMER_PILL_HIDE);
            if (!IsOverlayPanelOpen()) {
                POINT pt = {};
                RECT rc = {};
                if (GetCursorPos(&pt) && GetWindowRect(hwnd, &rc) && !PtInRect(&rc, pt)) {
                    HidePill();
                }
            }
        } else if (wParam == TIMER_PILL_WATCH) {
            if (!g_pillVisible) {
                KillTimer(hwnd, TIMER_PILL_WATCH);
                return 0;
            }
            if (!IsOverlayPanelOpen() && !g_pillTracking) {
                POINT pt = {};
                RECT rc = {};
                if (GetCursorPos(&pt) && GetWindowRect(hwnd, &rc)) {
                    if (pt.y > rc.bottom) HidePill();
                }
            }
        }
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// --- Multi-Monitor & Taskbar-Safe Placement ---
BOOL CALLBACK MonitorEnumProc(HMONITOR hMon, HDC, LPRECT, LPARAM lParam) {
    auto* list = reinterpret_cast<std::vector<MonitorEntry>*>(lParam);
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMon, &mi)) {
        MonitorEntry e;
        e.index = static_cast<int>(list->size());
        e.isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
        e.rcMonitor = mi.rcMonitor;
        e.rcWork = mi.rcWork;
        e.label = L"显示器 " + std::to_wstring(e.index + 1);
        if (e.isPrimary) e.label += L" (主)";
        list->push_back(std::move(e));
    }
    return TRUE;
}

void RefreshMonitors() {
    g_monitors.clear();
    EnumDisplayMonitors(nullptr, nullptr, MonitorEnumProc, reinterpret_cast<LPARAM>(&g_monitors));
    if (g_monitors.empty()) {
        MonitorEntry fb;
        fb.isPrimary = true;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &fb.rcWork, 0);
        fb.rcMonitor = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        fb.label = L"显示器 1 (主)";
        g_monitors.push_back(std::move(fb));
    }
    if (g_monitorIndex < 0 || g_monitorIndex >= static_cast<int>(g_monitors.size())) {
        g_monitorIndex = 0;
    }
}

void ApplyMonitorBounds() {
    if (!g_hwnd || g_monitors.empty()) return;
    const MonitorEntry& mon = g_monitors[g_monitorIndex];

    int x = mon.rcWork.left;
    int y = mon.rcWork.top;
    int w = mon.rcWork.right - mon.rcWork.left;
    int h = mon.rcWork.bottom - mon.rcWork.top;

    if (mon.rcWork.left == mon.rcMonitor.left &&
        mon.rcWork.top == mon.rcMonitor.top &&
        mon.rcWork.right == mon.rcMonitor.right &&
        mon.rcWork.bottom == mon.rcMonitor.bottom && h > 100) {
        h -= 1;
    }

    SetWindowPos(g_hwnd, HWND_BOTTOM, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (g_controller) {
        RECT rc = { 0, 0, w, h };
        g_controller->put_Bounds(rc);
    }

    if (g_splashHwnd) {
        SetWindowPos(g_splashHwnd, nullptr, x, y, w, h, SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
    }
    if (g_triggerHwnd) {
        int trigH = (std::max)(6, static_cast<int>(std::round(8.0f * GetWindowScale(g_hwnd))));
        SetWindowPos(g_triggerHwnd, nullptr, x, y, w, trigH,
                     SWP_NOACTIVATE | SWP_NOZORDER | (g_locked ? SWP_HIDEWINDOW : SWP_SHOWWINDOW));
    }
    if (g_pillHwnd) {
        if (g_pillVisible) RenderPill();
        else PositionPillWindow();
    }
}

// --- Lightweight JSON Helpers ---
std::wstring ExtractJsonString(const std::wstring& json, const std::wstring& key) {
    std::wstring token = L"\"" + key + L"\":\"";
    size_t pos = json.find(token);
    if (pos == std::wstring::npos) return {};
    pos += token.size();
    std::wstring out;
    while (pos < json.size()) {
        wchar_t c = json[pos++];
        if (c == L'\\' && pos < json.size()) {
            wchar_t n = json[pos++];
            if (n == L'\\' || n == L'"' || n == L'/') out += n;
            else if (n == L'n') out += L'\n';
            else if (n == L't') out += L'\t';
            else out += n;
        } else if (c == L'"') {
            break;
        } else {
            out += c;
        }
    }
    return out;
}

bool ExtractJsonBool(const std::wstring& json, const std::wstring& key, bool defVal) {
    if (json.find(L"\"" + key + L"\":true") != std::wstring::npos) return true;
    if (json.find(L"\"" + key + L"\":false") != std::wstring::npos) return false;
    return defVal;
}

// --- Power Saving (Auto-Suspend / Resume) ---
void UpdateSleepTimerState() {
    if (!g_hwnd) return;
    const bool needTimer = (g_sleepDelayMs >= 0) && !g_isSuspended;
    if (needTimer && !g_sleepTimerActive) {
        SetTimer(g_hwnd, TIMER_SLEEP, 1000, nullptr);
        g_sleepTimerActive = true;
    } else if (!needTimer && g_sleepTimerActive) {
        KillTimer(g_hwnd, TIMER_SLEEP);
        g_sleepTimerActive = false;
    }
}

void WakeWebView() {
    g_unfocusedMs = 0;
    if (g_isSuspended && g_webview) {
        ICoreWebView2_3* wv3 = nullptr;
        if (SUCCEEDED(g_webview->QueryInterface(IID_ICoreWebView2_3, reinterpret_cast<void**>(&wv3))) && wv3) {
            wv3->Resume();
            wv3->Release();
        }
        if (g_autoMute) {
            ICoreWebView2_8* wv8 = nullptr;
            if (SUCCEEDED(g_webview->QueryInterface(IID_ICoreWebView2_8, reinterpret_cast<void**>(&wv8))) && wv8) {
                wv8->put_IsMuted(FALSE);
                wv8->Release();
            }
        }
        g_isSuspended = false;
    }
    UpdateSleepTimerState();
}

void SuspendWebView() {
    if (!g_hasLoadedOnce || g_isSuspended || !g_webview) return;

    if (g_autoMute) {
        ICoreWebView2_8* wv8 = nullptr;
        if (SUCCEEDED(g_webview->QueryInterface(IID_ICoreWebView2_8, reinterpret_cast<void**>(&wv8))) && wv8) {
            wv8->put_IsMuted(TRUE);
            wv8->Release();
        }
    }
    ICoreWebView2_3* wv3 = nullptr;
    if (SUCCEEDED(g_webview->QueryInterface(IID_ICoreWebView2_3, reinterpret_cast<void**>(&wv3))) && wv3) {
        wv3->TrySuspend(nullptr);
        wv3->Release();
        g_isSuspended = true;
    }
    UpdateSleepTimerState();
}

void ApplyWebViewDefaultBg() {
    if (!g_controller) return;
    ICoreWebView2Controller2* ctrl2 = nullptr;
    if (SUCCEEDED(g_controller->QueryInterface(IID_ICoreWebView2Controller2, reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
        COREWEBVIEW2_COLOR col = { 255, 20, 22, 27 };
        ctrl2->put_DefaultBackgroundColor(col);
        ctrl2->Release();
    }
}

// --- Background Snapshot Capture (Online & Local Pages, Anti-Blank Guard) ---
bool IsSnapshotNonBlank(const std::wstring& path) {
    Gdiplus::Bitmap bmp(path.c_str());
    if (bmp.GetLastStatus() != Gdiplus::Ok) return false;
    UINT w = bmp.GetWidth();
    UINT h = bmp.GetHeight();
    if (w < 64 || h < 64) return false;

    Gdiplus::Color first;
    if (bmp.GetPixel(w / 7, h / 5, &first) != Gdiplus::Ok) return false;
    int maxDiff = 0;
    for (UINT gy = 1; gy <= 4; ++gy) {
        for (UINT gx = 1; gx <= 6; ++gx) {
            Gdiplus::Color c;
            if (bmp.GetPixel((w * gx) / 7, (h * gy) / 5, &c) == Gdiplus::Ok) {
                int d = std::abs(static_cast<int>(c.GetR()) - static_cast<int>(first.GetR()))
                      + std::abs(static_cast<int>(c.GetG()) - static_cast<int>(first.GetG()))
                      + std::abs(static_cast<int>(c.GetB()) - static_cast<int>(first.GetB()));
                if (d > maxDiff) maxDiff = d;
                if (maxDiff >= 18) return true;
            }
        }
    }
    return maxDiff >= 18;
}

class CaptureCompletedHandler final : public ComObject<ICoreWebView2CapturePreviewCompletedHandler, IID_ICoreWebView2CapturePreviewCompletedHandler> {
    IStream* m_stream = nullptr;
public:
    explicit CaptureCompletedHandler(IStream* s) : m_stream(s) { if (m_stream) m_stream->AddRef(); }
    ~CaptureCompletedHandler() override { if (m_stream) m_stream->Release(); }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result) override {
        if (m_stream) {
            m_stream->Commit(STGC_DEFAULT);
            m_stream->Release();
            m_stream = nullptr;
        }
        if (SUCCEEDED(result) && IsSnapshotNonBlank(g_snapshotTmpPath)) {
            MoveFileExW(g_snapshotTmpPath.c_str(), g_snapshotPath.c_str(), MOVEFILE_REPLACE_EXISTING);
        } else {
            DeleteFileW(g_snapshotTmpPath.c_str());
        }
        return S_OK;
    }
};

void CaptureSnapshot(bool force) {
    if (!g_webview || !g_hasLoadedOnce || !g_contentPainted || g_isSuspended || g_showingOfflinePage || g_splashHwnd) return;
    DWORD now = GetTickCount();
    if (!force && now - g_lastCaptureTick < 2500) return;
    g_lastCaptureTick = now;

    IStream* stream = nullptr;
    if (SUCCEEDED(SHCreateStreamOnFileW(g_snapshotTmpPath.c_str(),
            STGM_CREATE | STGM_WRITE | STGM_SHARE_DENY_WRITE, &stream)) && stream) {
        auto* handler = new CaptureCompletedHandler(stream);
        g_webview->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_JPEG, stream, handler);
        handler->Release();
        stream->Release();
    }
}

// --- WebView Bridge ---
void PushStateToOverlay() {
    if (!g_webview) return;

    std::wstring script;
    script.reserve(320);
    script += L"window.__deskPaneReceive&&window.__deskPaneReceive({type:'syncState',state:{locked:";
    script += g_locked ? L"true" : L"false";
    script += L",autoMute:"; script += g_autoMute ? L"true" : L"false";
    script += L",lightGlass:"; script += g_lightGlass ? L"true" : L"false";
    script += L",sleepDelay:'" + g_sleepDelay + L"'";
    script += L",monitorIndex:" + std::to_wstring(g_monitorIndex);
    script += L",monitors:[";
    for (size_t i = 0; i < g_monitors.size(); ++i) {
        if (i > 0) script += L",";
        script += L"{index:" + std::to_wstring(g_monitors[i].index) + L",label:'" + g_monitors[i].label + L"'}";
    }
    script += L"]}});";
    g_webview->ExecuteScript(script.c_str(), nullptr);
}

void SendOpenSpotlight(bool fromPill) {
    WakeWebView();
    DismissSplash();
    if (g_locked) SetClickThroughLock(false);

    HWND fg = GetForegroundWindow();
    if (fg != g_hwnd && !(fg != nullptr && IsChild(g_hwnd, fg))) {
        SetForegroundWindow(g_hwnd);
    }
    if (g_controller) g_controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);

    if (g_webview) {
        const wchar_t* cmd = fromPill
            ? L"window.__deskPaneReceive&&window.__deskPaneReceive({type:'toggleSpotlight'});"
            : L"window.__deskPaneReceive&&window.__deskPaneReceive({type:'openSpotlight'});";
        g_webview->ExecuteScript(cmd, nullptr);
    }
}

void TogglePrefsPopover() {
    WakeWebView();
    RefreshMonitors();
    PushStateToOverlay();
    if (g_webview) {
        g_webview->ExecuteScript(L"window.__deskPaneReceive&&window.__deskPaneReceive({type:'togglePrefs'});", nullptr);
    }
}

void NavigateToInput(const std::wstring& raw) {
    if (!g_webview) return;
    WakeWebView();
    g_showingOfflinePage = false;
    g_contentPainted = false;
    std::wstring uri = NormalizeUrlOrPath(raw);
    if (uri != g_lastUrl) {
        g_lastUrl = uri;
        SaveConfigKey(L"LastUrl", g_lastUrl.c_str());
    }
    g_pillDomain = FormatDisplayDomain(uri);
    if (g_pillVisible) RenderPill();
    g_webview->Navigate(uri.c_str());
}

void PickLocalHtmlFile() {
    wchar_t fileBuf[MAX_PATH] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"HTML 网页文件 (*.html;*.htm)\0*.html;*.htm\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"选择要在桌面打开的本地 HTML 文件";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

    if (GetOpenFileNameW(&ofn)) {
        NavigateToInput(fileBuf);
    }
}

void SetClickThroughLock(bool locked) {
    g_locked = locked;
    LONG_PTR ex = GetWindowLongPtrW(g_hwnd, GWL_EXSTYLE);
    if (g_locked) {
        SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED | WS_EX_TRANSPARENT);
        SetLayeredWindowAttributes(g_hwnd, 0, 255, LWA_ALPHA);
        g_prefsOpen = false;
        g_spotOpen = false;
        HidePill(true);
        if (g_triggerHwnd) ShowWindow(g_triggerHwnd, SW_HIDE);
    } else {
        SetWindowLongPtrW(g_hwnd, GWL_EXSTYLE, ex & ~WS_EX_TRANSPARENT);
        if (g_triggerHwnd) ShowWindow(g_triggerHwnd, SW_SHOWNOACTIVATE);
    }
    PushStateToOverlay();
}

void SwitchMonitor(int idx) {
    RefreshMonitors();
    if (idx >= 0 && idx < static_cast<int>(g_monitors.size())) {
        g_monitorIndex = idx;
        SaveConfigKey(L"MonitorIndex", std::to_wstring(g_monitorIndex).c_str());
        ApplyMonitorBounds();
        PushStateToOverlay();
    }
}

void SyncPillAfterPanelChange() {
    if (IsOverlayPanelOpen()) {
        if (g_pillVisible) RenderPill();
    } else if (g_pillVisible) {
        POINT pt = {};
        RECT rc = {};
        if (!GetCursorPos(&pt) || !GetWindowRect(g_pillHwnd, &rc) || !PtInRect(&rc, pt)) {
            HidePill();
        } else {
            RenderPill();
        }
    }
}

// --- WebView2 Event Handlers ---
class GotFocusHandler final : public ComObject<ICoreWebView2FocusChangedEventHandler, IID_ICoreWebView2FocusChangedEventHandler> {
public:
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2Controller*, IUnknown*) override {
        WakeWebView();
        return S_OK;
    }
};

class WebMessageHandler final : public ComObject<ICoreWebView2WebMessageReceivedEventHandler, IID_ICoreWebView2WebMessageReceivedEventHandler> {
public:
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) override {
        LPWSTR raw = nullptr;
        if (FAILED(args->TryGetWebMessageAsString(&raw)) || !raw) return S_OK;
        std::wstring msg(raw);
        CoTaskMemFree(raw);

        const std::wstring type = ExtractJsonString(msg, L"type");
        if (type == L"ready") {
            PushStateToOverlay();
        } else if (type == L"contentPainted") {
            g_contentPainted = true;
            if (g_splashHwnd && g_hwnd) {
                SetTimer(g_hwnd, TIMER_SPLASH_HIDE, 80, nullptr);
            }
            if (g_hwnd && !g_showingOfflinePage) {
                SetTimer(g_hwnd, TIMER_SNAPSHOT_CAPTURE, 1200, nullptr);
            }
        } else if (type == L"retryLastUrl") {
            NavigateToInput(g_lastUrl.empty() ? g_welcomeUrl : g_lastUrl);
        } else if (type == L"prefsState") {
            g_prefsOpen = ExtractJsonBool(msg, L"open", false);
            if (g_prefsOpen) ShowPill();
            SyncPillAfterPanelChange();
        } else if (type == L"spotState") {
            g_spotOpen = ExtractJsonBool(msg, L"open", false);
            SyncPillAfterPanelChange();
        } else if (type == L"navigate") {
            NavigateToInput(ExtractJsonString(msg, L"url"));
        } else if (type == L"pickLocalFile") {
            PickLocalHtmlFile();
        } else if (type == L"goHome") {
            g_prefsOpen = false;
            g_spotOpen = false;
            HidePill();
            NavigateToInput(g_welcomeUrl);
        } else if (type == L"setLocked") {
            SetClickThroughLock(ExtractJsonBool(msg, L"value", g_locked));
        } else if (type == L"setAutoMute") {
            g_autoMute = ExtractJsonBool(msg, L"value", g_autoMute);
            SaveConfigKey(L"AutoMute", g_autoMute ? L"1" : L"0");
        } else if (type == L"setLightGlass") {
            g_lightGlass = ExtractJsonBool(msg, L"value", g_lightGlass);
            SaveConfigKey(L"LightGlass", g_lightGlass ? L"1" : L"0");
            ApplyWebViewDefaultBg();
            if (g_pillVisible) RenderPill();
        } else if (type == L"setSleepDelay") {
            std::wstring v = ExtractJsonString(msg, L"value");
            if (!v.empty()) {
                g_sleepDelay = v;
                g_sleepDelayMs = ParseSleepDelayMs(v);
                SaveConfigKey(L"SleepDelay", g_sleepDelay.c_str());
                if (g_sleepDelayMs < 0) WakeWebView();
                else UpdateSleepTimerState();
            }
        } else if (type == L"setMonitor") {
            std::wstring v = ExtractJsonString(msg, L"value");
            if (!v.empty()) SwitchMonitor(_wtoi(v.c_str()));
        } else if (type == L"quit") {
            PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
        }
        return S_OK;
    }
};

class SourceChangedHandler final : public ComObject<ICoreWebView2SourceChangedEventHandler, IID_ICoreWebView2SourceChangedEventHandler> {
public:
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, ICoreWebView2SourceChangedEventArgs*) override {
        if (g_showingOfflinePage) return S_OK;
        LPWSTR uri = nullptr;
        if (sender && SUCCEEDED(sender->get_Source(&uri)) && uri) {
            if (wcscmp(uri, L"about:blank") != 0) {
                std::wstring domain = FormatDisplayDomain(uri);
                if (domain != g_pillDomain) {
                    g_pillDomain = std::move(domain);
                    if (g_pillVisible) RenderPill();
                }
            }
            CoTaskMemFree(uri);
        }
        return S_OK;
    }
};

class NavCompletedHandler final : public ComObject<ICoreWebView2NavigationCompletedEventHandler, IID_ICoreWebView2NavigationCompletedEventHandler> {
public:
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, ICoreWebView2NavigationCompletedEventArgs* args) override {
        BOOL isSuccess = TRUE;
        COREWEBVIEW2_WEB_ERROR_STATUS errStatus = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
        if (args) {
            args->get_IsSuccess(&isSuccess);
            args->get_WebErrorStatus(&errStatus);
        }

        g_hasLoadedOnce = true;

        // Handle network timeout / offline gracefully without showing white browser error page
        if (!isSuccess && errStatus != COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED) {
            g_showingOfflinePage = true;
            DismissSplash();
            if (sender) {
                sender->NavigateToString(BuildOfflineHtml(g_lastUrl, g_lightGlass).c_str());
            }
            return S_OK;
        }

        // Keep cached splash visible until real contentPainted arrives (fallback 4.5s if page has no text/media)
        if (g_splashHwnd && g_hwnd) {
            SetTimer(g_hwnd, TIMER_SPLASH_HIDE, g_contentPainted ? 80 : 4500, nullptr);
        }

        if (!g_showingOfflinePage) {
            LPWSTR uri = nullptr;
            if (sender && SUCCEEDED(sender->get_Source(&uri)) && uri) {
                if (wcscmp(uri, L"about:blank") != 0) {
                    if (g_lastUrl != uri) {
                        g_lastUrl = uri;
                        SaveConfigKey(L"LastUrl", g_lastUrl.c_str());
                    }
                    std::wstring domain = FormatDisplayDomain(uri);
                    if (domain != g_pillDomain) {
                        g_pillDomain = std::move(domain);
                        if (g_pillVisible) RenderPill();
                    }
                }
                CoTaskMemFree(uri);
            }
            // Refresh cached snapshot once real content is painted
            if (g_hwnd && g_contentPainted) SetTimer(g_hwnd, TIMER_SNAPSHOT_CAPTURE, 1200, nullptr);
        }

        g_prefsOpen = false;
        g_spotOpen = false;
        PushStateToOverlay();
        return S_OK;
    }
};

class ControllerCompletedHandler final : public ComObject<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler> {
public:
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Controller* controller) override {
        if (FAILED(result) || !controller) return S_OK;

        g_controller = controller;
        g_controller->AddRef();
        g_controller->get_CoreWebView2(&g_webview);

        RECT bounds = {};
        GetClientRect(g_hwnd, &bounds);
        g_controller->put_Bounds(bounds);
        ApplyWebViewDefaultBg();
        // Always visible behind g_splashHwnd so Chromium paints live frames at full speed -> zero-flash swap!
        g_controller->put_IsVisible(TRUE);

        if (g_splashHwnd && g_hwnd) {
            SetTimer(g_hwnd, TIMER_SPLASH_TIMEOUT, 12000, nullptr);
        }

        EventRegistrationToken tok = {};
        auto* focusHandler = new GotFocusHandler();
        g_controller->add_GotFocus(focusHandler, &tok);
        focusHandler->Release();

        if (g_webview) {
            ICoreWebView2Settings* settings = nullptr;
            if (SUCCEEDED(g_webview->get_Settings(&settings)) && settings) {
                settings->put_AreDefaultContextMenusEnabled(TRUE);
                settings->put_AreDevToolsEnabled(FALSE);
                settings->put_IsStatusBarEnabled(FALSE);
                settings->Release();
            }

            g_webview->AddScriptToExecuteOnDocumentCreated(kOverlayInitScript, nullptr);

            auto* msgHandler = new WebMessageHandler();
            g_webview->add_WebMessageReceived(msgHandler, &tok);
            msgHandler->Release();

            auto* srcHandler = new SourceChangedHandler();
            g_webview->add_SourceChanged(srcHandler, &tok);
            srcHandler->Release();

            auto* navHandler = new NavCompletedHandler();
            g_webview->add_NavigationCompleted(navHandler, &tok);
            navHandler->Release();

            const std::wstring& startUrl = g_lastUrl.empty() ? g_welcomeUrl : g_lastUrl;
            g_webview->Navigate(startUrl.c_str());
        }
        return S_OK;
    }
};

class EnvCompletedHandler final : public ComObject<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler> {
public:
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Environment* env) override {
        if (FAILED(result) || !env) {
            DismissSplash();
            MessageBoxW(nullptr, L"无法初始化 Microsoft Edge WebView2 运行时，请确认系统已安装 WebView2。", L"Desk Pane", MB_ICONERROR);
            return S_OK;
        }
        auto* ctrlHandler = new ControllerCompletedHandler();
        env->CreateCoreWebView2Controller(g_hwnd, ctrlHandler);
        ctrlHandler->Release();
        return S_OK;
    }
};

void InitWebView2() {
    std::wstring dllPath = g_exeDir + L"\\WebView2Loader.dll";
    HMODULE hLoader = LoadLibraryW(dllPath.c_str());
    if (!hLoader) hLoader = LoadLibraryW(L"WebView2Loader.dll");
    if (!hLoader) {
        DismissSplash();
        MessageBoxW(nullptr, L"缺少 WebView2Loader.dll，请重新运行 Desk Pane 安装包。", L"Desk Pane", MB_ICONERROR);
        PostQuitMessage(1);
        return;
    }

    auto fnCreate = reinterpret_cast<PFN_CreateCoreWebView2EnvironmentWithOptions>(
        reinterpret_cast<void*>(GetProcAddress(hLoader, "CreateCoreWebView2EnvironmentWithOptions")));
    if (!fnCreate) {
        DismissSplash();
        MessageBoxW(nullptr, L"WebView2Loader.dll 版本不兼容。", L"Desk Pane", MB_ICONERROR);
        PostQuitMessage(1);
        return;
    }

    SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", L"--hide-scrollbars");

    std::wstring userData = g_appDataDir + L"\\WebView2Data";
    auto* envHandler = new EnvCompletedHandler();
    HRESULT hr = fnCreate(nullptr, userData.c_str(), nullptr, envHandler);
    envHandler->Release();
    if (FAILED(hr)) {
        DismissSplash();
        MessageBoxW(nullptr, L"启动 WebView2 失败，请确认 Windows 11 已安装 Edge WebView2 Runtime。", L"Desk Pane", MB_ICONERROR);
    }
}

// --- System Tray ---
void AddTrayIcon(HWND hwnd) {
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = LoadIconW(g_hInst, MAKEINTRESOURCEW(1));
    lstrcpynW(g_nid.szTip, L"Desk Pane (Alt+Space 输入网址)", ARRAYSIZE(g_nid.szTip));
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

void ShowTrayMenu(HWND hwnd) {
    RefreshMonitors();
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN_SPOT, L"输入网址 / 指令 (Alt+Space)");
    AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN_FILE, L"打开本地 .html 文件...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    HMENU monMenu = CreatePopupMenu();
    for (const auto& m : g_monitors) {
        AppendMenuW(monMenu, MF_STRING | (m.index == g_monitorIndex ? MF_CHECKED : 0),
                    ID_TRAY_MON_BASE + m.index, m.label.c_str());
    }
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(monMenu), L"选择显示器");

    AppendMenuW(menu, MF_STRING | (g_locked ? MF_CHECKED : 0), ID_TRAY_LOCK, L"防误触锁定穿透 (Ctrl+Alt+L)");
    AppendMenuW(menu, MF_STRING | (IsAutoStartEnabled() ? MF_CHECKED : 0), ID_TRAY_AUTOSTART, L"开机自启动");
    AppendMenuW(menu, MF_STRING, ID_TRAY_HOME, L"返回欢迎页");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_QUIT, L"退出 Desk Pane");

    POINT pt = {};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
}

// --- Main Window Procedure ---
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return g_snapshotBmp ? 1 : DefWindowProcW(hwnd, msg, wParam, lParam);
    case WM_PAINT: {
        if (g_snapshotBmp) {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc = {};
            GetClientRect(hwnd, &rc);
            HDC memDC = CreateCompatibleDC(hdc);
            HGDIOBJ old = SelectObject(memDC, g_snapshotBmp);
            SetStretchBltMode(hdc, HALFTONE);
            StretchBlt(hdc, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                       memDC, 0, 0, g_snapshotW, g_snapshotH, SRCCOPY);
            SelectObject(memDC, old);
            DeleteDC(memDC);
            EndPaint(hwnd, &ps);
            return 0;
        }
        break;
    }
    case WM_WINDOWPOSCHANGING: {
        if (auto* wp = reinterpret_cast<WINDOWPOS*>(lParam)) {
            wp->hwndInsertAfter = HWND_BOTTOM;
            wp->flags &= ~SWP_NOZORDER;
        }
        return 0;
    }
    case WM_SIZE: {
        if (wParam == SIZE_MINIMIZED) {
            ShowWindow(hwnd, SW_RESTORE);
            ApplyMonitorBounds();
            return 0;
        }
        if (g_controller) {
            RECT rc = {};
            GetClientRect(hwnd, &rc);
            g_controller->put_Bounds(rc);
        }
        return 0;
    }
    case WM_DISPLAYCHANGE: {
        RefreshMonitors();
        ApplyMonitorBounds();
        PushStateToOverlay();
        return 0;
    }
    case WM_SETTINGCHANGE: {
        if (wParam == SPI_SETWORKAREA) {
            RefreshMonitors();
            ApplyMonitorBounds();
        }
        return 0;
    }
    case WM_ACTIVATE: {
        if (LOWORD(wParam) != WA_INACTIVE) {
            WakeWebView();
        } else {
            // Save latest rendered screen (including SPA page turns & local pages) when leaving desktop
            CaptureSnapshot();
            UpdateSleepTimerState();
        }
        return 0;
    }
    case WM_HOTKEY: {
        if (wParam == HOTKEY_SPOTLIGHT) SendOpenSpotlight(false);
        else if (wParam == HOTKEY_LOCK) SetClickThroughLock(!g_locked);
        return 0;
    }
    case WM_TIMER: {
        if (wParam == TIMER_SLEEP && g_sleepDelayMs >= 0) {
            HWND fg = GetForegroundWindow();
            if (fg == hwnd || (fg != nullptr && IsChild(hwnd, fg))) {
                WakeWebView();
            } else if (g_hasLoadedOnce) {
                if (g_unfocusedMs < 600000) g_unfocusedMs += 1000;
                if (!g_isSuspended && g_unfocusedMs >= static_cast<DWORD>(g_sleepDelayMs)) {
                    SuspendWebView();
                }
            }
        } else if (wParam == TIMER_SNAPSHOT_CAPTURE) {
            KillTimer(hwnd, TIMER_SNAPSHOT_CAPTURE);
            CaptureSnapshot(true);
        } else if (wParam == TIMER_SNAPSHOT_PERIODIC) {
            CaptureSnapshot(false);
        } else if (wParam == TIMER_SPLASH_HIDE || wParam == TIMER_SPLASH_TIMEOUT) {
            DismissSplash();
            if (g_contentPainted) SetTimer(hwnd, TIMER_SNAPSHOT_CAPTURE, 1200, nullptr);
        }
        return 0;
    }
    case WM_TRAYICON: {
        if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) ShowTrayMenu(hwnd);
        else if (lParam == WM_LBUTTONDBLCLK) SendOpenSpotlight(false);
        return 0;
    }
    case WM_COMMAND: {
        UINT id = LOWORD(wParam);
        if (id >= ID_TRAY_MON_BASE && id < ID_TRAY_MON_BASE + 32) {
            SwitchMonitor(static_cast<int>(id - ID_TRAY_MON_BASE));
            return 0;
        }
        switch (id) {
        case ID_TRAY_OPEN_SPOT: SendOpenSpotlight(false); break;
        case ID_TRAY_OPEN_FILE: PickLocalHtmlFile(); break;
        case ID_TRAY_LOCK:      SetClickThroughLock(!g_locked); break;
        case ID_TRAY_AUTOSTART: ToggleAutoStart(); break;
        case ID_TRAY_HOME:      NavigateToInput(g_welcomeUrl); break;
        case ID_TRAY_QUIT:      PostMessageW(hwnd, WM_CLOSE, 0, 0); break;
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (g_sleepTimerActive) KillTimer(hwnd, TIMER_SLEEP);
        KillTimer(hwnd, TIMER_SNAPSHOT_CAPTURE);
        KillTimer(hwnd, TIMER_SNAPSHOT_PERIODIC);
        DismissSplash();
        UnregisterHotKey(hwnd, HOTKEY_SPOTLIGHT);
        UnregisterHotKey(hwnd, HOTKEY_LOCK);
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        if (g_pillHwnd) { DestroyWindow(g_pillHwnd); g_pillHwnd = nullptr; }
        FreePillBuffer();
        if (g_triggerHwnd) { DestroyWindow(g_triggerHwnd); g_triggerHwnd = nullptr; }
        if (g_webview) { g_webview->Release(); g_webview = nullptr; }
        if (g_controller) { g_controller->Close(); g_controller->Release(); g_controller = nullptr; }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR lpCmdLine, int) {
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"DeskPane_SingleInstance_Mutex_v1");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    g_hInst = hInst;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Gdiplus::GdiplusStartupInput gdipIn;
    Gdiplus::GdiplusStartup(&g_gdiplusToken, &gdipIn, nullptr);

    InitPaths();
    LoadConfig();
    LoadStartupSnapshot();
    RefreshMonitors();

    if (lpCmdLine && lpCmdLine[0] != L'\0') {
        g_lastUrl = NormalizeUrlOrPath(lpCmdLine);
        g_pillDomain = FormatDisplayDomain(g_lastUrl);
    }

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(20, 22, 27));
    wc.lpszClassName = L"DeskPaneDesktopWindowClass";
    RegisterClassExW(&wc);

    WNDCLASSEXW sc = {};
    sc.cbSize = sizeof(sc);
    sc.lpfnWndProc = SplashWndProc;
    sc.hInstance = hInst;
    sc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    sc.lpszClassName = L"DeskPaneSplashClass";
    RegisterClassExW(&sc);

    WNDCLASSEXW tc = {};
    tc.cbSize = sizeof(tc);
    tc.lpfnWndProc = TriggerWndProc;
    tc.hInstance = hInst;
    tc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    tc.lpszClassName = L"DeskPaneTriggerClass";
    RegisterClassExW(&tc);

    WNDCLASSEXW pc = {};
    pc.cbSize = sizeof(pc);
    pc.lpfnWndProc = PillWndProc;
    pc.hInstance = hInst;
    pc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pc.lpszClassName = L"DeskPanePillClass";
    RegisterClassExW(&pc);

    // Compute exact target monitor bounds BEFORE creating windows (zero 1280x720 flash)
    const MonitorEntry& mon = g_monitors[g_monitorIndex];
    int initX = mon.rcWork.left;
    int initY = mon.rcWork.top;
    int initW = mon.rcWork.right - mon.rcWork.left;
    int initH = mon.rcWork.bottom - mon.rcWork.top;
    if (mon.rcWork.left == mon.rcMonitor.left && mon.rcWork.top == mon.rcMonitor.top &&
        mon.rcWork.right == mon.rcMonitor.right && mon.rcWork.bottom == mon.rcMonitor.bottom && initH > 100) {
        initH -= 1;
    }

    HWND progman = FindWindowW(L"Progman", nullptr);
    g_hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW,
        wc.lpszClassName,
        L"Desk Pane",
        WS_POPUP | WS_CLIPCHILDREN,
        initX, initY, initW, initH,
        progman, nullptr, hInst, nullptr
    );

    // Independent cached snapshot splash window created & painted at full monitor bounds FIRST
    if (g_snapshotBmp) {
        g_splashHwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            sc.lpszClassName,
            L"",
            WS_POPUP | WS_VISIBLE,
            initX, initY, initW, initH,
            g_hwnd, nullptr, hInst, nullptr
        );
        UpdateWindow(g_splashHwnd);
    }

    g_triggerHwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        tc.lpszClassName,
        L"",
        WS_POPUP | WS_VISIBLE,
        initX, initY, initW, 8,
        g_hwnd, nullptr, hInst, nullptr
    );
    SetLayeredWindowAttributes(g_triggerHwnd, 0, 1, LWA_ALPHA);

    g_pillHwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        pc.lpszClassName,
        L"",
        WS_POPUP,
        initX, initY, g_pillW, g_pillH,
        g_hwnd, nullptr, hInst, nullptr
    );

    ApplyMonitorBounds();
    AddTrayIcon(g_hwnd);
    SetTimer(g_hwnd, TIMER_SNAPSHOT_PERIODIC, 15000, nullptr);

    if (!RegisterHotKey(g_hwnd, HOTKEY_SPOTLIGHT, MOD_ALT | MOD_NOREPEAT, VK_SPACE)) {
        RegisterHotKey(g_hwnd, HOTKEY_SPOTLIGHT, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'K');
    }
    RegisterHotKey(g_hwnd, HOTKEY_LOCK, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'L');
    UpdateSleepTimerState();

    InitWebView2();

    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (wc.hbrBackground) DeleteObject(wc.hbrBackground);
    Gdiplus::GdiplusShutdown(g_gdiplusToken);
    CoUninitialize();
    if (hMutex) CloseHandle(hMutex);
    return 0;
}
