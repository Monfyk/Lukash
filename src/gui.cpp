// KairoBoost — графічна версія (Dear ImGui + DirectX 11)
#include "i18n.h"
#include "core.h"
#include "fortnite.h"
#include "tweaks.h"
#include "dns.h"
#include "edition.h"
#include "games.h"
#include "license.h"
#include "fpsmon.h"
#include "bgapps.h"
#include "update.h"

#include <commdlg.h>
#include "advisor.h"

#include <shellapi.h>

#include <d3d11.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

// ---------------------------------------------------------------------------
// Значок у треї
// ---------------------------------------------------------------------------

static const UINT WM_TRAY = WM_APP + 1;
static const UINT WM_SHOW_EXISTING = WM_APP + 2;  // повторний запуск програми
static const UINT ID_TRAY_OPEN = 1001, ID_TRAY_EXIT = 1002;
static NOTIFYICONDATAW g_tray{};
static UINT g_taskbarCreated = 0;
static bool g_reallyQuit = false;

static void TrayAdd(HWND hwnd) {
    g_tray.cbSize = sizeof(g_tray);
    g_tray.hWnd = hwnd;
    g_tray.uID = 1;
    g_tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_tray.uCallbackMessage = WM_TRAY;
    g_tray.hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON,
                                     GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    if (!g_tray.hIcon) g_tray.hIcon = LoadIconW(nullptr, (LPCWSTR)IDI_APPLICATION);
    wcsncpy(g_tray.szTip, L"KairoBoost", ARRAYSIZE(g_tray.szTip) - 1);
    Shell_NotifyIconW(NIM_ADD, &g_tray);
}

static void TrayRemove() { Shell_NotifyIconW(NIM_DELETE, &g_tray); }

static void TrayBalloon(const wchar_t* title, const wchar_t* text) {
    NOTIFYICONDATAW n = g_tray;
    n.uFlags = NIF_INFO;
    wcsncpy(n.szInfoTitle, title, ARRAYSIZE(n.szInfoTitle) - 1);
    wcsncpy(n.szInfo, text, ARRAYSIZE(n.szInfo) - 1);
    n.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

static void ShowFromTray(HWND hwnd) {
    ShowWindow(hwnd, SW_SHOW);
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
}

// Сховати вікно: у трей (якщо ввімкнено) або на панель задач
struct App;
static void HideWindow(HWND hwnd, bool toTray);

// ---------------------------------------------------------------------------
// Кольори та шрифти
// ---------------------------------------------------------------------------

// Палітра — змінюється темою в налаштуваннях (ApplyTheme)
static ImVec4 kBg, kPanel, kPanel2, kAccent, kAccent2, kGood, kWarn, kBad, kMuted, kFortnite;
static ImVec4 kText, kLogBg, kToggleOff, kOnAccent;  // основний текст, фон журналу, вимкнений перемикач, текст на кнопці
static bool g_lightTheme = false;
static float g_ui = 1.0f;      // масштаб інтерфейсу
static float g_round = 10.0f;  // заокруглення кутів
static bool g_styleDirty = false;

enum Theme { ThemeDark, ThemeOled, ThemeLight, ThemeCount };

static void ApplyTheme(int theme, ImVec4 accent) {
    g_lightTheme = theme == ThemeLight;
    kAccent = accent;
    if (theme == ThemeLight) {
        kBg = ImVec4(0.945f, 0.950f, 0.965f, 1);
        kPanel = ImVec4(1.0f, 1.0f, 1.0f, 1);
        kPanel2 = ImVec4(0.900f, 0.910f, 0.930f, 1);
        kText = ImVec4(0.100f, 0.110f, 0.135f, 1);
        kMuted = ImVec4(0.400f, 0.430f, 0.490f, 1);
        kLogBg = ImVec4(0.915f, 0.922f, 0.940f, 1);
        kToggleOff = ImVec4(0.760f, 0.775f, 0.810f, 1);
        kAccent2 = ImVec4(0.000f, 0.520f, 0.820f, 1);
        kGood = ImVec4(0.090f, 0.600f, 0.300f, 1);
        kWarn = ImVec4(0.780f, 0.520f, 0.000f, 1);
        kBad = ImVec4(0.850f, 0.200f, 0.200f, 1);
        kFortnite = ImVec4(0.500f, 0.300f, 0.900f, 1);
    } else {
        bool oled = theme == ThemeOled;
        kBg = oled ? ImVec4(0, 0, 0, 1) : ImVec4(0.055f, 0.063f, 0.086f, 1);
        kPanel = oled ? ImVec4(0.045f, 0.045f, 0.050f, 1) : ImVec4(0.086f, 0.098f, 0.133f, 1);
        kPanel2 = oled ? ImVec4(0.090f, 0.090f, 0.100f, 1) : ImVec4(0.118f, 0.133f, 0.180f, 1);
        kText = ImVec4(0.850f, 0.870f, 0.920f, 1);
        kMuted = ImVec4(0.560f, 0.600f, 0.680f, 1);
        kLogBg = oled ? ImVec4(0, 0, 0, 1) : ImVec4(0.040f, 0.045f, 0.062f, 1);
        kToggleOff = ImVec4(0.220f, 0.240f, 0.300f, 1);
        kAccent2 = ImVec4(0.169f, 0.784f, 1.000f, 1);
        kGood = ImVec4(0.290f, 0.871f, 0.502f, 1);
        kWarn = ImVec4(1.000f, 0.780f, 0.250f, 1);
        kBad = ImVec4(1.000f, 0.330f, 0.330f, 1);
        kFortnite = ImVec4(0.659f, 0.443f, 1.000f, 1);
    }
    // Текст на кольоровій кнопці: темний на світлому акценті, білий на темному
    float lum = 0.299f * accent.x + 0.587f * accent.y + 0.114f * accent.z;
    kOnAccent = lum > 0.55f ? ImVec4(0.05f, 0.05f, 0.07f, 1) : ImVec4(1, 1, 1, 1);
    g_styleDirty = true;
}

struct AccentPreset {
    const char* name;
    ImVec4 color;
};
static const AccentPreset kAccents[] = {
    {"Помаранчевий", ImVec4(1.000f, 0.420f, 0.169f, 1)}, {"Червоний", ImVec4(0.930f, 0.230f, 0.300f, 1)},
    {"Рожевий", ImVec4(0.950f, 0.350f, 0.700f, 1)},      {"Фіолетовий", ImVec4(0.600f, 0.400f, 1.000f, 1)},
    {"Синій", ImVec4(0.250f, 0.520f, 1.000f, 1)},        {"Блакитний", ImVec4(0.150f, 0.780f, 0.950f, 1)},
    {"Зелений", ImVec4(0.200f, 0.820f, 0.450f, 1)},      {"Жовтий", ImVec4(1.000f, 0.780f, 0.150f, 1)},
};

static ImFont* g_fontBody = nullptr;
static ImFont* g_fontBold = nullptr;
static ImFont* g_fontTitle = nullptr;
static ImFont* g_fontBig = nullptr;
static float g_dpi = 1.0f;

static ImVec4 Fade(ImVec4 c, float a) { return ImVec4(c.x, c.y, c.z, a); }

static ImVec4 CategoryColor(tw::Category c) {
    switch (c) {
        case tw::Network: return kAccent2;
        case tw::System: return kAccent;
        case tw::Cpu: return kWarn;
        case tw::Gpu: return kGood;
        case tw::Input: return ImVec4(1.0f, 0.45f, 0.70f, 1);
        case tw::Disk: return ImVec4(0.60f, 0.75f, 0.95f, 1);
        default: return kFortnite;
    }
}

// ---------------------------------------------------------------------------
// Фонові задачі
// ---------------------------------------------------------------------------

struct Task {
    std::thread thread;
    std::atomic<bool> running{false};
    std::atomic<bool> cancel{false};

    template <class F>
    bool Start(F fn) {
        if (running) return false;
        if (thread.joinable()) thread.join();
        cancel = false;
        running = true;
        thread = std::thread([this, fn] {
            fn();
            running = false;
        });
        return true;
    }
    void Join() {
        cancel = true;
        if (thread.joinable()) thread.join();
    }
};

// ---------------------------------------------------------------------------
// Стан застосунку
// ---------------------------------------------------------------------------

struct LiveTarget {
    std::string target, label;
    std::vector<float> samples;  // < 0 — втрачений пакет
    lb::PingResult result;
    bool done = false;

    void Stats(float& mn, float& avg, float& mx, float& jit, float& loss) const {
        mn = 1e9f, avg = 0, mx = 0, jit = 0;
        int ok = 0, jn = 0;
        float prev = -1;
        for (float s : samples) {
            if (s < 0) continue;
            mn = std::min(mn, s);
            mx = std::max(mx, s);
            avg += s;
            if (prev >= 0) {
                jit += std::fabs(s - prev);
                ++jn;
            }
            prev = s;
            ++ok;
        }
        avg = ok ? avg / ok : 0;
        jit = jn ? jit / jn : 0;
        if (!ok) mn = 0;
        loss = samples.empty() ? 0 : 100.0f * (samples.size() - ok) / samples.size();
    }
    float Score() const {
        float mn, avg, mx, jit, loss;
        Stats(mn, avg, mx, jit, loss);
        if (avg <= 0) return 1e9f;
        return avg + 2 * jit + loss * 10;
    }
};

enum Page { PageHome, PageAdvisor, PageFortnite, PageTweaks, PageBench, PageApps, PageTimer, PageRam, PageNet, PageDns, PageGame, PageInfo, PageSettings, PageCount };

struct DnsRow {
    int provider = -1;  // -1 = поточний DNS від провайдера
    std::string name, servers, note;
    std::string ip;
    std::vector<float> samples;
    dns::Result res;
    bool done = false;
};

// Функції, що входять лише в Pro (у редакції для продажу)
static bool IsProPage(int p) { return p == PageAdvisor || p == PageRam || p == PageNet || p == PageDns; }
static bool ProLocked() { return KB_IS_SALE && !lic::IsPro(); }

struct TweakState {
    bool on = false;
    std::string unavailable;
};

struct App {
    Page page = PageHome;
    bool elevated = false;
    DWORD build = 0;

    std::mutex logMutex;
    std::deque<std::string> log;
    bool logScroll = false;

    // Таймер
    float resMs = 0.5f;
    std::mutex sleepMutex;
    std::vector<float> sleepSamples;
    lb::SleepStats sleepStats;
    bool hasSleep = false;
    Task timerTask;

    // Мережа
    char targets[512] = "1.1.1.1 8.8.8.8 9.9.9.9";
    int pingCount = 30;
    std::mutex netMutex;
    std::vector<LiveTarget> live;
    bool liveIsFortnite = false;
    Task netTask;

    // Твіки
    std::vector<TweakState> tweakState;
    double tweakStateTime = -1e9;
    std::string pendingTweak;
    int tweakFilter = -1;  // -1 = усі
    Task tweakTask;
    bool confirmRevert = false;

    // Fortnite
    char fnDir[MAX_PATH] = "";
    std::string fnExe;
    bool fnRunning = false;
    bool onWifi = false;

    // Порадник
    Task advTask;
    std::mutex advMutex;
    adv::SystemInfo advInfo;
    std::vector<adv::Advice> advList;
    bool advReady = false, advStarted = false;

    // Повтор клавіш
    int kbDelay = 150, kbInterval = 10;
    char kbTest[256] = "";
    fn::Settings fnSettings;
    int fnFpsIdx = 0;
    bool fnVsync = false, fnPerf = false, fnFullscreen = false, fnLowGfx = false;
    bool fnUiLoaded = false;
    double fnTime = -1e9;

    // Режим гри
    char gameExe[256] = "FortniteClient-Win64-Shipping.exe";
    // Обрана гра (редакція для продажу)
    std::string gameId = "fortnite";
    char customExe[MAX_PATH] = "";
    char gamePath[MAX_PATH] = "";
    float gameRes = 0.5f;
    std::atomic<bool> gameStop{false};
    std::atomic<DWORD> gamePid{0};
    Task gameTask;

    // Очистка ОЗУ
    Task ramTask;
    bool ramAuto = true;
    int ramMode = 0;  // 0 = під час запуску гри, 1 = мало вільної пам'яті, 2 = за розкладом
    int ramFreePct = 20;
    int ramHoursIdx = 2;
    std::vector<std::string> ramExclude = {"FortniteClient-Win64-Shipping.exe", "EasyAntiCheat_EOS.exe",
                                           "audiodg.exe", "obs64.exe", "Discord.exe"};
    char ramNewExclude[128] = "";
    std::string ramLastText = TR("ще не виконувалась");
    ULONGLONG ramLastTick = 0;
    ULONGLONG ramCheckTick = 0;
    std::atomic<LONGLONG> ramLastFreed{0};
    std::atomic<bool> ramRequest{false};  // запит на очистку з потоку режиму гри

    bool minimizeOnGame = true;  // згортати вікно, коли гра запущена
    // Вигляд і поведінка (сторінка «Налаштування»)
    int theme = ThemeDark;
    int accentIdx = 0;  // -1 — свій колір
    float accentCustom[3] = {1.0f, 0.42f, 0.169f};
    float uiScale = 1.0f;
    float rounding = 10.0f;
    bool autoBoost = false;
    int autostart = -1;  // -1 — ще не перевіряли
    Page prevPage = PageHome;
    char licKey[256] = "";
    std::string licMsg;  // український текст (ключ перекладу), перекладається при показі
    bool licMsgOk = false;
    std::string licMsgTier;
    std::mutex licMutex;               // licMsg* змінюються й з фонових потоків
    std::atomic<bool> licBusy{false};  // йде перевірка ключа на сервері
    std::atomic<bool> licChanged{false};
    bool closeToTray = true;     // хрестик ховає програму в трей
    bool trayHintShown = false;

    // DNS
    std::mutex dnsMutex;
    std::vector<DnsRow> dnsRows;
    Task dnsTask;
    int dnsCurrent = -1;
    std::string dnsCurrentText;
    bool dnsChanged = false;
    double dnsInfoTime = -1e9;
    bool dnsTested = false;
    std::atomic<bool> dnsIntercepted{false};
    bool lowPower = false;       // економний режим зараз активний

    // Тест FPS «до/після»
    Task benchTask;
    std::atomic<int> benchPhase{0};
    std::atomic<float> benchProgress{0}, benchLive{0};
    std::atomic<int> benchSecLeft{0};
    int benchSecIdx = 1;  // 60 с
    std::mutex benchMutex;
    std::string benchErr;
    fps::Stats benchA, benchB;
    std::vector<float> benchFtA, benchFtB;
    bool benchHasResult = false;
    std::atomic<bool> benchWantBoost{false};  // потік тесту просить увімкнути БУСТ
    std::atomic<bool> benchNotify{false};
    bool benchCopyReq = false;
    double benchCopiedTime = 0;
    ImVec2 benchCardMin, benchCardMax;

    // Фонові програми
    Task bgTask;
    std::mutex bgMutex;
    std::vector<bg::App> bgList;
    bool bgListed = false;
    std::vector<std::string> bgClose;  // закривати при БУСТі
    bool bgAuto = false;

    // Оновлення
    std::mutex updMutex;
    upd::Info updInfo;
    bool updAvail = false;
    std::string updErr;
    std::atomic<bool> updBusy{false}, updRestart{false}, updNotify{false};
    std::atomic<float> updProgress{0};
};

static App* g_app = nullptr;
static void UpsellCard(App& a, const char* title, const char* text);  // нижче, розділ «Ліцензія»
// Куди ведуть кнопки «Купити»: на бота (через адресу, яку START.bat вписав у програму)
static std::string ShopUrl() {
    if (KB_SHOP_URL[0]) return KB_SHOP_URL;
    std::string base = lic::ServerBase();
    return base.empty() ? "" : base + "/buy?src=app";
}
static void OpenShop() {
    std::string u = ShopUrl();
    if (!u.empty()) ShellExecuteA(nullptr, "open", u.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
static const int kFpsOptions[] = {0, 60, 120, 144, 165, 240, 360};
static const char* kFpsNames[] = {"Без обмеження", "60", "120", "144", "165", "240", "360"};
static const int kHours[] = {1, 2, 4, 6, 12};
static const char* kHoursNames[] = {"Раз на 1 годину", "Раз на 2 години", "Раз на 4 години", "Раз на 6 годин",
                                    "Раз на 12 годин"};
// Перекладений список для ImGui::Combo
static std::vector<const char*> TrList(const char* const* items, int n) {
    std::vector<const char*> v(n);
    for (int i = 0; i < n; ++i) v[i] = TR(items[i]);
    return v;
}

static void AddLog(const std::string& s) {
    std::lock_guard<std::mutex> l(g_app->logMutex);
    SYSTEMTIME t;
    GetLocalTime(&t);
    char ts[16];
    snprintf(ts, sizeof(ts), "%02d:%02d:%02d  ", t.wHour, t.wMinute, t.wSecond);
    g_app->log.push_back(ts + s);
    while (g_app->log.size() > 500) g_app->log.pop_front();
    g_app->logScroll = true;
}

// ---------------------------------------------------------------------------
// Налаштування (%APPDATA%\KairoBoost\settings.ini)
// ---------------------------------------------------------------------------

static std::string SettingsFile() {
    std::string dir = lb::GetEnv("APPDATA") + "\\KairoBoost";
    CreateDirectoryA(dir.c_str(), nullptr);
    return dir + "\\settings.ini";
}

static void SaveSettings(const App& a) {
    std::string f = SettingsFile();
    auto put = [&](const char* k, const std::string& v) { WritePrivateProfileStringA("KairoBoost", k, v.c_str(), f.c_str()); };
    put("GameExe", a.gameExe);
    put("Game", a.gameId);
    put("CustomExe", a.customExe);
    put(("GamePath_" + a.gameId).c_str(), a.gamePath);
    put("GameRes", std::to_string(a.gameRes));
    put("FortniteDir", a.fnDir);
    put("RamAuto", a.ramAuto ? "1" : "0");
    put("RamMode", std::to_string(a.ramMode));
    put("RamFreePct", std::to_string(a.ramFreePct));
    put("RamHours", std::to_string(a.ramHoursIdx));
    std::string ex;
    for (auto& e : a.ramExclude) ex += (ex.empty() ? "" : ";") + e;
    put("RamExclude", ex);
    put("Targets", a.targets);
    put("MinimizeOnGame", a.minimizeOnGame ? "1" : "0");
    put("KeyDelay", std::to_string(a.kbDelay));
    put("KeyInterval", std::to_string(a.kbInterval));
    put("CloseToTray", a.closeToTray ? "1" : "0");
    put("Theme", std::to_string(a.theme));
    put("Accent", std::to_string(a.accentIdx));
    put("Lang", i18n::Code(i18n::GetLang()));
    char ac[64];
    snprintf(ac, sizeof(ac), "%.3f %.3f %.3f", a.accentCustom[0], a.accentCustom[1], a.accentCustom[2]);
    put("AccentCustom", ac);
    put("UiScale", std::to_string(a.uiScale));
    put("Rounding", std::to_string(a.rounding));
    put("AutoBoost", a.autoBoost ? "1" : "0");
    put("TrayHintShown", a.trayHintShown ? "1" : "0");
    std::string bgl;
    for (auto& e : a.bgClose) bgl += (bgl.empty() ? "" : ";") + e;
    put("BgClose", bgl);
    put("BgAuto", a.bgAuto ? "1" : "0");
    put("BenchSec", std::to_string(a.benchSecIdx));
}

static void LoadSettings(App& a) {
    std::string f = SettingsFile();
    if (!lb::FileExists(f)) return;
    char buf[2048];
    auto get = [&](const char* k) {
        GetPrivateProfileStringA("KairoBoost", k, "\x01", buf, sizeof(buf), f.c_str());
        return std::string(buf);
    };
    std::string v;
    if ((v = get("GameExe")) != "\x01" && !v.empty()) snprintf(a.gameExe, sizeof(a.gameExe), "%s", v.c_str());
    if ((v = get("Game")) != "\x01" && !v.empty()) a.gameId = v;
    if ((v = get("CustomExe")) != "\x01") snprintf(a.customExe, sizeof(a.customExe), "%s", v.c_str());
    if ((v = get(("GamePath_" + a.gameId).c_str())) != "\x01") snprintf(a.gamePath, sizeof(a.gamePath), "%s", v.c_str());
    if ((v = get("GameRes")) != "\x01") a.gameRes = std::clamp((float)atof(v.c_str()), 0.5f, 2.0f);
    if ((v = get("FortniteDir")) != "\x01") snprintf(a.fnDir, sizeof(a.fnDir), "%s", v.c_str());
    if ((v = get("RamAuto")) != "\x01") a.ramAuto = v == "1";
    if ((v = get("RamMode")) != "\x01") a.ramMode = std::clamp(atoi(v.c_str()), 0, 2);
    if ((v = get("RamFreePct")) != "\x01") a.ramFreePct = std::clamp(atoi(v.c_str()), 5, 50);
    if ((v = get("RamHours")) != "\x01") a.ramHoursIdx = std::clamp(atoi(v.c_str()), 0, 4);
    if ((v = get("RamExclude")) != "\x01") {
        a.ramExclude.clear();
        std::string cur;  // ділимо лише за ";" — в іменах exe бувають пробіли
        for (char c : v + ";") {
            if (c == ';') {
                if (!cur.empty()) a.ramExclude.push_back(cur);
                cur.clear();
            } else {
                cur += c;
            }
        }
    }
    if ((v = get("Targets")) != "\x01" && !v.empty()) snprintf(a.targets, sizeof(a.targets), "%s", v.c_str());
    if ((v = get("MinimizeOnGame")) != "\x01") a.minimizeOnGame = v == "1";
    if ((v = get("KeyDelay")) != "\x01") a.kbDelay = std::clamp(atoi(v.c_str()), 100, 1000);
    if ((v = get("KeyInterval")) != "\x01") a.kbInterval = std::clamp(atoi(v.c_str()), 5, 500);
    if ((v = get("CloseToTray")) != "\x01") a.closeToTray = v == "1";
    if ((v = get("Theme")) != "\x01") a.theme = std::clamp(atoi(v.c_str()), 0, (int)ThemeCount - 1);
    if ((v = get("Lang")) != "\x01") {
        int l = i18n::FromCode(v.c_str());
        if (l >= 0) i18n::SetLang(l);
    }
    if ((v = get("Accent")) != "\x01") a.accentIdx = std::clamp(atoi(v.c_str()), -1, (int)IM_ARRAYSIZE(kAccents) - 1);
    if ((v = get("AccentCustom")) != "\x01")
        sscanf(v.c_str(), "%f %f %f", &a.accentCustom[0], &a.accentCustom[1], &a.accentCustom[2]);
    if ((v = get("UiScale")) != "\x01") a.uiScale = std::clamp((float)atof(v.c_str()), 0.8f, 1.4f);
    if ((v = get("Rounding")) != "\x01") a.rounding = std::clamp((float)atof(v.c_str()), 0.0f, 16.0f);
    if ((v = get("AutoBoost")) != "\x01") a.autoBoost = v == "1";
    if ((v = get("TrayHintShown")) != "\x01") a.trayHintShown = v == "1";
    if ((v = get("BgAuto")) != "\x01") a.bgAuto = v == "1";
    if ((v = get("BenchSec")) != "\x01") a.benchSecIdx = std::clamp(atoi(v.c_str()), 0, 2);
    if ((v = get("BgClose")) != "\x01") {
        a.bgClose.clear();
        std::string cur;
        for (char c : v + ";") {
            if (c == ';') {
                if (!cur.empty()) a.bgClose.push_back(cur);
                cur.clear();
            } else {
                cur += c;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Дрібні віджети
// ---------------------------------------------------------------------------

static float S(float v) { return v * g_dpi * g_ui; }

// Ширина кнопки не менша за текст (переклади бувають довшими за українські)
static ImVec2 FitSize(const char* label, ImVec2 size) {
    if (size.x > 0) {
        float need = ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2 + S(6);
        size.x = std::max(size.x, need);
    }
    return size;
}
static bool FitButton(const char* label, ImVec2 size) { return ImGui::Button(label, FitSize(label, size)); }

static bool AccentButton(const char* label, ImVec2 size, ImVec4 color = kAccent) {
    size = FitSize(label, size);
    ImGui::PushStyleColor(ImGuiCol_Button, color);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(std::min(color.x + 0.08f, 1.f),
                                                          std::min(color.y + 0.08f, 1.f),
                                                          std::min(color.z + 0.08f, 1.f), 1));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, Fade(color, 0.8f));
    float lum = 0.299f * color.x + 0.587f * color.y + 0.114f * color.z;
    ImGui::PushStyleColor(ImGuiCol_Text, lum > 0.55f ? ImVec4(0.05f, 0.05f, 0.07f, 1) : ImVec4(1, 1, 1, 1));
    bool r = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return r;
}

static void Dot(ImVec4 color) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = ImGui::GetTextLineHeight();
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + h * 0.4f, p.y + h * 0.5f), h * 0.28f,
                                                ImGui::GetColorU32(color));
    ImGui::Dummy(ImVec2(h * 0.9f, h));
    ImGui::SameLine();
}

static void Pill(const char* text, ImVec4 color) {
    ImVec2 ts = ImGui::CalcTextSize(text);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float px = S(8), py = S(2);
    ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + ts.x + px * 2, p.y + ts.y + py * 2),
                                              ImGui::GetColorU32(Fade(color, 0.16f)), S(6));
    ImGui::SetCursorScreenPos(ImVec2(p.x + px, p.y + py));
    ImGui::TextColored(color, "%s", text);
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(ts.x + px * 2, ts.y + py * 2));
}

