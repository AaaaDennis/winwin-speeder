#include "app.h"
#include "json.h"
#include <powrprof.h>
#include <objbase.h>
#include <tlhelp32.h>
#include <shellapi.h>
#include <cstdlib>
#include <cstring>
#include <cstring>
#include <cstdio>

#pragma comment(lib, "powrprof.lib")

// ---------------- 基础 ----------------
bool IsAdmin() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION te{};
    DWORD sz = sizeof(te);
    BOOL ok = GetTokenInformation(tok, TokenElevation, &te, sz, &sz);
    CloseHandle(tok);
    return ok && te.TokenIsElevated;
}

std::wstring OssLine() {
    std::wstring product, display, build, ubr;
    HKEY h;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0, KEY_READ, &h) == ERROR_SUCCESS) {
        wchar_t buf[512]; DWORD sz = sizeof(buf), type = 0;
        if (RegQueryValueExW(h, L"ProductName", nullptr, &type, (LPBYTE)buf, &sz) == ERROR_SUCCESS) product = buf;
        sz = sizeof(buf);
        if (RegQueryValueExW(h, L"DisplayVersion", nullptr, &type, (LPBYTE)buf, &sz) == ERROR_SUCCESS) display = buf;
        sz = sizeof(buf);
        if (RegQueryValueExW(h, L"CurrentBuildNumber", nullptr, &type, (LPBYTE)buf, &sz) == ERROR_SUCCESS) build = buf;
        DWORD u = 0; sz = sizeof(u);
        if (RegQueryValueExW(h, L"UBR", nullptr, &type, (LPBYTE)&u, &sz) == ERROR_SUCCESS) ubr = IntToW((int)u);
        RegCloseKey(h);
    }
    int buildNum = _wtoi(build.c_str());
    if (buildNum >= 22000) {
        size_t p10 = product.find(L"Windows 10");
        if (p10 != std::wstring::npos) product.replace(p10, 10, L"Windows 11");
    }
    return product + L" " + display + L" (Build " + build + L"." + ubr + L")";
}

