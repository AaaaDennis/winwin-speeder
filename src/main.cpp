#include "app.h"
#include "json.h"
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <tlhelp32.h>
// GDI+ 只在 GUI 绘制里用，CLI 版也用同一份源码，头文件无副作用
#include <objidl.h>
#include <gdiplus.h>
using namespace Gdiplus;
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <map>
#include <string>
#include <vector>

// ---------------- 全局 ----------------
static HINSTANCE g_inst = nullptr;
static HWND g_main = nullptr, g_home = nullptr, g_page = nullptr;
static HFONT g_font = nullptr, g_fontBold = nullptr, g_fontTitle = nullptr;
static HFONT g_fontMono = nullptr, g_fontSmall = nullptr, g_fontBig = nullptr;
static HFONT g_fontSub = nullptr, g_fontCard = nullptr, g_fontH2 = nullptr;
static HBRUSH g_bgBrush = nullptr;

static Catalog g_cat;
static Profile g_prof;
static std::vector<const Action*> g_actions;
static std::wstring g_presetId;
static std::map<std::wstring, std::vector<std::wstring>> g_saved;

// 配置页状态（全自绘，不再用 ListView）
struct RowInfo { std::wstring risk, cur, nv; };
static std::vector<char> g_checked;       // 与 g_actions 一一对应
static std::vector<RowInfo> g_rows;       // 与 g_actions 一一对应
static std::map<std::wstring, RowInfo> g_rowCache;  // 同一会话内只读一次现状
static std::wstring g_descText, g_logText;
static int g_scroll = 0, g_sel = -1;
static int g_hover = 0;                   // 当前鼠标悬停的可点区域
static std::wstring g_toast;              // 页内一次性的提示文字
static ULONGLONG g_toastUntil = 0;
static bool g_pageShown = false;

// 实时监控
static int g_cpu = -1, g_gpu = -1, g_mem = -1;
static ULONGLONG g_lastIdle = 0, g_lastTotal = 0;
static bool g_cpuReady = false;

struct GpuMon {
    PDH_HQUERY q = nullptr;
    std::vector<PDH_HCOUNTER> cs;
    bool ready = false;

    void Init() {
        if (PdhOpenQueryW(nullptr, 0, &q) != ERROR_SUCCESS) { q = nullptr; return; }
        const wchar_t* path = L"\\GPU Engine(*)\\Utilization Percentage";
        DWORD len = 0;
        PdhExpandWildCardPathW(nullptr, path, nullptr, &len, 0);
        if (len == 0) return;
        std::vector<wchar_t> buf(len + 2, 0);
        if (PdhExpandWildCardPathW(nullptr, path, buf.data(), &len, 0) != ERROR_SUCCESS) return;
        for (wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) {
            std::wstring one(p);
            if (one.find(L"engtype_3D") == std::wstring::npos) continue;
            PDH_HCOUNTER c = nullptr;
            if (PdhAddCounterW(q, one.c_str(), 0, &c) == ERROR_SUCCESS) cs.push_back(c);
        }
        if (cs.empty()) return;
        PdhCollectQueryData(q);
        ready = true;
    }

    int Sample() {
        if (!ready) return -1;
        if (PdhCollectQueryData(q) != ERROR_SUCCESS) return -1;
        double sum = 0;
        bool any = false;
        for (size_t i = 0; i < cs.size(); ++i) {
            PDH_FMT_COUNTERVALUE v{};
            if (PdhGetFormattedCounterValue(cs[i], PDH_FMT_DOUBLE, nullptr, &v) == ERROR_SUCCESS &&
                v.CStatus == PDH_CSTATUS_VALID_DATA) {
                sum += v.doubleValue;
                any = true;
            }
        }
        if (!any) return -1;
        if (sum > 100.0) sum = 100.0;
        if (sum < 0) sum = 0;
        return (int)(sum + 0.5);
    }
};
static GpuMon g_gpuMon;

static const wchar_t* kAntiCheat[] = {
    L"vgc", L"vgk", L"vgtray", L"EasyAntiCheat", L"EasyAntiCheat_EOS", L"BEService", L"BEDaisy",
    L"RiotClientServices", L"ACE-BASE", L"ACE-GAME", L"AntiCheatExpert", L"TenSafe", L"TenSafe_1",
    L"SGuard", L"SGuard64", L"nProtect", L"XignCode", nullptr
};
static const wchar_t* kGames[] = {
    L"VALORANT-Win64-Shipping", L"VALORANT", L"DeltaForceClient-Win64-Shipping",
    L"DeltaForce-Win64-Shipping", L"DeltaForceClient", L"r5apex", L"LeagueClient", L"League of Legends", nullptr
};

static std::vector<std::wstring> ListOf(const wchar_t** arr) {
    std::vector<std::wstring> v;
    for (int i = 0; arr[i]; ++i) v.push_back(arr[i]);
    return v;
}

// ---------------- 控件工具 ----------------
static HWND MkText(HWND p, const wchar_t* t, int x, int y, int w, int h, HFONT f = nullptr, DWORD extra = 0) {
    HWND hw = CreateWindowExW(0, L"STATIC", t, WS_CHILD | WS_VISIBLE | extra, x, y, w, h, p, nullptr, g_inst, nullptr);
    if (f) SendMessageW(hw, WM_SETFONT, (WPARAM)f, TRUE);
    return hw;
}
static HWND MkEdit(HWND p, int x, int y, int w, int h, DWORD extra = 0) {
    HWND hw = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | extra,
        x, y, w, h, p, nullptr, g_inst, nullptr);
    SendMessageW(hw, WM_SETFONT, (WPARAM)g_font, TRUE);
    return hw;
}
static HWND MkButton(HWND p, int id, const wchar_t* t, int x, int y, int w, int h, HFONT f = nullptr, DWORD extra = 0) {
    HWND hw = CreateWindowExW(0, L"BUTTON", t, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | extra,
        x, y, w, h, p, (HMENU)(INT_PTR)id, g_inst, nullptr);
    SendMessageW(hw, WM_SETFONT, (WPARAM)(f ? f : g_font), TRUE);
    return hw;
}

enum {
    HIT_NONE = 0,
    HIT_CARD_GAME = 1, HIT_CARD_DEV, HIT_CARD_GEEK,
    HIT_GEAR_GAME, HIT_GEAR_DEV, HIT_GEAR_GEEK,
    HIT_STOP, HIT_BACK, HIT_SAVE, HIT_DEFAULT, HIT_LOG, HIT_ROW, HIT_BUG
};
#define ID_TIMER_MON 1

// ---------------- 配色 ----------------
static const COLORREF kBgTop      = RGB(21, 27, 39);
static const COLORREF kBgBottom    = RGB(9, 11, 15);
static const COLORREF kCardFill    = RGB(32, 40, 53);
static const COLORREF kCardFillHi  = RGB(40, 50, 66);
static const COLORREF kCardBorder  = RGB(60, 71, 89);
static const COLORREF kCardBorderHi= RGB(112, 128, 152);
static const COLORREF kTextMain    = RGB(240, 243, 248);
static const COLORREF kTextDim     = RGB(150, 159, 173);
static const COLORREF kTextFaint   = RGB(112, 121, 134);
static const COLORREF kAccent      = RGB(255, 148, 54);
static const COLORREF kCpuCol      = RGB(66, 132, 246);
static const COLORREF kGpuCol      = RGB(40, 198, 160);
static const COLORREF kMemCol      = RGB(246, 152, 48);
static const COLORREF kPrimary     = RGB(52, 112, 232);
static const COLORREF kTrack       = RGB(44, 53, 69);
static const COLORREF kPanelFill   = RGB(24, 30, 41);

// 首页布局（客户区 960×560）
static const RECT kHomeStop   = { 764, 32, 912, 74 };
static const RECT kHomeBug    = { 612, 32, 752, 74 };
static const RECT kCardGame   = { 48, 210, 440, 314 };
static const RECT kCardDev    = { 520, 210, 912, 314 };
static const RECT kCardGeek   = { 48, 332, 440, 436 };

