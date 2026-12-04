#pragma once
// Мови інтерфейсу. Ключ перекладу — український текст: TR("Текст") повертає
// переклад для поточної мови або сам текст, якщо перекладу немає.
#include <string>

namespace i18n {
enum Lang { UK = 0, EN = 1, DE = 2, RU = 3, COUNT = 4 };
void SetLang(int lang);
int GetLang();
const char* Code(int lang);   // "uk", "en", "de", "ru"
const char* Name(int lang);   // "Українська", "English", ...
int FromCode(const char* code); // -1, якщо невідомо
int SystemDefault();            // мова Windows -> одна з наших
const char* Tr(const char* uk);
std::wstring TrW(const char* uk); // для WinAPI (UTF-16)
}

#define TR(s) ::i18n::Tr(s)
