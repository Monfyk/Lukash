#include "bgapps.h"

#include "core.h"
#include "games.h"
#include "i18n.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <map>
#include <set>

namespace bg {

// Ніколи не показуємо і не закриваємо: система, драйвери, захист, лаунчери ігор і античити
static const char* kNever[] = {
    "system", "idle", "registry", "smss.exe", "csrss.exe", "wininit.exe", "winlogon.exe", "services.exe", "lsass.exe",
    "lsaiso.exe", "svchost.exe", "dwm.exe", "explorer.exe", "fontdrvhost.exe", "sihost.exe", "taskhostw.exe", "ctfmon.exe",
    "runtimebroker.exe", "searchhost.exe", "searchapp.exe", "searchui.exe", "searchindexer.exe", "startmenuexperiencehost.exe",
    "shellexperiencehost.exe", "textinputhost.exe", "applicationframehost.exe", "audiodg.exe", "conhost.exe", "dllhost.exe",
    "wudfhost.exe", "spoolsv.exe", "msmpeng.exe", "nissrv.exe", "mpdefendercoreservice.exe", "securityhealthsystray.exe",
    "securityhealthservice.exe", "smartscreen.exe", "lockapp.exe", "userinit.exe", "memory compression", "secure system",
    "wmiprvse.exe", "msedgewebview2.exe", "widgets.exe", "widgetservice.exe", "phoneexperiencehost.exe", "systemsettings.exe",
    "sgrmbroker.exe", "csrss", "useroobebroker.exe", "crossdeviceresume.exe", "taskmgr.exe", "cmd.exe", "powershell.exe",
    "windowsterminal.exe", "openconsole.exe", "mmc.exe", "regedit.exe", "werfault.exe", "consent.exe", "backgroundtaskhost.exe",
    // драйвери відеокарти й звуку
    "nvcontainer.exe", "nvdisplay.container.exe", "nvsphelper64.exe", "nvidia share.exe", "nvidia overlay.exe",
    "nvidia web helper.exe", "nvbroadcast.container.exe", "amdrsserv.exe", "amdrssrcext.exe", "atieclxx.exe", "atiesrxx.exe",
    "radeonsoftware.exe", "igfxem.exe", "igfxcuiservice.exe", "intelcphdcpsvc.exe", "rtkauduservice64.exe",
    "realtekaudioservice.exe", "nahimicsvc64.exe",
    // лаунчери (без них гра не працює)
    "steam.exe", "steamwebhelper.exe", "steamservice.exe", "gameoverlayui.exe", "epicgameslauncher.exe", "epicwebhelper.exe",
    "epiconlineservices.exe", "epiconlineserviceshost.exe", "battle.net.exe", "agent.exe", "riotclientservices.exe",
    "riotclientux.exe", "riotclientuxrender.exe", "riotclientcrashhandler.exe", "leagueclient.exe", "leagueclientux.exe",
    "leagueclientuxrender.exe", "eadesktop.exe", "eabackgroundservice.exe", "ealocalhostsvc.exe", "upc.exe", "ubisoftconnect.exe",
    "uplaywebcore.exe", "rockstarservice.exe", "launcher.exe", "socialclubhelper.exe", "playgtav.exe", "xboxpcapp.exe",
    "gamingservices.exe", "gamingservicesnet.exe", "gamebar.exe", "gamebarftserver.exe", "minecraftlauncher.exe",
    "robloxplayerbeta.exe", "javaw.exe",
    // античити
    "easyanticheat.exe", "easyanticheat_eos.exe", "beservice.exe", "beservice_x64.exe", "vgc.exe", "vgtray.exe",
    "faceit.exe", "faceitservice.exe", "faceitclient.exe", "eaanticheat.gameservice.exe", "eaanticheat.installer.exe",
    "gameguard.exe", "xigncode.exe", "esportal.exe",
};

struct Known {
    const char* exe;
    const char* hint;
    bool suggested;
};
static const Known kKnown[] = {
    {"chrome.exe", "Браузер: багато пам'яті. Вкладки можна відкрити знову", true},
    {"msedge.exe", "Браузер: багато пам'яті. Вкладки можна відкрити знову", true},
    {"firefox.exe", "Браузер: багато пам'яті. Вкладки можна відкрити знову", true},
    {"opera.exe", "Браузер: багато пам'яті. Вкладки можна відкрити знову", true},
    {"brave.exe", "Браузер: багато пам'яті. Вкладки можна відкрити знову", true},
    {"vivaldi.exe", "Браузер: багато пам'яті. Вкладки можна відкрити знову", true},
    {"browser.exe", "Браузер: багато пам'яті. Вкладки можна відкрити знову", true},
    {"onedrive.exe", "Синхронізує файли у фоні: диск і інтернет", true},
    {"dropbox.exe", "Синхронізує файли у фоні: диск і інтернет", true},
    {"googledrivefs.exe", "Синхронізує файли у фоні: диск і інтернет", true},
    {"utorrent.exe", "Качає файли — забирає інтернет і збільшує пінг", true},
    {"bittorrent.exe", "Качає файли — забирає інтернет і збільшує пінг", true},
    {"qbittorrent.exe", "Качає файли — забирає інтернет і збільшує пінг", true},
    {"ms-teams.exe", "Месенджер для роботи: пам'ять і процесор", true},
    {"teams.exe", "Месенджер для роботи: пам'ять і процесор", true},
    {"wallpaper32.exe", "Живі шпалери забирають відеокарту", true},
    {"wallpaper64.exe", "Живі шпалери забирають відеокарту", true},
    {"lively.exe", "Живі шпалери забирають відеокарту", true},
    {"creative cloud.exe", "Оновлення Adobe у фоні", true},
    {"adobe desktop service.exe", "Оновлення Adobe у фоні", true},
    {"ccxprocess.exe", "Оновлення Adobe у фоні", true},
    {"discord.exe", "Якщо не потрібен голосовий чат", false},
    {"spotify.exe", "Якщо не слухаєш музику", false},
    {"telegram.exe", "Месенджер", false},
    {"obs64.exe", "Запис і стрім — не закривай, якщо стрімиш", false},
};

static std::string Lower(std::string s) { return lb::ToLower(std::move(s)); }

bool Closable(const std::string& exeIn) {
    std::string exe = Lower(exeIn);
    if (exe.empty()) return false;
    for (const char* n : kNever)
        if (exe == n) return false;
    if (exe.rfind("kairoboost", 0) == 0) return false;
    for (auto& a : game::AntiCheatProcesses())
        if (exe == Lower(a)) return false;
    for (auto& p : game::Profiles())
        for (auto& e : p.exes)
            if (exe == Lower(e)) return false;
    for (auto& e : game::CurrentExes())
        if (exe == Lower(e)) return false;
    return true;
}

static std::string Utf8(const wchar_t* w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}

// Назва програми з опису файлу («Google Chrome» замість chrome.exe)
static std::string FileDescription(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return "";
    wchar_t path[MAX_PATH];
    DWORD n = MAX_PATH;
    std::string out;
    if (QueryFullProcessImageNameW(h, 0, path, &n)) {
        DWORD dummy = 0, sz = GetFileVersionInfoSizeW(path, &dummy);
        if (sz) {
            std::vector<unsigned char> buf(sz);
            if (GetFileVersionInfoW(path, 0, sz, buf.data())) {
                struct Tr {
                    WORD lang, cp;
                }* tr = nullptr;
                UINT len = 0;
                if (VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", (void**)&tr, &len) && len >= sizeof(Tr)) {
                    wchar_t q[64];
                    swprintf(q, 64, L"\\StringFileInfo\\%04x%04x\\FileDescription", tr->lang, tr->cp);
                    wchar_t* val = nullptr;
                    UINT vl = 0;
                    if (VerQueryValueW(buf.data(), q, (void**)&val, &vl) && vl > 1) out = Utf8(val);
                }
            }
        }
    }
    CloseHandle(h);
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    return out.size() > 40 ? out.substr(0, 40) : out;
}

struct ProcRow {
    DWORD pid;
    std::string exe;
};

static std::vector<ProcRow> UserProcesses() {
    std::vector<ProcRow> out;
    DWORD mySession = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &mySession);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32 pe{};
    pe.dwSize = sizeof(pe);
    if (Process32First(snap, &pe)) {
        do {
            DWORD s = 0;
            if (pe.th32ProcessID <= 4 || !ProcessIdToSessionId(pe.th32ProcessID, &s) || s != mySession) continue;
            out.push_back({pe.th32ProcessID, pe.szExeFile});
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
    return out;
}

static ULONGLONG CpuTime(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return 0;
    FILETIME c, e, k, u;
    ULONGLONG t = 0;
    if (GetProcessTimes(h, &c, &e, &k, &u))
        t = (((ULONGLONG)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((ULONGLONG)u.dwHighDateTime << 32) | u.dwLowDateTime);
    CloseHandle(h);
    return t;
}

std::vector<App> List(int cpuSampleMs) {
    std::vector<ProcRow> procs;
    for (auto& p : UserProcesses())
        if (Closable(p.exe)) procs.push_back(p);
    std::map<DWORD, ULONGLONG> t0;
    for (auto& p : procs) t0[p.pid] = CpuTime(p.pid);
    ULONGLONG w0 = GetTickCount64();
    Sleep(cpuSampleMs);
    double wall = (double)(GetTickCount64() - w0) * 10000.0;  // у 100 нс
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    double cores = si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 1;

    std::map<std::string, App> by;
    std::map<std::string, DWORD> firstPid;
    for (auto& p : procs) {
        std::string key = Lower(p.exe);
        App& a = by[key];
        if (a.exe.empty()) {
            a.exe = p.exe;
            firstPid[key] = p.pid;
        }
        a.processes++;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, p.pid);
        if (h) {
            PROCESS_MEMORY_COUNTERS_EX mc{};
            if (GetProcessMemoryInfo(h, (PROCESS_MEMORY_COUNTERS*)&mc, sizeof(mc))) a.memMB += mc.PrivateUsage / 1048576.0;
            CloseHandle(h);
        }
        ULONGLONG t1 = CpuTime(p.pid);
        if (t1 > t0[p.pid] && wall > 0) a.cpu += 100.0 * (t1 - t0[p.pid]) / wall / cores;
    }
    std::vector<App> out;
    for (auto& kv : by) {
        App a = kv.second;
        if (a.memMB < 1 || (a.memMB < 40 && a.cpu < 1)) continue;  // дрібниці й недоступні процеси не показуємо
        for (auto& k : kKnown)
            if (kv.first == k.exe) {
                a.hint = k.hint;
                a.suggested = k.suggested;
            }
        a.name = FileDescription(firstPid[kv.first]);
        out.push_back(a);
    }
    std::sort(out.begin(), out.end(), [](const App& x, const App& y) { return x.memMB > y.memMB; });
    return out;
}

struct WinCtx {
    std::set<DWORD>* pids;
    int posted;
};

static BOOL CALLBACK CloseWnd(HWND w, LPARAM lp) {
    auto* c = (WinCtx*)lp;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (c->pids->count(pid) && IsWindowVisible(w) && !GetWindow(w, GW_OWNER)) {
        PostMessageW(w, WM_CLOSE, 0, 0);
        c->posted++;
    }
    return TRUE;
}

int Close(const std::vector<std::string>& exesIn) {
    std::set<std::string> want;
    for (auto& e : exesIn)
        if (Closable(e)) want.insert(Lower(e));
    if (want.empty()) return 0;
    auto collect = [&] {
        std::set<DWORD> pids;
        for (auto& p : UserProcesses())
            if (want.count(Lower(p.exe))) pids.insert(p.pid);
        return pids;
    };
    std::set<DWORD> pids = collect();
    if (pids.empty()) return 0;
    std::set<std::string> running;
    for (auto& p : UserProcesses())
        if (pids.count(p.pid)) running.insert(Lower(p.exe));
    // 1. Просимо закритися (браузер збереже вкладки, програми — налаштування)
    WinCtx ctx{&pids, 0};
    EnumWindows(CloseWnd, (LPARAM)&ctx);
    for (int i = 0; i < 40 && !collect().empty(); ++i) Sleep(100);
    // 2. Що лишилося (згорнуте в трей, фонові процеси) — завершуємо
    for (DWORD pid : collect()) {
        HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
        if (h) {
            TerminateProcess(h, 0);
            CloseHandle(h);
        }
    }
    Sleep(200);
    int closed = 0;
    std::set<DWORD> left = collect();
    std::set<std::string> leftNames;
    for (auto& p : UserProcesses())
        if (left.count(p.pid)) leftNames.insert(Lower(p.exe));
    for (auto& n : running) {
        if (leftNames.count(n)) {
            lb::Log(TR("[!] Не вдалося закрити %s"), n.c_str());
        } else {
            lb::Log(TR("[OK] Закрито %s"), n.c_str());
            ++closed;
        }
    }
    return closed;
}

}  // namespace bg