// 配置页布局
static const RECT kCfgBack    = { 24, 16, 140, 50 };
static const RECT kCfgTable   = { 24, 76, 936, 352 };
static const RECT kCfgDesc    = { 24, 374, 936, 424 };
static const RECT kCfgLog     = { 24, 446, 936, 492 };
static const RECT kCfgSave    = { 24, 500, 164, 538 };
static const RECT kCfgDefault = { 176, 500, 296, 538 };
static const RECT kCfgLogBtn  = { 308, 500, 400, 538 };
#define CFG_ROW_H 30

// ---------------- 监控 ----------------
static void SampleCpu() {
    FILETIME fi, fk, fu;
    if (!GetSystemTimes(&fi, &fk, &fu)) return;
    ULARGE_INTEGER i, k, u;
    i.LowPart = fi.dwLowDateTime; i.HighPart = fi.dwHighDateTime;
    k.LowPart = fk.dwLowDateTime; k.HighPart = fk.dwHighDateTime;
    u.LowPart = fu.dwLowDateTime; u.HighPart = fu.dwHighDateTime;
    ULONGLONG total = k.QuadPart + u.QuadPart;
    if (!g_cpuReady) {
        g_lastIdle = i.QuadPart;
        g_lastTotal = total;
        g_cpuReady = true;
        return;
    }
    ULONGLONG di = i.QuadPart - g_lastIdle;
    ULONGLONG dt = total - g_lastTotal;
    g_lastIdle = i.QuadPart;
    g_lastTotal = total;
    if (dt == 0) return;
    double usage = 1.0 - (double)di / (double)dt;
    if (usage < 0) usage = 0;
    if (usage > 1) usage = 1;
    g_cpu = (int)(usage * 100 + 0.5);
}

static void SampleMem() {
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) g_mem = (int)ms.dwMemoryLoad;
}

static void SampleAll() {
    SampleCpu();
    SampleMem();
    g_gpu = g_gpuMon.Sample();
}

// ---------------- 绘图工具（GDI+ 画形状，GDI 画文字） ----------------
static void MakeRoundPath(GraphicsPath& path, const RectF& r, float rad) {
    if (rad < 0.5f) rad = 0.5f;
    float d = rad * 2;
    path.AddArc(r.X, r.Y, d, d, 180, 90);
    path.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    path.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    path.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    path.CloseFigure();
}

// 玻璃高光：圆角内一层自上而下的白色渐变 + 顶部 1px 亮线
static void GlassHighlight(HDC dc, const RECT& rc, float rad) {
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    RectF r((REAL)rc.left, (REAL)rc.top, (REAL)(rc.right - rc.left), (REAL)(rc.bottom - rc.top));
    GraphicsPath p;
    MakeRoundPath(p, r, rad);
    g.SetClip(&p);
    LinearGradientBrush br(PointF(r.X, r.Y - 2.0f), PointF(r.X, r.Y + r.Height * 0.48f),
                           Color(16, 255, 255, 255), Color(0, 255, 255, 255));
    g.FillRectangle(&br, r);
    g.ResetClip();
}

static void FillRound(HDC dc, const RECT& rc, float rad, COLORREF fill, COLORREF border = CLR_INVALID) {
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    RectF r((REAL)rc.left, (REAL)rc.top, (REAL)(rc.right - rc.left), (REAL)(rc.bottom - rc.top));
    GraphicsPath p;
    MakeRoundPath(p, r, rad);
    SolidBrush br(Color(255, GetRValue(fill), GetGValue(fill), GetBValue(fill)));
    g.FillPath(&br, &p);
    if (border != CLR_INVALID) {
        Pen pen(Color(255, GetRValue(border), GetGValue(border), GetBValue(border)), 1.0f);
        g.DrawPath(&pen, &p);
    }
}

static void FillRoundGrad(HDC dc, const RECT& rc, float rad, COLORREF top, COLORREF bottom, COLORREF border) {
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    RectF r((REAL)rc.left, (REAL)rc.top, (REAL)(rc.right - rc.left), (REAL)(rc.bottom - rc.top));
    GraphicsPath p;
    MakeRoundPath(p, r, rad);
    LinearGradientBrush br(PointF(r.X, r.Y), PointF(r.X, r.GetBottom()),
                           Color(255, GetRValue(top), GetGValue(top), GetBValue(top)),
                           Color(255, GetRValue(bottom), GetGValue(bottom), GetBValue(bottom)));
    g.FillPath(&br, &p);
    if (border != CLR_INVALID) {
        Pen pen(Color(255, GetRValue(border), GetGValue(border), GetBValue(border)), 1.0f);
        g.DrawPath(&pen, &p);
    }
}

static void PaintBackdrop(HDC dc, const RECT& rc) {
    Graphics g(dc);
    LinearGradientBrush bg(Point(0, rc.top), Point(0, rc.bottom),
                           Color(255, 22, 28, 40), Color(255, 8, 10, 14));
    g.FillRectangle(&bg, 0, 0, rc.right, rc.bottom);

    // 左上冷光，让纯渐变不那么死
    GraphicsPath glow;
    glow.AddEllipse(-180.0f, -300.0f, 980.0f, 700.0f);
    PathGradientBrush pgb(&glow);
    pgb.SetCenterColor(Color(58, 62, 116, 198));
    Color surround[] = { Color(0, 0, 0, 0) };
    int n = 1;
    pgb.SetSurroundColors(surround, &n);
    g.FillPath(&pgb, &glow);
}

static void Txt(HDC dc, const wchar_t* s, RECT r, HFONT f, COLORREF c, UINT flags) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    HFONT old = (HFONT)SelectObject(dc, f ? f : g_font);
    DrawTextW(dc, s, -1, &r, flags);
    SelectObject(dc, old);
}

// 一条紧凑进度：标签 + 圆角条 + 百分比，整体宽度 w
static void DrawMeter(HDC dc, int x, int y, int w, const wchar_t* label, int v, COLORREF color) {
    RECT lab{ x, y, x + 42, y + 26 };
    Txt(dc, label, lab, g_fontSub, kTextDim, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    int bx = x + 44, bw = w - 44 - 54;
    RECT track{ bx, y + 8, bx + bw, y + 18 };
    FillRound(dc, track, 5.0f, kTrack);
    if (v > 0) {
        int fw = (int)(bw * (v > 100 ? 100 : v) / 100.0);
        if (fw < 10) fw = 10;
        RECT fill{ bx, y + 8, bx + fw, y + 18 };
        COLORREF c = (v >= 85) ? RGB(214, 78, 64) : color;
        FillRound(dc, fill, 5.0f, c);
    }
    std::wstring t = (v >= 0) ? (IntToW(v) + L"%") : L"—";
    RECT num{ x + w - 52, y, x + w, y + 26 };
    Txt(dc, t.c_str(), num, g_fontBold, (v >= 0) ? kTextMain : kTextFaint, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
}

// ---------------- 进程统计（任务管理器口径近似） ----------------
struct ProcStats { int apps = 0, bg = 0, win = 0; };
static ProcStats g_pstats;
static std::map<DWORD, int> g_sysCache;

static bool IsSystemOwner(DWORD pid) {
    bool sys = false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    HANDLE tok = nullptr;
    if (OpenProcessToken(h, TOKEN_QUERY, &tok)) {
        DWORD len = 0;
        GetTokenInformation(tok, TokenUser, nullptr, 0, &len);
        if (len) {
            std::vector<BYTE> buf(len);
            if (GetTokenInformation(tok, TokenUser, buf.data(), len, &len)) {
                PSID sid = ((TOKEN_USER*)buf.data())->User.Sid;
                if (IsWellKnownSid(sid, WinLocalSystemSid) ||
                    IsWellKnownSid(sid, WinLocalServiceSid) ||
                    IsWellKnownSid(sid, WinNetworkServiceSid)) sys = true;
            }
        }
        CloseHandle(tok);
    }
    CloseHandle(h);
    return sys;
}

static ProcStats SampleProcStats() {
    ProcStats st;
    DWORD mySid = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &mySid);

    std::vector<DWORD> vis;
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        if (!IsWindowVisible(h)) return TRUE;
        if (GetWindow(h, GW_OWNER)) return TRUE;
        RECT r{};
        if (!GetWindowRect(h, &r) || r.right - r.left <= 0) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid) ((std::vector<DWORD>*)lp)->push_back(pid);
        return TRUE;
    }, (LPARAM)&vis);

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return st;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            DWORD pid = pe.th32ProcessID;
            if (pid <= 4) continue;
            DWORD sid = 0;
            if (!ProcessIdToSessionId(pid, &sid)) continue;
            bool sys = false;
            if (sid != mySid) {
                sys = true;
            } else {
                std::map<DWORD, int>::const_iterator it = g_sysCache.find(pid);
                if (it != g_sysCache.end()) sys = it->second != 0;
                else { sys = IsSystemOwner(pid); if (g_sysCache.size() < 4000) g_sysCache[pid] = sys ? 1 : 0; }
            }
            if (sys) { st.win++; continue; }
            bool visible = false;
            for (size_t i = 0; i < vis.size(); ++i) if (vis[i] == pid) { visible = true; break; }
            if (visible) st.apps++; else st.bg++;
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return st;
}

