#include "i18n.h"
#include "license.h"

#include "core.h"
#include "edition.h"

#include <bcrypt.h>
#include <winhttp.h>

#include <cstring>
#include <ctime>
#include <mutex>
#include <thread>
#include <vector>

namespace lic {

// Публічний ключ продавця (BCRYPT_ECCPUBLIC_BLOB, P-256). Секретна пара — у keys-private/, не в репозиторії.
static const unsigned char kPublicKey[] = {
    0x45, 0x43, 0x53, 0x31, 0x20, 0x00, 0x00, 0x00, 0xEF, 0xAA, 0xE5, 0xAE,
    0x33, 0x2F, 0xB8, 0x9D, 0x3A, 0x13, 0xBE, 0x78, 0x0C, 0xCC, 0xE4, 0xB0,
    0x75, 0x23, 0x31, 0x94, 0x50, 0x4C, 0xAA, 0x50, 0xC3, 0xDC, 0x2A, 0x89,
    0x3B, 0x0D, 0x60, 0xD6, 0x06, 0xEF, 0x20, 0xCB, 0x92, 0x06, 0x91, 0x8A,
    0x13, 0x67, 0xE8, 0x0C, 0x13, 0xC8, 0xF6, 0xC5, 0xB2, 0x5B, 0xD1, 0x36,
    0x86, 0x50, 0xCC, 0x73, 0x7C, 0x38, 0x6C, 0xC3, 0x95, 0xBD, 0x26, 0x37,
};
static const char* kMsgPrefix = "KairoBoost-License-v1";
static const char* kAlphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
static const char* kLicKey = "Software\\KairoBoost\\License";

// Адреса бота для перевірки активацій. bot/setup/deploy.ps1 вписує її в готовий exe замість маркера,
// тому вона не зберігається в коді. Без адреси (особиста версія) перевірка вимкнена.
static volatile char kLicUrl[256] = "@@KAIROBOOST-LICENSE-URL@@";
static const int kCheckEveryDays = 3;

const char* TierName(Tier t) { return t == Pro ? "Pro" : (t == Standard ? "Standard" : "—"); }

// Crockford base32 -> байти (I/L сприймаємо як 1, O — як 0)
static bool Decode(const std::string& text, std::vector<unsigned char>& out, size_t nbytes) {
    std::vector<int> vals;
    for (char c : text) {
        if (c == '-' || c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        c = (char)toupper((unsigned char)c);
        if (c == 'O') c = '0';
        if (c == 'I' || c == 'L') c = '1';
        const char* p = strchr(kAlphabet, c);
        if (!p || !c) return false;
        vals.push_back((int)(p - kAlphabet));
    }
    if (vals.size() != (nbytes * 8 + 4) / 5) return false;
    out.assign(nbytes, 0);
    size_t totalBits = vals.size() * 5, extra = totalBits - nbytes * 8;
    // збираємо біти зліва направо і відкидаємо зайві молодші
    size_t bit = 0;
    for (int v : vals)
        for (int b = 4; b >= 0; --b, ++bit) {
            if (bit >= nbytes * 8) continue;
            if ((v >> b) & 1) out[bit / 8] |= (unsigned char)(0x80 >> (bit % 8));
        }
    (void)extra;
    return true;
}

bool Sha256(const unsigned char* data, size_t len, unsigned char out[32]) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
              BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) == 0 &&
              BCryptHashData(h, (PUCHAR)data, (ULONG)len, 0) == 0 && BCryptFinishHash(h, out, 32, 0) == 0;
    if (h) BCryptDestroyHash(h);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

bool Verify(const std::string& key, Tier& tier, unsigned& serial) {
    std::vector<unsigned char> raw;
    if (!Decode(key, raw, 70)) return false;
    if (raw[0] != 1 || (raw[1] != Standard && raw[1] != Pro)) return false;
    std::vector<unsigned char> msg(kMsgPrefix, kMsgPrefix + strlen(kMsgPrefix));
    msg.insert(msg.end(), raw.begin(), raw.begin() + 6);
    unsigned char hash[32];
    if (!Sha256(msg.data(), msg.size(), hash)) return false;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE k = nullptr;
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) == 0 &&
              BCryptImportKeyPair(alg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &k, (PUCHAR)kPublicKey, sizeof(kPublicKey), 0) == 0 &&
              BCryptVerifySignature(k, nullptr, hash, 32, raw.data() + 6, 64, 0) == 0;
    if (k) BCryptDestroyKey(k);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return false;
    tier = (Tier)raw[1];
    memcpy(&serial, raw.data() + 2, 4);
    return true;
}

// ---------------------------------------------------------------------------

static std::mutex g_m;
static bool g_cached = false;
static Status g_status;