// Перемикач у стилі iOS; повертає true при натисканні
static bool Toggle(const char* id, bool on, bool busy) {
    float h = S(24), w = S(46);
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
    bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec4 bg = on ? kGood : kToggleOff;
    if (hovered) bg = Fade(bg, 0.85f);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(bg), h * 0.5f);
    float r = h * 0.5f - S(3);
    float cx = on ? p.x + w - h * 0.5f : p.x + h * 0.5f;
    dl->AddCircleFilled(ImVec2(cx, p.y + h * 0.5f), r, ImGui::GetColorU32(ImVec4(1, 1, 1, busy ? 0.4f : 1)));
    return clicked;
}

static void Title(const char* text, const char* subtitle = nullptr) {
    ImGui::PushFont(g_fontTitle);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
    if (subtitle) {
        ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
        ImGui::TextWrapped("%s", subtitle);
        ImGui::PopStyleColor();
    }
    ImGui::Spacing();
}

static void SectionTitle(const char* text) {
    ImGui::PushFont(g_fontTitle);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

static bool BeginCard(const char* id, ImVec2 size) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kPanel);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, g_round * g_dpi * g_ui);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(16), S(14)));
    return ImGui::BeginChild(id, size,
                             ImGuiChildFlags_Borders | (size.y == 0 ? ImGuiChildFlags_AutoResizeY : 0),
                             ImGuiWindowFlags_NoScrollbar);
}

static void EndCard() {
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

static void StatCard(const char* id, const char* label, const char* value, ImVec4 color, const char* hint,
                     float width) {
    BeginCard(id, ImVec2(width, S(118)));
    ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    ImGui::PushFont(g_fontBig);
    ImGui::TextColored(color, "%s", value);
    ImGui::PopFont();
    ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
    ImGui::TextUnformatted(hint);
    ImGui::PopStyleColor();
    EndCard();
}

static void HelpText(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

static void InfoBox(const char* text, ImVec4 color = kAccent2) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Fade(color, 0.10f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, S(8));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(12), S(10)));
    ImGui::BeginChild(ImGui::GetID(text), ImVec2(0, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

// ---------------------------------------------------------------------------
// Дії
// ---------------------------------------------------------------------------

static void RefreshTweaks(App& a, bool force = false) {
    if (a.tweakTask.running && a.tweakState.size() == tw::All().size()) return;
    if (a.lowPower && a.tweakState.size() == tw::All().size() && !force) return;  // під час гри не опитуємо реєстр і служби
    if (!force && ImGui::GetTime() - a.tweakStateTime < 2.0) return;
    const auto& all = tw::All();
    a.tweakState.resize(all.size());
    for (size_t i = 0; i < all.size(); ++i) {
        a.tweakState[i].unavailable = tw::Unavailable(all[i]);
        a.tweakState[i].on = a.tweakState[i].unavailable.empty() && tw::IsOn(all[i]);
    }
    a.tweakStateTime = ImGui::GetTime();
}

static void RunTweakJob(App& a, const std::string& pending, std::function<void()> job) {
    a.pendingTweak = pending;
    if (a.tweakTask.Start([&a, job] {
            job();
            a.tweakStateTime = -1e9;  // оновити стан одразу після завершення
        }))
        return;
    a.pendingTweak.clear();
}

static void StartRamClean(App& a, bool purgeStandby = true) {
    std::vector<std::string> ex = a.ramExclude;
    ex.push_back("KairoBoost.exe");
    ex.push_back("KairoBoostPro.exe");
    for (auto& e : game::CurrentExes()) ex.push_back(e);  // пам'ять гри і античитів не чіпаємо ніколи
    for (auto& e : game::AntiCheatProcesses()) ex.push_back(e);
    a.ramTask.Start([&a, ex, purgeStandby] {
        lb::CleanResult r = lb::CleanMemory(ex, purgeStandby);
        a.ramLastFreed = r.freedBytes;
    });
    SYSTEMTIME t;
    GetLocalTime(&t);
    char b[64];
    snprintf(b, sizeof(b), "%02d.%02d.%04d - %02d:%02d", t.wDay, t.wMonth, t.wYear, t.wHour, t.wMinute);
    a.ramLastText = b;
    a.ramLastTick = GetTickCount64();
}

// Автоматична очистка ОЗУ за умовами (викликається щокадру, навіть коли вікно згорнуте)
static void RamScheduler(App& a) {
    if (ProLocked()) {  // очистка ОЗУ — функція Pro
        a.ramRequest = false;
        return;
    }
    if (a.ramRequest && !a.ramTask.running) {
        a.ramRequest = false;
        lb::Log(TR("Гру запущено — звільняю пам'ять фонових програм"));
        StartRamClean(a, false);  // кеш файлів гри не чіпаємо, щоб не сповільнити завантаження
        return;
    }
    if (!a.ramAuto || a.ramTask.running || a.ramMode == 0) return;
    ULONGLONG now = GetTickCount64();
    if (now - a.ramCheckTick < 15000) return;
    a.ramCheckTick = now;
    if (a.ramMode == 1) {
        lb::MemInfo m = lb::GetMemInfo();
        int freePct = 100 - (int)m.load;
        bool cooldown = a.ramLastTick && now - a.ramLastTick < 5 * 60 * 1000ULL;
        if (freePct < a.ramFreePct && !cooldown) {
            lb::Log(TR("Вільної пам'яті %d%% — запускаю автоматичну очистку"), freePct);
            StartRamClean(a);
        }
    } else if (a.ramMode == 2) {
        ULONGLONG interval = (ULONGLONG)kHours[a.ramHoursIdx] * 3600 * 1000;
        if (!a.ramLastTick) a.ramLastTick = now;  // перший відлік — від запуску програми
        else if (now - a.ramLastTick >= interval) StartRamClean(a);
    }
}

static void StartGameMode(App& a) {
    if (a.gameTask.running) return;
    std::string exe = a.gameExe;
    if (exe.empty()) return;
    ULONG res = (ULONG)std::lround(a.gameRes * 10000.0);
    a.gameStop = false;
    SaveSettings(a);
    std::vector<std::string> closeList = a.bgAuto ? a.bgClose : std::vector<std::string>();
    a.gameTask.Start([&a, exe, res, closeList] {
        lb::RunGameMode(exe, res, a.gameStop, &a.gamePid, [&a, closeList](DWORD) {
            if (a.ramAuto && a.ramMode == 0) a.ramRequest = true;
            if (!closeList.empty()) std::thread([closeList] { bg::Close(closeList); }).detach();
        });
    });
}

static void StopGameMode(App& a) { a.gameStop = true; }

static void StartPingList(App& a, const std::vector<std::pair<std::string, std::string>>& list, bool fortnite) {
    if (list.empty() || a.netTask.running) return;
    {
        std::lock_guard<std::mutex> l(a.netMutex);
        a.live.clear();
        for (auto& t : list) {
            LiveTarget lt;
            lt.target = t.first;
            lt.label = t.second;
            a.live.push_back(lt);
        }
        a.liveIsFortnite = fortnite;
    }
    int count = a.pingCount;
    a.netTask.Start([&a, count] {
        size_t n;
        std::vector<std::string> targets;
        {
            std::lock_guard<std::mutex> l(a.netMutex);
            n = a.live.size();
            for (auto& lt : a.live) targets.push_back(lt.target);
        }
        lb::Log(TR("Тест мережі: %d серверів по %d запитів"), (int)n, count);
        std::vector<std::thread> workers;
        for (size_t i = 0; i < n; ++i) {
            workers.emplace_back([&a, i, t = targets[i], count] {
                lb::PingResult r = lb::Ping(
                    t, count,
                    [&a, i](int, double rtt) {
                        std::lock_guard<std::mutex> l(a.netMutex);
                        a.live[i].samples.push_back((float)rtt);
                    },
                    &a.netTask.cancel);
                std::lock_guard<std::mutex> l(a.netMutex);
                a.live[i].result = r;
                a.live[i].done = true;
            });
        }
        for (auto& w : workers) w.join();
        std::lock_guard<std::mutex> l(a.netMutex);
        int best = -1;
        for (int i = 0; i < (int)a.live.size(); ++i) {
            lb::LogPing(a.live[i].result);
            if (a.live[i].result.received && (best < 0 || a.live[i].result.Score() < a.live[best].result.Score()))
                best = i;
        }
        if (best >= 0)
            lb::Log(TR("Найкращий: %s (%.0f мс)"), a.live[best].label.empty() ? a.live[best].target.c_str()
                                                                           : a.live[best].label.c_str(),
                    a.live[best].result.avg);
    });
}

static void StartPing(App& a) {
    std::vector<std::pair<std::string, std::string>> list;
    for (auto& t : lb::Split(a.targets)) list.push_back({t, ""});
    StartPingList(a, list, false);
}

static void StartFortnitePing(App& a) {
    std::vector<std::pair<std::string, std::string>> list;
    for (auto& r : fn::Regions()) list.push_back({r.host, std::string(TR(r.name)) + " (" + r.code + ")"});
    StartPingList(a, list, true);
}

static void RunBenchmark(App& a) {
    a.timerTask.Start([&a] {
        std::vector<float> samples;
        lb::SleepStats s = lb::MeasureSleep1(300, &samples);
        {
            std::lock_guard<std::mutex> l(a.sleepMutex);
            a.sleepSamples = samples;
            a.sleepStats = s;
            a.hasSleep = true;
        }
        lb::Log(TR("Sleep(1): сер %.3f мс, мін %.3f, макс %.3f"), s.avg, s.min, s.max);
    });
}

// ---------------------------------------------------------------------------
// Картка твіка
// ---------------------------------------------------------------------------

static void TweakCard(App& a, size_t idx, float width) {
    const tw::Tweak& t = tw::All()[idx];
    const TweakState& st = a.tweakState[idx];
    bool busy = a.tweakTask.running;
    bool pending = busy && a.pendingTweak == t.id;
    bool unavailable = !st.unavailable.empty();

    ImGui::PushID(t.id);
    BeginCard(t.id, ImVec2(width, S(215)));
    if (unavailable) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.55f);

    Pill(t.category == tw::Input ? TR("Ввід") : tw::CategoryName(t.category), CategoryColor(t.category));
    if (t.reboot || t.gameRestart) {
        ImGui::SameLine();
        Pill(t.reboot ? TR("рестарт ПК") : TR("перезапуск гри"), kMuted);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Почне діяти %s"), tw::EffectText(t));
    } else {
        ImGui::SameLine();
        Pill(TR("одразу"), Fade(kGood, 0.9f));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Діє одразу після ввімкнення"));
    }
    ImGui::SameLine(ImGui::GetContentRegionMax().x - S(46));
    ImGui::BeginDisabled(busy || unavailable);
    if (Toggle("##t", st.on, pending)) {
        bool turnOn = !st.on;
        if (std::string(t.id) == "keyboard") tw::SetKeyRepeat(a.kbDelay, a.kbInterval);
        size_t i = idx;
        RunTweakJob(a, t.id, [i, turnOn] {
            const tw::Tweak& tk = tw::All()[i];
            if (turnOn) tw::Apply(tk); else tw::Revert(tk);
        });
    }
    ImGui::EndDisabled();

    ImGui::Dummy(ImVec2(0, S(4)));
    ImGui::PushFont(g_fontBold);
    ImGui::TextWrapped("%s", TR(t.name));
    ImGui::PopFont();
    HelpText(TR(t.desc));

    // Нижній рядок — притиснутий до низу картки
    float bottomY = ImGui::GetWindowHeight() - S(14) - ImGui::GetTextLineHeight();
    if (ImGui::GetCursorPosY() < bottomY) ImGui::SetCursorPosY(bottomY);
    if (unavailable) {
        ImGui::TextColored(kWarn, "%s", TR(st.unavailable.c_str()));
    } else if (pending) {
        ImGui::TextColored(kAccent2, TR("Застосовую..."));
    } else {
        ImGui::TextColored(kText, TR("Коли не варто?"));
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(S(320));
            ImGui::TextUnformatted(TR(t.caution));
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        if (t.recommended) {
            const char* rec = TR("рекомендовано");
            ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(rec).x);
            ImGui::TextColored(kGood, "%s", rec);
        }
    }
    if (unavailable) ImGui::PopStyleVar();
    EndCard();
    ImGui::PopID();
}

static void TweakGrid(App& a, std::function<bool(const tw::Tweak&)> filter) {
    RefreshTweaks(a);
    const auto& all = tw::All();
    float avail = ImGui::GetContentRegionAvail().x;
    float sp = ImGui::GetStyle().ItemSpacing.x;
    int cols = avail > S(860) ? 3 : 2;
    float w = (avail - sp * (cols - 1)) / cols;
    int col = 0;
    for (size_t i = 0; i < all.size(); ++i) {
        if (!filter(all[i])) continue;
        if (col) ImGui::SameLine();
        TweakCard(a, i, w);
        col = (col + 1) % cols;
    }
}

// ---------------------------------------------------------------------------
// Таблиця пінгу
// ---------------------------------------------------------------------------

static int DrawPingTable(App& a) {
    std::lock_guard<std::mutex> l(a.netMutex);
    int bestIdx = -1;
    float bestScore = 1e9f;
    for (int i = 0; i < (int)a.live.size(); ++i)
        if (a.live[i].Score() < bestScore) {
            bestScore = a.live[i].Score();
            bestIdx = i;
        }
    if (ImGui::BeginTable("res", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn(TR("Сервер"), 0, 3.0f);
        ImGui::TableSetupColumn(TR("Мін"), 0, 1.0f);
        ImGui::TableSetupColumn(TR("Сер"), 0, 1.0f);
        ImGui::TableSetupColumn(TR("Макс"), 0, 1.0f);
        ImGui::TableSetupColumn(TR("Джитер"), 0, 1.0f);
        ImGui::TableSetupColumn(TR("Втрати"), 0, 1.0f);
        ImGui::TableSetupColumn(TR("Графік"), 0, 3.0f);
        ImGui::TableHeadersRow();
        for (int i = 0; i < (int)a.live.size(); ++i) {
            auto& lt = a.live[i];
            float mn, avg, mx, jit, loss;
            lt.Stats(mn, avg, mx, jit, loss);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            bool best = i == bestIdx && avg > 0;
            if (best) Dot(kGood);
            ImGui::TextUnformatted(lt.label.empty() ? lt.target.c_str() : lt.label.c_str());
            if (!lt.label.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", lt.target.c_str());
            bool unresolved = lt.done && !lt.result.resolved;
            if (avg <= 0) {
                const char* why = unresolved ? TR("адресу не знайдено")
                                             : (lt.samples.empty() ? TR("очікую...") : TR("немає відповіді"));
                for (int c = 0; c < 4; ++c) {
                    ImGui::TableNextColumn();
                    ImGui::TextColored(kMuted, "--");
                }
                ImGui::TableNextColumn();
                if (lt.samples.empty() && !unresolved)
                    ImGui::TextColored(kMuted, "--");
                else
                    ImGui::TextColored(kBad, "100%%");
                ImGui::TableNextColumn();
                ImGui::TextColored(unresolved || !lt.samples.empty() ? kBad : kMuted, "%s", why);
                continue;
            }
            ImVec4 pc = avg < 40 ? kGood : (avg < 90 ? kWarn : kBad);
            ImGui::TableNextColumn();
            ImGui::Text("%.1f", mn);
            ImGui::TableNextColumn();
            ImGui::TextColored(pc, "%.1f", avg);
            ImGui::TableNextColumn();
            ImGui::Text("%.1f", mx);
            ImGui::TableNextColumn();
            ImGui::TextColored(jit < 5 ? kGood : (jit < 15 ? kWarn : kBad), "%.1f", jit);
            ImGui::TableNextColumn();
            ImGui::TextColored(loss < 0.5f ? kGood : (loss < 3 ? kWarn : kBad), "%.0f%%", loss);
            ImGui::TableNextColumn();
            std::vector<float> plot;
            for (float s : lt.samples) plot.push_back(s < 0 ? 0 : s);
            ImGui::PushID(i);
            ImGui::PushStyleColor(ImGuiCol_PlotLines, best ? kGood : kAccent2);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, kPanel2);
            ImGui::PlotLines("##p", plot.data(), (int)plot.size(), 0, nullptr, 0.0f, std::max(10.0f, mx * 1.2f),
                             ImVec2(-1, S(30)));
            ImGui::PopStyleColor(2);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    float mn, avg, mx, jit, loss;
    if (bestIdx >= 0) {
        a.live[bestIdx].Stats(mn, avg, mx, jit, loss);
        if (avg <= 0) bestIdx = -1;
    }
    return bestIdx;
}

static std::string BestPingText(App& a) {
    std::lock_guard<std::mutex> l(a.netMutex);
    float bs = 1e9f;
    std::string best = "--";
    for (auto& lt : a.live) {
        float mn, avg, mx, jit, loss;
        lt.Stats(mn, avg, mx, jit, loss);
        if (avg > 0 && lt.Score() < bs) {
            bs = lt.Score();
            char b[32];
            snprintf(b, sizeof(b), TR("%.0f мс"), avg);
            best = b;
        }
    }
    return best;
}

// ---------------------------------------------------------------------------
// Сторінки
// ---------------------------------------------------------------------------

static void PageHomeUi(App& a) {
    Title(TR("Головна"), KB_ED(TR("Timer Resolution, оптимізація Windows і мережі для Fortnite — в одній програмі."),
                           TR("Timer Resolution, оптимізація Windows і мережі для ігор — в одній програмі.")));
#if KB_IS_SALE
    {
        lic::Status ls = lic::Get();
        if (ls.trial && ls.keyTier != lic::Pro) {
            char b[512];
            snprintf(b, sizeof(b), TR("Пробний період Pro: залишилось днів — %d. Потім відкритими лишаться функції %s."),
                     ls.trialDaysLeft, ls.keyTier == lic::Standard ? "Standard" : TR("твоєї ліцензії"));
            InfoBox(b, ls.trialDaysLeft <= 2 ? kWarn : kFortnite);
            if (!ShopUrl().empty()) {
                if (AccentButton(ls.keyTier == lic::Standard ? TR("Оновити до Pro") : TR("Купити ключ у Telegram"), ImVec2(S(240), S(34)),
                                 kFortnite))
                    OpenShop();
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(kMuted, "%s", TR("Оплата зірками Telegram, ключ приходить одразу"));
            }
            ImGui::Spacing();
        }
    }
#endif

    ULONG coarsest = 0, finest = 0, current = 0;
    lb::TimerQuery(coarsest, finest, current);
    lb::MemInfo mem = lb::GetMemInfo();
    char v1[64], v2[64], v3[64];
    snprintf(v1, sizeof(v1), TR("%.3f мс"), current / 10000.0);
    snprintf(v2, sizeof(v2), "%lu%%", mem.load);
    bool gameOn = a.gameTask.running;
    DWORD pid = a.gamePid;
    snprintf(v3, sizeof(v3), "%s", gameOn ? (pid ? TR("У ГРІ") : TR("ЧЕКАЮ")) : TR("ВИМК"));
    std::string best = BestPingText(a);

    float avail = ImGui::GetContentRegionAvail().x;
    float sp = ImGui::GetStyle().ItemSpacing.x;
    float w = (avail - sp * 3) / 4;
    ImVec4 resColor = current <= 5100 ? kGood : (current <= 10000 ? kWarn : kBad);
    StatCard("c1", TR("Роздільність таймера"), v1, resColor, current <= 5100 ? TR("Максимальна точність") : TR("Стандартна"), w);
    ImGui::SameLine();
    char memHint[64];
    snprintf(memHint, sizeof(memHint), TR("Вільно %.1f з %.1f ГБ"), mem.avail / 1073741824.0, mem.total / 1073741824.0);
    StatCard("c2", TR("Оперативна пам'ять"), v2, mem.load < 70 ? kAccent2 : (mem.load < 85 ? kWarn : kBad), memHint, w);
    ImGui::SameLine();
    StatCard("c3", TR("Буст"), v3, gameOn ? kGood : kMuted, gameOn ? a.gameExe : TR("Не запущено"), w);
    ImGui::SameLine();
    StatCard("c4", TR("Найкращий пінг"), best.c_str(), kAccent, best == "--" ? TR("Перевір сервери") : TR("Останній тест"), w);

    ImGui::Spacing();
    BeginCard("quick", ImVec2(0, 0));
    SectionTitle(TR("Буст для гри"));
    HelpText(TR("Програма дочекається запуску гри, триматиме точний таймер, дасть грі високий пріоритет і за "
             "потреби очистить ОЗУ. Вікно можна згорнути."));
    ImGui::Spacing();
    ImGui::SetNextItemWidth(S(340));
    ImGui::BeginDisabled(gameOn);
    ImGui::InputTextWithHint("##qexe", "FortniteClient-Win64-Shipping.exe", a.gameExe, sizeof(a.gameExe));
    ImGui::SameLine();
#if KB_IS_SALE
    if (ImGui::Button(game::DisplayName().c_str())) snprintf(a.gameExe, sizeof(a.gameExe), "%s", game::ExeList().c_str());
#else
    if (ImGui::Button("Fortnite")) snprintf(a.gameExe, sizeof(a.gameExe), "%s", fn::kExe);
#endif
    ImGui::EndDisabled();
    if (ImGui::Checkbox(TR("Згортати KairoBoost, коли гра запущена"), &a.minimizeOnGame)) SaveSettings(a);
    ImGui::SameLine(0, S(24));
    if (ImGui::Checkbox(TR("Хрестик ховає програму в трей"), &a.closeToTray)) SaveSettings(a);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(TR("Закриття вікна не вимикає KairoBoost — він працює біля годинника.\n"
                          "Повністю вийти: правою кнопкою по значку в треї → Вихід."));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(TR("Згорнуте вікно не малюється — програма майже не використовує CPU і відеокарту."));
    ImGui::Spacing();
    if (!gameOn) {
        if (AccentButton(TR("БУСТ"), ImVec2(S(220), S(48)))) StartGameMode(a);
    } else {
        if (AccentButton(TR("ЗУПИНИТИ"), ImVec2(S(220), S(48)), kBad)) StopGameMode(a);
        ImGui::SameLine();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (S(48) - ImGui::GetTextLineHeight()) * 0.5f);
        if (pid)
            ImGui::TextColored(kGood, TR("  Гра запущена (PID %lu) — буст активний"), pid);
        else
            ImGui::TextColored(kWarn, TR("  Чекаю на запуск %s..."), a.gameExe);
    }
    ImGui::Spacing();
    if (a.bgAuto && !a.bgClose.empty())
        ImGui::TextColored(kGood, TR("Під час гри закриваються фонові програми: %d"), (int)a.bgClose.size());
    else
        ImGui::TextColored(kMuted, "%s", TR("Фонові програми під час гри не закриваються."));
    ImGui::SameLine();
    if (ImGui::SmallButton(TR("Налаштувати"))) a.page = PageApps;
    ImGui::SameLine(0, S(16));
    if (ImGui::SmallButton(TR("Перевірити FPS до/після"))) a.page = PageBench;
    EndCard();

    ImGui::Spacing();
    BeginCard("oneclick", ImVec2(0, 0));
    SectionTitle(TR("Оптимізація в один клік"));
    RefreshTweaks(a);
    int total = 0, on = 0;
    const auto& all = tw::All();
    for (size_t i = 0; i < all.size(); ++i) {
        if (!all[i].recommended || !a.tweakState[i].unavailable.empty()) continue;
        ++total;
        if (a.tweakState[i].on) ++on;
    }
    ImGui::Text(TR("Рекомендовані твіки: увімкнено %d з %d"), on, total);
    float frac = total ? (float)on / total : 0;
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, on == total ? kGood : kAccent);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, kPanel2);
    ImGui::ProgressBar(frac, ImVec2(-1, S(8)), "");
    ImGui::PopStyleColor(2);
    HelpText((std::string(KB_ED(TR("Вмикає лише безпечні твіки з позначкою «рекомендовано» (зокрема для Fortnite). Решта — на сторінці "),
                               TR("Вмикає лише безпечні твіки з позначкою «рекомендовано» (зокрема для обраної гри). Решта — на сторінці "))) +
              TR("«Твіки». Усе можна вимкнути назад.")).c_str());
    if (FitButton(TR("Порадник для мого ПК"), ImVec2(S(220), S(40)))) a.page = PageAdvisor;
    ImGui::SameLine();
    ImGui::BeginDisabled(a.tweakTask.running || on == total);
    if (AccentButton(on == total ? TR("Усе вже оптимізовано") : TR("Оптимізувати"), ImVec2(S(220), S(40))))
        RunTweakJob(a, "*", [] { tw::ApplyRecommended(true); });
    ImGui::EndDisabled();
    if (a.tweakTask.running) {
        ImGui::SameLine();
        ImGui::TextColored(kAccent2, TR("Застосовую..."));
    }
    EndCard();
}

