// KairoBoost — ліцензії (лише редакція для продажу).
// Ключ = дані (рівень, номер) + цифровий підпис ECDSA P-256. У програмі лише публічний ключ,
// тому створити дійсний ключ без секретного ключа продавця неможливо. Кількість ПК на ключ лічить бот.
#pragma once

#include <string>

namespace lic {

enum Tier { None = 0, Standard = 1, Pro = 2 };

struct Status {
    Tier tier = None;      // що відкрито зараз (з урахуванням пробного періоду)
    Tier keyTier = None;   // рівень активованого ключа
    bool trial = false;    // діє пробний період Pro
    int trialDaysLeft = 0;
    unsigned serial = 0;
};

const int kTrialDays = 7;

Status Get();                  // кешується, оновлюється після Activate/Deactivate
bool IsPro();                  // Pro-функції доступні (ключ Pro або пробний період)
bool HasAccess();              // програмою взагалі можна користуватися
const char* TierName(Tier t);  // "Standard" / "Pro"

// false + текст помилки (український ключ перекладу). Онлайн: Standard — 1 ПК, Pro — 2 ПК.
// Може чекати відповіді сервера до ~10 с — викликати не з потоку інтерфейсу.
bool Activate(const std::string& key, std::string& error);
void Deactivate();  // також звільняє місце цього ПК на сервері
bool OnlineEnabled();
// Раз на кілька днів перевіряє ключ на сервері. Якщо ключ заблоковано або він зайнятий
// іншими ПК — вимикає його і повертає текст причини; інакше nullptr. Може чекати мережу.
const char* PeriodicCheck();

bool Verify(const std::string& key, Tier& tier, unsigned& serial);

// Для автооновлення: адреса бота ("" — не вписана), SHA-256 і перевірка підпису продавця (r||s, 64 байти)
std::string ServerBase();
bool Sha256(const unsigned char* data, size_t len, unsigned char out[32]);
bool VerifySigned(const std::string& msg, const unsigned char sig[64]);

}  // namespace lic
