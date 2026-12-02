#include "app.h"
#include <dxgi.h>
#include <tlhelp32.h>
#include <cstdlib>
#include <cstring>

std::wstring GpuInfo::StatusText() const {
    if (status == L"nodriver") return L"未安装驱动";
    if (status == L"error") return L"设备异常（错误码 " + IntToW(errorCode) + L"）";
    if (status == L"ok") return L"驱动正常";
    return L"状态未知";
}

bool GpuInfo::Broken() const { return status == L"nodriver" || status == L"error"; }

std::wstring Profile::GpuVendors() const {
    std::vector<std::wstring> v;
    for (size_t i = 0; i < gpus.size(); ++i) {
        if (gpus[i].vendor.empty()) continue;
        bool dup = false;
        for (size_t k = 0; k < v.size(); ++k) if (v[k] == gpus[i].vendor) dup = true;
        if (!dup) v.push_back(gpus[i].vendor);
    }
    if (v.empty()) return L"未识别";
    return Join(v, L" + ");
}

bool OnBatteryNow() {
    SYSTEM_POWER_STATUS st{};
    if (!GetSystemPowerStatus(&st)) return false;
    if (st.BatteryFlag == 128) return false;
    return st.ACLineStatus == 0;
}

// 从注册表读显卡驱动版本：按 DriverDesc 匹配
static std::wstring DriverVersionFor(const std::wstring& desc) {
    std::wstring path = L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}";
    HKEY cls;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_READ, &cls) != ERROR_SUCCESS) return L"";
    std::wstring found;
    DWORD idx = 0;
    wchar_t sub[64];
    DWORD subLen;
    while (true) {
        subLen = 63;
        if (RegEnumKeyExW(cls, idx++, sub, &subLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        HKEY k;
        if (RegOpenKeyExW(cls, sub, 0, KEY_READ, &k) != ERROR_SUCCESS) continue;
        wchar_t d[512] = {0};
        DWORD sz = sizeof(d), type = 0;
        if (RegQueryValueExW(k, L"DriverDesc", nullptr, &type, (LPBYTE)d, &sz) == ERROR_SUCCESS) {
            std::wstring dd(d);
            if (_wcsicmp(dd.c_str(), desc.c_str()) == 0) {
                wchar_t ver[128] = {0};
                sz = sizeof(ver);
                if (RegQueryValueExW(k, L"DriverVersion", nullptr, &type, (LPBYTE)ver, &sz) == ERROR_SUCCESS)
                    found = ver;
            }
        }
        RegCloseKey(k);
        if (!found.empty()) break;
    }
    RegCloseKey(cls);
    return found;
}

static unsigned long long RegMemBytesFor(const std::wstring& desc) {
    std::wstring path = L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}";
    HKEY cls;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_READ, &cls) != ERROR_SUCCESS) return 0;
    unsigned long long bytes = 0;
    DWORD idx = 0;
    wchar_t sub[64];
    DWORD subLen;
    while (true) {
        subLen = 63;
        if (RegEnumKeyExW(cls, idx++, sub, &subLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        HKEY k;
        if (RegOpenKeyExW(cls, sub, 0, KEY_READ, &k) != ERROR_SUCCESS) continue;
        wchar_t d[512] = {0};
        DWORD sz = sizeof(d), type = 0;
        if (RegQueryValueExW(k, L"DriverDesc", nullptr, &type, (LPBYTE)d, &sz) == ERROR_SUCCESS && _wcsicmp(d, desc.c_str()) == 0) {
            unsigned long long v = 0;
            sz = sizeof(v);
            if (RegQueryValueExW(k, L"HardwareInformation.qwMemorySize", nullptr, &type, (LPBYTE)&v, &sz) == ERROR_SUCCESS) bytes = v;
        }
        RegCloseKey(k);
        if (bytes) break;
    }
    RegCloseKey(cls);
    return bytes;
}

static void CollectGpus(std::vector<GpuInfo>& out) {
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_IDXGIFactory1, (void**)&factory)) || !factory) return;

    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0;; ++i) {
        HRESULT hr = factory->EnumAdapters1(i, &adapter);
        if (hr == DXGI_ERROR_NOT_FOUND || FAILED(hr) || !adapter) break;
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc))) {
            std::wstring name = desc.Description;
            std::wstring upper = name;
            for (size_t k = 0; k < upper.size(); ++k) upper[k] = towupper(upper[k]);

            bool skip = (desc.VendorId == 0x1414)                       // Microsoft 基本显示 / WARP
                        || upper.find(L"BASIC RENDER") != std::wstring::npos
                        || upper.find(L"VIRTUAL") != std::wstring::npos
                        || upper.find(L"MIRROR") != std::wstring::npos
                        || upper.find(L"MUMU") != std::wstring::npos;
            if (!skip) {
                GpuInfo g;
                g.name = name;
                g.vendorId = desc.VendorId;
                unsigned long long mem = (unsigned long long)desc.DedicatedVideoMemory;
                unsigned long long regMem = RegMemBytesFor(name);
                if (regMem > mem) mem = regMem;
                g.vramGB = (double)mem / 1073741824.0;
                g.driver = DriverVersionFor(name);
                if (desc.VendorId == 0x10DE) g.vendor = L"NVIDIA";
                else if (desc.VendorId == 0x1002 || desc.VendorId == 0x1022) g.vendor = L"AMD";
                else if (desc.VendorId == 0x8086) g.vendor = L"Intel";
                else if (desc.VendorId == 0x5143) g.vendor = L"Qualcomm";
                else g.vendor = L"其他";

                if (upper.find(L"BASIC DISPLAY") != std::wstring::npos) g.status = L"nodriver";
                else g.status = L"ok";
                bool dup = false;
                for (size_t k = 0; k < out.size(); ++k)
                    if (_wcsicmp(out[k].name.c_str(), g.name.c_str()) == 0) dup = true;
                if (!dup) out.push_back(g);
            }
        }
        adapter->Release();
        adapter = nullptr;
    }
    factory->Release();
}