[[maybe_unused]] static std::string RegGet(const char* name) {
    std::string v;
    lb::RegGetString(HKEY_CURRENT_USER, kLicKey, name, v);
    return v;
}

[[maybe_unused]] static void RegSet(const char* name, const std::string& v) {
    HKEY k;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, kLicKey, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) == ERROR_SUCCESS) {
        RegSetValueExA(k, name, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)v.size() + 1);
        RegCloseKey(k);
    }
}

// ---------------------------------------------------------------------------
// Онлайн-активація: Standard — 1 ПК, Pro — 2 ПК (лічить бот)
// ---------------------------------------------------------------------------

std::string ServerBase() {
    std::string u;
    for (int i = 0; i < (int)sizeof(kLicUrl) && kLicUrl[i]; ++i) u += kLicUrl[i];
    if (u.rfind("https://", 0) != 0 && u.rfind("http://", 0) != 0) return "";  // маркер не замінено
    while (!u.empty() && u.back() == '/') u.pop_back();
    return u;
}

static std::string LicUrl() {
    std::string u = ServerBase();
    return u.empty() ? "" : u + "/api/license";
}

bool VerifySigned(const std::string& msg, const unsigned char sig[64]) {
    unsigned char hash[32];
    if (!Sha256((const unsigned char*)msg.data(), msg.size(), hash)) return false;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE k = nullptr;
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) == 0 &&
              BCryptImportKeyPair(alg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &k, (PUCHAR)kPublicKey, sizeof(kPublicKey), 0) == 0 &&
              BCryptVerifySignature(k, nullptr, hash, 32, (PUCHAR)sig, 64, 0) == 0;
    if (k) BCryptDestroyKey(k);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

bool OnlineEnabled() { return KB_IS_SALE && !LicUrl().empty(); }

// Ідентифікатор ПК: хеш MachineGuid (сам GUID нікуди не передається)
static std::string MachineId() {
    std::string guid;
    HKEY k;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Cryptography", 0, KEY_READ | KEY_WOW64_64KEY, &k) ==
        ERROR_SUCCESS) {
        char buf[128];
        DWORD n = sizeof(buf), type = 0;
        if (RegQueryValueExA(k, "MachineGuid", nullptr, &type, (BYTE*)buf, &n) == ERROR_SUCCESS && type == REG_SZ)
            guid.assign(buf, strnlen(buf, n));
        RegCloseKey(k);
    }
    if (guid.empty()) {
        char name[256];
        DWORD n = sizeof(name);
        if (GetComputerNameA(name, &n)) guid = name;
    }
    std::string src = "KairoBoost-hw|" + guid;
    unsigned char h[32];
    if (!Sha256((const unsigned char*)src.data(), src.size(), h)) return "";
    static const char* hex = "0123456789abcdef";
    std::string out;
    for (int i = 0; i < 16; ++i) {
        out += hex[h[i] >> 4];
        out += hex[h[i] & 15];
    }
    return out;
}

static std::wstring Widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}