static void DrawProcStats(HDC dc, int y) {
    wchar_t buf[256];
    swprintf(buf, 256, L"应用 %d    后台进程 %d    Windows 进程 %d",
             g_pstats.apps, g_pstats.bg, g_pstats.win);
    RECT r{ 48, y, 912, y + 22 };
    Txt(dc, buf, r, g_fontSmall, kTextFaint, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

// ---------------- Bug 反馈 ----------------
static void CopyToClipboard(const std::wstring& s) {
    if (!OpenClipboard(nullptr)) return;
    EmptyClipboard();
    size_t bytes = (s.size() + 1) * sizeof(wchar_t);
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (h) {
        void* p = GlobalLock(h);
        if (p) { memcpy(p, s.c_str(), bytes); GlobalUnlock(h); SetClipboardData(CF_UNICODETEXT, h); }
    }
    CloseClipboard();
}

static std::wstring BugReportText() {
    std::wstring s;
    s += L"### WinWin Speeder 问题反馈\r\n\r\n";
    s += L"版本：1.3  (x64, MinGW)\r\n";
    s += L"时间：" + NowText() + L"\r\n";
    s += L"系统：" + g_prof.os + L"\r\n";
    s += L"机型：" + g_prof.chassis + (g_prof.isLaptop ? L"（笔记本）" : L"（台式机）") + L"\r\n";
    s += L"CPU：" + g_prof.cpu + L"    内存：" + IntToW((int)(g_prof.ramGB + 0.5)) + L" GB\r\n";
    if (!g_prof.gpus.empty()) {
        const GpuInfo& g0 = g_prof.gpus[0];
        s += L"显卡：" + g0.name + L"    驱动：" + g0.driver + L"\r\n";
    }
    s += L"当前占用：CPU " + IntToW(g_cpu) + L"%   GPU " + (g_gpu < 0 ? std::wstring(L"—") : IntToW(g_gpu) + L"%") +
         L"   内存 " + IntToW(g_mem) + L"%\r\n";
    s += L"进程统计：应用 " + IntToW(g_pstats.apps) + L" / 后台 " + IntToW(g_pstats.bg) + L" / Windows " + IntToW(g_pstats.win) + L"\r\n\r\n";
    s += L"### 复现步骤\r\n1. \r\n2. \r\n3. \r\n\r\n### 期望结果\r\n\r\n\r\n### 实际结果\r\n\r\n\r\n";
    s += L"### 相关文件\r\n";
    s += L"预设：" + ResolveConfigPath() + L"\r\n";
    s += L"日志目录：" + DataDir() + L"\\logs\r\n";
    s += L"最近快照：" + DataDir() + L"\\snapshots\\last.json\r\n";
    return s;
}

static void ShowBugReport() {
    std::wstring body = BugReportText();
    EnsureDir(DataDir());
    EnsureDir(DataDir() + L"\\logs");
    std::wstring path = DataDir() + L"\\logs\\bug-report-" + NowFileStamp() + L".txt";
    bool saved = WriteAllTextUtf8(path, body);
    CopyToClipboard(body);
    g_toast = saved ? L"反馈报告已生成，内容已复制到剪贴板。" : L"报告写入失败，内容已复制到剪贴板。";
    g_toastUntil = GetTickCount64() + 7000;
    InvalidateRect(g_home, nullptr, FALSE);
}
// 齿轮按钮：圆形底 + 细线齿轮
static void DrawGearButton(HDC dc, int cx, int cy, int rad, bool hover, COLORREF holeColor) {
    RECT circle{ cx - rad, cy - rad, cx + rad, cy + rad };
    FillRound(dc, circle, (float)rad, hover ? RGB(70, 86, 110) : RGB(38, 47, 62),
              hover ? RGB(176, 196, 222) : RGB(84, 97, 118));

    int gap = rad / 2 + 2;
    RECT h{ cx - gap, cy - gap, cx + gap, cy + gap };
    FillRound(dc, h, (float)gap, holeColor);

    const double rOut = rad * 0.50, rIn = rad * 0.37, hole = rad * 0.15;
    const int N = 8;
    const double PI2 = 6.283185307179586;
    POINT pts[32];
    for (int i = 0; i < N; ++i) {
        double base = i * PI2 / N;
        double w = 0.19, g = 0.09;
        double a1 = base - w, a2 = base + w, a3 = base + w + g, a4 = base + PI2 / N - w - g;
        pts[i * 4 + 0].x = cx + (LONG)lround(cos(a1) * rOut); pts[i * 4 + 0].y = cy + (LONG)lround(sin(a1) * rOut);
        pts[i * 4 + 1].x = cx + (LONG)lround(cos(a2) * rOut); pts[i * 4 + 1].y = cy + (LONG)lround(sin(a2) * rOut);
        pts[i * 4 + 2].x = cx + (LONG)lround(cos(a3) * rIn);  pts[i * 4 + 2].y = cy + (LONG)lround(sin(a3) * rIn);
        pts[i * 4 + 3].x = cx + (LONG)lround(cos(a4) * rIn);  pts[i * 4 + 3].y = cy + (LONG)lround(sin(a4) * rIn);
    }
    COLORREF col = hover ? RGB(235, 241, 250) : RGB(196, 205, 220);
    HBRUSH br = CreateSolidBrush(col);
    HPEN pn = CreatePen(PS_SOLID, 1, col);
    HGDIOBJ ob = SelectObject(dc, br);
    HGDIOBJ op = SelectObject(dc, pn);
    Polygon(dc, pts, N * 4);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(pn);

    RECT hh{ cx - (int)hole, cy - (int)hole, cx + (int)hole, cy + (int)hole };
    FillRound(dc, hh, (float)hole, holeColor);
}

// 预设卡片
static void DrawCard(HDC dc, const RECT& r, const wchar_t* title, const wchar_t* note,
                     const std::wstring& count, bool hover) {
    FillRoundGrad(dc, r, 14.0f, hover ? RGB(52, 66, 88) : RGB(34, 43, 58),
                  hover ? RGB(37, 47, 63) : RGB(24, 31, 43),
                  hover ? kCardBorderHi : kCardBorder);

    RECT tr{ r.left + 22, r.top + 18, r.right - 96, r.top + 52 };
    Txt(dc, title, tr, g_fontCard, kTextMain, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    if (note && *note) {
        RECT nr{ r.left + 24, r.top + 58, r.right - 96, r.top + 82 };
        Txt(dc, note, nr, g_fontSmall, kTextFaint, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
    RECT cr{ r.left + 60, r.top + 22, r.right - 112, r.top + 50 };
    Txt(dc, count.c_str(), cr, g_font, kTextDim, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
}

// 描边胶囊按钮 / 主色按钮
static void DrawPill(HDC dc, const RECT& r, const wchar_t* text, bool hover, bool primary = false) {
    if (primary)
        FillRound(dc, r, 9.0f, hover ? RGB(70, 132, 244) : kPrimary, RGB(72, 134, 246));
    else
        FillRound(dc, r, 9.0f, hover ? RGB(44, 55, 73) : RGB(31, 39, 52),
                  hover ? kCardBorderHi : RGB(72, 84, 102));
    Txt(dc, text, r, primary ? g_fontBold : g_font, primary ? kTextMain : kTextDim,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}


// ---------------- 保存的勾选 ----------------
static void LoadSaved() {
    std::wstring path = DataDir() + L"\\profiles.json";
    bool ok = false;
    std::wstring text = ReadAllTextUtf8(path, &ok);
    if (!ok || text.empty()) return;
    std::string u = WideToUtf8(text);
    jsonx::Value root;
    std::string err;
    jsonx::Parser p(u);
    if (!p.parse(root, err) || root.t != jsonx::Type::Object) return;
    for (size_t i = 0; i < root.obj.size(); ++i) {
        const jsonx::Value& v = root.obj[i].second;
        if (!v.isArr()) continue;
        std::vector<std::wstring> ids;
        for (size_t k = 0; k < v.arr.size(); ++k)
            if (v.arr[k].isStr()) ids.push_back(Utf8ToWide(v.arr[k].str));
        g_saved[Utf8ToWide(root.obj[i].first)] = ids;
    }
}

static bool SaveSaved() {
    EnsureDir(DataDir());
    std::wstring out = L"{";
    bool first = true;
    for (std::map<std::wstring, std::vector<std::wstring>>::const_iterator it = g_saved.begin(); it != g_saved.end(); ++it) {
        if (!first) out += L",";
        first = false;
        out += L"\"" + it->first + L"\":[";
        for (size_t i = 0; i < it->second.size(); ++i) {
            if (i) out += L",";
            out += L"\"" + it->second[i] + L"\"";
        }
        out += L"]";
    }
    out += L"}";
    return WriteAllTextUtf8(DataDir() + L"\\profiles.json", out);
}

// ---------------- 应用 ----------------
static std::vector<const Action*> ActionsOf(const std::wstring& presetId) {
    return g_cat.ActionsFor(presetId);
}

static bool IsCheckedBySaved(const std::wstring& presetId, const std::wstring& actionId) {
    std::map<std::wstring, std::vector<std::wstring>>::const_iterator it = g_saved.find(presetId);
    if (it == g_saved.end()) return false;
    for (size_t i = 0; i < it->second.size(); ++i)
        if (it->second[i] == actionId) return true;
    return false;
}

static std::vector<const Action*> DefaultSelection(const std::wstring& presetId) {
    std::vector<const Action*> all = ActionsOf(presetId);
    std::map<std::wstring, std::vector<std::wstring>>::const_iterator it = g_saved.find(presetId);
    std::vector<const Action*> out;
    for (size_t i = 0; i < all.size(); ++i) {
        bool on = false;
        if (it != g_saved.end()) on = IsCheckedBySaved(presetId, all[i]->id);
        else {
            on = DefaultEnabled(presetId, *all[i]);
            if (g_prof.isLaptop && all[i]->risk != L"low" && all[i]->type != L"power") on = false;
        }
        if (on) out.push_back(all[i]);
    }
    return out;
}

static void RunApplyWith(const std::wstring& presetId, const std::vector<const Action*>& items, bool dry) {
    const Preset* p = g_cat.FindPreset(presetId);
    SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    Result r = Apply(g_cat, p, items, dry);
    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    g_logText = Join(r.lines, L"\r\n");
    if (g_page) InvalidateRect(g_page, nullptr, FALSE);

    std::wstring tail = dry ? L"\r\n\r\n预演完成。"
                            : L"\r\n\r\n完成 " + IntToW(r.changed) + L" 项，失败 " + IntToW(r.failed) + L" 项。";
    if (!dry && !r.snapshotPath.empty()) tail += L"\r\n快照：" + r.snapshotPath;
    if (!dry) tail += L"\r\n\r\n现在可以启动游戏 / 项目了。用完后回来点「停止加速」。";
    MessageBoxW(g_main, (std::wstring(r.ok ? L"执行成功。" : L"有项目未成功，详见日志。") + tail).c_str(),
                L"WinWin Seedter", MB_OK | (r.ok ? MB_ICONINFORMATION : MB_ICONWARNING));
}

static void RelaunchElevated(const std::wstring& presetId, const std::vector<const Action*>& items) {
    std::wstring ids;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) ids += L",";
        ids += items[i]->id;
    }
    std::wstring params = L"--apply " + presetId + L" --ids " + ids + L" --gui-result";
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = exe;
    sei.lpParameters = params.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&sei)) {
        if (sei.hProcess) CloseHandle(sei.hProcess);
        PostQuitMessage(0);
    } else {
        MessageBoxW(g_main, L"提权失败（可能点了取消）。", L"WinWin Seedter", MB_OK | MB_ICONWARNING);
    }
}

// 统一前置检查：反作弊 / 二次确认 / 提权
static void ConfirmAndRun(const std::wstring& presetId, const std::vector<const Action*>& items, bool dry,
                          const std::wstring& source) {
    if (items.empty()) {
        MessageBoxW(g_main, L"这套配置没有勾选任何项目。", L"WinWin Seedter", MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::vector<std::wstring> ac = FindProcesses(ListOf(kAntiCheat));
    std::vector<std::wstring> gm = FindProcesses(ListOf(kGames));
    if (!dry && (!ac.empty() || !gm.empty())) {
        std::wstring names = Join(ac, L" / ");
        if (!gm.empty()) names += (names.empty() ? L"" : L" / ") + Join(gm, L" / ");
        std::wstring m = L"检测到游戏或反作弊正在运行：" + names +
                         L"\r\n\r\n在游戏运行中改系统环境，容易被判定为异常。建议先退出游戏再优化。\r\n\r\n仍然继续？";
        if (MessageBoxW(g_main, m.c_str(), L"建议先退出游戏", MB_OKCANCEL | MB_ICONWARNING) != IDOK) return;
    }

    int low = 0, mid = 0, high = 0;
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i]->risk == L"high") high++;
        else if (items[i]->risk == L"mid") mid++;
        else low++;
    }
    std::wstring msg = source + L"\r\n\r\n" + (dry ? L"将预演 " : L"将应用 ") + IntToW((int)items.size()) +
                       L" 项：低风险 " + IntToW(low) + L"，中风险 " + IntToW(mid) + L"，高风险 " + IntToW(high) +
                       L"\r\n\r\n" +
                       (dry ? L"预演只读取现状，不会修改任何设置。" : L"执行前会自动创建快照，随时可以恢复。优化完成后再启动游戏。");
    if (!dry && high > 0)
        msg += L"\r\n\r\n注意：会清空后台——除系统保留清单外全部结束（Steam、浏览器、Office、聊天、夸克、豆包、远程协助工具、第三方输入法都在内），"
               L"未保存的内容会直接丢失。任务栏、桌面、开始菜单、Windows 原生输入法、音频、网络、显卡驱动、反作弊会保留。"
               L"被结束的程序停止加速后不会自动重启，需要时手动打开即可。";
    msg += L"\r\n\r\n继续？";
    if (MessageBoxW(g_main, msg.c_str(), L"确认执行", MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) != IDOK) return;

    if (!dry && !IsAdmin()) {
        std::wstring q = L"修改服务需要管理员权限。\r\n\r\n点「确定」我会以管理员身份重新启动并直接执行这套方案；点「取消」则放弃本次操作。";
        if (MessageBoxW(g_main, q.c_str(), L"需要提权", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) return;
        RelaunchElevated(presetId, items);
        return;
    }
    RunApplyWith(presetId, items, dry);
}

static void DoRestore() {
    if (!IsAdmin()) {
        MessageBoxW(g_main, L"恢复同样需要管理员权限，请右键「以管理员身份运行」本程序后再点恢复。",
                    L"需要提权", MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::wstring last = DataDir() + L"\\snapshots\\last.json";
    if (!FileExists(last)) {
        MessageBoxW(g_main, L"还没有快照。先应用一次优化才会生成快照。", L"WinWin Seedter", MB_OK);
        return;
    }
    if (MessageBoxW(g_main, L"「停止加速」会按上次快照把系统还原到优化前（服务启动类型、计划任务、注册表、电源计划）。\r\n\r\n被结束的进程不会自动重启（资源管理器会自动拉起），需要用到时手动打开即可。\r\n\r\n继续？",
                    L"确认停止加速", MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2) != IDOK) return;

    SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    Result r = Rollback(L"");
    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    g_logText = Join(r.lines, L"\r\n");
    if (g_page) InvalidateRect(g_page, nullptr, FALSE);
    std::wstring m = L"恢复完成 " + IntToW(r.changed) + L" 项，失败 " + IntToW(r.failed) + L" 项。";
    MessageBoxW(g_main, m.c_str(), L"WinWin Seedter", MB_OK | (r.ok ? MB_ICONINFORMATION : MB_ICONWARNING));
}

// ---------------- 配置页 ----------------
static void PopulateActions();

static void ShowDesc(int idx) {
    if (idx < 0 || idx >= (int)g_actions.size()) return;
    const Action& a = *g_actions[idx];
    g_descText = a.name + L"  ·  " + a.RiskText() + L"风险\r\n" + a.desc + L"\r\n对象：" + a.type + L" / " + a.target;
    if (g_page) InvalidateRect(g_page, nullptr, FALSE);
}

static void PopulateActions() {
    if (g_presetId.empty()) g_presetId = L"game";
    if (!g_cat.FindPreset(g_presetId) && !g_cat.presets.empty()) g_presetId = g_cat.presets[0].id;
    g_actions = ActionsOf(g_presetId);
    g_checked.assign(g_actions.size(), 0);
    g_rows.clear();
    g_rows.reserve(g_actions.size());

    SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    for (size_t i = 0; i < g_actions.size(); ++i) {
        const Action& a = *g_actions[i];
        RowInfo info;
        std::map<std::wstring, RowInfo>::const_iterator c = g_rowCache.find(a.id);
        if (c != g_rowCache.end()) info = c->second;
        else {
            SnapItem it;
            std::wstring e;
            Capture(a, it, e);
            info.risk = a.RiskText();
            info.cur = DescribeOld(it);
            info.nv = DescribeNew(a);
            g_rowCache[a.id] = info;
        }
        g_rows.push_back(info);

        bool on = false;
        if (g_saved.find(g_presetId) != g_saved.end()) on = IsCheckedBySaved(g_presetId, a.id);
        else {
            on = DefaultEnabled(g_presetId, a);
            if (g_prof.isLaptop && a.risk != L"low" && a.type != L"power") on = false;
        }
        g_checked[i] = on ? 1 : 0;
    }
    SetCursor(LoadCursorW(nullptr, IDC_ARROW));

    const Preset* p = g_cat.FindPreset(g_presetId);
    g_descText = p ? p->desc : L"";
    g_logText.clear();
    g_scroll = 0;
    g_sel = -1;
}

// 从主页齿轮进入某个预设自己的配置页（只能改这一个预设）
static void OpenPreset(const std::wstring& pid) {
    g_presetId = pid;
    PopulateActions();
    g_pageShown = true;
    ShowWindow(g_home, SW_HIDE);
    ShowWindow(g_page, SW_SHOW);
    InvalidateRect(g_page, nullptr, TRUE);
}

static std::vector<const Action*> CollectChecked() {
    std::vector<const Action*> out;
    for (size_t i = 0; i < g_actions.size() && i < g_checked.size(); ++i)
        if (g_checked[i]) out.push_back(g_actions[i]);
    return out;
}

static void SaveCurrentChecks() {
    std::vector<const Action*> items = CollectChecked();
    std::vector<std::wstring> ids;
    for (size_t i = 0; i < items.size(); ++i) ids.push_back(items[i]->id);
    g_saved[g_presetId] = ids;
    SaveSaved();
}

static void ResetToDefault() {
    g_saved.erase(g_presetId);
    SaveSaved();
    PopulateActions();
    MessageBoxW(g_main, L"已恢复这套预设的默认勾选。", L"WinWin Seedter", MB_OK | MB_ICONINFORMATION);
}

static void OpenLatestLog() {
    std::wstring dir = DataDir() + L"\\logs";
    EnsureDir(dir);
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*.log").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        MessageBoxW(g_main, L"还没有执行日志。先应用一次优化才会生成。", L"WinWin Seedter", MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::wstring newest = fd.cFileName;
    FILETIME best = fd.ftLastWriteTime;
    while (FindNextFileW(h, &fd)) {
        if (CompareFileTime(&fd.ftLastWriteTime, &best) > 0) {
            best = fd.ftLastWriteTime;
            newest = fd.cFileName;
        }
    }
    FindClose(h);
    ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + dir + L"\\" + newest + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}

// ---------------- 命中测试 ----------------
static bool HitRect(const RECT& r, POINT p) {
    return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom;
}
static int GearCx(const RECT& card) { return card.right - 62; }
static int GearCy(const RECT& card) { return (card.top + card.bottom) / 2; }

static int HomeHit(POINT p) {
    if (HitRect(kHomeStop, p)) return HIT_STOP;
    if (HitRect(kHomeBug, p)) return HIT_BUG;
    const RECT cards[3] = { kCardGame, kCardDev, kCardGeek };
    const int cardHit[3] = { HIT_CARD_GAME, HIT_CARD_DEV, HIT_CARD_GEEK };
    const int gearHit[3] = { HIT_GEAR_GAME, HIT_GEAR_DEV, HIT_GEAR_GEEK };
    for (int i = 0; i < 3; ++i) {
        int dx = p.x - GearCx(cards[i]), dy = p.y - GearCy(cards[i]);
        if (dx * dx + dy * dy <= 24 * 24) return gearHit[i];
        if (HitRect(cards[i], p)) return cardHit[i];
    }
    return HIT_NONE;
}

static int CfgVisRows() { return (kCfgTable.bottom - kCfgTable.top - 36) / CFG_ROW_H; }
static int CfgMaxScroll() {
    int n = (int)g_actions.size();
    int v = CfgVisRows();
    return n > v ? n - v : 0;
}

static int CfgHit(POINT p) {
    if (HitRect(kCfgBack, p)) return HIT_BACK;
    if (HitRect(kCfgSave, p)) return HIT_SAVE;
    if (HitRect(kCfgDefault, p)) return HIT_DEFAULT;
    if (HitRect(kCfgLogBtn, p)) return HIT_LOG;
    if (HitRect(kCfgTable, p) && p.y >= kCfgTable.top + 34) return HIT_ROW;
    return HIT_NONE;
}

// ---------------- 首页绘制 ----------------
static void DrawHomePage(HDC dc) {
    RECT t{ 48, 26, 760, 88 };
    Txt(dc, L"WinWin Speeder", t, g_fontTitle, kTextMain, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    RECT s{ 50, 90, 900, 116 };
    Txt(dc, L"请先运行本工具，再启动游戏 / 项目", s, g_fontBold, kAccent, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    DrawMeter(dc, 48, 150, 280, L"CPU", g_cpu, kCpuCol);
    DrawMeter(dc, 340, 150, 280, L"GPU", g_gpu, kGpuCol);
    DrawMeter(dc, 632, 150, 280, L"内存", g_mem, kMemCol);

    DrawPill(dc, kHomeStop, L"停止加速", g_hover == HIT_STOP, false);
    DrawPill(dc, kHomeBug, L"Bug 反馈", g_hover == HIT_BUG, false);

    DrawProcStats(dc, 124);

    struct CardDef { RECT r; const wchar_t* title; const wchar_t* note; const wchar_t* pid; int cardHit; int gearHit; };
    const CardDef defs[3] = {
        { kCardGame, L"游戏加速", L"保留反作弊程序", L"game", HIT_CARD_GAME, HIT_GEAR_GAME },
        { kCardDev,  L"项目加速", L"保留编译环境",       L"dev",  HIT_CARD_DEV,  HIT_GEAR_DEV },
        { kCardGeek, L"自定义",   L"",                 L"geek", HIT_CARD_GEEK, HIT_GEAR_GEEK }
    };
    for (int i = 0; i < 3; ++i) {
        bool cardHov = (g_hover == defs[i].cardHit);
        bool gearHov = (g_hover == defs[i].gearHit);
        std::wstring cnt = IntToW((int)ActionsOf(defs[i].pid).size()) + L" 项";
        DrawCard(dc, defs[i].r, defs[i].title, defs[i].note, cnt, cardHov);
        DrawGearButton(dc, GearCx(defs[i].r), GearCy(defs[i].r), 22, gearHov, RGB(36, 45, 59));
    }

    RECT h2{ 48, 486, 640, 506 };
    Txt(dc, L"被结束的程序，重启后会自动恢复。",
        h2, g_fontSmall, kTextFaint, DT_LEFT | DT_SINGLELINE);

    if (!g_toast.empty()) {
        RECT tr{ 470, 82, 912, 104 };
        Txt(dc, g_toast.c_str(), tr, g_fontSmall, RGB(104, 214, 152),
            DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
}

// ---------------- 配置页绘制 ----------------
static void DrawCheckBox(HDC dc, const RECT& r, bool on, bool hover) {
    if (on) {
        FillRound(dc, r, 4.0f, RGB(52, 112, 232), RGB(92, 148, 246));
        HPEN pn = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
        HGDIOBJ op = SelectObject(dc, pn);
        MoveToEx(dc, r.left + 4, r.top + 9, nullptr);
        LineTo(dc, r.left + 7, r.top + 13);
        LineTo(dc, r.right - 4, r.top + 5);
        SelectObject(dc, op);
        DeleteObject(pn);
    } else {
        FillRound(dc, r, 4.0f, RGB(28, 35, 46), hover ? RGB(132, 148, 172) : RGB(92, 104, 124));
    }
}

static void DrawCfgPage(HDC dc) {
    DrawPill(dc, kCfgBack, L"← 返回主页", g_hover == HIT_BACK, false);

    const Preset* p = g_cat.FindPreset(g_presetId);
    std::wstring name = p ? p->name : L"配置";
    RECT tr{ 152, 14, 600, 46 };
    Txt(dc, name.c_str(), tr, g_fontH2, kTextMain, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SIZE sz{};
    HDC tmp = GetDC(nullptr);
    HFONT old = (HFONT)SelectObject(tmp, g_fontH2);
    GetTextExtentPoint32W(tmp, name.c_str(), (int)name.size(), &sz);
    SelectObject(tmp, old);
    ReleaseDC(nullptr, tmp);
    RECT cr{ 152 + sz.cx + 14, 14, 152 + sz.cx + 180, 46 };
    std::wstring cnt = IntToW((int)g_actions.size()) + L" 项";
    Txt(dc, cnt.c_str(), cr, g_font, kTextDim, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    std::wstring sub = g_prof.chassis + L"    " + g_prof.GpuVendors();
    if (g_prof.isLaptop) sub += L"    笔记本：中/高风险默认不勾";
    RECT sr{ 154, 44, 930, 66 };
    Txt(dc, sub.c_str(), sr, g_fontSmall, kTextFaint, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // 表格
    FillRound(dc, kCfgTable, 12.0f, RGB(22, 28, 38), RGB(50, 61, 78));

    RECT hName{ 84, kCfgTable.top, 640, kCfgTable.top + 34 };
    RECT hRisk{ 656, kCfgTable.top, 744, kCfgTable.top + 34 };
    RECT hCur{ 744, kCfgTable.top, 844, kCfgTable.top + 34 };
    RECT hNew{ 844, kCfgTable.top, 920, kCfgTable.top + 34 };
    Txt(dc, L"动作", hName, g_fontSmall, kTextFaint, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    Txt(dc, L"风险", hRisk, g_fontSmall, kTextFaint, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    Txt(dc, L"当前", hCur, g_fontSmall, kTextFaint, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    Txt(dc, L"目标", hNew, g_fontSmall, kTextFaint, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    HBRUSH line = CreateSolidBrush(RGB(48, 58, 74));
    RECT ln{ kCfgTable.left + 10, kCfgTable.top + 34, kCfgTable.right - 12, kCfgTable.top + 35 };
    FillRect(dc, &ln, line);
    DeleteObject(line);

    int top = kCfgTable.top + 34;
    int vis = CfgVisRows();
    int n = (int)g_actions.size();

    int saved = SaveDC(dc);
    IntersectClipRect(dc, kCfgTable.left + 1, top, kCfgTable.right - 10, kCfgTable.bottom - 2);
    for (int i = 0; i < vis; ++i) {
        int idx = g_scroll + i;
        if (idx >= n) break;
        int y = top + i * CFG_ROW_H;
        bool on = idx < (int)g_checked.size() && g_checked[idx];
        bool selected = (idx == g_sel);

        if (selected) {
            RECT rr{ kCfgTable.left + 2, y + 1, kCfgTable.right - 12, y + CFG_ROW_H - 1 };
            FillRound(dc, rr, 7.0f, RGB(33, 48, 72));
            RECT bar{ rr.left + 1, y + 5, rr.left + 4, y + CFG_ROW_H - 5 };
            FillRound(dc, bar, 2.0f, kPrimary);
        }

        RECT cb{ 52, y + 6, 70, y + 24 };
        DrawCheckBox(dc, cb, on, false);

        RECT rn{ 84, y, 640, y + CFG_ROW_H };
        RECT rr2{ 656, y, 744, y + CFG_ROW_H };
        RECT rc2{ 744, y, 844, y + CFG_ROW_H };
        RECT rv{ 844, y, 920, y + CFG_ROW_H };
        COLORREF nameCol = on ? kTextMain : RGB(196, 203, 214);
        Txt(dc, g_actions[idx]->name.c_str(), rn, g_font, nameCol, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (idx < (int)g_rows.size()) {
            Txt(dc, g_rows[idx].risk.c_str(), rr2, g_fontSmall, kTextDim, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            Txt(dc, g_rows[idx].cur.c_str(), rc2, g_fontSmall, kTextDim, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            Txt(dc, g_rows[idx].nv.c_str(), rv, g_fontSmall, kTextDim, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
    }
    RestoreDC(dc, saved);

    // 滚动条
    int maxScroll = CfgMaxScroll();
    if (maxScroll > 0) {
        RECT track{ kCfgTable.right - 14, top + 2, kCfgTable.right - 10, kCfgTable.bottom - 6 };
        FillRound(dc, track, 2.0f, RGB(14, 18, 26));
        int th = track.bottom - track.top;
        int hh = th * vis / n;
        if (hh < 26) hh = 26;
        int pos = track.top + (th - hh) * g_scroll / maxScroll;
        RECT thumb{ track.left, pos, track.right, pos + hh };
        FillRound(dc, thumb, 2.0f, RGB(96, 110, 132));
    }

    // 说明
    RECT dl{ 24, 354, 500, 374 };
    Txt(dc, L"说明（点上面任意一项查看）", dl, g_fontSmall, kTextFaint, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    FillRound(dc, kCfgDesc, 10.0f, RGB(22, 28, 38), RGB(50, 61, 78));
    RECT dt{ kCfgDesc.left + 14, kCfgDesc.top + 8, kCfgDesc.right - 14, kCfgDesc.bottom - 6 };
    Txt(dc, g_descText.c_str(), dt, g_fontSmall, kTextDim, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS);

    // 日志
    RECT ll{ 24, 426, 300, 446 };
    Txt(dc, L"执行日志", ll, g_fontSmall, kTextFaint, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    FillRound(dc, kCfgLog, 8.0f, RGB(22, 28, 38), RGB(50, 61, 78));
    RECT lt{ kCfgLog.left + 12, kCfgLog.top + 6, kCfgLog.right - 12, kCfgLog.bottom - 4 };
    Txt(dc, g_logText.c_str(), lt, g_fontSmall, kTextDim, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS);

    DrawPill(dc, kCfgSave, L"保存配置", g_hover == HIT_SAVE, true);
    DrawPill(dc, kCfgDefault, L"默认配置", g_hover == HIT_DEFAULT, false);
    DrawPill(dc, kCfgLogBtn, L"日志", g_hover == HIT_LOG, false);

    RECT ht{ 420, 508, 936, 532 };
    Txt(dc, L"保存只记这一套勾选；回主页点它的卡片才应用（自动快照）",
        ht, g_fontSmall, kTextFaint, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

static void GoHome() {
    g_pageShown = false;
    g_hover = HIT_NONE;
    ShowWindow(g_page, SW_HIDE);
    ShowWindow(g_home, SW_SHOW);
    g_prof = DetectProfile();
    InvalidateRect(g_home, nullptr, TRUE);
}

static void ClickConfig(POINT p) {
    if (HitRect(kCfgBack, p)) { GoHome(); return; }
    if (HitRect(kCfgSave, p)) {
        std::vector<const Action*> items = CollectChecked();
        if (items.empty()) {
            MessageBoxW(g_main, L"没有勾选任何项目。", L"WinWin Seedter", MB_OK);
            return;
        }
        SaveCurrentChecks();
        std::wstring m = L"已保存 " + IntToW((int)items.size()) +
                         L" 项勾选。\r\n\r\n回主页点这套预设的卡片就会应用。";
        MessageBoxW(g_main, m.c_str(), L"配置已保存", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (HitRect(kCfgDefault, p)) { ResetToDefault(); return; }
    if (HitRect(kCfgLogBtn, p)) { OpenLatestLog(); return; }

    if (HitRect(kCfgTable, p) && p.y >= kCfgTable.top + 34) {
        int idx = g_scroll + (p.y - (kCfgTable.top + 34)) / CFG_ROW_H;
        if (idx < 0 || idx >= (int)g_actions.size()) return;
        if (p.x >= 48 && p.x <= 76) {
            g_checked[idx] = g_checked[idx] ? 0 : 1;
        }
        g_sel = idx;
        ShowDesc(idx);
        InvalidateRect(g_page, nullptr, FALSE);
    }
}

static void ClickHome(POINT p) {
    const RECT cards[3] = { kCardGame, kCardDev, kCardGeek };
    const wchar_t* pids[3] = { L"game", L"dev", L"geek" };
    const int gearHit[3] = { HIT_GEAR_GAME, HIT_GEAR_DEV, HIT_GEAR_GEEK };

    if (HitRect(kHomeStop, p)) { DoRestore(); return; }
    if (HitRect(kHomeBug, p)) { ShowBugReport(); return; }
    for (int i = 0; i < 3; ++i) {
        int dx = p.x - GearCx(cards[i]), dy = p.y - GearCy(cards[i]);
        if (dx * dx + dy * dy <= 24 * 24) {
            if (g_cat.FindPreset(pids[i])) OpenPreset(pids[i]);
            return;
        }
    }
    for (int i = 0; i < 3; ++i) {
        if (HitRect(cards[i], p)) {
            const Preset* pr = g_cat.FindPreset(pids[i]);
            if (pr) {
                std::vector<const Action*> items = DefaultSelection(pids[i]);
                ConfirmAndRun(pids[i], items, false, L"预设：" + pr->name);
            }
            return;
        }
    }
    (void)gearHit;
}

// ---------------- 页面过程 ----------------
static LRESULT CALLBACK PageProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    INT_PTR pageId = (INT_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_TIMER:
            if (pageId == 1 && wp == ID_TIMER_MON) {
                static int tick = 0;
                if (!g_toast.empty() && GetTickCount64() > g_toastUntil) {
                    g_toast.clear();
                }
                SampleAll();
                if (tick++ % 3 == 0) g_pstats = SampleProcStats();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);

            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
            HGDIOBJ oldBmp = SelectObject(mem, bmp);

            PaintBackdrop(mem, rc);
            if (pageId == 1) DrawHomePage(mem);
            else DrawCfgPage(mem);

            BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, oldBmp);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            int h = (pageId == 1) ? HomeHit(pt) : CfgHit(pt);
            if (h != g_hover) {
                g_hover = h;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            return 0;
        }

        case WM_MOUSELEAVE:
            if (g_hover != HIT_NONE) {
                g_hover = HIT_NONE;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_SETCURSOR: {
            if (LOWORD(lp) == HTCLIENT) {
                POINT cp;
                GetCursorPos(&cp);
                ScreenToClient(hwnd, &cp);
                int h = (pageId == 1) ? HomeHit(cp) : CfgHit(cp);
                if (h != HIT_NONE) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
            }
            break;
        }

        case WM_LBUTTONDOWN:
            if (pageId == 1) ClickHome(pt);
            else ClickConfig(pt);
            return 0;

        case WM_MOUSEWHEEL:
            if (pageId == 2) {
                int delta = GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
                g_scroll -= delta * 2;
                if (g_scroll < 0) g_scroll = 0;
                if (g_scroll > CfgMaxScroll()) g_scroll = CfgMaxScroll();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_KEYDOWN:
            if (wp == VK_ESCAPE && pageId == 2) { GoHome(); return 0; }
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------- 页面窗口 ----------------
static void BuildHome() {
    g_home = CreateWindowExW(0, L"SeedterPage", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                             0, 0, 960, 560, g_main, nullptr, g_inst, nullptr);
    SetWindowLongPtrW(g_home, GWLP_USERDATA, 1);
}

static void BuildPage() {
    g_page = CreateWindowExW(0, L"SeedterPage", L"", WS_CHILD | WS_CLIPCHILDREN,
                             0, 0, 960, 560, g_main, nullptr, g_inst, nullptr);
    SetWindowLongPtrW(g_page, GWLP_USERDATA, 2);
}

// ---------------- 主窗口 ----------------
static LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_CTLCOLORSTATIC: {
            SetBkColor((HDC)wp, RGB(255, 255, 255));
            return (LRESULT)g_bgBrush;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int RunGui() {
    GdiplusStartupInput gsi;
    ULONG_PTR gpToken = 0;
    GdiplusStartup(&gpToken, &gsi, nullptr);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainProc;
    wc.hInstance = g_inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                 GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
    wc.hIconSm = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    wc.hbrBackground = g_bgBrush;
    wc.lpszClassName = L"SeedterMain";
    RegisterClassExW(&wc);

    WNDCLASSEXW pc{};
    pc.cbSize = sizeof(pc);
    pc.lpfnWndProc = PageProc;
    pc.hInstance = g_inst;
    pc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pc.hbrBackground = g_bgBrush;
    pc.lpszClassName = L"SeedterPage";
    RegisterClassExW(&pc);

    RECT rc{ 0, 0, 960, 560 };
    AdjustWindowRect(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
    g_main = CreateWindowExW(0, L"SeedterMain", L"WinWin Speeder 1.3  ·  Win10/11",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, g_inst, nullptr);
    if (!g_main) return 1;

    BuildHome();
    BuildPage();

    SampleAll();  // 建立 CPU 基线
    SetTimer(g_home, ID_TIMER_MON, 1000, nullptr);

    ShowWindow(g_main, SW_SHOW);
    UpdateWindow(g_main);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    GdiplusShutdown(gpToken);
    return 0;
}

// ---------------- 命令行 ----------------
static void Out(const std::wstring& s) {
    std::string u = WideToUtf8(s);
    fwrite(u.data(), 1, u.size(), stdout);
    fputc('\n', stdout);
}

static const wchar_t* ArgValue(int argc, wchar_t** argv, const wchar_t* key) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (_wcsicmp(argv[i], key) == 0) {
            if (wcsncmp(argv[i + 1], L"--", 2) == 0) return nullptr;
            return argv[i + 1];
        }
    }
    return nullptr;
}
static bool HasArg(int argc, wchar_t** argv, const wchar_t* key) {
    for (int i = 1; i < argc; ++i)
        if (_wcsicmp(argv[i], key) == 0) return true;
    return false;
}

static int ShowProfileCmd() {
    Profile p = DetectProfile();
    Out(L"机型      : " + p.chassis);
    Out(L"处理器    : " + p.cpu);
    Out(L"内存      : " + IntToW((int)p.ramGB) + L" GB");
    Out(L"供电      : " + (p.hasBattery ? (p.onBattery ? L"电池 " + IntToW(p.batteryPct) + L"%" : L"已插电") : L"市电"));
    Out(L"电源计划  : " + PowerName(GetActivePower()));
    for (size_t i = 0; i < p.gpus.size(); ++i)
        Out(L"显卡      : " + p.gpus[i].name + L" [" + p.gpus[i].vendor + L"] 驱动 " + p.gpus[i].driver +
            L" 显存 " + IntToW((int)p.gpus[i].vramGB) + L"GB 状态 " + p.gpus[i].StatusText());
    std::vector<std::wstring> ac = FindProcesses(ListOf(kAntiCheat));
    Out(L"反作弊进程: " + (ac.empty() ? std::wstring(L"无") : Join(ac, L" / ")));
    std::wstring smi = NvidiaSmi();
    Out(L"nvidia-smi: " + (smi.empty() ? std::wstring(L"不可用") : smi));
    return 0;
}

static int SelfTestCmd() {
    Out(L"WinWin Seedter 自检");
    Out(L"  系统        : " + OssLine());
    Out(L"  管理员      : " + std::wstring(IsAdmin() ? L"是" : L"否"));
    Out(L"  数据目录    : " + DataDir());
    std::wstring path = ResolveConfigPath();
    Out(L"  预设文件    : " + path);
    if (!FileExists(path)) { Out(L"结果: 失败（找不到 presets.json）"); return 2; }

    std::wstring err;
    Catalog cat;
    if (!cat.Load(path, err)) { Out(L"结果: 失败（" + err + L"）"); return 2; }
    Out(L"  预设数量    : " + IntToW((int)cat.presets.size()));
    Out(L"  动作数量    : " + IntToW((int)cat.actions.size()));
    std::vector<std::wstring> issues = Validate(cat);
    Out(L"  校验问题    : " + (issues.empty() ? std::wstring(L"无") : IntToW((int)issues.size()) + L" 条"));
    for (size_t i = 0; i < issues.size(); ++i) Out(L"    - " + issues[i]);

    int go = 0, no = 0;
    for (size_t i = 0; i < cat.actions.size(); ++i) {
        const Action& a = cat.actions[i];
        std::wstring st = L"?";
        if (a.type == L"service") st = SvcGetStart(a.target);
        else if (a.type == L"task") st = TaskState(a.target);
        else st = L"ok";
        if (st == L"missing") { ++no; Out(L"    [缺少] " + a.id + L" -> " + a.target); }
        else ++go;
    }
    Out(L"  对象存在性  : 可用 " + IntToW(go) + L" / 缺失 " + IntToW(no));
    Out(std::wstring(L"结果: ") + (issues.empty() ? L"通过" : L"有告警"));
    return issues.empty() ? 0 : 3;
}

static int PlanCmd(const std::wstring& presetId) {
    std::wstring err;
    Catalog cat;
    if (!cat.Load(ResolveConfigPath(), err)) { Out(err); return 2; }
    const Preset* p = cat.FindPreset(presetId);
    if (!p) { Out(L"没有这个预设：" + presetId); return 2; }
    std::vector<const Action*> items = cat.ActionsFor(p->id);
    Out(L"预演预设：" + p->name + L"（" + IntToW((int)items.size()) + L" 项，不改动任何设置）");
    for (size_t i = 0; i < items.size(); ++i) {
        SnapItem it;
        std::wstring e;
        Capture(*items[i], it, e);
        Out(L"  [" + items[i]->RiskText() + L"] " + items[i]->name + L" : " + DescribeOld(it) + L" -> " + DescribeNew(*items[i]));
    }
    return 0;
}

static int ApplyCmd(const std::wstring& presetId, const std::wstring& ids, bool dry, bool guiResult) {
    std::wstring err;
    Catalog cat;
    if (!cat.Load(ResolveConfigPath(), err)) { Out(err); if (guiResult) MessageBoxW(nullptr, err.c_str(), L"WinWin Seedter", MB_OK); return 2; }
    const Preset* p = cat.FindPreset(presetId);
    if (!p) { Out(L"没有这个预设：" + presetId); return 2; }

    std::vector<const Action*> items;
    if (!ids.empty()) {
        std::vector<std::wstring> parts = Split(ids, L',');
        for (size_t i = 0; i < parts.size(); ++i) {
            const Action* a = cat.FindAction(Trim(parts[i]));
            if (a) items.push_back(a);
            else Out(L"忽略未知动作：" + parts[i]);
        }
    } else {
        std::vector<const Action*> all = cat.ActionsFor(p->id);
        for (size_t i = 0; i < all.size(); ++i) if (DefaultEnabled(p->id, *all[i])) items.push_back(all[i]);
    }

    Result r = Apply(cat, p, items, dry);
    for (size_t i = 0; i < r.lines.size(); ++i) Out(r.lines[i]);
    Out(L"--- 完成 " + IntToW(r.changed) + L" 项，失败 " + IntToW(r.failed) + L" 项 ---");
    if (guiResult) {
        std::wstring m = Join(r.lines, L"\r\n");
        MessageBoxW(nullptr, m.c_str(), dry ? L"预演结果" : L"执行结果", MB_OK | (r.ok ? MB_ICONINFORMATION : MB_ICONWARNING));
    }
    return r.ok ? 0 : 4;
}

static int RollbackCmd(const std::wstring& path, bool guiResult) {
    Result r = Rollback(path);
    for (size_t i = 0; i < r.lines.size(); ++i) Out(r.lines[i]);
    Out(L"--- 恢复 " + IntToW(r.changed) + L" 项，失败 " + IntToW(r.failed) + L" 项 ---");
    if (guiResult) {
        std::wstring m = Join(r.lines, L"\r\n");
        MessageBoxW(nullptr, m.c_str(), L"恢复结果", MB_OK | (r.ok ? MB_ICONINFORMATION : MB_ICONWARNING));
    }
    return r.ok ? 0 : 4;
}

static int AppMain() {
    SetConsoleOutputCP(CP_UTF8);
    g_inst = GetModuleHandleW(nullptr);

    g_bgBrush = CreateSolidBrush(RGB(12, 14, 20));
    g_font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    g_fontBold = CreateFontW(-16, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    g_fontTitle = CreateFontW(-40, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    g_fontMono = CreateFontW(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
    g_fontSmall = CreateFontW(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    g_fontBig = CreateFontW(-20, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    g_fontSub = CreateFontW(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    g_fontCard = CreateFontW(-23, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    g_fontH2 = CreateFontW(-22, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) argc = 1;

    std::wstring err;
    std::wstring cfg = ResolveConfigPath();
    if (!g_cat.Load(cfg, err)) g_cat = Catalog();

    bool guiResult = HasArg(argc, argv, L"--gui-result");
    const wchar_t* applyPreset = ArgValue(argc, argv, L"--apply");
    const wchar_t* planPreset = ArgValue(argc, argv, L"--plan");
    const wchar_t* rollbackPath = ArgValue(argc, argv, L"--rollback");

    if (HasArg(argc, argv, L"--selftest")) return SelfTestCmd();
    if (HasArg(argc, argv, L"--profile")) return ShowProfileCmd();
    if (HasArg(argc, argv, L"--monitor")) {
        GpuMon mon;
        mon.Init();
        SampleCpu();
        for (int i = 0; i < 3; ++i) {
            Sleep(900);
            SampleCpu();
            SampleMem();
            int g = mon.Sample();
            Out(L"CPU " + IntToW(g_cpu) + L"%   GPU " + (g < 0 ? std::wstring(L"—") : IntToW(g) + L"%") +
                L"   内存 " + IntToW(g_mem) + L"%");
        }
        return 0;
    }
    if (const wchar_t* listAct = ArgValue(argc, argv, L"--proclist")) {
        const Action* a = g_cat.FindAction(listAct);
        if (!a) { Out(L"找不到动作：" + std::wstring(listAct)); return 2; }
        std::vector<std::wstring> names;
        int n = CountProcessTargets(*a, names);
        Out(L"动作：" + a->name);
        Out(L"将结束 " + IntToW(n) + L" 个进程：");
        for (size_t i = 0; i < names.size(); ++i) Out(L"  " + names[i]);
        return 0;
    }
    if (planPreset) return PlanCmd(planPreset);
    if (applyPreset) {
        const wchar_t* ids = ArgValue(argc, argv, L"--ids");
        return ApplyCmd(applyPreset, ids ? ids : L"", HasArg(argc, argv, L"--dry"), guiResult);
    }
    if (HasArg(argc, argv, L"--rollback")) return RollbackCmd(rollbackPath ? rollbackPath : L"", guiResult);
    if (HasArg(argc, argv, L"--help")) {
        Out(L"WinWin Seedter 1.1");
        Out(L"  WinWinSeedter.exe                    打开图形界面");
        Out(L"  --monitor                            打印 CPU/GPU/内存占用");
        Out(L"  --profile                            打印机型 / 显卡 / 供电");
        Out(L"  --selftest                           环境自检");
        Out(L"  --plan <预设id>                      只读预演");
        Out(L"  --apply <预设id> [--ids a,b] [--dry] 执行");
        Out(L"  --rollback [快照路径]                恢复");
        Out(L"  --proclist <动作id>                  只读：列出这条进程动作会结束哪些程序");
        return 0;
    }

    g_prof = DetectProfile();
    LoadSaved();
    g_gpuMon.Init();

    if (g_cat.presets.empty())
        MessageBoxW(nullptr, (L"预设文件读取失败：\r\n" + cfg).c_str(), L"WinWin Seedter", MB_OK | MB_ICONERROR);

    return RunGui();
}

#ifdef SEEDTER_CONSOLE
int main() { return AppMain(); }
#else
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) { return AppMain(); }
#endif
































