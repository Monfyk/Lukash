// KairoBoost — вимірювання FPS гри без втручання в гру.
// Читає системні події Windows (ETW) про виведення кадрів — так само працюють PresentMon, CapFrameX
// і NVIDIA FrameView. У процес гри нічого не впроваджується, тому це безпечно для античитів.
// Потрібні права адміністратора.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <string>
#include <vector>

namespace fps {

struct Stats {
    int frames = 0;
    double seconds = 0;
    double avgFps = 0;
    double low1 = 0;          // 1% low: FPS, нижче якого лише 1% кадрів
    double low01 = 0;         // 0.1% low
    double medianMs = 0;
    double stutters = 0;      // фризів (кадр довший за 2.5× медіану і на 8+ мс) за хвилину
    double stabilityPct = 0;  // частка кадрів, близьких до медіани (±20%): більше — плавніше
};

// Запускає запис кадрів процесу pid. false + err (український ключ перекладу).
bool Start(DWORD pid, std::string& err);
void Stop();
bool Running();
// Забирає накопичені часи кадрів (мс) і починає новий відрізок
std::vector<float> Take();
// Кадрів за останню секунду (для показу під час тесту)
double LiveFps();
Stats Analyze(const std::vector<float>& frameMs);

}  // namespace fps