// ---------------------------------------------------------------------------
// Порадник
// ---------------------------------------------------------------------------

static void StartAnalysis(App& a) {
    a.advStarted = true;
    a.advTask.Start([&a] {
        adv::SystemInfo info = adv::Collect();
        std::vector<adv::Advice> list = adv::Analyze(info);
        int crit = 0;
        for (auto& x : list) crit += x.level == adv::Critical;
        {
            std::lock_guard<std::mutex> l(a.advMutex);
            a.advInfo = info;
            a.advList = list;
            a.advReady = true;
        }
        lb::Log(TR("Порадник: %d порад, з них найважливіших — %d"), (int)list.size(), crit);
    });
}

static void CopyToClipboard(const std::string& utf8) {
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, n * sizeof(wchar_t));
    if (!mem) return;
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, (wchar_t*)GlobalLock(mem), n);
    GlobalUnlock(mem);
    if (OpenClipboard(nullptr)) {
        EmptyClipboard();
        SetClipboardData(CF_UNICODETEXT, mem);
        CloseClipboard();
    } else {
        GlobalFree(mem);
    }
}

static ImVec4 LevelColor(adv::Level l) {
    switch (l) {
        case adv::Critical: return kBad;
        case adv::Recommended: return kAccent;
        case adv::Optional: return kAccent2;
        case adv::Good: return kGood;
        default: return kMuted;
    }
}

static Page PageByName(const std::string& n) {
    if (n == "fortnite") return PageFortnite;
    if (n == "ram") return PageRam;
    if (n == "dns") return PageDns;
    if (n == "net") return PageNet;
    if (n == "timer") return PageTimer;
    return PageHome;
}

// Виконати дію поради (у фоні), потім перевірити ПК знову
static void RunAdvice(App& a, const adv::Advice& x) {
    if (x.action == adv::OpenPage) {
        a.page = PageByName(x.page);
        return;
    }
    adv::Advice copy = x;
    RunTweakJob(a, x.tweakId.empty() ? "advice" : x.tweakId, [&a, copy] {
        if (copy.action == adv::EnableTweak || copy.action == adv::DisableTweak) {
            if (const tw::Tweak* t = tw::Find(copy.tweakId)) {
                if (copy.action == adv::EnableTweak) tw::Apply(*t); else tw::Revert(*t);
            }
        } else if (copy.action == adv::FortniteMaxFps) {
            fn::Settings cur = fn::ReadSettings();
            adv::SystemInfo info;
            {
                std::lock_guard<std::mutex> l(a.advMutex);
                info = a.advInfo;
            }
            bool weak = info.physicalCores <= 4 || !info.HasDiscrete();
            int fps = cur.fpsLimit && info.refreshMax && cur.fpsLimit < (int)info.refreshMax ? 0 : cur.fpsLimit;
            fn::WriteSettings(fps, false, cur.performanceMode || weak, true, cur.lowGraphics);
        }
    });
    a.advReady = false;
    a.advStarted = false;  // після завершення дії — новий аналіз
    a.fnTime = -1e9;
}

