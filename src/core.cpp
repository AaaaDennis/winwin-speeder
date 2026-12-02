#include "app.h"
#include "json.h"
#include <shlwapi.h>
#include <cstdio>

#pragma comment(lib, "shlwapi.lib")

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string a(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &a[0], n, nullptr, nullptr);
    return a;
}

std::wstring Trim(const std::wstring& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == L' ' || s[b] == L'\t' || s[b] == L'\r' || s[b] == L'\n')) ++b;
    while (e > b && (s[e - 1] == L' ' || s[e - 1] == L'\t' || s[e - 1] == L'\r' || s[e - 1] == L'\n')) --e;
    return s.substr(b, e - b);
}

std::wstring Join(const std::vector<std::wstring>& v, const wchar_t* sep) {
    std::wstring out;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) out += sep;
        out += v[i];
    }
    return out;
}

std::vector<std::wstring> Split(const std::wstring& s, wchar_t sep) {
    std::vector<std::wstring> out;
    std::wstring cur;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == sep) { out.push_back(cur); cur.clear(); }
        else cur += s[i];
    }
    out.push_back(cur);
    return out;
}

bool FileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring ExeDir() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p(buf);
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"." : p.substr(0, pos);
}

std::wstring DataDir() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"ProgramData", buf, MAX_PATH);
    if (n == 0) return L"C:\\ProgramData\\WinWinSeedter";
    return std::wstring(buf) + L"\\WinWinSeedter";
}

std::wstring ReadAllTextUtf8(const std::wstring& path, bool* ok) {
    if (ok) *ok = false;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::wstring();
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz)) { CloseHandle(h); return std::wstring(); }
    std::string buf((size_t)sz.QuadPart, '\0');
    DWORD read = 0;
    if (buf.size() > 0) ReadFile(h, &buf[0], (DWORD)buf.size(), &read, nullptr);
    CloseHandle(h);
    if (read < buf.size()) buf.resize(read);
    // 去掉 UTF-8 BOM
    if (buf.size() >= 3 && (unsigned char)buf[0] == 0xEF && (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF)
        buf.erase(0, 3);
    if (ok) *ok = true;
    return Utf8ToWide(buf);
}

bool WriteAllTextUtf8(const std::wstring& path, const std::wstring& text) {
    std::string a = WideToUtf8(text);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    if (!a.empty()) WriteFile(h, a.data(), (DWORD)a.size(), &written, nullptr);
    CloseHandle(h);
    return true;
}

bool EnsureDir(const std::wstring& path) {
    if (path.empty()) return false;
    if (CreateDirectoryW(path.c_str(), nullptr)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

std::wstring NowText() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t buf[64];
    swprintf(buf, 64, L"%04d-%02d-%02d %02d:%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

std::wstring NowFileStamp() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t buf[40];
    swprintf(buf, 40, L"%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

std::wstring IntToW(int v) {
    wchar_t buf[24];
    swprintf(buf, 24, L"%d", v);
    return buf;
}

// ---------------- 模型 ----------------
std::wstring Action::RiskText() const {
    if (risk == L"high") return L"高";
    if (risk == L"mid") return L"中";
    return L"低";
}

std::wstring Action::Display() const {
    return L"[" + RiskText() + L"] " + name;
}

bool Catalog::Load(const std::wstring& path, std::wstring& err) {
    bool ok = false;
    std::wstring text = ReadAllTextUtf8(path, &ok);
    if (!ok) { err = L"读取失败：" + path; return false; }

    jsonx::Value root;
    std::string jerr;
    std::string utf8 = WideToUtf8(text);
    jsonx::Parser parser(utf8);
    if (!parser.parse(root, jerr)) { err = L"JSON 解析失败：" + Utf8ToWide(jerr); return false; }

    const jsonx::Value* builds = root.get("supportedBuilds");
    if (builds && builds->isArr())
        for (size_t i = 0; i < builds->arr.size(); ++i) this->builds.push_back((int)builds->arr[i].num);

    const jsonx::Value* ps = root.get("presets");
    if (ps && ps->isArr()) {
        for (size_t i = 0; i < ps->arr.size(); ++i) {
            const jsonx::Value& p = ps->arr[i];
            Preset pr;
            pr.id = Utf8ToWide(p.s("id"));
            pr.name = Utf8ToWide(p.s("name"));
            pr.desc = Utf8ToWide(p.s("desc"));
            presets.push_back(pr);
        }
    }

    std::vector<std::wstring> allIds;
    for (size_t i = 0; i < presets.size(); ++i) allIds.push_back(presets[i].id);

    const jsonx::Value* acts = root.get("actions");
    if (acts && acts->isArr()) {
        for (size_t i = 0; i < acts->arr.size(); ++i) {
            const jsonx::Value& a = acts->arr[i];
            Action ac;
            ac.id = Utf8ToWide(a.s("id"));
            ac.type = Utf8ToWide(a.s("type"));
            ac.target = Utf8ToWide(a.s("target"));
            ac.name = Utf8ToWide(a.s("name"));
            ac.desc = Utf8ToWide(a.s("desc"));
            ac.risk = Utf8ToWide(a.s("risk"));
            if (ac.risk.empty()) ac.risk = L"low";
            ac.value = Utf8ToWide(a.s("value"));
            ac.arg = Utf8ToWide(a.s("arg"));
            ac.kind = Utf8ToWide(a.s("kind"));
            ac.defaultOn = a.boolean("default", true);
            ac.keep = Utf8ToWide(a.s("keep"));

            const jsonx::Value* pl = a.get("presets");
            if (pl && pl->isArr()) {
                for (size_t k = 0; k < pl->arr.size(); ++k) {
                    std::wstring pid = Utf8ToWide(pl->arr[k].str);
                    if (pid == L"all") {
                        for (size_t m = 0; m < allIds.size(); ++m) ac.presets.push_back(allIds[m]);
                    } else {
                        bool dup = false;
                        for (size_t m = 0; m < ac.presets.size(); ++m)
                            if (ac.presets[m] == pid) { dup = true; break; }
                        if (!dup) ac.presets.push_back(pid);
                    }
                }
            }
            actions.push_back(ac);
        }
    }
    return true;
}

const Preset* Catalog::FindPreset(const std::wstring& id) const {
    for (size_t i = 0; i < presets.size(); ++i)
        if (_wcsicmp(presets[i].id.c_str(), id.c_str()) == 0) return &presets[i];
    return nullptr;
}

const Action* Catalog::FindAction(const std::wstring& id) const {
    for (size_t i = 0; i < actions.size(); ++i)
        if (_wcsicmp(actions[i].id.c_str(), id.c_str()) == 0) return &actions[i];
    return nullptr;
}

bool DefaultEnabled(const std::wstring& presetId, const Action& a) {
    if (presetId == L"game" || presetId == L"dev") return true;
    if (presetId == L"geek") return false;
    return a.defaultOn;
}

std::vector<const Action*> Catalog::ActionsFor(const std::wstring& presetId) const {    std::vector<const Action*> out;
    for (size_t i = 0; i < actions.size(); ++i) {
        for (size_t k = 0; k < actions[i].presets.size(); ++k) {
            if (actions[i].presets[k] == presetId) { out.push_back(&actions[i]); break; }
        }
    }
    return out;
}

bool Catalog::SupportsBuild(int build) const {
    for (size_t i = 0; i < builds.size(); ++i)
        if (builds[i] == build) return true;
    return false;
}