int RunCapture(const std::wstring& cmd, std::string& outBytes, DWORD& exitCode) {
    outBytes.clear();
    exitCode = (DWORD)-1;
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE r = nullptr, w = nullptr;
    if (!CreatePipe(&r, &w, &sa, 0)) return -1;
    SetHandleInformation(r, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = w;
    si.hStdError = w;
    si.hStdInput = nullptr;

    PROCESS_INFORMATION pi{};
    std::wstring c = cmd;
    BOOL ok = CreateProcessW(nullptr, &c[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(w);
    if (!ok) { CloseHandle(r); return -1; }

    char buf[4096];
    DWORD got = 0;
    while (ReadFile(r, buf, sizeof(buf), &got, nullptr) && got > 0) outBytes.append(buf, got);
    WaitForSingleObject(pi.hProcess, 30000);
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(r);
    return 0;
}

static std::wstring DecodeBytes(const std::string& b) {
    int zeros = 0;
    for (size_t i = 1; i < b.size(); i += 2)
        if (b[i] == 0) ++zeros;
    if (b.size() > 8 && zeros >(int)(b.size() / 4)) {
        size_t n = b.size() / 2;
        std::wstring w(n, L'\0');
        memcpy(&w[0], b.data(), n * 2);
        return w;
    }
    return Utf8ToWide(b);
}

// ---------------- 服务 ----------------
std::wstring SvcGetStart(const std::wstring& name) {
    HKEY h;
    std::wstring key = L"SYSTEM\\CurrentControlSet\\Services\\" + name;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS) return L"missing";
    DWORD v = 0, sz = sizeof(v), type = 0;
    LONG rc = RegQueryValueExW(h, L"Start", nullptr, &type, (LPBYTE)&v, &sz);
    RegCloseKey(h);
    if (rc != ERROR_SUCCESS) return L"unknown";
    switch (v) {
        case 0: case 1: return L"system";
        case 2: return L"auto";
        case 3: return L"manual";
        case 4: return L"disabled";
        default: return L"unknown";
    }
}

bool SvcSetStart(const std::wstring& name, const std::wstring& value, std::wstring& err) {
    DWORD st = 0;
    if (value == L"disabled") st = SERVICE_DISABLED;
    else if (value == L"manual") st = SERVICE_DEMAND_START;
    else if (value == L"auto") st = SERVICE_AUTO_START;
    else { err = L"不支持的启动类型"; return false; }

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) { err = L"打不开服务管理器"; return false; }
    SC_HANDLE svc = OpenServiceW(scm, name.c_str(),
        SERVICE_CHANGE_CONFIG | SERVICE_QUERY_STATUS | SERVICE_STOP | SERVICE_START);
    if (!svc) {
        DWORD e = GetLastError();
        CloseServiceHandle(scm);
        err = L"服务 " + name + L" 不存在或无法打开（错误码 " + IntToW((int)e) + L"）";
        return false;
    }
    BOOL ok = ChangeServiceConfigW(svc, SERVICE_NO_CHANGE, st, SERVICE_NO_CHANGE,
        nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    DWORD e = GetLastError();
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    if (!ok) {
        if (e == 5) err = L"拒绝访问：该服务受系统保护，管理员也无法修改（错误码 5）";
        else err = L"修改启动类型失败（错误码 " + IntToW((int)e) + L"）";
        return false;
    }
    return true;
}

bool SvcRunning(const std::wstring& name) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceW(scm, name.c_str(), SERVICE_QUERY_STATUS);
    bool run = false;
    if (svc) {
        SERVICE_STATUS st{};
        if (QueryServiceStatus(svc, &st))
            run = (st.dwCurrentState == SERVICE_RUNNING || st.dwCurrentState == SERVICE_STOP_PENDING);
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return run;
}

void SvcStop(const std::wstring& name, int timeoutMs) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return;
    SC_HANDLE svc = OpenServiceW(scm, name.c_str(), SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (svc) {
        SERVICE_STATUS st{};
        QueryServiceStatus(svc, &st);
        if (st.dwCurrentState != SERVICE_STOPPED) {
            ControlService(svc, SERVICE_CONTROL_STOP, &st);
            DWORD end = GetTickCount() + timeoutMs;
            while (GetTickCount() < end) {
                Sleep(200);
                SERVICE_STATUS s2{};
                if (!QueryServiceStatus(svc, &s2)) break;
                if (s2.dwCurrentState == SERVICE_STOPPED) break;
            }
        }
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

void SvcStart(const std::wstring& name) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return;
    SC_HANDLE svc = OpenServiceW(scm, name.c_str(), SERVICE_START | SERVICE_QUERY_STATUS);
    if (svc) {
        StartServiceW(svc, 0, nullptr);
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

// ---------------- 计划任务 ----------------
std::wstring TaskState(const std::wstring& path) {
    std::string bytes;
    DWORD code = (DWORD)-1;
    std::wstring cmd = L"schtasks.exe /Query /TN \"" + path + L"\" /XML";
    if (RunCapture(cmd, bytes, code) != 0 || code != 0) return L"missing";
    std::wstring w = DecodeBytes(bytes);
    size_t pos = w.find(L"<Enabled>");
    if (pos == std::wstring::npos) return L"enabled";
    if (w.compare(pos + 9, 5, L"false") == 0) return L"disabled";
    return L"enabled";
}

bool TaskSet(const std::wstring& path, bool enabled, std::wstring& err) {
    std::string bytes;
    DWORD code = (DWORD)-1;
    std::wstring cmd = L"schtasks.exe /Change /TN \"" + path + L"\" " + (enabled ? L"/ENABLE" : L"/DISABLE");
    if (RunCapture(cmd, bytes, code) != 0 || code != 0) {
        err = L"修改计划任务失败：" + Trim(DecodeBytes(bytes));
        return false;
    }
    return true;
}

// ---------------- 注册表 ----------------
static bool SplitHive(const std::wstring& path, HKEY& root, std::wstring& sub) {
    size_t pos = path.find(L'\\');
    std::wstring hive = (pos == std::wstring::npos) ? path : path.substr(0, pos);
    sub = (pos == std::wstring::npos) ? L"" : path.substr(pos + 1);
    if (_wcsicmp(hive.c_str(), L"HKCU") == 0 || _wcsicmp(hive.c_str(), L"HKEY_CURRENT_USER") == 0) root = HKEY_CURRENT_USER;
    else if (_wcsicmp(hive.c_str(), L"HKLM") == 0 || _wcsicmp(hive.c_str(), L"HKEY_LOCAL_MACHINE") == 0) root = HKEY_LOCAL_MACHINE;
    else if (_wcsicmp(hive.c_str(), L"HKCR") == 0) root = HKEY_CLASSES_ROOT;
    else if (_wcsicmp(hive.c_str(), L"HKU") == 0) root = HKEY_USERS;
    else return false;
    return true;
}

bool RegRead(const std::wstring& path, const std::wstring& name, std::wstring& value,
             std::wstring& kind, bool& exists) {
    value.clear();
    kind.clear();
    exists = false;
    HKEY root = nullptr;
    std::wstring sub;
    if (!SplitHive(path, root, sub)) return false;
    HKEY h;
    if (RegOpenKeyExW(root, sub.c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS) return true;
    DWORD type = 0, sz = 0;
    LONG rc = RegQueryValueExW(h, name.c_str(), nullptr, &type, nullptr, &sz);
    if (rc == ERROR_SUCCESS) {
        if (type == REG_DWORD) {
            DWORD v = 0;
            sz = sizeof(v);
            if (RegQueryValueExW(h, name.c_str(), nullptr, &type, (LPBYTE)&v, &sz) == ERROR_SUCCESS) {
                value = IntToW((int)v);
                kind = L"dword";
                exists = true;
            }
        } else {
            std::vector<wchar_t> buf(sz / 2 + 2, 0);
            if (RegQueryValueExW(h, name.c_str(), nullptr, &type, (LPBYTE)buf.data(), &sz) == ERROR_SUCCESS) {
                value = buf.data();
                kind = L"string";
                exists = true;
            }
        }
    }
    RegCloseKey(h);
    return true;
}

bool RegWrite(const std::wstring& path, const std::wstring& name, const std::wstring& kind,
              const std::wstring& value, std::wstring& err) {
    HKEY root = nullptr;
    std::wstring sub;
    if (!SplitHive(path, root, sub)) { err = L"注册表根不支持"; return false; }
    HKEY h;
    DWORD disp = 0;
    if (RegCreateKeyExW(root, sub.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &h, &disp) != ERROR_SUCCESS) {
        err = L"创建注册表项失败：" + path;
        return false;
    }
    LONG rc;
    if (_wcsicmp(kind.c_str(), L"dword") == 0) {
        DWORD v = (DWORD)_wtoi(value.c_str());
        rc = RegSetValueExW(h, name.c_str(), 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
    } else {
        rc = RegSetValueExW(h, name.c_str(), 0, REG_SZ, (const BYTE*)value.c_str(),
                            (DWORD)((value.size() + 1) * sizeof(wchar_t)));
    }
    RegCloseKey(h);
    if (rc != ERROR_SUCCESS) { err = L"写入注册表失败（错误码 " + IntToW((int)rc) + L"）"; return false; }
    return true;
}

bool RegDelete(const std::wstring& path, const std::wstring& name) {
    HKEY root = nullptr;
    std::wstring sub;
    if (!SplitHive(path, root, sub)) return false;
    HKEY h;
    if (RegOpenKeyExW(root, sub.c_str(), 0, KEY_SET_VALUE, &h) != ERROR_SUCCESS) return true;
    RegDeleteValueW(h, name.c_str());
    RegCloseKey(h);
    return true;
}

// ---------------- 电源 ----------------
std::wstring PowerName(const std::wstring& guid) {
    if (guid == L"8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c") return L"高性能";
    if (guid == L"e9a42b02-d5df-448d-aa00-03f14749eb61") return L"卓越性能";
    if (guid == L"381b4222-f694-41f0-9685-ff5bb260df2e") return L"平衡";
    if (guid == L"a1841308-3541-4fab-bc81-f71556f20b4a") return L"节能";
    return guid.empty() ? L"未知" : guid;
}

bool IsHighOrBetter(const std::wstring& guid) {
    return guid == L"8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c" || guid == L"e9a42b02-d5df-448d-aa00-03f14749eb61";
}

std::wstring GetActivePower() {
    GUID* g = nullptr;
    if (PowerGetActiveScheme(nullptr, &g) != ERROR_SUCCESS || !g) return L"";
    wchar_t buf[64] = {0};
    StringFromGUID2(*g, buf, 64);
    LocalFree(g);
    std::wstring s(buf);
    if (s.size() > 2 && s[0] == L'{') s = s.substr(1, s.size() - 2);
    for (size_t i = 0; i < s.size(); ++i) s[i] = (wchar_t)towlower(s[i]);
    return s;
}

bool SetPower(const std::wstring& guid, std::wstring& err) {
    std::wstring braces = L"{" + guid + L"}";
    GUID g;
    if (CLSIDFromString(braces.c_str(), &g) != NOERROR) { err = L"电源方案 GUID 非法"; return false; }
    if (PowerSetActiveScheme(nullptr, &g) != ERROR_SUCCESS) { err = L"切换电源计划失败"; return false; }
    return true;
}

// ---------------- 保护名单 ----------------
static const wchar_t* kProtected[] = {
    L"rpcss", L"dcomlaunch", L"plugplay", L"power", L"profsvc", L"schedule", L"winmgmt", L"eventlog",
    L"cryptsvc", L"gpsvc", L"usermanager", L"usosvc", L"trustedinstaller", L"audiosrv",
    L"audioendpointbuilder", L"dhcp", L"dnscache", L"nlasvc", L"netprofm", L"lanmanworkstation",
    L"wlansvc", L"bfe", L"mpssvc", L"windefend", L"securityhealthservice", L"wdnisvc", L"sense",
    L"deviceinstall", L"deviceassociationservice", L"systemeventsbroker", L"timebrokersvc", L"sens",
    L"eventsystem", L"fontcache", L"wpnservice", L"appinfo", L"brokerinfrastructure",
    L"staterepository", L"appxsvc", L"clipsvc", L"tokenbroker", L"seclogon", L"sppsvc",
    L"vgc", L"vgk", L"easyanticheat", L"easyanticheat_eos", L"beservice", L"bedaisy",
    L"riotclientservices", L"ace-base", L"ace-game", L"anticheatexpert", L"tensafe", L"tensafe_1",
    L"sguard", L"sguard64", L"nprotect", L"xigncode3", L"pnkbstra", L"msmpeng", L"nisdrv", nullptr
};

bool IsProtectedService(const std::wstring& name) {
    for (int i = 0; kProtected[i]; ++i)
        if (_wcsicmp(kProtected[i], name.c_str()) == 0) return true;
    return false;
}

// ---------------- 进程 ----------------
struct PEntry { DWORD pid; std::wstring name; };

static std::wstring ToLowerW(std::wstring s) {
    for (size_t i = 0; i < s.size(); ++i) s[i] = (wchar_t)towlower(s[i]);
    return s;
}

static std::vector<PEntry> SnapshotProcesses() {
    std::vector<PEntry> v;
    HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (h == INVALID_HANDLE_VALUE) return v;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(h, &pe)) {
        do {
            PEntry e;
            e.pid = pe.th32ProcessID;
            e.name = pe.szExeFile;
            v.push_back(e);
        } while (Process32NextW(h, &pe));
    }
    CloseHandle(h);
    return v;
}

// 系统组件 / 驱动 / 反作弊 / 输入法 / 终端一律不动
static bool IsProtectedProcessName(const std::wstring& lower, bool allowShell) {
    static const wchar_t* exact[] = {
        L"system", L"registry", L"smss.exe", L"csrss.exe", L"wininit.exe", L"winlogon.exe",
        L"services.exe", L"lsass.exe", L"svchost.exe", L"dwm.exe", L"fontdrvhost.exe",
        L"sihost.exe", L"ctfmon.exe", L"audiodg.exe", L"taskhostw.exe", L"runtimebroker.exe",
        L"searchhost.exe", L"searchapp.exe", L"searchui.exe", L"startmenuexperiencehost.exe", L"shellexperiencehost.exe",
        L"textinputhost.exe", L"lockapp.exe", L"logonui.exe", L"consent.exe", L"wmiprvse.exe",
        L"spoolsv.exe", L"msdtc.exe", L"sppsvc.exe", L"securityhealthservice.exe", L"msmpeng.exe",
        L"nissrv.exe", L"conhost.exe", L"dllhost.exe", L"wudfhost.exe", L"taskmgr.exe",
        L"securityhealthsystray.exe", L"securityhealthhost.exe", L"smartscreen.exe", L"widgets.exe",
        L"cmd.exe", L"powershell.exe", L"pwsh.exe", L"windowsterminal.exe", L"openconsole.exe",
        L"winwinseedter.exe", L"winwinspeeder.exe", L"seedter-cli.exe", L"tabtip.exe",
        L"shellhost.exe", L"widgetservice.exe", L"textinputhost.exe", L"startmenuexperiencehost.exe",
        L"securityhealthagent.exe", L"coreauthui.exe", nullptr
    };
    for (int i = 0; exact[i]; ++i)
        if (lower == exact[i]) return true;

    static const wchar_t* contains[] = {
        L"nvidia", L"nvcontainer", L"amd", L"radeon", L"igfx", L"vgc", L"vgk",
        L"easyanticheat", L"ace-", L"anticheatexpert", L"tensafe", L"sguard", L"nprotect",
        L"xigncode", L"bedaisy", L"beservice", L"riotclientservices", L"windefend", L"mpdefender",
        L"chsime", L"ctfmon", L"inputpersonalization",
        L"realtek", L"rtk", L"waves", L"dolby", L"intel", L"qualcomm", L"killer", nullptr
    };
    for (int i = 0; contains[i]; ++i)
        if (lower.find(contains[i]) != std::wstring::npos) return true;

    if (lower == L"explorer.exe" || lower == L"systemsettings.exe" ||
        lower == L"applicationframehost.exe")
        return !allowShell;
    return false;
}

static bool SameSession(DWORD pid) {
    DWORD sid = 0;
    if (!ProcessIdToSessionId(pid, &sid)) return false;
    DWORD mine = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &mine);
    return sid == mine;
}

// 动作自带的额外保留名单（只对这条动作生效）
static void FillKeepSet(const Action& a, std::vector<std::wstring>& out) {
    if (a.keep.empty()) return;
    std::vector<std::wstring> parts = Split(a.keep, L';');
    for (size_t i = 0; i < parts.size(); ++i) {
        std::wstring s = ToLowerW(Trim(parts[i]));
        if (!s.empty()) out.push_back(s);
    }
}

static bool InKeepSet(const std::vector<std::wstring>& keep, const std::wstring& lower) {
    for (size_t i = 0; i < keep.size(); ++i) if (keep[i] == lower) return true;
    return false;
}

// 数一下一条 process 动作现在会命中多少个进程（names 返回被命中的进程名，便于核对）
int CountProcessTargets(const Action& a, std::vector<std::wstring>& names) {
    std::vector<std::wstring> want;
    if (a.target != L"*") {
        std::vector<std::wstring> parts = Split(a.target, L';');
        for (size_t i = 0; i < parts.size(); ++i) {
            std::wstring s = ToLowerW(Trim(parts[i]));
            if (!s.empty()) want.push_back(s);
        }
    }
    bool allowShell = false;
    for (size_t k = 0; k < want.size(); ++k) if (want[k] == L"explorer.exe") allowShell = true;
    std::vector<std::wstring> extraKeep;
    FillKeepSet(a, extraKeep);
    DWORD foregroundPid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foregroundPid);
    int n = 0;
    std::vector<PEntry> ps = SnapshotProcesses();
    for (size_t i = 0; i < ps.size(); ++i) {
        if (ps[i].pid <= 4 || ps[i].pid == GetCurrentProcessId()) continue;
        if (!SameSession(ps[i].pid)) continue;
        std::wstring low = ToLowerW(ps[i].name);
        bool hit = false;
        if (a.target == L"*") {
            if (IsProtectedProcessName(low, false)) continue;
            if (InKeepSet(extraKeep, low)) continue;
            if (ps[i].pid == foregroundPid) continue;
            hit = true;
        } else {
            for (size_t k = 0; k < want.size(); ++k) if (low == want[k]) { hit = true; break; }
            if (hit && IsProtectedProcessName(low, allowShell)) hit = false;
        }
        if (hit) {
            ++n;
            if (names.size() < 300) names.push_back(ps[i].name);
        }
    }
    return n;
}

// 真正结束进程；protected 名单与 End task 的权限都在这里兜底
static int KillProcessTargets(const Action& a, std::vector<std::wstring>& done, std::vector<std::wstring>& denied) {
    std::vector<std::wstring> want;
    if (a.target != L"*") {
        std::vector<std::wstring> parts = Split(a.target, L';');
        for (size_t i = 0; i < parts.size(); ++i) {
            std::wstring s = ToLowerW(Trim(parts[i]));
            if (!s.empty()) want.push_back(s);
        }
    }
    bool allowShell = false;
    for (size_t k = 0; k < want.size(); ++k) if (want[k] == L"explorer.exe") allowShell = true;
    std::vector<std::wstring> extraKeep;
    FillKeepSet(a, extraKeep);
    DWORD foregroundPid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foregroundPid);
    int killed = 0;
    std::vector<PEntry> ps = SnapshotProcesses();
    for (size_t i = 0; i < ps.size(); ++i) {
        DWORD pid = ps[i].pid;
        if (pid <= 4 || pid == GetCurrentProcessId()) continue;
        if (!SameSession(pid)) continue;
        std::wstring low = ToLowerW(ps[i].name);
        bool hit = false;
        if (a.target == L"*") {
            if (IsProtectedProcessName(low, false)) continue;
            if (InKeepSet(extraKeep, low)) continue;
            if (pid == foregroundPid) continue;
            hit = true;
        } else {
            for (size_t k = 0; k < want.size(); ++k) if (low == want[k]) { hit = true; break; }
        }
        if (!hit) continue;
        if (IsProtectedProcessName(low, allowShell)) continue;

        HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
        if (!h) { denied.push_back(ps[i].name); continue; }
        if (TerminateProcess(h, 1)) { ++killed; if (done.size() < 8) done.push_back(ps[i].name); }
        else denied.push_back(ps[i].name);
        CloseHandle(h);
    }
    return killed;
}

// ---------------- 快照 ----------------
bool Capture(const Action& a, SnapItem& it, std::wstring& err) {
    it = SnapItem();
    it.type = a.type;
    it.target = a.target;
    it.arg = a.arg;
    it.kind = a.kind;
    it.name = a.name;

    if (a.type == L"service") {
        it.oldValue = SvcGetStart(a.target);
        it.wasRunning = SvcRunning(a.target);
    } else if (a.type == L"task") {
        it.oldValue = TaskState(a.target);
    } else if (a.type == L"registry") {
        std::wstring v, k;
        bool ex = false;
        RegRead(a.target, a.arg, v, k, ex);
        it.oldValue = v;
        it.oldKind = k;
        it.oldExists = ex;
    } else if (a.type == L"power") {
        it.oldValue = GetActivePower();
    } else if (a.type == L"process") {
        int n = 0;
        std::vector<std::wstring> names;
        n = CountProcessTargets(a, names);
        it.oldValue = L"run:" + IntToW(n);
        it.wasRunning = n > 0;
    }
    return true;
}

static std::wstring StateText(const std::wstring& type, const std::wstring& v) {
    if (v == L"missing") return L"不存在";
    if (v == L"unknown") return L"未知";
    if (type == L"service") {
        if (v == L"system") return L"系统启动";
        if (v == L"auto") return L"自动";
        if (v == L"manual") return L"手动";
        if (v == L"disabled") return L"已禁用";
        return v;
    }
    if (type == L"task") {
        if (v == L"enabled") return L"已启用";
        if (v == L"disabled") return L"已禁用";
        return v;
    }
    if (type == L"registry") {
        if (v == L"missing") return L"不存在";
    }
    return v;
}

std::wstring DescribeOld(const SnapItem& it) {
    if (it.type == L"service" || it.type == L"task") {
        std::wstring s = StateText(it.type, it.oldValue);
        if (it.wasRunning) s += L" / 正在运行";
        return s;
    }
    if (it.type == L"registry") return it.oldExists ? StateText(it.type, it.oldValue) : L"未设置";
    if (it.type == L"power") return PowerName(it.oldValue);
    if (it.type == L"process") {
        std::wstring v = it.oldValue;
        if (v.compare(0, 4, L"run:") == 0) v = v.substr(4);
        int n = _wtoi(v.c_str());
        return n <= 0 ? std::wstring(L"未运行") : (IntToW(n) + L" 个在跑");
    }
    return it.oldValue;
}

std::wstring DescribeNew(const Action& a) {
    if (a.type == L"power") return L"高性能（更高则保持）";
    if (a.type == L"service" || a.type == L"task") return StateText(a.type, a.value);
    if (a.type == L"registry") return StateText(a.type, a.value);
    if (a.type == L"process") return a.target == L"*" ? std::wstring(L"清空白名单外后台") : std::wstring(L"结束进程");
    return a.value;
}

static std::wstring JsonEsc(const std::wstring& s) {
    std::wstring o;
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        if (c == L'"' || c == L'\\') { o += L'\\'; o += c; }
        else if (c == L'\n') o += L"\\n";
        else if (c == L'\r') o += L"\\r";
        else if (c == L'\t') o += L"\\t";
        else o += c;
    }
    return o;
}

static std::wstring SnapshotJson(const Snapshot& s) {
    std::wstring j = L"{\"created\":\"" + JsonEsc(s.created) + L"\",\"os\":\"" + JsonEsc(s.os) +
                     L"\",\"machine\":\"" + JsonEsc(s.machine) + L"\",\"preset\":\"" + JsonEsc(s.preset) +
                     L"\",\"items\":[";
    for (size_t i = 0; i < s.items.size(); ++i) {
        const SnapItem& it = s.items[i];
        if (i) j += L",";
        j += L"{\"type\":\"" + JsonEsc(it.type) + L"\",\"target\":\"" + JsonEsc(it.target) +
             L"\",\"arg\":\"" + JsonEsc(it.arg) + L"\",\"kind\":\"" + JsonEsc(it.kind) +
             L"\",\"name\":\"" + JsonEsc(it.name) + L"\",\"oldValue\":\"" + JsonEsc(it.oldValue) +
             L"\",\"oldKind\":\"" + JsonEsc(it.oldKind) + L"\",\"oldExists\":" + (it.oldExists ? L"true" : L"false") +
             L",\"wasRunning\":" + (it.wasRunning ? L"true" : L"false") + L"}";
    }
    j += L"]}";
    return j;
}

static bool LoadSnapshotFile(const std::wstring& path, Snapshot& s, std::wstring& err) {
    bool ok = false;
    std::wstring text = ReadAllTextUtf8(path, &ok);
    if (!ok) { err = L"找不到快照文件：" + path; return false; }
    jsonx::Value root;
    std::string jerr;
    jsonx::Parser p(WideToUtf8(text));
    if (!p.parse(root, jerr)) { err = L"快照文件损坏：" + Utf8ToWide(jerr); return false; }
    s.created = Utf8ToWide(root.s("created"));
    s.os = Utf8ToWide(root.s("os"));
    s.machine = Utf8ToWide(root.s("machine"));
    s.preset = Utf8ToWide(root.s("preset"));
    const jsonx::Value* items = root.get("items");
    if (items && items->isArr()) {
        for (size_t i = 0; i < items->arr.size(); ++i) {
            const jsonx::Value& v = items->arr[i];
            SnapItem it;
            it.type = Utf8ToWide(v.s("type"));
            it.target = Utf8ToWide(v.s("target"));
            it.arg = Utf8ToWide(v.s("arg"));
            it.kind = Utf8ToWide(v.s("kind"));
            it.name = Utf8ToWide(v.s("name"));
            it.oldValue = Utf8ToWide(v.s("oldValue"));
            it.oldKind = Utf8ToWide(v.s("oldKind"));
            it.oldExists = v.boolean("oldExists", false);
            it.wasRunning = v.boolean("wasRunning", false);
            s.items.push_back(it);
        }
    }
    return true;
}

// ---------------- 执行 ----------------
enum ExecStatus { EXEC_OK = 0, EXEC_SKIP = 1, EXEC_FAIL = 2 };

static ExecStatus Execute(const Action& a, std::wstring& msg) {
    if (a.type == L"service") {
        if (IsProtectedService(a.target)) { msg = L"该服务在保护名单内，禁止停用"; return EXEC_FAIL; }
        std::wstring err;
        if (!SvcSetStart(a.target, a.value, err)) { msg = err; return EXEC_FAIL; }
        if (a.value == L"disabled" && SvcRunning(a.target)) SvcStop(a.target, 8000);
        return EXEC_OK;
    }
    if (a.type == L"task") {
        std::wstring err;
        if (!TaskSet(a.target, a.value == L"enabled", err)) { msg = err; return EXEC_FAIL; }
        return EXEC_OK;
    }
    if (a.type == L"registry") {
        std::wstring err;
        if (!RegWrite(a.target, a.arg, a.kind, a.value, err)) { msg = err; return EXEC_FAIL; }
        return EXEC_OK;
    }
    if (a.type == L"process") {
        std::vector<std::wstring> done, denied;
        int killed = KillProcessTargets(a, done, denied);
        if (killed == 0) {
            msg = denied.empty() ? L"没有需要结束的进程" : L"有 " + IntToW((int)denied.size()) + L" 个进程拒绝结束（权限或已被占用）";
            return denied.empty() ? EXEC_SKIP : EXEC_FAIL;
        }
        msg = L"结束 " + IntToW(killed) + L" 个" + (done.empty() ? L"" : L"：" + Join(done, L" / "));
        return EXEC_OK;
    }
    if (a.type == L"power") {
        if (OnBatteryNow()) { msg = L"当前用电池供电，跳过电源计划切换（插电后生效）"; return EXEC_SKIP; }
        std::wstring err;
        if (!SetPower(a.target, err)) { msg = err; return EXEC_FAIL; }
        return EXEC_OK;
    }
    msg = L"未知动作类型：" + a.type;
    return EXEC_FAIL;
}

static bool AlreadyInTarget(const Action& a, const SnapItem& it) {
    if (a.type == L"process") return it.oldValue == L"run:0";
    if (a.type == L"service" || a.type == L"task") return it.oldValue == a.value;
    if (a.type == L"registry") return it.oldExists && _wcsicmp(it.oldValue.c_str(), a.value.c_str()) == 0;
    return false;
}

Result Apply(const Catalog& cat, const Preset* p, const std::vector<const Action*>& items, bool dryRun) {
    Result r;
    Snapshot snap;
    snap.created = NowText();
    snap.os = OssLine();
    wchar_t machine[256] = {0};
    DWORD msz = 255;
    GetComputerNameW(machine, &msz);
    snap.machine = machine;
    snap.preset = p ? p->name : L"自定义";

    for (size_t i = 0; i < items.size(); ++i) {
        SnapItem it;
        std::wstring err;
        if (!Capture(*items[i], it, err)) {
            r.lines.push_back(L"[跳过] " + items[i]->name + L"：读取现状失败 " + err);
            r.ok = false;
            r.failed++;
            continue;
        }
        snap.items.push_back(it);
    }

    if (!dryRun) {
        std::wstring dir = DataDir() + L"\\snapshots";
        EnsureDir(DataDir());
        EnsureDir(dir);
        std::wstring name = L"snapshot-" + NowFileStamp() + L".json";
        std::wstring full = dir + L"\\" + name;
        std::wstring json = SnapshotJson(snap);
        if (!WriteAllTextUtf8(full, json) || !WriteAllTextUtf8(dir + L"\\last.json", json)) {
            r.lines.push_back(L"[中止] 快照保存失败，未做任何改动");
            r.ok = false;
            return r;
        }
        r.snapshotPath = full;
        r.lines.push_back(L"[快照] " + full);
    }

    for (size_t i = 0; i < items.size(); ++i) {
        const Action& a = *items[i];
        if (i >= snap.items.size()) break;
        const SnapItem& it = snap.items[i];

        if ((a.type == L"service" || a.type == L"task") && it.oldValue == L"missing") {
            r.lines.push_back(L"[跳过] " + a.name + L"：本机没有这个" +
                              (a.type == L"service" ? L"服务" : L"计划任务") + L"（精简版可能已移除）");
            continue;
        }
        if (a.type == L"power" && IsHighOrBetter(it.oldValue)) {
            r.lines.push_back(L"[保持] " + a.name + L"：当前已是" + PowerName(it.oldValue) + L"，不做降级切换");
            continue;
        }
        if (AlreadyInTarget(a, it)) {
            r.lines.push_back(L"[已是] " + a.name + L"：当前就是目标状态，无需改动");
            continue;
        }

        std::wstring head = std::wstring(dryRun ? L"[预演] " : L"[执行] ") + a.name +
                            L"（" + DescribeOld(it) + L" → " + DescribeNew(a) + L"）";
        if (dryRun) { r.lines.push_back(head); continue; }

        std::wstring msg;
        ExecStatus st = Execute(a, msg);
        if (st == EXEC_OK) { r.lines.push_back(head + L"  完成" + (msg.empty() ? L"" : L"（" + msg + L"）")); r.changed++; }
        else if (st == EXEC_SKIP) { r.lines.push_back(L"[跳过] " + a.name + L"：" + msg); }
        else { r.lines.push_back(head + L"  失败：" + msg); r.ok = false; r.failed++; }
    }

    if (!dryRun) WriteLog(r, L"apply");
    return r;
}

Result Rollback(const std::wstring& path) {
    Result r;
    Snapshot s;
    std::wstring file = path.empty() ? (DataDir() + L"\\snapshots\\last.json") : path;
    std::wstring err;
    if (!LoadSnapshotFile(file, s, err)) {
        r.ok = false;
        r.lines.push_back(L"[中止] " + err);
        return r;
    }
    r.lines.push_back(L"[快照] " + s.created + L"  " + s.preset + L"  " + s.os);

    for (size_t i = 0; i < s.items.size(); ++i) {
        const SnapItem& it = s.items[i];
        std::wstring head = L"[恢复] " + it.name + L"（" + it.oldValue + L"）";
        try {
            if (it.type == L"process") {
                bool wantsShell = ToLowerW(it.target).find(L"explorer.exe") != std::wstring::npos;
                if (wantsShell) {
                    ShellExecuteW(nullptr, L"open", L"explorer.exe", nullptr, nullptr, SW_SHOWNORMAL);
                    r.lines.push_back(head + L"  已重新拉起资源管理器；其他被结束的进程需要手动打开");
                } else {
                    r.lines.push_back(head + L"  进程已被结束，不会自动重启");
                }
                r.changed++;
                continue;
            } else if (it.type == L"service") {
                bool runningOk = !it.wasRunning || SvcRunning(it.target);
                if (SvcGetStart(it.target) == it.oldValue && runningOk) {
                    r.lines.push_back(head + L"  无需改动");
                    continue;
                }
                if (it.oldValue == L"disabled" || it.oldValue == L"manual" || it.oldValue == L"auto") {
                    std::wstring e;
                    if (!SvcSetStart(it.target, it.oldValue, e)) { r.lines.push_back(head + L"  失败：" + e); r.ok = false; r.failed++; continue; }
                }
                if (it.wasRunning) SvcStart(it.target);
            } else if (it.type == L"task") {
                if (TaskState(it.target) == it.oldValue) { r.lines.push_back(head + L"  无需改动"); continue; }
                std::wstring e;
                if (!TaskSet(it.target, it.oldValue == L"enabled", e)) { r.lines.push_back(head + L"  失败：" + e); r.ok = false; r.failed++; continue; }
            } else if (it.type == L"registry") {
                std::wstring cur, ck;
                bool ex = false;
                RegRead(it.target, it.arg, cur, ck, ex);
                bool same = (ex == it.oldExists) && (!it.oldExists || _wcsicmp(cur.c_str(), it.oldValue.c_str()) == 0);
                if (same) { r.lines.push_back(head + L"  无需改动"); continue; }
                std::wstring e;
                if (it.oldExists) {
                    if (!RegWrite(it.target, it.arg, it.oldKind, it.oldValue, e)) { r.lines.push_back(head + L"  失败：" + e); r.ok = false; r.failed++; continue; }
                } else RegDelete(it.target, it.arg);
            } else if (it.type == L"power") {
                if (GetActivePower() == it.oldValue) { r.lines.push_back(head + L"  无需改动"); continue; }
                if (OnBatteryNow()) { r.lines.push_back(head + L"  跳过：电池供电"); continue; }
                std::wstring e;
                if (!SetPower(it.oldValue, e)) { r.lines.push_back(head + L"  失败：" + e); r.ok = false; r.failed++; continue; }
            }
            r.lines.push_back(head + L"  完成");
            r.changed++;
        } catch (...) {
            r.lines.push_back(head + L"  失败：未知异常");
            r.ok = false;
            r.failed++;
        }
    }
    WriteLog(r, L"rollback");
    return r;
}

void WriteLog(const Result& r, const wchar_t* kind) {
    std::wstring dir = DataDir() + L"\\logs";
    EnsureDir(DataDir());
    EnsureDir(dir);
    std::wstring file = dir + L"\\seedter-" + NowFileStamp().substr(0, 8) + L".log";
    bool ok = false;
    std::wstring old = ReadAllTextUtf8(file, &ok);
    std::wstring add = L"===== " + NowText() + L" [" + kind + L"] =====\r\n";
    for (size_t i = 0; i < r.lines.size(); ++i) add += r.lines[i] + L"\r\n";
    WriteAllTextUtf8(file, old + add);
}

std::vector<std::wstring> Validate(const Catalog& cat) {
    std::vector<std::wstring> issues;
    std::vector<std::wstring> ids;
    for (size_t i = 0; i < cat.actions.size(); ++i) {
        const Action& a = cat.actions[i];
        if (a.id.empty()) issues.push_back(L"第 " + IntToW(i + 1) + L" 条动作缺少 id");
        bool dup = false;
        for (size_t k = 0; k < ids.size(); ++k) if (ids[k] == a.id) dup = true;
        if (dup) issues.push_back(L"动作 id 重复：" + a.id);
        ids.push_back(a.id);
        if (a.type != L"service" && a.type != L"task" && a.type != L"registry" &&
            a.type != L"power" && a.type != L"process")
            issues.push_back(L"动作 " + a.id + L" 类型非法：" + a.type);
        if (a.type == L"process" && Trim(a.target).empty())
            issues.push_back(L"动作 " + a.id + L" 没有写明要结束哪个进程");
        if (a.type == L"service" && IsProtectedService(a.target))
            issues.push_back(L"动作 " + a.id + L" 指向受保护服务 " + a.target + L"，已拒绝加载");
        for (size_t k = 0; k < a.presets.size(); ++k)
            if (!cat.FindPreset(a.presets[k])) issues.push_back(L"动作 " + a.id + L" 引用了不存在的预设 " + a.presets[k]);
    }
    if (cat.presets.empty()) issues.push_back(L"没有定义任何预设");
    return issues;
}

std::wstring ResolveConfigPath() {
    std::wstring dir = ExeDir();
    std::wstring p1 = dir + L"\\presets.json";
    if (FileExists(p1)) return p1;
    std::wstring p2 = dir + L"\\..\\presets.json";
    if (FileExists(p2)) return p2;
    return p1;
}