static void PageAdvisorUi(App& a) {
    Title(TR("Порадник"), TR("Аналізує саме твій ПК і пояснює, що варто ввімкнути, а що ні. Працює без інтернету."));
    if (!a.advStarted && !a.tweakTask.running) StartAnalysis(a);

    std::lock_guard<std::mutex> l(a.advMutex);
    if (!a.advReady) {
        BeginCard("advwait", ImVec2(0, 0));
        ImGui::TextColored(kAccent2, a.tweakTask.running ? TR("Застосовую...") : TR("Аналізую ПК..."));
        EndCard();
        return;
    }

    // --- Твій ПК ---
    BeginCard("advpc", ImVec2(0, 0));
    SectionTitle(TR("Твій ПК"));
    std::string sum = a.advInfo.Summary();
    size_t pos = 0;
    while (pos < sum.size()) {
        size_t e = sum.find('\n', pos);
        std::string line = sum.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        if (!line.empty()) {
            size_t c = line.find(": ");
            if (c != std::string::npos) {
                ImGui::TextColored(kMuted, "%s", line.substr(0, c + 1).c_str());
                ImGui::SameLine();
                ImGui::TextUnformatted(line.substr(c + 2).c_str());
            } else {
                ImGui::TextUnformatted(line.c_str());
            }
        }
        if (e == std::string::npos) break;
        pos = e + 1;
    }
    ImGui::Spacing();
    ImGui::BeginDisabled(a.advTask.running || a.tweakTask.running);
    if (FitButton(TR("Перевірити знову"), ImVec2(S(180), S(34)))) {
        a.advReady = false;
        a.advStarted = false;
    }
    ImGui::SameLine();
    if (FitButton(TR("Скопіювати звіт"), ImVec2(S(180), S(34)))) {
        std::string rep = TR("KairoBoost — звіт про ПК\n\n") + sum + TR("\nПоради:\n");
        for (auto& x : a.advList) rep += std::string("[") + adv::LevelName(x.level) + "] " + x.title + " — " + x.text + "\n";
        CopyToClipboard(rep);
        lb::Log(TR("[OK] Звіт скопійовано в буфер обміну"));
    }
    ImGui::SameLine();
    int todo = 0;
    for (auto& x : a.advList)
        if ((x.level == adv::Critical || x.level == adv::Recommended) &&
            (x.action == adv::EnableTweak || x.action == adv::FortniteMaxFps))
            ++todo;
    ImGui::BeginDisabled(todo == 0);
    char btn[64];
    snprintf(btn, sizeof(btn), todo ? TR("Застосувати важливе (%d)") : TR("Усе важливе застосовано"), todo);
    if (AccentButton(btn, ImVec2(S(260), S(34)))) {
        std::vector<adv::Advice> list;
        for (auto& x : a.advList)
            if ((x.level == adv::Critical || x.level == adv::Recommended) &&
                (x.action == adv::EnableTweak || x.action == adv::FortniteMaxFps))
                list.push_back(x);
        RunTweakJob(a, "advice", [list] {
            for (auto& x : list) {
                if (x.action == adv::EnableTweak) {
                    if (const tw::Tweak* t = tw::Find(x.tweakId)) tw::Apply(*t);
                } else {
                    fn::Settings cur = fn::ReadSettings();
                    fn::WriteSettings(cur.fpsLimit, false, true, true, cur.lowGraphics);
                }
            }
        });
        a.advReady = false;
        a.advStarted = false;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(TR("Вмикає всі поради «Найважливіше» і «Рекомендовано», які можна застосувати автоматично."));
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    EndCard();

    // --- Поради за групами ---
    for (int lvl = adv::Critical; lvl <= adv::NotForYou; ++lvl) {
        bool any = false;
        for (auto& x : a.advList) any |= x.level == lvl;
        if (!any) continue;
        ImGui::Spacing();
        ImGui::PushID(lvl);
        BeginCard("lvl", ImVec2(0, 0));
        ImGui::PushFont(g_fontTitle);
        ImGui::TextColored(LevelColor((adv::Level)lvl), "%s", adv::LevelName((adv::Level)lvl));
        ImGui::PopFont();
        int k = 0;
        for (size_t i = 0; i < a.advList.size(); ++i) {
            const adv::Advice& x = a.advList[i];
            if (x.level != lvl) continue;
            ImGui::PushID((int)i);
            if (k++) ImGui::Separator();
            float right = ImGui::GetContentRegionMax().x;
            bool hasBtn = x.action != adv::None && lvl != adv::Good && lvl != adv::NotForYou;
            ImGui::BeginGroup();
            Dot(LevelColor((adv::Level)lvl));
            ImGui::PushFont(g_fontBold);
            ImGui::TextUnformatted(x.title.c_str());
            ImGui::PopFont();
            ImGui::PushTextWrapPos(hasBtn ? right - S(170) : right);
            ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
            ImGui::TextWrapped("%s", x.text.c_str());
            ImGui::PopStyleColor();
            ImGui::PopTextWrapPos();
            ImGui::EndGroup();
            if (hasBtn) {
                ImGui::SameLine(right - S(150));
                const char* label = x.action == adv::EnableTweak    ? TR("Увімкнути")
                                    : x.action == adv::DisableTweak ? TR("Вимкнути")
                                    : x.action == adv::OpenPage     ? TR("Відкрити")
                                                                    : TR("Налаштувати");
                ImGui::BeginDisabled(a.tweakTask.running);
                bool click = lvl == adv::Critical ? AccentButton(label, ImVec2(S(150), S(34)), kBad)
                                                  : FitButton(label, ImVec2(S(150), S(34)));
                ImGui::EndDisabled();
                if (click) {
                    adv::Advice copy = x;
                    ImGui::PopID();
                    EndCard();
                    ImGui::PopID();
                    // Мютекс тримаємо — RunAdvice його не чіпає синхронно
                    RunAdvice(a, copy);
                    return;
                }
            }
            ImGui::PopID();
        }
        EndCard();
        ImGui::PopID();
    }
}

// Вибір гри (редакція для продажу): застосувати до модуля game і оновити залежні частини
static void ApplyGame(App& a, const std::string& id, bool loadPath) {
    if (!game::Select(id)) return;
    a.gameId = id;
    game::SetCustomExe(a.customExe);
    if (loadPath) {
        // шлях для цієї гри — з налаштувань
        std::string f = lb::GetEnv("APPDATA") + "\\KairoBoost\\settings.ini";
        char buf[MAX_PATH] = "";
        GetPrivateProfileStringA("KairoBoost", ("GamePath_" + id).c_str(), "", buf, sizeof(buf), f.c_str());
        snprintf(a.gamePath, sizeof(a.gamePath), "%s", buf);
    }
    game::SetManualPath(a.gamePath);
    std::string list = game::ExeList();
    if (!list.empty()) snprintf(a.gameExe, sizeof(a.gameExe), "%s", list.c_str());
    a.tweakStateTime = -1e9;
    a.fnTime = -1e9;
    a.advStarted = false;
    a.advReady = false;
}

static std::string BrowseExe(HWND owner) {
    char file[MAX_PATH] = "";
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = "*.exe\0*.exe\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = sizeof(file);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    return GetOpenFileNameA(&ofn) ? std::string(file) : std::string();
}

static void GamePickerCard(App& a) {
    BeginCard("gamepick", ImVec2(0, 0));
    SectionTitle(TR("Гра"));
    const auto& ps = game::Profiles();
    int cur = 0;
    for (int i = 0; i < (int)ps.size(); ++i)
        if (a.gameId == ps[i].id) cur = i;
    ImGui::SetNextItemWidth(S(320));
    if (ImGui::BeginCombo("##game", TR(ps[cur].name))) {
        for (int i = 0; i < (int)ps.size(); ++i)
            if (ImGui::Selectable(TR(ps[i].name), i == cur)) {
                ApplyGame(a, ps[i].id, true);
                SaveSettings(a);
            }
        ImGui::EndCombo();
    }
    if (a.gameId == "custom") {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(S(300));
        if (ImGui::InputTextWithHint("##cexe", TR("game.exe або повний шлях"), a.customExe, sizeof(a.customExe)))
            game::SetCustomExe(a.customExe);
    }
    ImGui::Spacing();
    if (game::CurrentExes().empty()) {
        Dot(kWarn);
        ImGui::TextColored(kWarn, TR("Вкажи exe своєї гри (кнопка «Огляд…» або введи ім'я, напр. game.exe)"));
    } else if (!a.fnExe.empty()) {
        Dot(kGood);
        ImGui::TextColored(kGood, TR("Гру знайдено"));
        ImGui::SameLine();
        if (a.fnRunning) Pill(TR("гра запущена"), kAccent2);
        HelpText(a.fnExe.c_str());
    } else {
        Dot(kWarn);
        ImGui::TextColored(kWarn, TR("Шлях до гри не знайдено автоматично"));
        HelpText(TR("Запусти гру — KairoBoost знайде її сам, або вкажи exe кнопкою «Огляд…». Без шляху працюють пріоритет, "
                 "QoS і режим гри; для вибору відеокарти потрібен шлях."));
    }
    ImGui::SetNextItemWidth(S(420));
    ImGui::InputTextWithHint("##gpath", TR("Шлях до exe гри (необов'язково)"), a.gamePath, sizeof(a.gamePath));
    ImGui::SameLine();
    if (ImGui::Button(TR("Огляд…"))) {
        std::string f = BrowseExe(GetActiveWindow());
        if (!f.empty()) {
            snprintf(a.gamePath, sizeof(a.gamePath), "%s", f.c_str());
            if (a.gameId == "custom") snprintf(a.customExe, sizeof(a.customExe), "%s", f.c_str());
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(TR("Зберегти"))) {
        if (a.gameId == "custom") game::SetCustomExe(a.customExe);
        game::SetManualPath(a.gamePath);
        ApplyGame(a, a.gameId, false);
        SaveSettings(a);
    }
    EndCard();
}

static void PageFortniteUi(App& a) {
#if KB_IS_SALE
    Title(TR("Гра"), TR("Налаштування Windows і самої гри під обрану гру."));
#else
    Title("Fortnite", TR("Налаштування Windows і самої гри саме під Fortnite."));
#endif
    if (a.onWifi) {
        InfoBox(TR("Ти граєш через Wi-Fi. Найбільший виграш у пінгу, джитері та втратах дає кабель (Ethernet): "
                "Wi-Fi додає кілька-десятки мілісекунд і стрибки пінгу, які не прибере жодна програма."), kWarn);
        ImGui::Spacing();
    }
    if (ImGui::GetTime() - a.fnTime > (a.lowPower ? 30.0 : 2.0)) {
        a.fnExe = game::CurrentPath();
        a.fnRunning = game::IsRunning();
        a.onWifi = dns::OnWifi();
        a.fnSettings = fn::ReadSettings();
        if (!a.fnUiLoaded && a.fnSettings.found) {
            a.fnVsync = a.fnSettings.vsync;
            a.fnPerf = a.fnSettings.performanceMode;
            a.fnFullscreen = a.fnSettings.fullscreen;
            a.fnLowGfx = a.fnSettings.lowGraphics;
            a.fnFpsIdx = 0;
            for (int i = 0; i < 7; ++i)
                if (kFpsOptions[i] == a.fnSettings.fpsLimit) a.fnFpsIdx = i;
            a.fnUiLoaded = true;
        }
        a.fnTime = ImGui::GetTime();
    }

    // --- Гра ---
#if KB_IS_SALE
    GamePickerCard(a);  // у версії для продажу шлях до гри задається тут (і для Fortnite теж)
#else
    BeginCard("fngame", ImVec2(0, 0));
    if (!a.fnExe.empty()) {
        Dot(kGood);
        ImGui::TextColored(kGood, TR("Fortnite знайдено"));
        ImGui::SameLine();
        if (a.fnRunning) Pill(TR("гра запущена"), kAccent2);
        HelpText(a.fnExe.c_str());
    } else {
        Dot(kWarn);
        ImGui::TextColored(kWarn, TR("Fortnite не знайдено автоматично"));
        HelpText(TR("Вкажи папку гри (наприклад C:\\Program Files\\Epic Games\\Fortnite)."));
    }
    ImGui::SetNextItemWidth(S(420));
    ImGui::InputTextWithHint("##fndir", TR("Папка Fortnite (необов'язково)"), a.fnDir, sizeof(a.fnDir));
    ImGui::SameLine();
    if (ImGui::Button(TR("Зберегти"))) {
        fn::SetManualDir(a.fnDir);
        SaveSettings(a);
        a.fnTime = -1e9;
        a.tweakStateTime = -1e9;
    }
    EndCard();
#endif

    // --- Твіки Fortnite ---
    ImGui::Spacing();
    SectionTitle((std::string(TR("Твіки для ")) + game::DisplayName()).c_str());
    TweakGrid(a, [](const tw::Tweak& t) { return t.category == tw::Fortnite; });

    if (!game::IsFortnite()) {
        // Для інших ігор — що налаштувати в самій грі
        ImGui::Spacing();
        BeginCard("gametips", ImVec2(0, 0));
        SectionTitle(TR("Налаштування в самій грі"));
        ImGui::TextWrapped("%s", TR(game::Current().tip));
        ImGui::Spacing();
        HelpText(TR("Кабель замість Wi-Fi, частота опитування миші 1000 Гц+, свіжий драйвер відеокарти — "
                 "дають ефект у будь-якій грі."));
        EndCard();
        return;
    }

    if (ProLocked()) {
        ImGui::Spacing();
        UpsellCard(a, TR("Налаштування Fortnite і сервери — у KairoBoost Pro"),
                   TR("FPS, VSync, режим продуктивності, повноекранний режим, мінімальна графіка одним кліком і пінг до "
                   "регіонів Epic з підказкою, який вибрати."));
        return;
    }

    // --- Налаштування гри ---
    ImGui::Spacing();
    BeginCard("fnset", ImVec2(0, 0));
    SectionTitle(TR("Налаштування гри"));
    if (!a.fnSettings.found) {
        HelpText(TR("Файл налаштувань не знайдено. Запусти Fortnite хоча б раз і закрий гру."));
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
        ImGui::Text(TR("Зараз у файлі: FPS %s · VSync %s · %s"), a.fnSettings.fpsLimit ? std::to_string(a.fnSettings.fpsLimit).c_str() : TR("без обмеження"),
                    a.fnSettings.vsync ? TR("увімк") : TR("вимк"),
                    a.fnSettings.performanceMode ? TR("режим продуктивності") : (a.fnSettings.rhi.empty() ? "DirectX" : a.fnSettings.rhi.c_str()));
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::BeginDisabled(a.fnRunning);
        ImGui::TextUnformatted(TR("Обмеження FPS"));
        ImGui::SameLine(S(200));
        ImGui::SetNextItemWidth(S(180));
        ImGui::Combo("##fps", &a.fnFpsIdx, TrList(kFpsNames, 7).data(), 7);
        ImGui::Checkbox(TR("Вертикальна синхронізація (VSync)"), &a.fnVsync);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Вимкни для мінімальної затримки вводу."));
        ImGui::Checkbox(TR("Режим продуктивності (Performance Mode)"), &a.fnPerf);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Найбільший приріст FPS, особливо на слабких ПК і в будівництві."));
        ImGui::Checkbox(TR("Повноекранний режим (найменша затримка вводу)"), &a.fnFullscreen);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(TR("«Вікно без рамки» додає затримку через композитор Windows. Повноекранний режим — ні."));
        ImGui::Checkbox(TR("Мінімальна графіка: тіні, ефекти, постобробка, згладжування"), &a.fnLowGfx);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(TR("Дальність огляду і текстури не змінюються — вони важливі для гри і майже не впливають на FPS."));
        HelpText(TR("Для максимального FPS і мінімальної затримки: режим продуктивності, повноекранний режим, VSync "
                 "вимкнено, мінімальна графіка, FPS — без обмеження або трохи вище частоти монітора."));
        if (FitButton(TR("Обрати все для макс. FPS"), ImVec2(S(240), S(32)))) {
            a.fnVsync = false;
            a.fnPerf = true;
            a.fnFullscreen = true;
            a.fnLowGfx = true;
            a.fnFpsIdx = 0;
        }
        if (AccentButton(TR("Записати налаштування"), ImVec2(S(240), S(38)))) {
            int fps = kFpsOptions[a.fnFpsIdx];
            bool vs = a.fnVsync, perf = a.fnPerf, full = a.fnFullscreen, low = a.fnLowGfx;
            RunTweakJob(a, "fn_settings", [fps, vs, perf, full, low] { fn::WriteSettings(fps, vs, perf, full, low); });
            a.fnTime = -1e9;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!fn::HasSettingsBackup());
        if (FitButton(TR("Повернути як було"), ImVec2(S(200), S(38)))) {
            fn::RestoreSettingsBackup();
            a.fnUiLoaded = false;
            a.fnTime = -1e9;
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (a.fnRunning) ImGui::TextColored(kWarn, TR("Закрий Fortnite, щоб змінити налаштування (гра перезаписує файл при виході)."));
    }
    EndCard();

    // --- Сервери ---
    ImGui::Spacing();
    BeginCard("fnsrv", ImVec2(0, 0));
    SectionTitle(TR("Сервери Fortnite"));
    HelpText(TR("Пінг до дата-центрів Epic Games. Обери найкращий регіон у грі: Налаштування → Гра → "
             "Регіон підбору гравців (Matchmaking Region)."));
    bool running = a.netTask.running;
    if (!running) {
        if (AccentButton(TR("Перевірити регіони"), ImVec2(S(220), S(38)))) StartFortnitePing(a);
    } else {
        if (AccentButton(TR("Стоп"), ImVec2(S(220), S(38)), kBad)) a.netTask.cancel = true;
    }
    bool isFn;
    {
        std::lock_guard<std::mutex> l(a.netMutex);
        isFn = a.liveIsFortnite && !a.live.empty();
    }
    if (isFn) {
        ImGui::Spacing();
        int best = DrawPingTable(a);
        if (best >= 0) {
            std::lock_guard<std::mutex> l(a.netMutex);
            std::string msg = TR("Найкращий регіон: ") + a.live[best].label;
            InfoBox(msg.c_str(), kGood);
        }
    }
    EndCard();

    // --- Обслуговування ---
    ImGui::Spacing();
    BeginCard("fnmaint", ImVec2(0, 0));
    SectionTitle(TR("Обслуговування"));
    ImGui::BeginDisabled(a.fnRunning || a.tweakTask.running);
    if (FitButton(TR("Очистити логи і звіти про збої"), ImVec2(S(300), S(36))))
        RunTweakJob(a, "fn_logs", [] { fn::CleanLogs(); });
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (FitButton(TR("Буст для Fortnite"), ImVec2(S(220), S(36)))) {
        snprintf(a.gameExe, sizeof(a.gameExe), "%s", fn::kExe);
        StartGameMode(a);
        a.page = PageHome;
    }
    HelpText(TR("Логи і звіти про збої з часом займають місце; гра створить нові за потреби."));
    EndCard();

    // --- Що ще зробити ---
    ImGui::Spacing();
    BeginCard("fntips", ImVec2(0, 0));
    SectionTitle(TR("Що ще дає найбільший ефект"));
    HelpText(TR("Цього програма змінити не може — тільки ти в грі або в налаштуваннях заліза:"));
    const char* tips[] = {
        TR("У грі: Відео → NVIDIA Reflex Low Latency → «Увімк. + прискорення» (на картах NVIDIA) — мінус 10-30 мс "
        "затримки вводу."),
        TR("У грі: Відео → Режим відображення — «Повноекранний» (або «Вікно без рамки» з твіком «Оптимізації для "
        "віконних ігор»)."),
        TR("Кабель замість Wi-Fi — найбільший виграш у пінгу і стабільності."),
        TR("Миша: частота опитування 1000 Гц або вище (у програмі виробника миші)."),
        TR("Драйвер відеокарти — останньої версії; у панелі NVIDIA/AMD: режим живлення «Максимальна продуктивність»."),
        TR("Регіон підбору гравців — з найменшим пінгом (кнопка «Перевірити регіони» вище)."),
    };
    for (auto* t : tips) {
        Dot(kAccent2);
        ImGui::TextWrapped("%s", t);
    }
    EndCard();
}

// Налаштування повтору клавіш (FilterKeys) — повзунки
static void KeyRepeatPanel(App& a) {
    const tw::Tweak* kt = tw::Find("keyboard");
    if (!kt) return;
    size_t idx = (size_t)(kt - &tw::All()[0]);
    bool on = idx < a.tweakState.size() && a.tweakState[idx].on;
    bool busy = a.tweakTask.running;

    BeginCard("kbpanel", ImVec2(0, 0));
    SectionTitle(TR("Повтор клавіш"));
    ImGui::SameLine();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + S(4));
    if (on) {
        int d, i;
        if (tw::ReadSystemKeyRepeat(d, i))
            ImGui::TextColored(kGood, TR("  зараз: %d мс / %d мс"), d, i);
    } else {
        ImGui::TextColored(kMuted, TR("  зараз: стандартні налаштування Windows"));
    }
    HelpText(TR("Як FilterKeysSetter: «Фільтрація введення» Windows з власними інтервалами (натискання не "
             "фільтруються). Затисни клавішу в полі нижче, щоб перевірити."));
    ImGui::Spacing();

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(TR("Затримка перед повтором"));
    ImGui::SameLine(S(260));
    ImGui::SetNextItemWidth(S(300));
    ImGui::SliderInt("##kbdelay", &a.kbDelay, 100, 1000, TR("%d мс"));
    if (a.kbDelay < 150) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(kWarn, TR("може дублювати символи"));
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(TR("Інтервал повтору"));
    ImGui::SameLine(S(260));
    ImGui::SetNextItemWidth(S(300));
    char fmt[64];
    snprintf(fmt, sizeof(fmt), TR("%%d мс  (~%d разів/с)"), 1000 / std::max(1, a.kbInterval));
    ImGui::SliderInt("##kbint", &a.kbInterval, 5, 100, fmt);
    if (a.kbInterval < 16)
        HelpText(TR("Інтервал менше 16 мс може обмежуватися системним таймером Windows (крок 15.6 мс) — найточніше "
                 "працює, поки KairoBoost тримає Timer Resolution (режим гри або сторінка Timer Resolution)."));
    ImGui::TextColored(kMuted, TR("Пресети:"));
    struct Preset { const char* name; int d, i; };
    static const Preset presets[] = {{"Швидко", 250, 20}, {"Дуже швидко", 200, 15}, {"Максимум", 150, 10}, {"Екстрим", 100, 5}};
    for (auto& p : presets) {
        ImGui::SameLine();
        if (ImGui::SmallButton(TR(p.name))) {
            a.kbDelay = p.d;
            a.kbInterval = p.i;
        }
    }
    ImGui::Spacing();
    ImGui::BeginDisabled(busy);
    if (AccentButton(on ? TR("Застосувати значення") : TR("Увімкнути з цими значеннями"), ImVec2(S(280), S(38)))) {
        tw::SetKeyRepeat(a.kbDelay, a.kbInterval);
        SaveSettings(a);
        RunTweakJob(a, "keyboard", [idx] { tw::Apply(tw::All()[idx]); });
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!on);
    if (FitButton(TR("Стандарт Windows"), ImVec2(S(200), S(38))))
        RunTweakJob(a, "keyboard", [idx] { tw::Revert(tw::All()[idx]); });
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::Spacing();
    ImGui::InputTextMultiline("##kbtest", a.kbTest, sizeof(a.kbTest), ImVec2(-1, S(56)));
    if (!a.kbTest[0] && !ImGui::IsItemActive()) {
        ImVec2 r = ImGui::GetItemRectMin();
        ImGui::GetWindowDrawList()->AddText(ImVec2(r.x + S(10), r.y + S(8)), ImGui::GetColorU32(kMuted),
                                            TR("Тестове поле: клацни і затисни будь-яку клавішу"));
    }
    EndCard();
}

static void PageTweaksUi(App& a) {
    Title(TR("Твіки системи"),
          TR("Кожен твік вмикається окремо. Вимкнення повертає саме ті значення, що були до KairoBoost."));
    // Фільтри
    const char* allLabel = TR("Усі");
    auto chip = [&](const char* label, int value) {
        bool sel = a.tweakFilter == value;
        ImGui::PushStyleColor(ImGuiCol_Button, sel ? Fade(kAccent, 0.25f) : kPanel);
        ImGui::PushStyleColor(ImGuiCol_Text, sel ? kAccent : kText);
        if (ImGui::Button(label)) a.tweakFilter = value;
        ImGui::PopStyleColor(2);
        ImGui::SameLine();
    };
    chip(allLabel, -1);
    for (int c = 0; c < tw::Fortnite; ++c) chip(tw::CategoryName((tw::Category)c), c);
    ImGui::NewLine();
    ImGui::Spacing();

    ImGui::BeginDisabled(a.tweakTask.running);
    if (AccentButton(TR("Увімкнути рекомендовані"), ImVec2(S(240), S(36))))
        RunTweakJob(a, "*", [] { tw::ApplyRecommended(false); });
    ImGui::SameLine();
    if (AccentButton(TR("Відкотити все"), ImVec2(S(170), S(36)), kBad)) a.confirmRevert = true;
    ImGui::SameLine();
    if (FitButton(TR("Очистити DNS-кеш"), ImVec2(S(180), S(36)))) RunTweakJob(a, "dns", [] { lb::FlushDns(); });
    ImGui::EndDisabled();
    ImGui::Spacing();

    int f = a.tweakFilter;
    TweakGrid(a, [f](const tw::Tweak& t) { return t.category != tw::Fortnite && (f < 0 || t.category == f); });
    if (f < 0 || f == tw::Input) {
        ImGui::Spacing();
        KeyRepeatPanel(a);
    }

    if (a.confirmRevert) {
        ImGui::OpenPopup(TR("Відкотити все?"));
        a.confirmRevert = false;
    }
    if (ImGui::BeginPopupModal(TR("Відкотити все?"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(TR("Усі зміни KairoBoost (твіки, QoS, налаштування Fortnite) буде повернуто\n"
                               "до оригінальних значень."));
        ImGui::Spacing();
        if (AccentButton(TR("Так, відкотити"), ImVec2(S(170), 0), kBad)) {
            RunTweakJob(a, "*", [] { tw::RevertEverything(); });
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (FitButton(TR("Скасувати"), ImVec2(S(170), 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

static void PageTimerUi(App& a) {
    Title("Timer Resolution",
          TR("Зменшує крок системного таймера Windows (стандартно 15.6 мс). Точніший таймер — стабільніший frametime "
          "і менша затримка вводу."));
    bool busy = a.gameTask.running || a.timerTask.running;

    ULONG coarsest = 0, finest = 0, current = 0;
    lb::TimerQuery(coarsest, finest, current);
    ULONG held = lb::TimerHeld();

    BeginCard("tstate", ImVec2(0, 0));
    ImGui::PushFont(g_fontBig);
    ImGui::TextColored(current <= 5100 ? kGood : kAccent, TR("%.4f мс"), current / 10000.0);
    ImGui::PopFont();
    ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
    ImGui::Text(TR("Діапазон: %.4f ... %.4f мс"), finest / 10000.0, coarsest / 10000.0);
    if (held)
        ImGui::Text(TR("KairoBoost тримає: %.4f мс"), held / 10000.0);
    else
        ImGui::TextUnformatted(TR("KairoBoost зараз нічого не тримає"));
    ImGui::PopStyleColor();
    EndCard();

    ImGui::Spacing();
    BeginCard("tctl", ImVec2(0, 0));
    if (a.gameTask.running) ImGui::TextColored(kWarn, TR("Таймером зараз керує режим гри."));
    ImGui::BeginDisabled(busy);
    ImGui::SetNextItemWidth(S(320));
    ImGui::SliderFloat("##res", &a.resMs, 0.5f, 2.0f, TR("%.3f мс"));
    ImGui::SameLine();
    if (AccentButton(TR("Встановити"), ImVec2(S(130), 0))) {
        ULONG actual = 0;
        if (lb::TimerHold((ULONG)std::lround(a.resMs * 10000.0), &actual))
            lb::Log(TR("Timer Resolution: %.4f мс"), actual / 10000.0);
        else
            lb::Log(TR("[!] Не вдалося встановити Timer Resolution"));
    }
    ImGui::SameLine();
    if (FitButton(TR("Відпустити"), ImVec2(S(130), 0))) {
        lb::TimerRelease();
        lb::Log(TR("Timer Resolution відпущено"));
    }
    ImGui::Spacing();
    if (FitButton(TR("Авто-підбір"), ImVec2(S(200), S(36)))) {
        a.timerTask.Start([&a] {
            ULONG best = lb::AutoTuneResolution(&a.timerTask.cancel);
            a.resMs = best / 10000.0f;
            a.gameRes = a.resMs;
        });
    }
    ImGui::SameLine();
    if (FitButton(TR("Тест Sleep(1)"), ImVec2(S(200), S(36)))) RunBenchmark(a);
    ImGui::EndDisabled();
    if (a.timerTask.running) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(kAccent2, TR("Працюю..."));
    }
    HelpText(TR("Авто-підбір шукає значення, при якому Sleep(1) найближчий до 1 мс (зазвичай 0.50-0.51 мс), і "
             "використовує його в режимі гри."));
    EndCard();

    ImGui::Spacing();
    BeginCard("tplot", ImVec2(0, 0));
    ImGui::TextUnformatted(TR("Тривалість Sleep(1), мс"));
    {
        std::lock_guard<std::mutex> l(a.sleepMutex);
        if (a.hasSleep) {
            ImGui::SameLine();
            ImGui::TextColored(kAccent2, TR("  сер %.3f   мін %.3f   макс %.3f"), a.sleepStats.avg, a.sleepStats.min,
                               a.sleepStats.max);
            float top = std::max(2.0f, (float)a.sleepStats.max * 1.1f);
            ImGui::PushStyleColor(ImGuiCol_PlotLines, kAccent2);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, kPanel2);
            ImGui::PlotLines("##sleep", a.sleepSamples.data(), (int)a.sleepSamples.size(), 0, nullptr, 0.0f, top,
                             ImVec2(-1, S(110)));
            ImGui::PopStyleColor(2);
        } else {
            HelpText(TR("Натисни «Тест Sleep(1)», щоб побачити реальну точність таймера. Без програми зазвичай "
                     "~15.6 мс або ~2 мс, з 0.5 мс — близько 1 мс."));
        }
    }
    EndCard();

    ImGui::Spacing();
    SectionTitle(TR("Пов'язані твіки"));
    TweakGrid(a, [](const tw::Tweak& t) { return std::string(t.id) == "globaltimer"; });
}

static void PageRamUi(App& a) {
    Title(TR("Очистка ОЗУ"),
          TR("Звільняє оперативну пам'ять: скидає неактивні сторінки програм і очищає кеш standby, який іноді "
          "не віддається грі й спричиняє фризи."));
    lb::MemInfo m = lb::GetMemInfo();
    double used = (m.total - m.avail) / 1073741824.0, freeG = m.avail / 1073741824.0, total = m.total / 1073741824.0;

    BeginCard("ram", ImVec2(0, 0));
    SectionTitle(TR("Пам'ять"));
    ImGui::SameLine();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + S(4));
    ImGui::TextColored(kMuted, TR("  Остання очистка: %s"), a.ramLastText.c_str());
    ImGui::SameLine(ImGui::GetContentRegionMax().x - S(150));
    ImGui::BeginDisabled(a.ramTask.running);
    if (AccentButton(a.ramTask.running ? TR("Очищаю...") : TR("Очистити"), ImVec2(S(150), S(38)), kBad)) StartRamClean(a);
    ImGui::EndDisabled();
    ImGui::Spacing();

    // Смуга використання
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x, h = S(18);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(kPanel2), S(5));
    float frac = m.total ? (float)((m.total - m.avail) / (double)m.total) : 0;
    ImVec4 bar = m.load < 70 ? kAccent2 : (m.load < 85 ? kWarn : kBad);
    dl->AddRectFilled(p, ImVec2(p.x + w * frac, p.y + h), ImGui::GetColorU32(bar), S(5));
    ImGui::Dummy(ImVec2(w, h));
    Dot(bar);
    ImGui::Text(TR("Використано %.1f ГБ"), used);
    ImGui::SameLine(0, S(24));
    Dot(kPanel2);
    ImGui::Text(TR("Вільно %.1f ГБ"), freeG);
    ImGui::SameLine(ImGui::GetContentRegionMax().x - S(110));
    ImGui::TextColored(kMuted, TR("%.1f ГБ всього"), total);
    LONGLONG freed = a.ramLastFreed;
    if (freed > 0) ImGui::TextColored(kGood, TR("Минулого разу звільнено %.0f МБ"), freed / 1048576.0);
    EndCard();

    ImGui::Spacing();
    float avail = ImGui::GetContentRegionAvail().x, sp = ImGui::GetStyle().ItemSpacing.x;
    float half = (avail - sp) / 2;

    BeginCard("ramauto", ImVec2(half, S(320)));
    SectionTitle(TR("Розклад"));
    ImGui::SameLine(ImGui::GetContentRegionMax().x - S(46));
    if (Toggle("##ramauto", a.ramAuto, false)) {
        a.ramAuto = !a.ramAuto;
        SaveSettings(a);
    }
    ImGui::TextColored(kMuted, TR("Автоматична очистка"));
    ImGui::Spacing();
    ImGui::BeginDisabled(!a.ramAuto);
    ImGui::TextUnformatted(TR("Запускати, коли:"));
    bool changed = false;
    changed |= ImGui::RadioButton(TR("запускається гра (режим гри / БУСТ)"), &a.ramMode, 0);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(TR("Звільняє пам'ять фонових програм. Кеш файлів гри не чіпається,\n"
                          "щоб не сповільнити завантаження матчу."));
    changed |= ImGui::RadioButton(TR("вільної пам'яті менше ніж"), &a.ramMode, 1);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(S(110));
    changed |= ImGui::SliderInt("##pct", &a.ramFreePct, 5, 50, "%d%%");
    changed |= ImGui::RadioButton(TR("за розкладом"), &a.ramMode, 2);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(S(180));
    changed |= ImGui::Combo("##hours", &a.ramHoursIdx, TrList(kHoursNames, 5).data(), 5);
    ImGui::EndDisabled();
    if (changed) SaveSettings(a);
    ImGui::Spacing();
    InfoBox(TR("Очистка швидка, але після неї ПК може на мить сповільнитися. Пам'ять гри не чіпаємо."));
    EndCard();

    ImGui::SameLine();
    BeginCard("ramex", ImVec2(half, S(320)));
    SectionTitle(TR("Винятки"));
    HelpText(TR("Пам'ять цих програм не очищається."));
    ImGui::SetNextItemWidth(-S(110));
    bool enter = ImGui::InputTextWithHint("##newex", "program.exe", a.ramNewExclude, sizeof(a.ramNewExclude),
                                          ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if ((ImGui::Button(TR("Додати"), ImVec2(-1, 0)) || enter) && a.ramNewExclude[0]) {
        a.ramExclude.push_back(a.ramNewExclude);
        a.ramNewExclude[0] = 0;
        SaveSettings(a);
    }
    ImGui::BeginChild("exlist", ImVec2(0, 0));
    for (size_t i = 0; i < a.ramExclude.size(); ++i) {
        ImGui::PushID((int)i);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(a.ramExclude[i].c_str());
        ImGui::SameLine(ImGui::GetContentRegionMax().x - S(30));
        if (ImGui::SmallButton("x")) {
            a.ramExclude.erase(a.ramExclude.begin() + i);
            SaveSettings(a);
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    EndCard();
}

static void PageNetUi(App& a) {
    Title(TR("Тест мережі"),
          TR("Пінг, джитер і втрати до кількох серверів одночасно. Адреса — ICMP-пінг, адреса:порт — TCP-пінг "
          "(для серверів, що не відповідають на звичайний пінг)."));
    bool running = a.netTask.running;
    BeginCard("nctl", ImVec2(0, 0));
    ImGui::BeginDisabled(running);
    ImGui::SetNextItemWidth(-S(330));
    ImGui::InputTextWithHint("##targets", "1.1.1.1 8.8.8.8 server.com:443", a.targets, sizeof(a.targets));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(S(160));
    ImGui::SliderInt("##count", &a.pingCount, 5, 200, TR("%d запитів"));
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (!running) {
        if (AccentButton(TR("Старт"), ImVec2(-1, 0))) StartPing(a);
    } else {
        if (AccentButton(TR("Стоп"), ImVec2(-1, 0), kBad)) a.netTask.cancel = true;
    }
    ImGui::TextColored(kMuted, TR("Швидкий вибір:"));
    ImGui::SameLine();
    ImGui::BeginDisabled(running);
    if (ImGui::SmallButton(TR("Сервери Fortnite"))) StartFortnitePing(a);
    ImGui::SameLine();
    if (ImGui::SmallButton("DNS")) snprintf(a.targets, sizeof(a.targets), "1.1.1.1 8.8.8.8 9.9.9.9");
    ImGui::SameLine();
    if (ImGui::SmallButton("Epic Games")) snprintf(a.targets, sizeof(a.targets), "epicgames.com:443 fortnite.com:443");
    ImGui::SameLine();
    if (ImGui::SmallButton("Discord")) snprintf(a.targets, sizeof(a.targets), "discord.com:443 gateway.discord.gg:443");
    ImGui::EndDisabled();
    EndCard();

    ImGui::Spacing();
    bool empty;
    {
        std::lock_guard<std::mutex> l(a.netMutex);
        empty = a.live.empty();
    }
    if (empty) {
        HelpText(TR("Результати з'являться тут."));
        return;
    }
    BeginCard("ntable", ImVec2(0, 0));
    DrawPingTable(a);
    HelpText(TR("Пінг у мс. Зелена крапка — найкращий сервер (пінг + 2×джитер + штраф за втрати)."));
    EndCard();
}

// ---------------------------------------------------------------------------
// DNS
// ---------------------------------------------------------------------------

static void RefreshDnsInfo(App& a, bool force = false) {
    if (!force && ImGui::GetTime() - a.dnsInfoTime < 3.0) return;
    a.dnsCurrent = dns::CurrentProvider();
    auto cur = dns::CurrentServers();
    a.dnsCurrentText.clear();
    for (auto& c : cur) a.dnsCurrentText += (a.dnsCurrentText.empty() ? "" : " / ") + c;
    a.dnsChanged = dns::IsChanged();
    a.dnsInfoTime = ImGui::GetTime();
}

static void StartDnsTest(App& a) {
    if (a.dnsTask.running) return;
    RefreshDnsInfo(a, true);
    {
        std::lock_guard<std::mutex> l(a.dnsMutex);
        a.dnsRows.clear();
        const auto& ps = dns::Providers();
        for (int i = 0; i < (int)ps.size(); ++i) {
            DnsRow r;
            r.provider = i;
            r.name = ps[i].name;
            r.note = TR(ps[i].note);
            r.servers = std::string(ps[i].v4[0]) + " / " + ps[i].v4[1];
            r.ip = ps[i].v4[0];
            a.dnsRows.push_back(r);
        }
        // DNS від провайдера, якщо зараз стоїть не один із відомих
        auto cur = dns::CurrentServers();
        if (a.dnsCurrent < 0 && !cur.empty()) {
            DnsRow r;
            r.name = TR("Провайдер / роутер");
            r.note = TR("DNS, який зараз видає твоя мережа");
            r.servers = a.dnsCurrentText;
            r.ip = cur[0];
            a.dnsRows.push_back(r);
        }
    }
    a.dnsTested = true;
    a.dnsTask.Start([&a] {
        size_t n;
        std::vector<std::string> ips;
        {
            std::lock_guard<std::mutex> l(a.dnsMutex);
            n = a.dnsRows.size();
            for (auto& r : a.dnsRows) ips.push_back(r.ip);
        }
        lb::Log(TR("Тест DNS: %d серверів"), (int)n);
        a.dnsIntercepted = dns::InterceptionDetected();
        if (a.dnsIntercepted) lb::Log(TR("[!] DNS-запити перехоплюються мережею — результати тесту недостовірні"));
        std::vector<std::thread> w;
        for (size_t i = 0; i < n; ++i)
            w.emplace_back([&a, i, ip = ips[i]] {
                dns::Result r = dns::Measure(ip, 16, &a.dnsTask.cancel, [&a, i](double ms) {
                    std::lock_guard<std::mutex> l(a.dnsMutex);
                    a.dnsRows[i].samples.push_back((float)ms);
                });
                std::lock_guard<std::mutex> l(a.dnsMutex);
                a.dnsRows[i].res = r;
                a.dnsRows[i].done = true;
            });
        for (auto& t : w) t.join();
        std::lock_guard<std::mutex> l(a.dnsMutex);
        int best = -1;
        for (int i = 0; i < (int)a.dnsRows.size(); ++i)
            if (a.dnsRows[i].res.avg >= 0 && (best < 0 || a.dnsRows[i].res.avg < a.dnsRows[best].res.avg)) best = i;
        if (best >= 0) lb::Log(TR("Найшвидший DNS: %s (%.0f мс)"), a.dnsRows[best].name.c_str(), a.dnsRows[best].res.avg);
    });
}

static double RowAvg(const DnsRow& r) {
    if (r.done) return r.res.avg;
    // Живе значення під час тесту
    double sum = 0;
    int ok = 0;
    for (float s : r.samples)
        if (s >= 0) sum += s, ++ok;
    return ok ? sum / ok : -1;
}

static void PageDnsUi(App& a) {
    Title("DNS", TR("Вибір найшвидшого DNS-сервера. Програма надсилає справжні DNS-запити і міряє час відповіді."));
    RefreshDnsInfo(a);
    if (!a.dnsTested && !a.dnsTask.running) StartDnsTest(a);

    BeginCard("dnscur", ImVec2(0, 0));
    ImGui::TextColored(kMuted, TR("Зараз:"));
    ImGui::SameLine();
    const auto& ps = dns::Providers();
    if (a.dnsCurrent >= 0) {
        ImGui::PushFont(g_fontBold);
        ImGui::TextUnformatted(ps[a.dnsCurrent].name);
        ImGui::PopFont();
        ImGui::SameLine();
    }
    ImGui::TextColored(kMuted, "%s", a.dnsCurrentText.empty() ? TR("немає активного підключення") : a.dnsCurrentText.c_str());
    ImGui::Spacing();
    ImGui::BeginDisabled(a.dnsTask.running);
    if (AccentButton(a.dnsTask.running ? TR("Перевіряю...") : TR("Перевірити ще раз"), ImVec2(S(200), S(36)))) StartDnsTest(a);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(a.tweakTask.running);
    if (ImGui::Button(a.dnsChanged ? TR("Повернути як було") : TR("Автоматично (від провайдера)"), ImVec2(S(260), S(36))))
        RunTweakJob(a, "dns", [&a] {
            dns::Restore();
            a.dnsInfoTime = -1e9;
        });
    ImGui::EndDisabled();
    HelpText(TR("DNS впливає на швидкість відкриття сайтів, входу в лаунчер і підключення до матчу, але не на пінг "
             "у самій грі."));
    EndCard();
    ImGui::Spacing();
    if (a.dnsIntercepted) {
        InfoBox(TR("Твоя мережа перехоплює DNS-запити (так роблять деякі провайдери, роутери або антивіруси): відповідь "
                "приходить навіть з адреси, де DNS-сервера немає. Через це цифри нижче недостовірні, а зміна DNS у "
                "Windows може нічого не дати. Перевір налаштування роутера/антивіруса або спитай провайдера."),
                kWarn);
        ImGui::Spacing();
    }

    // Сортування: найшвидші зверху (після завершення тесту)
    std::lock_guard<std::mutex> l(a.dnsMutex);
    std::vector<int> order(a.dnsRows.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = (int)i;
    bool allDone = !a.dnsTask.running;
    if (allDone)
        std::stable_sort(order.begin(), order.end(), [&](int x, int y) {
            double ax = a.dnsRows[x].res.avg, ay = a.dnsRows[y].res.avg;
            if (ax < 0) return false;
            if (ay < 0) return true;
            return ax < ay;
        });
    int fastest = -1;
    for (int i : order)
        if (RowAvg(a.dnsRows[i]) >= 0 && (fastest < 0 || RowAvg(a.dnsRows[i]) < RowAvg(a.dnsRows[fastest]))) fastest = i;
    if (a.dnsIntercepted) fastest = -1;  // при перехопленні "найшвидший" був би вигадкою

    BeginCard("dnslist", ImVec2(0, 0));
    int rank = 0;
    for (int i : order) {
        const DnsRow& r = a.dnsRows[i];
        ++rank;
        ImGui::PushID(i);
        if (rank > 1) ImGui::Separator();
        float rowY = ImGui::GetCursorPosY();
        // Номер
        ImVec2 p = ImGui::GetCursorScreenPos();
        float box = S(34);
        ImGui::GetWindowDrawList()->AddRect(p, ImVec2(p.x + box, p.y + box), ImGui::GetColorU32(Fade(kText, 0.15f)),
                                            S(8));
        char num[8];
        snprintf(num, sizeof(num), "%d", rank);
        ImVec2 ts = ImGui::CalcTextSize(num);
        ImGui::GetWindowDrawList()->AddText(ImVec2(p.x + (box - ts.x) / 2, p.y + (box - ts.y) / 2),
                                            ImGui::GetColorU32(kText), num);
        ImGui::Dummy(ImVec2(box, box));
        ImGui::SameLine(0, S(14));
        // Назва, адреси, примітка
        ImGui::BeginGroup();
        ImGui::PushFont(g_fontBold);
        ImGui::TextUnformatted(TR(r.name.c_str()));
        ImGui::PopFont();
        ImGui::SameLine();
        ImGui::TextColored(kMuted, "%s", r.servers.c_str());
        bool isCurrent = (r.provider >= 0 && r.provider == a.dnsCurrent) || (r.provider < 0 && a.dnsCurrent < 0);
        if (isCurrent) {
            ImGui::SameLine();
            Pill(TR("поточний"), kText);
        }
        if (i == fastest && allDone) {
            ImGui::SameLine();
            Pill(TR("найшвидший"), kGood);
        }
        ImGui::TextColored(kMuted, "%s", TR(r.note.c_str()));
        ImGui::EndGroup();

        // Відгук і кнопка — праворуч
        float right = ImGui::GetContentRegionMax().x;
        ImGui::SameLine(right - S(330));
        ImGui::SetCursorPosY(rowY + S(6));
        double avg = RowAvg(r);
        ImGui::TextColored(kMuted, TR("Середній відгук"));
        ImGui::SameLine();
        if (avg >= 0) {
            ImVec4 c = avg < 20 ? kGood : (avg < 60 ? kWarn : kBad);
            Dot(c);
            ImGui::PushFont(g_fontBold);
            ImGui::Text(TR("%.0f мс"), avg);
            ImGui::PopFont();
        } else if (r.done) {
            Dot(kBad);
            ImGui::TextColored(kBad, TR("немає відповіді"));
        } else {
            ImGui::TextColored(kMuted, "...");
        }
        if (r.provider >= 0) {
            ImGui::SameLine(right - S(120));
            ImGui::SetCursorPosY(rowY);
            ImGui::BeginDisabled(a.tweakTask.running || isCurrent);
            bool fast = i == fastest && allDone;
            int pi = r.provider;
            bool clicked = fast ? AccentButton(isCurrent ? TR("Вибрано") : TR("Найшвидший"), ImVec2(S(120), S(36)), kBad)
                                : ImGui::Button(isCurrent ? TR("Вибрано") : TR("Вибрати"), ImVec2(S(120), S(36)));
            if (clicked)
                RunTweakJob(a, "dns", [&a, pi] {
                    dns::Apply(dns::Providers()[pi]);
                    a.dnsInfoTime = -1e9;
                });
            ImGui::EndDisabled();
        }
        ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), rowY + S(46)));
        ImGui::PopID();
    }
    EndCard();
    HelpText(TR("Порада: різниця в кілька мілісекунд майже непомітна. Обирай стабільний сервер без втрат; "
             "AdGuard блокує рекламу, Quad9 і Comodo — шкідливі сайти."));
}

static void PageGameUi(App& a) {
    Title(TR("Режим гри"),
          TR("Чекає на запуск гри, тримає Timer Resolution, ставить High-пріоритет і вимикає EcoQoS (якщо гра без "
          "захисту античитом), за потреби очищає ОЗУ."));
    bool on = a.gameTask.running;
    DWORD pid = a.gamePid;
    BeginCard("gcfg", ImVec2(0, 0));
    ImGui::BeginDisabled(on);
    ImGui::TextUnformatted(TR("exe гри"));
    ImGui::SetNextItemWidth(S(360));
    ImGui::InputTextWithHint("##gexe", "FortniteClient-Win64-Shipping.exe", a.gameExe, sizeof(a.gameExe));
    ImGui::SameLine();
#if KB_IS_SALE
    if (ImGui::Button(game::DisplayName().c_str())) snprintf(a.gameExe, sizeof(a.gameExe), "%s", game::ExeList().c_str());
#else
    if (ImGui::Button("Fortnite")) snprintf(a.gameExe, sizeof(a.gameExe), "%s", fn::kExe);
#endif
    ImGui::TextUnformatted("Timer Resolution");
    ImGui::SetNextItemWidth(S(360));
    ImGui::SliderFloat("##gres", &a.gameRes, 0.5f, 2.0f, TR("%.3f мс"));
    ImGui::EndDisabled();
    if (ImGui::Checkbox(TR("Згортати KairoBoost, коли гра запущена"), &a.minimizeOnGame)) SaveSettings(a);
    ImGui::Spacing();
    if (!on) {
        if (AccentButton(TR("Запустити режим гри"), ImVec2(S(260), S(48)))) StartGameMode(a);
    } else {
        if (AccentButton(TR("Зупинити"), ImVec2(S(260), S(48)), kBad)) StopGameMode(a);
    }
    EndCard();

    ImGui::Spacing();
    BeginCard("gstate", ImVec2(0, 0));
    ImGui::PushFont(g_fontTitle);
    if (!on) {
        Dot(kMuted);
        ImGui::TextColored(kMuted, TR("Вимкнено"));
    } else if (!pid) {
        Dot(kWarn);
        ImGui::TextColored(kWarn, TR("Чекаю на запуск %s"), a.gameExe);
    } else {
        Dot(kGood);
        ImGui::TextColored(kGood, TR("Гра запущена — буст активний"));
    }
    ImGui::PopFont();
    if (on && pid) {
        ULONG c = 0, f = 0, cur = 0;
        lb::TimerQuery(c, f, cur);
        ImGui::Text(TR("PID %lu  ·  таймер %.3f мс"), pid, cur / 10000.0);
    }
    ImGui::Spacing();
    InfoBox(TR("Fortnite захищений EasyAntiCheat, тому змінити йому пріоритет «на льоту» не можна. Для цього увімкни "
            "твік «Високий пріоритет CPU для Fortnite» на сторінці Fortnite — Windows сама запускатиме гру з "
            "високим пріоритетом."));
    EndCard();
}

// ---------------------------------------------------------------------------
// Тест FPS «до/після»
// ---------------------------------------------------------------------------

enum BenchPhase { BenchIdle, BenchWaitGame, BenchCountdown, BenchA, BenchSwitch, BenchB, BenchDone, BenchError };
static const int kBenchSecs[] = {30, 60, 90};
static const char* kBenchSecsNames[] = {"30 с", "60 с", "90 с"};

static void BenchBeep(int n) {
    for (int i = 0; i < n; ++i) {
        Beep(1046, 120);
        if (i + 1 < n) Sleep(80);
    }
}

static void StartBench(App& a) {
    if (a.benchTask.running) return;
    std::string exe = a.gameExe;
    int secs = kBenchSecs[std::clamp(a.benchSecIdx, 0, 2)];
    {
        std::lock_guard<std::mutex> l(a.benchMutex);
        a.benchErr.clear();
    }
    a.benchProgress = 0;
    a.benchTask.Start([&a, exe, secs] {
        bool wasBoost = a.gameTask.running;
        auto stopped = [&a] { return (bool)a.benchTask.cancel; };
        auto finish = [&a, wasBoost](int phase, const std::string& err) {
            fps::Stop();
            if (!err.empty()) {
                std::lock_guard<std::mutex> l(a.benchMutex);
                a.benchErr = err;
                lb::Log("[!] %s", TR(err.c_str()));
            }
            if (wasBoost && !a.gameTask.running) a.benchWantBoost = true;  // повертаємо БУСТ, як було
            a.benchPhase = phase;
        };
        // Чекає sec секунд, оновлюючи прогрес; false — тест скасовано або гру закрито
        DWORD pid = 0;
        auto wait = [&](double sec, int phase) {
            a.benchPhase = phase;
            double t0 = lb::NowMs();
            int n = 0;
            while (!stopped()) {
                double el = (lb::NowMs() - t0) / 1000.0;
                if (el >= sec) return true;
                a.benchProgress = (float)(el / sec);
                a.benchSecLeft = (int)std::ceil(sec - el);
                a.benchLive = (float)fps::LiveFps();
                if (++n % 10 == 0 && lb::FindProcess(exe) != pid) return false;
                Sleep(100);
            }
            return false;
        };

        a.benchPhase = BenchWaitGame;
        while (!stopped() && !(pid = lb::FindProcess(exe))) Sleep(500);
        if (stopped()) return finish(BenchIdle, "");
        std::string err;
        if (!fps::Start(pid, err)) return finish(BenchError, err);
        lb::Log(TR("Тест FPS: через 10 с починаю запис (спершу без БУСТу)"));
        if (!wait(10, BenchCountdown)) return finish(stopped() ? BenchIdle : BenchError, stopped() ? "" : "Гру закрито під час тесту.");

        // 1. Без БУСТу: вимикаємо режим гри і повертаємо грі звичайний пріоритет
        if (a.gameTask.running) {
            a.gameStop = true;
            for (int i = 0; i < 100 && a.gameTask.running; ++i) Sleep(50);
        }
        if (HANDLE h = OpenProcess(PROCESS_SET_INFORMATION, FALSE, pid)) {
            SetPriorityClass(h, NORMAL_PRIORITY_CLASS);
            CloseHandle(h);
        }
        if (fps::Take().empty())
            return finish(BenchError, "Не бачу кадрів гри. Переконайся, що гра відкрита на весь екран і не згорнута, і спробуй ще раз.");
        BenchBeep(1);
        if (!wait(secs, BenchA)) return finish(stopped() ? BenchIdle : BenchError, stopped() ? "" : "Гру закрито під час тесту.");
        std::vector<float> ftA = fps::Take();

        // 2. Вмикаємо БУСТ і даємо кілька секунд, щоб усе застосувалося
        BenchBeep(2);
        a.benchWantBoost = true;
        if (!wait(6, BenchSwitch)) return finish(stopped() ? BenchIdle : BenchError, stopped() ? "" : "Гру закрито під час тесту.");
        fps::Take();
        if (!wait(secs, BenchB)) return finish(stopped() ? BenchIdle : BenchError, stopped() ? "" : "Гру закрито під час тесту.");
        std::vector<float> ftB = fps::Take();
        fps::Stop();

        fps::Stats sa = fps::Analyze(ftA), sb = fps::Analyze(ftB);
        if (sa.frames < 50 || sb.frames < 50) return finish(BenchError, "Замало кадрів для порівняння. Спробуй ще раз, не згортаючи гру.");
        {
            std::lock_guard<std::mutex> l(a.benchMutex);
            a.benchA = sa;
            a.benchB = sb;
            a.benchFtA = ftA;
            a.benchFtB = ftB;
            a.benchHasResult = true;
        }
        lb::Log(TR("Тест FPS: середній %.0f → %.0f, 1%% low %.0f → %.0f"), sa.avgFps, sb.avgFps, sa.low1, sb.low1);
        BenchBeep(3);
        a.benchNotify = true;
        a.benchPhase = BenchDone;
    });
}

// Часи кадрів, стиснуті до n точок (у кожній — найдовший кадр, щоб фризи було видно)
static std::vector<float> Squeeze(const std::vector<float>& v, int n) {
    std::vector<float> out;
    if (v.empty()) return out;
    int step = std::max(1, (int)v.size() / n);
    for (size_t i = 0; i < v.size(); i += step) {
        float m = 0;
        for (size_t j = i; j < std::min(v.size(), i + step); ++j) m = std::max(m, v[j]);
        out.push_back(m);
    }
    return out;
}

static void DeltaText(double before, double after, bool lowerBetter, const char* fmt) {
    double d = before > 0 ? (after - before) / before * 100.0 : 0;
    bool good = lowerBetter ? d < -2 : d > 2, bad = lowerBetter ? d > 2 : d < -2;
    ImVec4 c = good ? kGood : (bad ? kBad : kMuted);
    (void)fmt;
    if (std::fabs(d) < 0.5)
        ImGui::TextColored(c, "%s", TR("без змін"));
    else
        ImGui::TextColored(c, "%+.0f%%", d);
}

static void PageBenchUi(App& a) {
    Title(TR("Тест FPS"),
          TR("Чесне порівняння: програма записує FPS у твоїй грі спершу без БУСТу, потім з БУСТом, і показує різницю. "
             "Нічого не впроваджує в гру — читає лише системні події Windows, тож це безпечно для античитів."));
    int phase = a.benchPhase;
    bool running = a.benchTask.running;

    BeginCard("bench", ImVec2(0, 0));
    SectionTitle(TR("Як провести тест"));
    HelpText(TR("1. Запусти гру і зайди туди, де картинка не дуже змінюється: тренування, творчий режим, порожня карта."));
    HelpText(TR("2. Натисни «Почати тест» і повернись у гру. Через 10 с почнеться запис."));
    HelpText(TR("3. Залишайся в тій самій сцені весь час. Один сигнал — запис без БУСТу, два — увімкнено БУСТ, три — готово."));
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(TR("Гра:"));
    ImGui::SameLine();
    ImGui::TextColored(kAccent, "%s", KB_ED(std::string("Fortnite"), game::DisplayName()).c_str());
    ImGui::SameLine(0, S(24));
    ImGui::TextUnformatted(TR("Кожен запис:"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(S(90));
    ImGui::BeginDisabled(running);
    if (ImGui::Combo("##bsec", &a.benchSecIdx, TrList(kBenchSecsNames, 3).data(), 3)) SaveSettings(a);
    ImGui::EndDisabled();
    ImGui::Spacing();
    if (!running) {
        if (AccentButton(TR("Почати тест"), ImVec2(S(220), S(44)))) StartBench(a);
    } else {
        if (AccentButton(TR("Скасувати"), ImVec2(S(220), S(44)), kBad)) a.benchTask.cancel = true;
        ImGui::SameLine();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (S(44) - ImGui::GetTextLineHeight()) * 0.5f);
        char st[256] = "";
        int left = a.benchSecLeft;
        float live = a.benchLive;
        switch (phase) {
            case BenchWaitGame: snprintf(st, sizeof(st), TR("  Чекаю на запуск %s..."), a.gameExe); break;
            case BenchCountdown: snprintf(st, sizeof(st), TR("  Повертайся в гру — запис через %d с"), left); break;
            case BenchA: snprintf(st, sizeof(st), TR("  Запис без БУСТу: %d с · %.0f FPS"), left, live); break;
            case BenchSwitch: snprintf(st, sizeof(st), "%s", TR("  Вмикаю БУСТ...")); break;
            case BenchB: snprintf(st, sizeof(st), TR("  Запис з БУСТом: %d с · %.0f FPS"), left, live); break;
            default: break;
        }
        ImGui::TextColored(phase == BenchA ? kWarn : kGood, "%s", st);
        if (phase == BenchA || phase == BenchB || phase == BenchCountdown) {
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, phase == BenchA ? kWarn : kGood);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, kPanel2);
            ImGui::ProgressBar(a.benchProgress, ImVec2(-1, S(6)), "");
            ImGui::PopStyleColor(2);
        }
    }
    {
        std::lock_guard<std::mutex> l(a.benchMutex);
        if (!a.benchErr.empty() && phase == BenchError) {
            ImGui::Spacing();
            InfoBox(TR(a.benchErr.c_str()), kBad);
        }
    }
    EndCard();

    std::lock_guard<std::mutex> l(a.benchMutex);
    if (!a.benchHasResult) return;
    const fps::Stats &A = a.benchA, &B = a.benchB;
    ImGui::Spacing();
    BeginCard("benchres", ImVec2(0, 0));
    ImGui::PushFont(g_fontTitle);
    ImGui::TextColored(kAccent, "KAIRO");
    ImGui::SameLine(0, S(4));
    ImGui::TextUnformatted(TR("BOOST · тест FPS"));
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + S(4));
    ImGui::TextColored(kMuted, "  %s", KB_ED(std::string("Fortnite"), game::DisplayName()).c_str());

    // Головні цифри: плавність важливіша за середній FPS
    float avail = ImGui::GetContentRegionAvail().x, sp = ImGui::GetStyle().ItemSpacing.x;
    float w = (avail - sp * 2) / 3;
    auto big = [&](const char* id, const char* label, double before, double after, bool lowerBetter, const char* unit) {
        BeginCard(id, ImVec2(w, S(112)));
        ImGui::TextColored(kMuted, "%s", label);
        double d = before > 0 ? (after - before) / before * 100.0 : 0;
        bool good = lowerBetter ? d < -2 : d > 2, bad = lowerBetter ? d > 2 : d < -2;
        ImGui::PushFont(g_fontBig);
        if (std::fabs(d) < 0.5)
            ImGui::TextColored(kMuted, "%s", TR("без змін"));
        else
            ImGui::TextColored(good ? kGood : (bad ? kBad : kMuted), "%+.0f%%", d);
        ImGui::PopFont();
        ImGui::TextColored(kMuted, unit, before, after);
        EndCard();
    };
    big("b1", TR("1% low (просідання)"), A.low1, B.low1, false, TR("%.0f → %.0f FPS"));
    ImGui::SameLine();
    big("b2", TR("Фризи"), A.stutters, B.stutters, true, TR("%.1f → %.1f за хвилину"));
    ImGui::SameLine();
    big("b3", TR("Середній FPS"), A.avgFps, B.avgFps, false, TR("%.0f → %.0f FPS"));

    ImGui::Spacing();
    if (ImGui::BeginTable("bt", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn(TR("Показник"), 0, 2.2f);
        ImGui::TableSetupColumn(TR("Без БУСТу"), 0, 1);
        ImGui::TableSetupColumn(TR("З БУСТом"), 0, 1);
        ImGui::TableSetupColumn(TR("Різниця"), 0, 1);
        ImGui::TableHeadersRow();
        auto row = [&](const char* name, double x, double y, bool lowerBetter, const char* fmt) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(name);
            ImGui::TableNextColumn();
            ImGui::Text(fmt, x);
            ImGui::TableNextColumn();
            ImGui::Text(fmt, y);
            ImGui::TableNextColumn();
            DeltaText(x, y, lowerBetter, fmt);
        };
        row(TR("Середній FPS"), A.avgFps, B.avgFps, false, "%.0f");
        row("1% low", A.low1, B.low1, false, "%.0f");
        row("0.1% low", A.low01, B.low01, false, "%.0f");
        row(TR("Фризів за хвилину"), A.stutters, B.stutters, true, "%.1f");
        row(TR("Рівних кадрів, %"), A.stabilityPct, B.stabilityPct, false, "%.0f");
        ImGui::EndTable();
    }

    // Графіки часу кадру: що нижче й рівніше — то плавніше
    ImGui::Spacing();
    ImGui::TextColored(kMuted, "%s", TR("Час кадру (мс): нижче й рівніше — плавніше. Піки — фризи."));
    float maxMs = 0;
    for (float f : a.benchFtA) maxMs = std::max(maxMs, f);
    for (float f : a.benchFtB) maxMs = std::max(maxMs, f);
    maxMs = std::min(maxMs * 1.1f, 100.f);
    std::vector<float> ga = Squeeze(a.benchFtA, 400), gb = Squeeze(a.benchFtB, 400);
    float gw = (ImGui::GetContentRegionAvail().x - sp) / 2;
    float gx = ImGui::GetCursorPosX();
    Dot(kWarn);
    ImGui::TextUnformatted(TR("Без БУСТу"));
    ImGui::SameLine(gx + gw + sp);
    Dot(kGood);
    ImGui::TextUnformatted(TR("З БУСТом"));
    ImGui::PushStyleColor(ImGuiCol_PlotLines, kWarn);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, kPanel2);
    ImGui::PlotLines("##ga", ga.data(), (int)ga.size(), 0, nullptr, 0, maxMs, ImVec2(gw, S(110)));
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_PlotLines, kGood);
    ImGui::PlotLines("##gb", gb.data(), (int)gb.size(), 0, nullptr, 0, maxMs, ImVec2(gw, S(110)));
    ImGui::PopStyleColor(2);

    double d1 = A.low1 > 0 ? (B.low1 - A.low1) / A.low1 * 100 : 0;
    if (std::fabs(d1) < 3 && std::fabs(A.stutters - B.stutters) < 1)
        HelpText(TR("Різниця в межах похибки — схоже, твій ПК уже добре налаштований. Спробуй порадник: він покаже, що ще можна покращити."));
    EndCard();
    a.benchCardMin = ImGui::GetItemRectMin();
    a.benchCardMax = ImGui::GetItemRectMax();
    ImGui::Spacing();
    if (FitButton(TR("Скопіювати результат як картинку"), ImVec2(S(300), S(38)))) a.benchCopyReq = true;
#if KB_IS_SALE
    if (lic::Get().keyTier == lic::None && !ShopUrl().empty()) {
        ImGui::SameLine();
        if (AccentButton(TR("Сподобалось? Купити ключ"), ImVec2(S(260), S(38)), kFortnite)) OpenShop();
    }
#endif
    if (a.benchCopiedTime > 0 && lb::NowMs() - a.benchCopiedTime < 2500) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(kGood, "%s", TR("Скопійовано — встав у Telegram чи Discord (Ctrl+V)"));
    }
}

// ---------------------------------------------------------------------------
// Фонові програми
// ---------------------------------------------------------------------------

static bool BgSelected(const App& a, const std::string& exe) {
    std::string e = lb::ToLower(exe);
    for (auto& x : a.bgClose)
        if (lb::ToLower(x) == e) return true;
    return false;
}

static void RefreshBg(App& a) {
    a.bgTask.Start([&a] {
        auto list = bg::List();
        std::lock_guard<std::mutex> l(a.bgMutex);
        a.bgList = list;
        a.bgListed = true;
    });
}

static void CloseBgNow(App& a, std::vector<std::string> list) {
    if (list.empty() || a.bgTask.running) return;
    a.bgTask.Start([&a, list] {
        int n = bg::Close(list);
        lb::Log(TR("Фонові програми: закрито %d"), n);
        auto fresh = bg::List();
        std::lock_guard<std::mutex> l(a.bgMutex);
        a.bgList = fresh;
    });
}

static void PageAppsUi(App& a) {
    Title(TR("Фонові програми"),
          TR("Браузер, торенти й синхронізація файлів забирають пам'ять, процесор та інтернет прямо під час гри. "
             "Обери, що закривати, — і БУСТ закриватиме це сам, щойно запуститься гра."));
    if (!a.bgListed && !a.bgTask.running) RefreshBg(a);

    BeginCard("bgauto", ImVec2(0, 0));
    if (Toggle("##bgauto", a.bgAuto, false)) {
        a.bgAuto = !a.bgAuto;
        SaveSettings(a);
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::Text(TR("Закривати вибрані програми, коли запускається гра (БУСТ) — вибрано: %d"), (int)a.bgClose.size());
    EndCard();
    ImGui::Spacing();

    BeginCard("bglist", ImVec2(0, 0));
    SectionTitle(TR("Що зараз працює"));
    ImGui::SameLine(ImGui::GetContentRegionMax().x - S(350));
    ImGui::BeginDisabled(a.bgTask.running);
    if (FitButton(a.bgTask.running ? TR("Зачекай...") : TR("Оновити список"), ImVec2(S(140), S(34)))) RefreshBg(a);
    ImGui::SameLine();
    std::vector<std::string> sel;
    {
        std::lock_guard<std::mutex> l(a.bgMutex);
        for (auto& x : a.bgList)
            if (BgSelected(a, x.exe)) sel.push_back(x.exe);
    }
    ImGui::BeginDisabled(sel.empty());
    if (AccentButton(TR("Закрити вибрані"), ImVec2(S(200), S(34)), kBad)) CloseBgNow(a, sel);
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::Spacing();

    std::lock_guard<std::mutex> l(a.bgMutex);
    if (!a.bgListed) {
        ImGui::TextColored(kMuted, "%s", TR("Дивлюся, що працює..."));
    } else if (a.bgList.empty()) {
        ImGui::TextColored(kGood, "%s", TR("Зайвих програм не видно — усе чисто."));
    } else if (ImGui::BeginTable("bgt", 5, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("##c", ImGuiTableColumnFlags_WidthFixed, S(34));
        ImGui::TableSetupColumn(TR("Програма"), 0, 2.4f);
        ImGui::TableSetupColumn(TR("Пам'ять"), 0, 0.8f);
        ImGui::TableSetupColumn(TR("Процесор"), 0, 0.8f);
        ImGui::TableSetupColumn(TR("Чому закрити"), 0, 3.2f);
        ImGui::TableHeadersRow();
        double totalMem = 0;
        for (size_t i = 0; i < a.bgList.size(); ++i) {
            const bg::App& x = a.bgList[i];
            ImGui::PushID((int)i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            bool on = BgSelected(a, x.exe);
            if (ImGui::Checkbox("##on", &on)) {
                std::string e = lb::ToLower(x.exe);
                a.bgClose.erase(std::remove_if(a.bgClose.begin(), a.bgClose.end(), [&](const std::string& s) { return lb::ToLower(s) == e; }),
                                a.bgClose.end());
                if (on) a.bgClose.push_back(x.exe);
                SaveSettings(a);
            }
            if (on) totalMem += x.memMB;
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(x.name.empty() ? x.exe.c_str() : x.name.c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s · %d", x.exe.c_str(), x.processes);
            if (x.suggested) {
                ImGui::SameLine();
                Pill(TR("можна закрити"), kGood);
            }
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            if (x.memMB >= 1024)
                ImGui::TextColored(x.memMB > 1500 ? kWarn : kText, TR("%.1f ГБ"), x.memMB / 1024.0);
            else
                ImGui::Text(TR("%.0f МБ"), x.memMB);
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(x.cpu > 5 ? kWarn : kText, "%.1f%%", x.cpu);
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(kMuted, "%s", x.hint ? TR(x.hint) : "");
            ImGui::PopID();
        }
        ImGui::EndTable();
        if (totalMem > 0) {
            ImGui::Spacing();
            ImGui::TextColored(kGood, TR("Вибрані програми займають %.1f ГБ пам'яті"), totalMem / 1024.0);
        }
    }
    ImGui::Spacing();
    InfoBox(TR("Програми спершу просимо закритися самі (браузер збереже вкладки), а ті, що не закрились, завершуємо. "
               "Незбережене в них може загубитися. Системні процеси, лаунчери ігор і античити тут не показуються й не закриваються."));
    EndCard();
}

// ---------------------------------------------------------------------------
// Оновлення програми
// ---------------------------------------------------------------------------

static void UpdateBanner(App& a) {
    std::string ver;
    {
        std::lock_guard<std::mutex> l(a.updMutex);
        if (!a.updAvail) return;
        ver = a.updInfo.version;
    }
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Fade(kAccent, 0.12f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, S(8));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(14), S(10)));
    ImGui::BeginChild("upd", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kAccent, TR("Доступна нова версія %s (у тебе %s)"), ver.c_str(), upd::Version());
    ImGui::SameLine(ImGui::GetContentRegionMax().x - S(170) - S(44));  // правіше — шестерня налаштувань
    if (a.updBusy) {
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, kAccent);
        ImGui::ProgressBar(a.updProgress, ImVec2(S(170), S(30)), TR("Завантажую..."));
        ImGui::PopStyleColor();
    } else if (AccentButton(TR("Оновити"), ImVec2(S(170), S(30)))) {
        a.updBusy = true;
        a.updProgress = 0;
        std::thread([&a] {
            upd::Info info;
            {
                std::lock_guard<std::mutex> l(a.updMutex);
                info = a.updInfo;
                a.updErr.clear();
            }
            std::string err;
            if (upd::Install(info, err, &a.updProgress)) {
                lb::Log(TR("Оновлення встановлено — перезапускаю програму"));
                a.updRestart = true;
            } else {
                std::lock_guard<std::mutex> l(a.updMutex);
                a.updErr = err;
                lb::Log("[!] %s", TR(err.c_str()));
            }
            a.updBusy = false;
        }).detach();
    }
    {
        std::lock_guard<std::mutex> l(a.updMutex);
        if (!a.updErr.empty()) ImGui::TextColored(kBad, "%s", TR(a.updErr.c_str()));
    }
    HelpText(TR("Оновлення перевірене цифровим підписом. Налаштування й ліцензія збережуться."));
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    ImGui::Spacing();
}

static void PageInfoUi(App&) {
    Title(TR("Як це працює"));
    BeginCard("info", ImVec2(0, 0));
    ImGui::PushFont(g_fontTitle);
    ImGui::TextColored(kAccent, TR("Чесно про пінг"));
    ImGui::PopFont();
    ImGui::TextWrapped("%s%s",
        KB_ED(TR("Сервіси на кшталт ExitLag зменшують пінг,"), TR("Ігрові VPN-сервіси зменшують пінг,")), TR(" пускаючи трафік гри через свої сервери по всьому світу "
        "(кращий маршрут + дублювання пакетів). Без такої мережі серверів жодна програма на твоєму ПК не змінить "
        "маршрут пакетів в інтернеті. Тому KairoBoost не обіцяє «-50 пінгу», а робить те, що реально можна "
        "зробити локально: стабільніший FPS, менша затримка вводу, пріоритет трафіку гри у твоїй мережі і вибір "
        "найкращого регіону."));
    ImGui::Spacing();
    ImGui::PushFont(g_fontTitle);
    ImGui::TextColored(kAccent2, TR("Що реально робить KairoBoost"));
    ImGui::PopFont();
    const char* items[] = {
        TR("Timer Resolution — точніші таймери Windows: стабільніший frametime, менша затримка вводу."),
        TR("Твіки Windows — пріоритети для ігор, схема живлення, енергозбереження мережі, ігрова панель тощо. "
        "Кожен вмикається окремо і відкочується назад."),
        KB_ED(TR("Fortnite — високий пріоритет через Windows (сумісно з EasyAntiCheat), дискретна відеокарта, налаштування "
              "FPS/VSync/режиму продуктивності, пінг до регіонів Epic."),
              TR("Будь-яка гра — високий пріоритет через Windows (сумісно з античитами), дискретна відеокарта, QoS, режим "
              "гри; для Fortnite ще й налаштування FPS/VSync/режиму продуктивності і пінг до регіонів Epic.")),
        TR("QoS DSCP 46 — пріоритет пакетів гри у твоїй мережі (Wi-Fi, роутер)."),
        TR("Очистка ОЗУ — вручну, при запуску гри, за нестачі пам'яті або за розкладом."),
    };
    for (auto* it : items) {
        Dot(kGood);
        ImGui::TextWrapped("%s", it);
    }
    ImGui::Spacing();
    ImGui::PushFont(g_fontTitle);
    ImGui::TextColored(kWarn, TR("Безпека"));
    ImGui::PopFont();
    ImGui::TextWrapped(
        TR("KairoBoost не втручається в пам'ять чи файли гри (для Fortnite — лише стандартний файл налаштувань) "
        "— тільки налаштування Windows. Усі зміни реєстру зберігаються в резервну копію; кнопка «Відкотити все» на "
        "сторінці «Твіки» повертає все як було."));
    EndCard();
}

// ---------------------------------------------------------------------------
// Ліцензія: Pro-функції, активація
// ---------------------------------------------------------------------------

static void ProFeatureList() {
    const char* items[] = {TR("Порадник — аналіз твого ПК і поради, що вмикати"),
                           TR("Очистка ОЗУ — вручну, при старті гри, за нестачі пам'яті або за розкладом"),
                           TR("DNS — тест і вибір найшвидшого сервера, захист від перехоплення"),
                           TR("Тест мережі — пінг, джитер і втрати до будь-яких серверів"),
                           TR("Fortnite — налаштування FPS і графіки та пінг до регіонів")};
    for (auto* it : items) {
        Dot(kFortnite);
        ImGui::TextWrapped("%s", it);
    }
}

static void UpsellCard(App& a, const char* title, const char* text) {
    BeginCard("upsell", ImVec2(0, 0));
    ImGui::PushFont(g_fontTitle);
    ImGui::TextColored(kFortnite, "%s", title);
    ImGui::PopFont();
    HelpText(text);
    ImGui::Spacing();
    if (AccentButton(TR("Ввести ключ"), ImVec2(S(200), S(38)), kFortnite)) {
        a.prevPage = a.page;
        a.page = PageSettings;
    }
    if (!ShopUrl().empty()) {
        ImGui::SameLine();
        if (FitButton(TR("Купити Pro"), ImVec2(S(200), S(38)))) OpenShop();
    }
    EndCard();
}

static void UpsellUi(App& a, int page) {
    const char* names[] = {"", TR("Порадник"), "", "", "", TR("Очистка ОЗУ"), TR("Тест мережі"), "DNS"};
    const char* descs[] = {"",
                           TR("Аналізує саме твій ПК — процесор, відеокарту, пам'ять, монітор, мережу — і пояснює, що "
                           "ввімкнути, а що для тебе не варто."),
                           "", "", "",
                           TR("Звільняє оперативну пам'ять і кеш, який не віддається грі: вручну, при старті гри, за нестачі "
                           "пам'яті або за розкладом."),
                           TR("Пінг, джитер і втрати до кількох серверів одночасно, з графіками і вибором найкращого."),
                           TR("Справжній тест швидкості DNS-серверів, вибір найшвидшого в один клік і перевірка, чи мережа "
                           "не перехоплює DNS.")};
    Title(names[page], descs[page]);
    UpsellCard(a, TR("Це функція KairoBoost Pro"), TR("Онови ліцензію до Pro, щоб відкрити її разом з іншими функціями:"));
    ImGui::Spacing();
    BeginCard("prolist", ImVec2(0, 0));
    SectionTitle(TR("Що входить у Pro"));
    ProFeatureList();
    EndCard();
}

static void ActivationRequiredUi(App& a) {
    Title(TR("Активуй KairoBoost"), TR("Пробний період закінчився. Введи ключ ліцензії, щоб продовжити."));
    UpsellCard(a, TR("Потрібен ключ ліцензії"),
               TR("Ключ приходить у Telegram-боті одразу після покупки. Standard — усі твіки, вибір гри, БУСТ і Timer Resolution; "
               "Pro — ще й порадник, очистка ОЗУ, DNS, тест мережі й налаштування Fortnite."));
}

// Розділ «Ліцензія» на сторінці налаштувань
static void LicenseSection(App& a) {
    lic::Status ls = lic::Get();
    BeginCard("license", ImVec2(0, 0));
    SectionTitle(TR("Ліцензія"));
    if (ls.keyTier != lic::None) {
        Dot(ls.keyTier == lic::Pro ? kFortnite : kGood);
        ImGui::Text(TR("KairoBoost %s  ·  ключ #%u"), lic::TierName(ls.keyTier), ls.serial);
    } else if (ls.trial) {
        Dot(kWarn);
        ImGui::TextColored(kWarn, TR("Пробний Pro: залишилось днів — %d"), ls.trialDaysLeft);
    } else {
        Dot(kBad);
        ImGui::TextColored(kBad, TR("Не активовано"));
    }
    if (ls.keyTier == lic::Standard && ls.trial)
        HelpText(TR("Поки діє пробний період, функції Pro теж відкриті."));
    ImGui::Spacing();
    ImGui::SetNextItemWidth(-S(170));
    bool enter = ImGui::InputTextWithHint("##key", TR("Встав ключ ліцензії (XXXXXXXX-XXXXXXXX-…)"), a.licKey, sizeof(a.licKey),
                                          ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    bool busy = a.licBusy;
    ImGui::BeginDisabled(busy);
    if ((AccentButton(busy ? TR("Перевіряю...") : TR("Активувати"), ImVec2(-1, 0), kFortnite) || enter) && !busy && a.licKey[0]) {
        a.licBusy = true;
        std::string key = a.licKey;
        // Перевірка на сервері може тривати кілька секунд — не блокуємо вікно
        std::thread([&a, key] {
            std::string err;
            bool ok = lic::Activate(key, err);
            {
                std::lock_guard<std::mutex> l(a.licMutex);
                if (ok) {
                    lic::Status ns = lic::Get();
                    lb::Log(TR("[OK] Ліцензію активовано: KairoBoost %s"), lic::TierName(ns.keyTier));
                    a.licMsg = "Активовано: KairoBoost ";
                    a.licMsgTier = lic::TierName(ns.keyTier);
                } else {
                    a.licMsg = err;
                    a.licMsgTier.clear();
                }
                a.licMsgOk = ok;
            }
            a.licChanged = ok;
            a.licBusy = false;
        }).detach();
    }
    ImGui::EndDisabled();
    if (a.licChanged.exchange(false)) {
        a.licKey[0] = 0;
        a.tweakStateTime = -1e9;
    }
    {
        std::lock_guard<std::mutex> l(a.licMutex);
        if (!a.licMsg.empty())
            ImGui::TextColored(a.licMsgOk ? kGood : kBad, "%s%s", TR(a.licMsg.c_str()), a.licMsgTier.c_str());
    }
    if (ls.keyTier != lic::None && !busy) {
        if (ImGui::SmallButton(TR("Деактивувати на цьому ПК"))) {
            lic::Deactivate();
            std::lock_guard<std::mutex> l(a.licMutex);
            a.licMsg = "Ключ видалено з цього ПК";
            a.licMsgTier.clear();
            a.licMsgOk = true;
        }
    }
    if (!ShopUrl().empty()) {
        ImGui::SameLine();
        if (ImGui::SmallButton(ls.keyTier == lic::Pro ? TR("Магазин") : TR("Купити / оновити до Pro"))) OpenShop();
    }
    EndCard();
    ImGui::Spacing();
}

// ---------------------------------------------------------------------------
// Налаштування
// ---------------------------------------------------------------------------

static ImVec4 CurrentAccent(const App& a) {
    if (a.accentIdx >= 0) return kAccents[a.accentIdx].color;
    return ImVec4(a.accentCustom[0], a.accentCustom[1], a.accentCustom[2], 1);
}

static void ApplyLook(App& a) {
    g_ui = a.uiScale;
    g_round = a.rounding;
    ApplyTheme(a.theme, CurrentAccent(a));
}

// Автозапуск через Планувальник завдань: програма потребує прав адміністратора, а звичайний
// автозапуск (ключ Run) такі програми мовчки пропускає.
static std::string TaskName() { return KB_ED("KairoBoost", "KairoBoostPro"); }

static bool AutostartEnabled() {
    std::string out = lb::RunCapture(("schtasks.exe /Query /TN " + TaskName()).c_str());
    return out.find(TaskName()) != std::string::npos;
}

static std::string XmlEscape(const std::string& v) {
    std::string r;
    for (char c : v) {
        if (c == '&') r += "&amp;";
        else if (c == '<') r += "&lt;";
        else if (c == '>') r += "&gt;";
        else r += c;
    }
    return r;
}

static bool SetAutostart(bool on) {
    if (!on) {
        lb::RunHidden(("schtasks.exe /Delete /TN " + TaskName() + " /F").c_str());
        return !AutostartEnabled();
    }
    wchar_t exeW[MAX_PATH];
    GetModuleFileNameW(nullptr, exeW, MAX_PATH);
    int n = WideCharToMultiByte(CP_UTF8, 0, exeW, -1, nullptr, 0, nullptr, nullptr);
    std::string exe(n - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, exeW, -1, &exe[0], n, nullptr, nullptr);
    std::string user = lb::GetEnv("USERDOMAIN") + "\\" + lb::GetEnv("USERNAME");
    // Без обмежень за часом і живленням (стандартні налаштування schtasks зупиняли б програму через 72 год
    // і не запускали б її на ноутбуці від батареї)
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n"
        "<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
        "  <RegistrationInfo><Description>KairoBoost — автозапуск</Description></RegistrationInfo>\n"
        "  <Triggers><LogonTrigger><Enabled>true</Enabled><UserId>" + XmlEscape(user) + "</UserId></LogonTrigger></Triggers>\n"
        "  <Principals><Principal id=\"Author\"><UserId>" + XmlEscape(user) +
        "</UserId><LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals>\n"
        "  <Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>"
        "<DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries><StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>"
        "<ExecutionTimeLimit>PT0S</ExecutionTimeLimit><StartWhenAvailable>true</StartWhenAvailable><Priority>7</Priority></Settings>\n"
        "  <Actions Context=\"Author\"><Exec><Command>" + XmlEscape(exe) + "</Command><Arguments>--tray</Arguments></Exec></Actions>\n"
        "</Task>\n";
    // Файл завдання — у UTF-16, як очікує Планувальник
    int wn = MultiByteToWideChar(CP_UTF8, 0, xml.c_str(), -1, nullptr, 0);
    std::wstring wxml(wn - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, xml.c_str(), -1, &wxml[0], wn);
    std::string file = lb::GetEnv("TEMP") + "\\kairoboost_task.xml";
    if (FILE* f = fopen(file.c_str(), "wb")) {
        unsigned char bom[2] = {0xFF, 0xFE};
        fwrite(bom, 1, 2, f);
        fwrite(wxml.data(), sizeof(wchar_t), wxml.size(), f);
        fclose(f);
    }
    lb::RunHidden(("schtasks.exe /Create /TN " + TaskName() + " /XML \"" + file + "\" /F").c_str());
    DeleteFileA(file.c_str());
    return AutostartEnabled();
}

// Рядок налаштування: назва, опис і перемикач праворуч
static bool SettingRow(const char* id, const char* label, const char* desc, bool on, bool busy = false) {
    ImGui::PushID(id);
    float right = ImGui::GetContentRegionMax().x;
    ImGui::BeginGroup();
    ImGui::PushFont(g_fontBold);
    ImGui::TextUnformatted(label);
    ImGui::PopFont();
    ImGui::PushTextWrapPos(right - S(70));
    ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
    ImGui::TextWrapped("%s", desc);
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    float y = ImGui::GetItemRectMin().y;
    ImGui::SameLine(right - S(46));
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, y + S(4)));
    ImGui::BeginDisabled(busy);
    bool clicked = Toggle("##tg", on, busy);
    ImGui::EndDisabled();
    ImGui::PopID();
    ImGui::Spacing();
    return clicked;
}

// Кнопка-варіант (вибраний — підсвічений акцентом)
static bool Choice(const char* label, bool selected, ImVec2 size = ImVec2(0, 0)) {
    ImGui::PushStyleColor(ImGuiCol_Button, selected ? Fade(kAccent, 0.22f) : kPanel2);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Fade(kAccent, selected ? 0.30f : 0.12f));
    ImGui::PushStyleColor(ImGuiCol_Text, selected ? kAccent : kText);
    bool r = ImGui::Button(label, size);
    ImGui::PopStyleColor(3);
    return r;
}

// Після зміни мови: тексти порадника генеруються під час аналізу — перераховуємо
static void RefreshAfterLanguage(App& a) {
    if (a.advStarted && !a.advTask.running) StartAnalysis(a);
}

static void PageSettingsUi(App& a) {
    Title(TR("Налаштування"), TR("Вигляд програми, автозапуск і поведінка."));
#if KB_IS_SALE
    LicenseSection(a);
#endif
    if (a.autostart < 0) a.autostart = AutostartEnabled() ? 1 : 0;
    bool changed = false;

    // --- Вигляд ---
    BeginCard("look", ImVec2(0, 0));
    SectionTitle(TR("Вигляд"));
    ImGui::TextColored(kMuted, TR("Тема"));
    const char* themes[] = {TR("Темна"), TR("Чорна (OLED)"), TR("Світла")};
    for (int i = 0; i < ThemeCount; ++i) {
        if (i) ImGui::SameLine();
        if (Choice(themes[i], a.theme == i, ImVec2(S(150), S(36)))) {
            a.theme = i;
            changed = true;
        }
    }
    ImGui::Spacing();
    ImGui::TextColored(kMuted, TR("Колір акценту"));
    for (int i = 0; i < (int)IM_ARRAYSIZE(kAccents); ++i) {
        if (i) ImGui::SameLine();
        ImGui::PushID(i);
        ImVec2 p = ImGui::GetCursorScreenPos();
        float sz = S(34);
        if (ImGui::InvisibleButton("##ac", ImVec2(sz, sz))) {
            a.accentIdx = i;
            changed = true;
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 c(p.x + sz / 2, p.y + sz / 2);
        dl->AddCircleFilled(c, sz * 0.40f, ImGui::GetColorU32(kAccents[i].color));
        if (a.accentIdx == i) dl->AddCircle(c, sz * 0.49f, ImGui::GetColorU32(kText), 0, S(2));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR(kAccents[i].name));
        ImGui::PopID();
    }
    ImGui::SameLine(0, S(18));
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kMuted, TR("Свій:"));
    ImGui::SameLine();
    if (ImGui::ColorEdit3("##custom", a.accentCustom, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel)) {
        a.accentIdx = -1;
        changed = true;
    }
    ImGui::Spacing();
    ImGui::TextColored(kMuted, TR("Розмір інтерфейсу"));
    const float scales[] = {0.9f, 1.0f, 1.1f, 1.25f};
    const char* scaleNames[] = {"90%", "100%", "110%", "125%"};
    for (int i = 0; i < 4; ++i) {
        if (i) ImGui::SameLine();
        if (Choice(scaleNames[i], std::fabs(a.uiScale - scales[i]) < 0.01f, ImVec2(S(80), S(34)))) {
            a.uiScale = scales[i];
            changed = true;
        }
    }
    ImGui::Spacing();
    ImGui::TextColored(kMuted, TR("Заокруглення кутів"));
    ImGui::SetNextItemWidth(S(330));
    if (ImGui::SliderFloat("##round", &a.rounding, 0.0f, 16.0f, "%.0f")) changed = true;
    ImGui::Spacing();
    if (FitButton(TR("Скинути вигляд"), ImVec2(S(180), S(34)))) {
        a.theme = ThemeDark;
        a.accentIdx = 0;
        a.uiScale = 1.0f;
        a.rounding = 10.0f;
        changed = true;
    }
    EndCard();

    // --- Програма ---
    ImGui::Spacing();
    BeginCard("behav", ImVec2(0, 0));
    SectionTitle(TR("Програма"));
    if (SettingRow("auto", TR("Запускати разом з Windows"),
                   TR("KairoBoost стартує при вході в систему, одразу в треї, без запиту прав адміністратора."),
                   a.autostart == 1, a.tweakTask.running)) {
        bool want = a.autostart != 1;
        RunTweakJob(a, "autostart", [&a, want] {
            bool ok = SetAutostart(want) == want;
            a.autostart = -1;  // перечитати
            lb::Log(TR("[%s] Автозапуск %s"), ok ? "OK" : TR("ПОМИЛКА"), want ? TR("увімкнено") : TR("вимкнено"));
        });
    }
    if (SettingRow("boost", TR("Вмикати БУСТ при запуску програми"),
                   TR("Режим гри стартує сам і чекає на гру. Разом з автозапуском — нічого не треба натискати перед грою."),
                   a.autoBoost)) {
        a.autoBoost = !a.autoBoost;
        SaveSettings(a);
    }
    if (SettingRow("min", TR("Ховати KairoBoost, коли гра запущена"),
                   TR("Вікно не малюється під час гри — програма майже не використовує ресурси."), a.minimizeOnGame)) {
        a.minimizeOnGame = !a.minimizeOnGame;
        SaveSettings(a);
    }
    if (SettingRow("tray", TR("Хрестик ховає програму в трей"),
                   TR("Закриття вікна не вимикає буст. Повністю вийти — правою кнопкою по значку в треї → «Вихід»."),
                   a.closeToTray)) {
        a.closeToTray = !a.closeToTray;
        SaveSettings(a);
    }
    ImGui::Spacing();
    ImGui::PushFont(g_fontBold);
    ImGui::TextUnformatted(TR("Мова"));
    ImGui::PopFont();
    ImGui::SetNextItemWidth(S(240));
    if (ImGui::BeginCombo("##lang", i18n::Name(i18n::GetLang()))) {
        for (int l = 0; l < i18n::COUNT; ++l) {
            if (ImGui::Selectable(i18n::Name(l), l == i18n::GetLang()) && l != i18n::GetLang()) {
                i18n::SetLang(l);
                SaveSettings(a);
                RefreshAfterLanguage(a);
            }
        }
        ImGui::EndCombo();
    }
    EndCard();

    // --- Про програму ---
    ImGui::Spacing();
    BeginCard("about", ImVec2(0, 0));
    SectionTitle(TR("Про програму"));
    ImGui::Text(TR("%s  ·  версія %s"), KB_ED("KairoBoost", "KairoBoost Pro"), KB_VERSION);
    HelpText(KB_ED(TR("Оптимізатор Windows для Fortnite."), TR("Оптимізатор Windows для ігор.")));
    HelpText(TR("Інтерфейс: Dear ImGui (ліцензія MIT)."));
#if KB_IS_SALE
    HelpText(TR("Не пов'язано з Epic Games, Valve, Riot Games, Activision, Blizzard, Ubisoft та іншими видавцями ігор. "
             "Назви ігор належать їхнім власникам."));
#endif
    if (FitButton(TR("Відкрити папку налаштувань"), ImVec2(S(260), S(34)))) {
        std::string dir = lb::GetEnv("APPDATA") + "\\KairoBoost";
        ShellExecuteA(nullptr, "open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    EndCard();

    if (changed) {
        ApplyLook(a);
        SaveSettings(a);
    }
}

// Шестерня — кнопка «Налаштування» у правому верхньому куті
static void DrawGear(ImDrawList* dl, ImVec2 c, float R, ImU32 col, ImU32 hole) {
    const int teeth = 8;
    const float pi = 3.14159265f;
    float Rb = R * 0.74f;
    std::vector<ImVec2> pts;
    for (int i = 0; i < teeth; ++i) {
        float a0 = i * 2 * pi / teeth;
        float w2 = pi / teeth * 0.62f, w1 = pi / teeth * 0.36f;
        auto P = [&](float ang, float r) { return ImVec2(c.x + cosf(ang) * r, c.y + sinf(ang) * r); };
        pts.push_back(P(a0 - w2, Rb));
        pts.push_back(P(a0 - w1, R));
        pts.push_back(P(a0 + w1, R));
        pts.push_back(P(a0 + w2, Rb));
    }
    dl->AddConcavePolyFilled(pts.data(), (int)pts.size(), col);
    dl->AddCircleFilled(c, R * 0.34f, hole, 24);
}

static void GearButton(App& a) {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    float size = S(40);
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - size - S(26), vp->WorkPos.y + S(12)));
    ImGui::SetNextWindowSize(ImVec2(size, size));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##gear", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove);
    ImGui::PopStyleVar();
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton("##gearbtn", ImVec2(size, size));
    bool hovered = ImGui::IsItemHovered();
    bool active = a.page == PageSettings;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 c(p.x + size / 2, p.y + size / 2);
    if (hovered || active) dl->AddCircleFilled(c, size / 2, ImGui::GetColorU32(Fade(kAccent, active ? 0.20f : 0.12f)));
    ImU32 col = ImGui::GetColorU32(active || hovered ? kAccent : kMuted);
    ImU32 hole = ImGui::GetColorU32(hovered || active ? ImVec4(0, 0, 0, 0) : kBg);
    DrawGear(dl, c, size * 0.32f, col, hole);
    if (hovered || active) dl->AddCircleFilled(c, size * 0.32f * 0.34f, ImGui::GetColorU32(kBg), 24);
    if (hovered) ImGui::SetTooltip(TR("Налаштування"));
    if (clicked) {
        if (active) {
            a.page = a.prevPage;
        } else {
            a.prevPage = a.page;
            a.page = PageSettings;
        }
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Головний кадр
// ---------------------------------------------------------------------------

static void DrawUi(App& a) {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();

    // --- Бокова панель ---
    float sideW = S(220);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kPanel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(14), S(18)));
    ImGui::BeginChild("side", ImVec2(sideW, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PushFont(g_fontTitle);
    ImGui::TextColored(kAccent, "KAIRO");
    ImGui::SameLine(0, S(6));
    ImGui::TextUnformatted("BOOST");
#if KB_IS_SALE
    {
        lic::Status ls = lic::Get();
        if (ls.tier != lic::None) {
            ImGui::SameLine(0, S(6));
            if (ls.tier == lic::Pro)
                ImGui::TextColored(kFortnite, "PRO");
            else
                ImGui::TextColored(kMuted, "STD");
        }
    }
#endif
    ImGui::PopFont();
    ImGui::TextColored(kMuted, KB_ED(TR("оптимізатор для Fortnite"), TR("оптимізатор для ігор")));
    ImGui::Dummy(ImVec2(0, S(14)));

    const char* names[PageCount] = {TR("Головна"),     TR("Порадник"),    KB_ED("Fortnite", TR("Гра")),    TR("Твіки"),
                                    TR("Тест FPS"),    TR("Фонові програми"), "Timer Resolution",
                                    TR("Очистка ОЗУ"), TR("Тест мережі"), "DNS",       TR("Режим гри"),
                                    TR("Як це працює"), TR("Налаштування")};
    for (int i = 0; i < PageSettings; ++i) {  // «Налаштування» — окремо, кнопкою-шестернею
        bool sel = a.page == i;
        ImVec4 acc = i == PageFortnite ? kFortnite : kAccent;
        ImGui::PushStyleColor(ImGuiCol_Button, sel ? Fade(acc, 0.18f) : ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Fade(acc, sel ? 0.25f : 0.10f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, Fade(acc, 0.30f));
        ImGui::PushStyleColor(ImGuiCol_Text, sel ? acc : kText);
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(14), S(9)));
        if (ImGui::Button(names[i], ImVec2(-1, 0))) a.page = (Page)i;
        if (IsProPage(i) && ProLocked()) {  // позначка «PRO» на закритих функціях
            ImVec2 mx = ImGui::GetItemRectMax(), mn = ImGui::GetItemRectMin();
            const char* tag = "PRO";
            ImVec2 ts = ImGui::CalcTextSize(tag);
            ImVec2 tp(mx.x - ts.x - S(14), mn.y + (mx.y - mn.y - ts.y) * 0.5f);
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(tp.x - S(6), tp.y - S(1)), ImVec2(tp.x + ts.x + S(6), tp.y + ts.y + S(1)),
                                                      ImGui::GetColorU32(Fade(kFortnite, 0.18f)), S(5));
            ImGui::GetWindowDrawList()->AddText(tp, ImGui::GetColorU32(kFortnite), tag);
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(4);
    }

    float bottom = ImGui::GetWindowHeight() - S(18) - ImGui::GetTextLineHeightWithSpacing() * 4;
    if (ImGui::GetCursorPosY() < bottom) ImGui::SetCursorPosY(bottom);
    Dot(a.elevated ? kGood : kBad);
    ImGui::TextColored(a.elevated ? kMuted : kBad, a.elevated ? TR("Адміністратор") : TR("Без прав адміна"));
    Dot(a.gameTask.running ? kGood : kMuted);
    ImGui::TextColored(kMuted, a.gameTask.running ? TR("Буст активний") : TR("Буст вимкнено"));
    Dot(a.lowPower ? kAccent2 : kMuted);
    ImGui::TextColored(kMuted, a.lowPower ? TR("Економний режим") : TR("Звичайний режим"));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(TR("Під час гри KairoBoost знижує свій пріоритет, працює в режимі ефективності Windows\n"
                          "і рідко перемальовує вікно, щоб не забирати ресурси в гри."));
    ImGui::TextColored(kMuted, "Windows build %lu", a.build);
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::SameLine(0, 0);

    // --- Основна область ---
    ImGui::BeginGroup();
    float logH = S(130);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(24), S(20)));
    ImGui::BeginChild("main", ImVec2(0, -logH), ImGuiChildFlags_AlwaysUseWindowPadding);
    if (!a.elevated) {
        InfoBox(TR("Програма запущена без прав адміністратора — твіки, QoS і очистка ОЗУ не спрацюють."), kBad);
        ImGui::Spacing();
    }
    UpdateBanner(a);