Profile DetectProfile() {
    Profile p;
    p.os = OssLine();

    // CPU 名称
    HKEY h;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &h) == ERROR_SUCCESS) {
        wchar_t buf[256] = {0};
        DWORD sz = sizeof(buf), type = 0;
        if (RegQueryValueExW(h, L"ProcessorNameString", nullptr, &type, (LPBYTE)buf, &sz) == ERROR_SUCCESS)
            p.cpu = Trim(buf);
        RegCloseKey(h);
    }

    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) p.ramGB = (double)ms.ullTotalPhys / 1073741824.0;

    SYSTEM_POWER_STATUS ps{};
    if (GetSystemPowerStatus(&ps)) {
        if (ps.BatteryFlag != 128 && ps.BatteryLifePercent != 255) {
            p.hasBattery = true;
            p.batteryPct = ps.BatteryLifePercent;
            p.onBattery = (ps.ACLineStatus == 0);
        } else if (ps.ACLineStatus == 0) {
            p.onBattery = true;
        }
    }
    p.isLaptop = p.hasBattery;
    p.chassis = p.hasBattery ? (p.onBattery ? L"笔记本 / 电池供电" : L"笔记本 / 已插电") : L"台式机 / 市电";

    CollectGpus(p.gpus);
    return p;
}

std::vector<std::wstring> FindProcesses(const std::vector<std::wstring>& names) {
    std::vector<std::wstring> found;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return found;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            std::wstring pn = pe.szExeFile;
            size_t dot = pn.find_last_of(L'.');
            if (dot != std::wstring::npos) pn = pn.substr(0, dot);
            for (size_t i = 0; i < names.size(); ++i) {
                if (_wcsicmp(pn.c_str(), names[i].c_str()) == 0) {
                    bool dup = false;
                    for (size_t k = 0; k < found.size(); ++k) if (found[k] == pn) dup = true;
                    if (!dup) found.push_back(pn);
                    break;
                }
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

std::wstring NvidiaSmi() {
    wchar_t sys[MAX_PATH] = {0};
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring exe = std::wstring(sys) + L"\\nvidia-smi.exe";
    if (!FileExists(exe)) return L"";
    std::string bytes;
    DWORD code = (DWORD)-1;
    std::wstring cmd = L"\"" + exe + L"\" --query-gpu=name,temperature.gpu,power.draw,power.limit,"
                       L"clocks.sm,clocks.max.sm,fan.speed,utilization.gpu,memory.used,memory.total "
                       L"--format=csv,noheader,nounits";
    if (RunCapture(cmd, bytes, code) != 0 || code != 0) return L"";
    return Trim(Utf8ToWide(bytes));
}


