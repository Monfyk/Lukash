// KairoBoost — автооновлення (редакція для продажу з вписаною адресою бота).
// Бот віддає версію, SHA-256 і розмір файлу, підписані ключем продавця. Програма качає новий exe,
// перевіряє підпис і хеш, підміняє себе і перезапускається.
#pragma once

#include <atomic>
#include <string>

namespace upd {

struct Info {
    std::string version, sha256;
    size_t size = 0;
};

bool Enabled();
// true — на сервері є новіша версія з дійсним підписом
bool Check(Info& out);
// Качає, перевіряє і ставить оновлення. true — новий exe на місці, програму треба перезапустити (Relaunch).
bool Install(const Info& info, std::string& err, std::atomic<float>* progress = nullptr);
// Запускає оновлену програму (вона дочекається завершення цієї копії)
bool Relaunch();
// Викликати на початку WinMain: чекає, поки закриється стара копія, і прибирає старий файл.
// true — програму щойно оновлено.
bool AfterUpdate(const char* cmdLine);
const char* Version();

}  // namespace upd