#if KB_IS_SALE
    if (!lic::HasAccess() && a.page != PageSettings && a.page != PageInfo) {
        ActivationRequiredUi(a);
    } else if (IsProPage(a.page) && ProLocked()) {
        UpsellUi(a, a.page);
    } else
#endif
    switch (a.page) {
        case PageHome: PageHomeUi(a); break;
        case PageAdvisor: PageAdvisorUi(a); break;
        case PageFortnite: PageFortniteUi(a); break;
        case PageTweaks: PageTweaksUi(a); break;
        case PageBench: PageBenchUi(a); break;
        case PageApps: PageAppsUi(a); break;
        case PageTimer: PageTimerUi(a); break;
        case PageRam: PageRamUi(a); break;
        case PageNet: PageNetUi(a); break;
        case PageDns: PageDnsUi(a); break;
        case PageGame: PageGameUi(a); break;
        case PageSettings: PageSettingsUi(a); break;
        default: PageInfoUi(a); break;
    }
    ImGui::EndChild();

    // --- Журнал ---
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kLogBg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(16), S(10)));
    ImGui::BeginChild("log", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::TextColored(kMuted, TR("ЖУРНАЛ"));
    const char* clearLbl = TR("Очистити лог");
    ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(clearLbl).x - ImGui::GetStyle().FramePadding.x * 2);
    if (ImGui::SmallButton(clearLbl)) {
        std::lock_guard<std::mutex> l(a.logMutex);
        a.log.clear();
    }
    ImGui::BeginChild("logtext", ImVec2(0, 0));
    {
        std::lock_guard<std::mutex> l(a.logMutex);
        for (auto& line : a.log) {
            ImVec4 c = kText;
            if (line.find("[OK]") != std::string::npos) c = kGood;
            else if (line.find("[!]") != std::string::npos || line.find(TR("[ПОМИЛКА]")) != std::string::npos) c = kBad;
            ImGui::PushStyleColor(ImGuiCol_Text, c);
            ImGui::TextUnformatted(line.c_str());
            ImGui::PopStyleColor();
        }
        if (a.logScroll) {
            ImGui::SetScrollHereY(1.0f);
            a.logScroll = false;
        }
    }
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::EndGroup();

    ImGui::End();
    GearButton(a);
}

