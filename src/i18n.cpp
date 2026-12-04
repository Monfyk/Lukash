#include "i18n.h"
#include <windows.h>
#include <string_view>
#include <unordered_map>

namespace i18n {
namespace {
struct Row { const char* t[COUNT]; };
const Row kTable[] = {
#include "i18n_table.inc"
};
int g_lang = UK;

const std::unordered_map<std::string_view, int>& Index() {
    static const std::unordered_map<std::string_view, int> idx = [] {
        std::unordered_map<std::string_view, int> m;
        m.reserve(sizeof(kTable) / sizeof(kTable[0]) * 2);
        for (int i = 0; i < (int)(sizeof(kTable) / sizeof(kTable[0])); ++i) m.emplace(kTable[i].t[UK], i);
        return m;
    }();
    return idx;
}
}  // namespace

void SetLang(int lang) { g_lang = (lang >= 0 && lang < COUNT) ? lang : UK; }
int GetLang() { return g_lang; }

const char* Code(int lang) {
    static const char* c[COUNT] = {"uk", "en", "de", "ru"};
    return (lang >= 0 && lang < COUNT) ? c[lang] : "uk";
}
const char* Name(int lang) {
    static const char* n[COUNT] = {"Українська", "English", "Deutsch", "Русский"};
    return (lang >= 0 && lang < COUNT) ? n[lang] : n[0];
}
int FromCode(const char* code) {
    if (!code) return -1;
    for (int i = 0; i < COUNT; ++i)
        if (_stricmp(code, Code(i)) == 0) return i;
    return -1;
}
int SystemDefault() {
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
        case LANG_UKRAINIAN: return UK;
        case LANG_RUSSIAN:
        case LANG_BELARUSIAN: return RU;
        case LANG_GERMAN: return DE;
        default: return EN;
    }
}

const char* Tr(const char* uk) {
    if (!uk || g_lang == UK) return uk;
    auto& idx = Index();
    auto it = idx.find(std::string_view(uk));
    if (it == idx.end()) return uk;
    const char* s = kTable[it->second].t[g_lang];
    return (s && *s) ? s : uk;
}

std::wstring TrW(const char* uk) {
    const char* s = Tr(uk);
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    return w;
}
}  // namespace i18n