static bool HttpPostJson(const std::string& url, const std::string& body, std::string& resp) {
    std::wstring wurl = Widen(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = L"", path[1024] = L"";
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) return false;
    bool ok = false;
    HINTERNET s = WinHttpOpen(L"KairoBoost", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(L"KairoBoost", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HINTERNET c = s ? WinHttpConnect(s, host, uc.nPort, 0) : nullptr;
    HINTERNET r = c ? WinHttpOpenRequest(c, L"POST", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                    : nullptr;
    if (r) {
        WinHttpSetTimeouts(r, 8000, 8000, 10000, 10000);
        const wchar_t* hdr = L"Content-Type: application/json\r\n";
        if (WinHttpSendRequest(r, hdr, (DWORD)-1L, (LPVOID)body.data(), (DWORD)body.size(), (DWORD)body.size(), 0) &&
            WinHttpReceiveResponse(r, nullptr)) {
            DWORD status = 0, sz = sizeof(status);
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz,
                                WINHTTP_NO_HEADER_INDEX);
            resp.clear();
            for (;;) {
                DWORD avail = 0, got = 0;
                if (!WinHttpQueryDataAvailable(r, &avail) || avail == 0) break;
                std::string chunk(avail, '\0');
                if (!WinHttpReadData(r, &chunk[0], avail, &got) || got == 0) break;
                resp.append(chunk.data(), got);
                if (resp.size() > 65536) break;
            }
            ok = status == 200;
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    return ok;
}

// "ok" — дозволено; "invalid" / "limit" / "revoked" — відмова; "" — немає зв'язку
static std::string ServerCall(const char* action, const std::string& key) {
    std::string clean;
    for (char ch : key)
        if (isalnum((unsigned char)ch) || ch == '-') clean += ch;
    std::string body = std::string("{\"action\":\"") + action + "\",\"key\":\"" + clean + "\",\"hwid\":\"" + MachineId() + "\"}";
    std::string resp;
    if (!HttpPostJson(LicUrl(), body, resp)) return "";
    if (resp.find("\"ok\":true") != std::string::npos) return "ok";
    size_t p = resp.find("\"code\":\"");
    if (p == std::string::npos) return "";
    p += 8;
    size_t e = resp.find('"', p);
    return e == std::string::npos ? "" : resp.substr(p, e - p);
}

static const char* RefusalText(const std::string& code) {
    if (code == "limit")
        return "Цей ключ уже використовується на іншому ПК. Звільни його там (Налаштування → «Деактивувати на цьому ПК») або напиши в підтримку бота.";
    if (code == "revoked") return "Цей ключ заблоковано. Якщо це помилка — напиши в підтримку бота.";
    if (code == "invalid") return "Ключ недійсний. Перевір, чи скопійовано його повністю.";
    return "Не вдалося перевірити ключ: потрібен інтернет. Перевір з'єднання і спробуй ще раз.";
}

static Status Compute() {
    Status s;
#if !KB_IS_SALE
    s.tier = s.keyTier = Pro;  // особиста редакція — усе відкрито
    return s;
#else
    Tier t;
    unsigned serial;
    std::string key = RegGet("Key");
    if (!key.empty() && Verify(key, t, serial)) {
        s.keyTier = t;
        s.serial = serial;
    }
    // Пробний період Pro — від першого запуску
    long long now = (long long)time(nullptr);
    std::string start = RegGet("TrialStart");
    if (start.empty()) {
        start = std::to_string(now);
        RegSet("TrialStart", start);
    }
    long long days = (now - atoll(start.c_str())) / 86400;
    int left = kTrialDays - (int)days;
    if (left < 0) left = 0;
    if (s.keyTier == Pro) {
        s.tier = Pro;
    } else if (left > 0) {
        s.tier = Pro;
        s.trial = true;
        s.trialDaysLeft = left;
    } else {
        s.tier = s.keyTier;
    }
    return s;
#endif
}

Status Get() {
    std::lock_guard<std::mutex> l(g_m);
    if (!g_cached) {
        g_status = Compute();
        g_cached = true;
    }
    return g_status;
}

bool IsPro() { return Get().tier == Pro; }
bool HasAccess() { return Get().tier != None; }

bool Activate(const std::string& key, std::string& error) {
    Tier t;
    unsigned serial;
    if (!Verify(key, t, serial)) {
        error = "Ключ недійсний. Перевір, чи скопійовано його повністю.";  // перекладається при показі
        return false;
    }
    if (OnlineEnabled()) {
        std::string res = ServerCall("activate", key);
        if (res != "ok") {
            error = RefusalText(res);
            return false;
        }
        RegSet("LastCheck", std::to_string((long long)time(nullptr)));
    }
    RegSet("Key", key);
    std::lock_guard<std::mutex> l(g_m);
    g_cached = false;
    return true;
}

const char* PeriodicCheck() {
    if (!OnlineEnabled()) return nullptr;
    std::string key = RegGet("Key");
    Tier t;
    unsigned serial;
    if (key.empty() || !Verify(key, t, serial)) return nullptr;
    long long now = (long long)time(nullptr), last = atoll(RegGet("LastCheck").c_str());
    if (last > 0 && now - last < kCheckEveryDays * 86400LL && now >= last) return nullptr;
    std::string res = ServerCall("activate", key);
    if (res == "ok") {
        RegSet("LastCheck", std::to_string(now));
        return nullptr;
    }
    if (res.empty() || res == "error" || res == "bad_request") return nullptr;  // немає зв'язку — спробуємо пізніше
    // Ключ заблоковано або зайнятий іншими ПК — вимикаємо ліцензію на цьому ПК
    HKEY k;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, kLicKey, 0, KEY_WRITE, &k) == ERROR_SUCCESS) {
        RegDeleteValueA(k, "Key");
        RegCloseKey(k);
    }
    std::lock_guard<std::mutex> l(g_m);
    g_cached = false;
    return RefusalText(res);
}

void Deactivate() {
    std::string key = RegGet("Key");
    if (OnlineEnabled() && !key.empty()) std::thread([key] { ServerCall("release", key); }).detach();  // звільняємо місце
    HKEY k;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, kLicKey, 0, KEY_WRITE, &k) == ERROR_SUCCESS) {
        RegDeleteValueA(k, "Key");
        RegCloseKey(k);
    }
    std::lock_guard<std::mutex> l(g_m);
    g_cached = false;
}

}  // namespace lic