static void SetupStyle() {
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();  // скидання розмірів перед новим масштабом
    if (g_lightTheme)
        ImGui::StyleColorsLight(&st);
    else
        ImGui::StyleColorsDark(&st);
    float r = g_round;
    st.WindowRounding = 0;
    st.ChildRounding = r;
    st.FrameRounding = r * 0.7f;
    st.GrabRounding = r * 0.7f;
    st.PopupRounding = r * 0.8f;
    st.ScrollbarRounding = r * 0.8f;
    st.TabRounding = r * 0.7f;
    st.FramePadding = ImVec2(10, 7);
    st.ItemSpacing = ImVec2(10, 9);
    st.WindowBorderSize = 0;
    st.ChildBorderSize = 1;
    st.FrameBorderSize = 0;
    st.PopupBorderSize = 1;
    st.GrabMinSize = 14;
    auto mix = [](ImVec4 a, ImVec4 b, float t) {
        return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, 1);
    };
    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = kText;
    c[ImGuiCol_TextDisabled] = kMuted;
    c[ImGuiCol_WindowBg] = kBg;
    c[ImGuiCol_ChildBg] = kBg;
    c[ImGuiCol_PopupBg] = kPanel;
    c[ImGuiCol_Border] = Fade(kText, g_lightTheme ? 0.10f : 0.06f);
    c[ImGuiCol_FrameBg] = kPanel2;
    c[ImGuiCol_FrameBgHovered] = mix(kPanel2, kText, 0.06f);
    c[ImGuiCol_FrameBgActive] = mix(kPanel2, kText, 0.12f);
    c[ImGuiCol_Button] = kPanel2;
    c[ImGuiCol_ButtonHovered] = mix(kPanel2, kText, 0.07f);
    c[ImGuiCol_ButtonActive] = mix(kPanel2, kText, 0.14f);
    c[ImGuiCol_SliderGrab] = kAccent;
    c[ImGuiCol_SliderGrabActive] = kAccent;
    c[ImGuiCol_CheckMark] = kAccent;
    c[ImGuiCol_Header] = Fade(kAccent, 0.2f);
    c[ImGuiCol_HeaderHovered] = Fade(kAccent, 0.3f);
    c[ImGuiCol_HeaderActive] = Fade(kAccent, 0.4f);
    c[ImGuiCol_TableHeaderBg] = kPanel2;
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = Fade(kText, 0.03f);
    c[ImGuiCol_TableBorderLight] = Fade(kText, 0.05f);
    c[ImGuiCol_TableBorderStrong] = Fade(kText, 0.08f);
    c[ImGuiCol_Separator] = Fade(kText, 0.08f);
    c[ImGuiCol_TextSelectedBg] = Fade(kAccent, 0.35f);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.5f);
    c[ImGuiCol_PlotLines] = kAccent2;
    c[ImGuiCol_PlotLinesHovered] = kAccent;
    c[ImGuiCol_PlotHistogram] = kAccent;
    c[ImGuiCol_TitleBg] = kPanel2;
    c[ImGuiCol_TitleBgActive] = kPanel2;
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = Fade(kText, 0.18f);
    c[ImGuiCol_ScrollbarGrabHovered] = Fade(kText, 0.28f);
    c[ImGuiCol_ScrollbarGrabActive] = Fade(kText, 0.38f);
    st.ScaleAllSizes(g_dpi * g_ui);
    ImGui::GetIO().FontGlobalScale = g_ui;
    g_styleDirty = false;
}

