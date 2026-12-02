#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>
#include <string>
#include <vector>

// ---------------- 基础工具 ----------------
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& s);
std::wstring Trim(const std::wstring& s);
std::wstring Join(const std::vector<std::wstring>& v, const wchar_t* sep);
std::vector<std::wstring> Split(const std::wstring& s, wchar_t sep);
bool FileExists(const std::wstring& p);
std::wstring ExeDir();
std::wstring DataDir();
std::wstring ReadAllTextUtf8(const std::wstring& path, bool* ok = nullptr);
bool WriteAllTextUtf8(const std::wstring& path, const std::wstring& text);
bool EnsureDir(const std::wstring& path);
std::wstring NowText();
std::wstring NowFileStamp();
std::wstring IntToW(int v);

// ---------------- 预设模型 ----------------
struct Action {
    std::wstring id, type, target, name, desc, risk, value, arg, kind;
    std::wstring keep;  // process: 额外保留名单（分号分隔，仅本动作生效）
    bool defaultOn = true;
    std::vector<std::wstring> presets;
    std::wstring RiskText() const;
    std::wstring Display() const;
};

struct Preset {
    std::wstring id, name, desc;
};

struct Catalog {
    std::vector<int> builds;
    std::vector<Preset> presets;
    std::vector<Action> actions;
    bool Load(const std::wstring& path, std::wstring& err);
    const Preset* FindPreset(const std::wstring& id) const;
    const Action* FindAction(const std::wstring& id) const;
    std::vector<const Action*> ActionsFor(const std::wstring& presetId) const;
    bool SupportsBuild(int build) const;
};

// 预设的默认勾选：游戏/项目加速全选（=全部禁用），自定义全不选
bool DefaultEnabled(const std::wstring& presetId, const Action& a);

// 只读：列出某条 process 动作会命中哪些进程
int CountProcessTargets(const Action& a, std::vector<std::wstring>& names);

// ---------------- 系统与硬件 ----------------
struct GpuInfo {
    std::wstring name, vendor, driver, service;
    int vendorId = 0;
    double vramGB = 0;
    int errorCode = 0;
    std::wstring status = L"unknown";
    std::wstring StatusText() const;
    bool Broken() const;
};

struct Profile {
    bool isLaptop = false;
    std::wstring chassis = L"未知";
    bool hasBattery = false;
    bool onBattery = false;
    int batteryPct = -1;
    std::wstring cpu;
    double ramGB = 0;
    std::vector<GpuInfo> gpus;
    std::wstring os;
    std::wstring GpuVendors() const;
};

Profile DetectProfile();
bool OnBatteryNow();
std::vector<std::wstring> FindProcesses(const std::vector<std::wstring>& names);
std::wstring NvidiaSmi();

// ---------------- 运行时数据 ----------------
struct SnapItem {
    std::wstring type, target, arg, kind, name, oldValue, oldKind;
    bool oldExists = false;
    bool wasRunning = false;
};

struct Snapshot {
    std::wstring created, os, machine, preset;
    std::vector<SnapItem> items;
};

struct Result {
    bool ok = true;
    int changed = 0, failed = 0;
    std::vector<std::wstring> lines;
    std::wstring snapshotPath;
};

// ---------------- 引擎 ----------------
bool IsAdmin();
std::wstring OssLine();

std::wstring SvcGetStart(const std::wstring& name);
bool SvcSetStart(const std::wstring& name, const std::wstring& value, std::wstring& err);
bool SvcRunning(const std::wstring& name);
void SvcStop(const std::wstring& name, int timeoutMs);
void SvcStart(const std::wstring& name);

std::wstring TaskState(const std::wstring& path);
bool TaskSet(const std::wstring& path, bool enabled, std::wstring& err);

bool RegRead(const std::wstring& path, const std::wstring& name, std::wstring& value,
             std::wstring& kind, bool& exists);
bool RegWrite(const std::wstring& path, const std::wstring& name, const std::wstring& kind,
              const std::wstring& value, std::wstring& err);
bool RegDelete(const std::wstring& path, const std::wstring& name);

std::wstring PowerName(const std::wstring& guid);
bool IsHighOrBetter(const std::wstring& guid);
std::wstring GetActivePower();
bool SetPower(const std::wstring& guid, std::wstring& err);

bool IsProtectedService(const std::wstring& name);
bool Capture(const Action& a, SnapItem& out, std::wstring& err);
std::wstring DescribeOld(const SnapItem& it);
std::wstring DescribeNew(const Action& a);
Result Apply(const Catalog& cat, const Preset* p, const std::vector<const Action*>& items, bool dryRun);
Result Rollback(const std::wstring& path);
void WriteLog(const Result& r, const wchar_t* kind);
std::vector<std::wstring> Validate(const Catalog& cat);
std::wstring ResolveConfigPath();
int RunCapture(const std::wstring& cmd, std::string& outBytes, DWORD& exitCode);



