#include "fpsmon.h"

#include <evntcons.h>
#include <evntrace.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

namespace fps {

// Провайдери подій: DXGI (DirectX 10/11/12), D3D9 і ядро графіки (запасний варіант для Vulkan/OpenGL)
static const GUID kDxgi = {0xCA11C036, 0x0102, 0x4A2D, {0xA6, 0xAD, 0xF0, 0x3C, 0xFE, 0xD5, 0xD3, 0xC9}};
static const GUID kD3d9 = {0x783ACA0A, 0x790E, 0x4D7F, {0x84, 0x51, 0xAA, 0x85, 0x05, 0x11, 0xC6, 0xB9}};
static const GUID kDxgKrnl = {0x802EC45A, 0x1E99, 0x4B83, {0x99, 0x20, 0x87, 0xC9, 0x82, 0x77, 0xBA, 0x9D}};
static const wchar_t* kSession = L"KairoBoost-FPS";

static std::mutex g_m;
static DWORD g_pid = 0;
static std::vector<long long> g_api, g_kmt;  // моменти Present (QPC): через DirectX і через ядро
static std::deque<long long> g_last;         // для «живого» FPS
static long long g_freq = 1;
static TRACEHANDLE g_session = 0, g_trace = INVALID_PROCESSTRACE_HANDLE;
static std::thread g_thread;
static std::atomic<bool> g_running{false};
static std::vector<unsigned char> g_props;

static EVENT_TRACE_PROPERTIES* Props() {
    size_t sz = sizeof(EVENT_TRACE_PROPERTIES) + 2 * 1024;
    g_props.assign(sz, 0);
    auto* p = (EVENT_TRACE_PROPERTIES*)g_props.data();
    p->Wnode.BufferSize = (ULONG)sz;
    p->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    p->Wnode.ClientContext = 1;  // час подій у QPC
    p->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    p->BufferSize = 64;
    p->MinimumBuffers = 8;
    p->MaximumBuffers = 64;
    p->FlushTimer = 1;
    p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    return p;
}

static void WINAPI OnEvent(PEVENT_RECORD e) {
    const EVENT_HEADER& h = e->EventHeader;
    if (h.ProcessId != g_pid) return;
    USHORT id = h.EventDescriptor.Id;
    bool api = false, kmt = false;
    if (IsEqualGUID(h.ProviderId, kDxgi)) api = id == 42 || id == 55;  // Present_Start, PresentMultiplaneOverlay_Start
    else if (IsEqualGUID(h.ProviderId, kD3d9)) api = id == 1;          // Present_Start
    else if (IsEqualGUID(h.ProviderId, kDxgKrnl)) kmt = id == 166 || id == 168 || id == 252;  // Blit, Flip, FlipMPO
    if (!api && !kmt) return;
    long long t = h.TimeStamp.QuadPart;
    std::lock_guard<std::mutex> l(g_m);
    (api ? g_api : g_kmt).push_back(t);
    if (api || g_api.empty()) {
        g_last.push_back(t);
        while (!g_last.empty() && t - g_last.front() > g_freq) g_last.pop_front();
    }
}

bool Running() { return g_running; }

bool Start(DWORD pid, std::string& err) {
    Stop();
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_freq = f.QuadPart;
    {
        std::lock_guard<std::mutex> l(g_m);
        g_pid = pid;
        g_api.clear();
        g_kmt.clear();
        g_last.clear();
    }
    // Сесія могла лишитися від попереднього запуску (аварійне завершення) — закриваємо
    ControlTraceW(0, kSession, Props(), EVENT_TRACE_CONTROL_STOP);
    ULONG rc = StartTraceW(&g_session, kSession, Props());
    if (rc != ERROR_SUCCESS) {
        err = rc == ERROR_ACCESS_DENIED ? "Для вимірювання FPS потрібні права адміністратора."
                                        : "Не вдалося запустити вимірювання FPS.";
        return false;
    }
    EnableTraceEx2(g_session, &kDxgi, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_INFORMATION, 0, 0, 0, nullptr);
    EnableTraceEx2(g_session, &kD3d9, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_INFORMATION, 0, 0, 0, nullptr);
    // Лише ключове слово Present — щоб не навантажувати систему
    EnableTraceEx2(g_session, &kDxgKrnl, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_INFORMATION, 0x8000000, 0, 0, nullptr);

    EVENT_TRACE_LOGFILEW lf{};
    lf.LoggerName = (LPWSTR)kSession;
    lf.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD | PROCESS_TRACE_MODE_RAW_TIMESTAMP;
    lf.EventRecordCallback = OnEvent;
    g_trace = OpenTraceW(&lf);
    if (g_trace == INVALID_PROCESSTRACE_HANDLE) {
        ControlTraceW(g_session, nullptr, Props(), EVENT_TRACE_CONTROL_STOP);
        g_session = 0;
        err = "Не вдалося запустити вимірювання FPS.";
        return false;
    }
    g_running = true;
    g_thread = std::thread([] {
        TRACEHANDLE t = g_trace;
        ProcessTrace(&t, 1, nullptr, nullptr);
        g_running = false;
    });
    return true;
}

void Stop() {
    if (g_session) {
        ControlTraceW(g_session, nullptr, Props(), EVENT_TRACE_CONTROL_STOP);
        g_session = 0;
    }
    if (g_trace != INVALID_PROCESSTRACE_HANDLE) {
        CloseTrace(g_trace);
        g_trace = INVALID_PROCESSTRACE_HANDLE;
    }
    if (g_thread.joinable()) g_thread.join();
    g_running = false;
}

std::vector<float> Take() {
    std::vector<long long> ts;
    {
        std::lock_guard<std::mutex> l(g_m);
        // Кадри через DirectX точніші; події ядра — лише якщо DirectX-подій немає (Vulkan/OpenGL)
        ts = g_api.size() >= 10 ? g_api : g_kmt;
        g_api.clear();
        g_kmt.clear();
    }
    std::vector<float> out;
    for (size_t i = 1; i < ts.size(); ++i) {
        double ms = (ts[i] - ts[i - 1]) * 1000.0 / g_freq;
        if (ms > 0 && ms < 2000) out.push_back((float)ms);
    }
    return out;
}

double LiveFps() {
    std::lock_guard<std::mutex> l(g_m);
    if (g_last.size() < 2) return 0;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (now.QuadPart - g_last.back() > g_freq) return 0;  // кадрів не було понад секунду
    return (g_last.size() - 1) * (double)g_freq / (double)(g_last.back() - g_last.front() + 1);
}

static double Percentile(std::vector<float> v, double p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    size_t i = (size_t)std::min<double>(v.size() - 1, std::floor(p / 100.0 * (v.size() - 1) + 0.5));
    return v[i];
}

Stats Analyze(const std::vector<float>& ft) {
    Stats s;
    if (ft.size() < 10) return s;
    double total = 0;
    for (float f : ft) total += f;
    s.frames = (int)ft.size();
    s.seconds = total / 1000.0;
    s.avgFps = s.frames / s.seconds;
    s.medianMs = Percentile(ft, 50);
    double p99 = Percentile(ft, 99), p999 = Percentile(ft, 99.9);
    s.low1 = p99 > 0 ? 1000.0 / p99 : 0;
    s.low01 = p999 > 0 ? 1000.0 / p999 : 0;
    int st = 0, close = 0;
    for (float f : ft) {
        if (f > s.medianMs * 2.5 && f - s.medianMs > 8) ++st;
        if (std::fabs(f - s.medianMs) <= s.medianMs * 0.2) ++close;
    }
    s.stutters = s.seconds > 0 ? st * 60.0 / s.seconds : 0;
    s.stabilityPct = 100.0 * close / s.frames;
    return s;
}

}  // namespace fps