static void LoadFonts() {
    ImGuiIO& io = ImGui::GetIO();
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0x0400, 0x052F, 0x2000, 0x206F, 0x2190, 0x21FF, 0};
    char win[MAX_PATH];
    GetWindowsDirectoryA(win, MAX_PATH);
    std::string dir = std::string(win) + "\\Fonts\\";
    // Перший знайдений шрифт з кирилицею; вбудований шрифт ImGui — крайній випадок (без кирилиці)
    auto load = [&](std::initializer_list<const char*> files, float size) -> ImFont* {
        for (const char* f : files) {
            std::string p = dir + f;
            if (GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES)
                return io.Fonts->AddFontFromFileTTF(p.c_str(), size * g_dpi, nullptr, ranges);
        }
        ImFontConfig cfg;
        cfg.SizePixels = size * g_dpi;
        return io.Fonts->AddFontDefault(&cfg);
    };
    g_fontBody = load({"segoeui.ttf", "tahoma.ttf", "arial.ttf", "verdana.ttf"}, 17);
    g_fontBold = load({"seguisb.ttf", "segoeuib.ttf", "tahomabd.ttf", "arialbd.ttf", "arial.ttf"}, 17);
    g_fontTitle = load({"seguisb.ttf", "segoeuib.ttf", "tahomabd.ttf", "arialbd.ttf", "arial.ttf"}, 22);
    g_fontBig = load({"segoeuib.ttf", "tahomabd.ttf", "arialbd.ttf", "arial.ttf"}, 34);
    io.FontDefault = g_fontBody;
}

