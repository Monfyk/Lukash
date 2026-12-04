// KairoBoost — фонові програми: що забирає пам'ять і процесор, і закриття вибраних на час гри.
#pragma once

#include <string>
#include <vector>

namespace bg {

struct App {
    std::string exe;       // ім'я процесу, напр. "chrome.exe"
    std::string name;      // зрозуміла назва (з опису файлу), якщо є
    int processes = 0;     // скільки процесів (у браузерів їх десятки)
    double memMB = 0;      // пам'ять, МБ
    double cpu = 0;        // % процесора (від усіх ядер)
    const char* hint = nullptr;  // український ключ перекладу: чому варто закрити
    bool suggested = false;      // зазвичай закривають без проблем
};

// Програми користувача, відсортовані за пам'яттю. Системні процеси, лаунчери ігор,
// античити, сама гра й KairoBoost сюди не потрапляють. Займає ~cpuSampleMs (заміряє процесор).
std::vector<App> List(int cpuSampleMs = 700);

// Можна показувати і закривати (не системний, не лаунчер, не античит)
bool Closable(const std::string& exe);

// Закриває програми: спершу просить вікна закритися, через кілька секунд завершує решту процесів.
// Повертає, скільки програм закрито.
int Close(const std::vector<std::string>& exes);

}  // namespace bg