// ---------------------------------------------------------------------------
// DirectX 11 + Win32 (на основі офіційного прикладу Dear ImGui)
// ---------------------------------------------------------------------------

static ID3D11Device* g_device = nullptr;
static ID3D11DeviceContext* g_context = nullptr;
static IDXGISwapChain* g_swapChain = nullptr;
static ID3D11RenderTargetView* g_rtv = nullptr;
static bool g_occluded = false;
static UINT g_resizeW = 0, g_resizeH = 0;

static void CreateRenderTarget() {
    ID3D11Texture2D* back = nullptr;
    g_swapChain->GetBuffer(0, IID_PPV_ARGS(&back));
    if (back) {
        g_device->CreateRenderTargetView(back, nullptr, &g_rtv);
        back->Release();
    }
}

static void CleanupRenderTarget() {
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
}

static bool CreateDevice(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    D3D_FEATURE_LEVEL fl;
    const D3D_FEATURE_LEVEL levels[2] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2,
                                               D3D11_SDK_VERSION, &sd, &g_swapChain, &g_device, &fl, &g_context);
    if (hr == DXGI_ERROR_UNSUPPORTED)
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION,
                                           &sd, &g_swapChain, &g_device, &fl, &g_context);
    if (hr != S_OK) return false;
    CreateRenderTarget();
    return true;
}

static void CleanupDevice() {
    CleanupRenderTarget();
    if (g_swapChain) g_swapChain->Release();
    if (g_context) g_context->Release();
    if (g_device) g_device->Release();
    g_swapChain = nullptr;
    g_context = nullptr;
    g_device = nullptr;
}

static LRESULT WINAPI WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return true;
    switch (msg) {
        case WM_SIZE:
            if (wp == SIZE_MINIMIZED) return 0;
            g_resizeW = LOWORD(lp);
            g_resizeH = HIWORD(lp);
            return 0;
        case WM_GETMINMAXINFO: {
            auto* mm = (MINMAXINFO*)lp;
            mm->ptMinTrackSize.x = (LONG)(960 * g_dpi);
            mm->ptMinTrackSize.y = (LONG)(640 * g_dpi);
            return 0;
        }
        case WM_SYSCOMMAND:
            if ((wp & 0xfff0) == SC_KEYMENU) return 0;
            break;
        case WM_CLOSE:
            if (!g_reallyQuit && g_app && g_app->closeToTray) {
                HideWindow(hwnd, true);
                if (!g_app->trayHintShown) {
                    TrayBalloon(i18n::TrW("KairoBoost працює у треї").c_str(),
                                i18n::TrW("Буст і таймер продовжують працювати. Вийти: правою кнопкою по значку → Вихід.").c_str());
                    g_app->trayHintShown = true;
                    SaveSettings(*g_app);
                }
                return 0;
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_SHOW_EXISTING:
            ShowFromTray(hwnd);
            return 0;
        case WM_TRAY:
            if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_LBUTTONDBLCLK) {
                ShowFromTray(hwnd);
            } else if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) {
                HMENU m = CreatePopupMenu();
                AppendMenuW(m, MF_STRING, ID_TRAY_OPEN, i18n::TrW("Відкрити KairoBoost").c_str());
                AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(m, MF_STRING, ID_TRAY_EXIT, i18n::TrW("Вихід").c_str());
                SetMenuDefaultItem(m, ID_TRAY_OPEN, FALSE);
                POINT pt;
                GetCursorPos(&pt);
                SetForegroundWindow(hwnd);  // інакше меню не закривається кліком повз нього
                UINT cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(m);
                if (cmd == ID_TRAY_OPEN) ShowFromTray(hwnd);
                if (cmd == ID_TRAY_EXIT) {
                    g_reallyQuit = true;
                    DestroyWindow(hwnd);
                }
            }
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    if (g_taskbarCreated && msg == g_taskbarCreated) {  // Провідник перезапустився — повертаємо значок
        TrayAdd(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void HideWindow(HWND hwnd, bool toTray) {
    if (toTray)
        ShowWindow(hwnd, SW_HIDE);
    else
        ShowWindow(hwnd, SW_MINIMIZE);
}

// Копіює прямокутник щойно намальованого кадру в буфер обміну як картинку (результат тесту FPS)
static bool CaptureToClipboard(HWND hwnd, ImVec2 mn, ImVec2 mx) {
    ID3D11Texture2D* back = nullptr;
    if (FAILED(g_swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back)) || !back) return false;
    D3D11_TEXTURE2D_DESC d;
    back->GetDesc(&d);
    int x0 = std::clamp((int)mn.x, 0, (int)d.Width), y0 = std::clamp((int)mn.y, 0, (int)d.Height);
    int x1 = std::clamp((int)mx.x, 0, (int)d.Width), y1 = std::clamp((int)mx.y, 0, (int)d.Height);
    int w = x1 - x0, h = y1 - y0;
    bool ok = false;
    D3D11_TEXTURE2D_DESC sd = d;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    sd.MiscFlags = 0;
    ID3D11Texture2D* st = nullptr;
    if (w > 0 && h > 0 && SUCCEEDED(g_device->CreateTexture2D(&sd, nullptr, &st))) {
        g_context->CopyResource(st, back);
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(g_context->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
            HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + (size_t)w * h * 4);
            if (g) {
                auto* bi = (BITMAPINFOHEADER*)GlobalLock(g);
                *bi = BITMAPINFOHEADER{};
                bi->biSize = sizeof(BITMAPINFOHEADER);
                bi->biWidth = w;
                bi->biHeight = h;  // рядки знизу вгору
                bi->biPlanes = 1;
                bi->biBitCount = 32;
                bi->biCompression = BI_RGB;
                auto* px = (unsigned char*)(bi + 1);
                bool rgba = d.Format == DXGI_FORMAT_R8G8B8A8_UNORM || d.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                for (int y = 0; y < h; ++y) {
                    const unsigned char* src = (const unsigned char*)m.pData + (size_t)(y0 + y) * m.RowPitch + (size_t)x0 * 4;
                    unsigned char* dst = px + (size_t)(h - 1 - y) * w * 4;
                    for (int x = 0; x < w; ++x) {
                        dst[x * 4 + 0] = rgba ? src[x * 4 + 2] : src[x * 4 + 0];
                        dst[x * 4 + 1] = src[x * 4 + 1];
                        dst[x * 4 + 2] = rgba ? src[x * 4 + 0] : src[x * 4 + 2];
                        dst[x * 4 + 3] = 255;
                    }
                }
                GlobalUnlock(g);
                if (OpenClipboard(hwnd)) {
                    EmptyClipboard();
                    ok = SetClipboardData(CF_DIB, g) != nullptr;
                    CloseClipboard();
                }
                if (!ok) GlobalFree(g);
            }
            g_context->Unmap(st, 0);
        }
        st->Release();
    }
    back->Release();
    return ok;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR cmdLine, int) {
    bool startInTray = cmdLine && strstr(cmdLine, "--tray");  // автозапуск з Windows
    bool justUpdated = upd::AfterUpdate(cmdLine);  // після оновлення: чекаємо, поки закриється стара копія
    // Лише одна копія: повторний запуск показує вже відкрите вікно (зокрема з трею)
    HANDLE single = CreateMutexW(nullptr, TRUE, L"KairoBoost_SingleInstance");
    if (single && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(L"KairoBoostWnd", nullptr);
        if (other) {
            AllowSetForegroundWindow(ASFW_ANY);
            PostMessageW(other, WM_SHOW_EXISTING, 0, 0);
        }
        return 0;
    }
    ImGui_ImplWin32_EnableDpiAwareness();
    {
        POINT pt{0, 0};
        g_dpi = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY));
        if (g_dpi <= 0) g_dpi = 1.0f;
    }

    App app;
    g_app = &app;
    i18n::SetLang(KB_ED(i18n::UK, i18n::SystemDefault()));  // до LoadSettings: мова за замовчуванням
    lb::SetLogSink([](const std::string& s) { AddLog(s); });
    if (!lb::Init()) {
        MessageBoxW(nullptr, i18n::TrW("Не вдалося завантажити функції таймера з ntdll.dll").c_str(), L"KairoBoost", MB_ICONERROR);
        return 1;
    }
    app.elevated = lb::IsElevated();
    app.build = lb::WindowsBuild();
    LoadSettings(app);
    ApplyLook(app);
#if KB_IS_SALE
    ApplyGame(app, app.gameId, false);
    // Раз на кілька днів перевіряємо ключ на сервері (у фоні; без інтернету — нічого не робимо)
    std::thread([&app] {
        if (const char* why = lic::PeriodicCheck()) {
            lb::Log("[!] %s", TR(why));
            std::lock_guard<std::mutex> l(app.licMutex);
            app.licMsg = why;
            app.licMsgTier.clear();
            app.licMsgOk = false;
            app.licChanged = true;
        }
    }).detach();
#endif
    fn::SetManualDir(app.fnDir);
    {
        int d, i;
        if (tw::ReadSystemKeyRepeat(d, i)) app.kbDelay = d, app.kbInterval = i;  // що реально стоїть у системі
        tw::SetKeyRepeat(app.kbDelay, app.kbInterval);
    }
    app.resMs = app.gameRes;
    lb::Log(TR("KairoBoost запущено. Windows build %lu%s"), app.build,
            app.elevated ? "" : TR(" — [!] без прав адміністратора"));
#ifdef KB_DEMO
    {
        std::vector<float> fa, fb;
        unsigned seed = 7;
        auto rnd = [&seed] { seed = seed * 1103515245u + 12345u; return (seed >> 16) % 1000 / 1000.0f; };
        for (int i = 0; i < 9000; ++i) fa.push_back(6.2f + rnd() * 1.8f + (rnd() < 0.006f ? 22 + rnd() * 25 : 0));
        for (int i = 0; i < 9400; ++i) fb.push_back(6.0f + rnd() * 1.1f + (rnd() < 0.0015f ? 14 + rnd() * 12 : 0));
        app.benchFtA = fa;
        app.benchFtB = fb;
        app.benchA = fps::Analyze(fa);
        app.benchB = fps::Analyze(fb);
        app.benchHasResult = true;
        app.page = PageBench;
    }
#endif
    if (justUpdated) lb::Log(TR("[OK] Програму оновлено до версії %s"), upd::Version());
    // Перевірка оновлень: при запуску і далі раз на 6 годин
    if (upd::Enabled())
        std::thread([&app] {
            Sleep(4000);
            for (;;) {
                upd::Info info;
                if (upd::Check(info)) {
                    std::lock_guard<std::mutex> l(app.updMutex);
                    if (!app.updAvail || app.updInfo.version != info.version) {
                        app.updInfo = info;
                        app.updAvail = true;
                        app.updNotify = true;
                        lb::Log(TR("Доступна нова версія %s"), info.version.c_str());
                    }
                }
                Sleep(6 * 3600 * 1000);
            }
        }).detach();

    WNDCLASSEXW wc{sizeof(wc), CS_CLASSDC, WndProc, 0, 0, inst, LoadIconW(inst, MAKEINTRESOURCEW(1)), nullptr,
                   nullptr, nullptr, L"KairoBoostWnd", nullptr};
    if (!wc.hIcon) wc.hIcon = LoadIconW(nullptr, (LPCWSTR)IDI_APPLICATION);
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    RegisterClassExW(&wc);
    int w = (int)(1180 * g_dpi), h = (int)(780 * g_dpi);
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2, y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"KairoBoost", WS_OVERLAPPEDWINDOW,
                              std::max(0, x), std::max(0, y), w, h, nullptr, nullptr, inst, nullptr);

    // Темний заголовок вікна (Windows 10 20H1+ / 11)
    {
        typedef HRESULT(WINAPI * DwmSet_t)(HWND, DWORD, LPCVOID, DWORD);
        HMODULE dwm = LoadLibraryA("dwmapi.dll");
        if (dwm) {
            auto fn = (DwmSet_t)(void*)GetProcAddress(dwm, "DwmSetWindowAttribute");
            BOOL dark = TRUE;
            if (fn) fn(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
        }
    }

    if (!CreateDevice(hwnd)) {
        CleanupDevice();
        MessageBoxW(nullptr, i18n::TrW("Не вдалося ініціалізувати DirectX 11").c_str(), L"KairoBoost", MB_ICONERROR);
        return 1;
    }
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    TrayAdd(hwnd);
    ShowWindow(hwnd, startInTray ? SW_HIDE : SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    SetupStyle();
    LoadFonts();
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_device, g_context);
    if (app.autoBoost) StartGameMode(app);  // налаштування «Вмикати БУСТ при запуску програми»

    // Цикл малювання економний: кадр малюється лише коли є ввід або раз на певний час.
    //  - вікно активне:          до 60 к/с під час взаємодії, ~15 к/с у спокої
    //  - вікно у фоні:           ~4 к/с (під час гри — 1 к/с)
    //  - згорнуте / перекрите:   не малюється взагалі, лише фонові перевірки раз на секунду
    bool done = false;
    DWORD prevPid = 0;
    int busyFrames = 3;  // кілька кадрів після вводу — щоб анімації ImGui встигли завершитися
    while (!done) {
        bool minimized = IsIconic(hwnd) || !IsWindowVisible(hwnd);
        bool focused = GetForegroundWindow() == hwnd;
        DWORD pid = app.gamePid;
        bool inGame = pid != 0;

        // Гра щойно запустилася — згортаємо вікно
        if (inGame && !prevPid && app.minimizeOnGame && !minimized) {
            HideWindow(hwnd, app.closeToTray);
            minimized = true;
        }
        prevPid = pid;

        bool wantLow = minimized || (inGame && !focused);
        if (wantLow != app.lowPower) {
            app.lowPower = wantLow;
            lb::SetSelfLowPower(wantLow);
        }

        DWORD timeout;
        if (minimized || g_occluded) timeout = 1000;
        else if (busyFrames > 0) timeout = 0;
        else if (!focused) timeout = inGame ? 1000 : 250;
        else timeout = 66;
        if (timeout && MsgWaitForMultipleObjectsEx(0, nullptr, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0)
            busyFrames = 3;
        else if (busyFrames > 0)
            --busyFrames;

        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) done = true;
        }
        if (done) break;
        RamScheduler(app);
        if (app.benchWantBoost.exchange(false)) StartGameMode(app);
        if (app.benchNotify.exchange(false))
            TrayBalloon(L"KairoBoost", i18n::TrW("Тест FPS завершено — відкрий програму, щоб побачити результат").c_str());
        if (app.updNotify.exchange(false))
            TrayBalloon(L"KairoBoost", i18n::TrW("Доступна нова версія KairoBoost — онови її на головній сторінці").c_str());
        if (app.updRestart) {
            if (upd::Relaunch()) break;
            app.updRestart = false;
        }

        if (IsIconic(hwnd) || !IsWindowVisible(hwnd)) continue;
        if (g_occluded) {
            if (g_swapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) continue;
            g_occluded = false;
        }
        if (g_resizeW && g_resizeH) {
            CleanupRenderTarget();
            g_swapChain->ResizeBuffers(0, g_resizeW, g_resizeH, DXGI_FORMAT_UNKNOWN, 0);
            g_resizeW = g_resizeH = 0;
            CreateRenderTarget();
        }

        if (g_styleDirty) SetupStyle();  // зміна теми/масштабу — між кадрами
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        DrawUi(app);
        ImGui::Render();
        const float clear[4] = {kBg.x, kBg.y, kBg.z, 1.0f};
        g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_context->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (app.benchCopyReq) {
            app.benchCopyReq = false;
            if (CaptureToClipboard(hwnd, app.benchCardMin, app.benchCardMax)) app.benchCopiedTime = lb::NowMs();
        }
        // Без очікування vsync: частоту кадрів і так обмежує цикл вище
        g_occluded = g_swapChain->Present(busyFrames > 0 ? 1 : 0, 0) == DXGI_STATUS_OCCLUDED;
    }

    // Зупиняємо фонові задачі
    SaveSettings(app);
    app.gameStop = true;
    app.gameTask.Join();
    app.netTask.Join();
    app.timerTask.Join();
    app.tweakTask.Join();
    app.ramTask.Join();
    app.dnsTask.Join();
    app.advTask.Join();
    app.benchTask.Join();
    app.bgTask.Join();
    fps::Stop();
    lb::SetLogSink(nullptr);
    lb::Shutdown();

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDevice();
    TrayRemove();
    if (IsWindow(hwnd)) DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return 0;
}
