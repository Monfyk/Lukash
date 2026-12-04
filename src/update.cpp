#include "update.h"

#include "core.h"
#include "edition.h"
#include "i18n.h"
#include "license.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

#include <cstdio>
#include <cstring>
#include <vector>

namespace upd {

// Маркер версії: бот знаходить його в exe і так дізнається версію завантаженого файлу
extern "C" volatile const char kKbVersionMarker[] = "@@KB-VERSION:" KB_VERSION "@@";
static const char* kPrefix = "KairoBoost-Update-v1|";

const char* Version() { return KB_VERSION; }

bool Enabled() { return KB_IS_SALE && !lic::ServerBase().empty(); }

static std::wstring Widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}

static bool HttpGet(const std::string& url, std::string& out, size_t maxBytes, size_t expect = 0,
                    std::atomic<float>* progress = nullptr) {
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
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                    : nullptr;
    if (r) {
        WinHttpSetTimeouts(r, 10000, 10000, 15000, 30000);
        if (WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(r, nullptr)) {
            DWORD status = 0, sz = sizeof(status);
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz,
                                WINHTTP_NO_HEADER_INDEX);
            out.clear();
            ok = status == 200;
            while (ok) {
                DWORD avail = 0, got = 0;
                if (!WinHttpQueryDataAvailable(r, &avail)) {
                    ok = false;
                    break;
                }
                if (avail == 0) break;
                std::string chunk(avail, '\0');
                if (!WinHttpReadData(r, &chunk[0], avail, &got)) {
                    ok = false;
                    break;
                }
                out.append(chunk.data(), got);
                if (out.size() > maxBytes) ok = false;
                if (progress && expect) *progress = (float)out.size() / (float)expect;
            }
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    return ok;
}

static std::string JsonStr(const std::string& j, const char* key) {
    std::string k = std::string("\"") + key + "\":";
    size_t p = j.find(k);
    if (p == std::string::npos) return "";
    p += k.size();
    if (p < j.size() && j[p] == '"') {
        size_t e = j.find('"', p + 1);
        return e == std::string::npos ? "" : j.substr(p + 1, e - p - 1);
    }
    size_t e = j.find_first_of(",}", p);
    return j.substr(p, e - p);
}

static bool Hex(const std::string& h, unsigned char* out, size_t n) {
    if (h.size() != n * 2) return false;
    for (size_t i = 0; i < n; ++i) {
        unsigned v;
        if (sscanf(h.c_str() + i * 2, "%2x", &v) != 1) return false;
        out[i] = (unsigned char)v;
    }
    return true;
}

static int Cmp(const std::string& a, const std::string& b) {
    int x[3] = {0, 0, 0}, y[3] = {0, 0, 0};
    sscanf(a.c_str(), "%d.%d.%d", &x[0], &x[1], &x[2]);
    sscanf(b.c_str(), "%d.%d.%d", &y[0], &y[1], &y[2]);
    for (int i = 0; i < 3; ++i)
        if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}

bool Check(Info& out) {
    if (!Enabled()) return false;
    (void)kKbVersionMarker[0];
    std::string j;
    if (!HttpGet(lic::ServerBase() + "/api/update", j, 4096)) return false;
    if (j.find("\"ok\":true") == std::string::npos) return false;
    Info i;
    i.version = JsonStr(j, "version");
    i.sha256 = JsonStr(j, "sha256");
    i.size = (size_t)atoll(JsonStr(j, "size").c_str());
    unsigned char sig[64];
    if (i.version.empty() || i.size < 100000 || i.size > 64u * 1048576 || !Hex(JsonStr(j, "sig"), sig, 64)) return false;
    std::string msg = std::string(kPrefix) + i.version + "|" + i.sha256 + "|" + std::to_string(i.size);
    if (!lic::VerifySigned(msg, sig)) {
        lb::Log(TR("[!] Оновлення: підпис недійсний — пропускаю"));
        return false;
    }
    if (Cmp(i.version, KB_VERSION) <= 0) return false;
    out = i;
    return true;
}

static std::wstring SelfPath() {
    wchar_t p[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, p, MAX_PATH * 2);
    return std::wstring(p, n);
}

bool Install(const Info& info, std::string& err, std::atomic<float>* progress) {
    std::string data;
    if (!HttpGet(lic::ServerBase() + "/api/update/file", data, info.size + 1, info.size, progress) || data.size() != info.size) {
        err = "Не вдалося завантажити оновлення. Перевір інтернет і спробуй ще раз.";
        return false;
    }
    unsigned char h[32], want[32];
    if (!lic::Sha256((const unsigned char*)data.data(), data.size(), h) || !Hex(info.sha256, want, 32) || memcmp(h, want, 32) != 0) {
        err = "Файл оновлення пошкоджено — спробуй ще раз.";
        return false;
    }
    std::wstring self = SelfPath(), fresh = self + L".new", old = self + L".old";
    HANDLE f = CreateFileW(fresh.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, data.data(), (DWORD)data.size(), &wrote, nullptr) && wrote == data.size();
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    if (!ok) {
        DeleteFileW(fresh.c_str());
        err = "Не вдалося записати оновлення поруч із програмою.";
        return false;
    }
    // Запущений exe можна перейменувати (але не перезаписати) — відсуваємо його і ставимо новий
    DeleteFileW(old.c_str());
    if (!MoveFileExW(self.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(fresh.c_str());
        err = "Не вдалося замінити файл програми.";
        return false;
    }
    if (!MoveFileExW(fresh.c_str(), self.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        MoveFileExW(old.c_str(), self.c_str(), MOVEFILE_REPLACE_EXISTING);  // повертаємо як було
        DeleteFileW(fresh.c_str());
        err = "Не вдалося замінити файл програми.";
        return false;
    }
    return true;
}

bool Relaunch() {
    std::wstring self = SelfPath();
    std::wstring cmd = L"\"" + self + L"\" --updated " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(self.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool AfterUpdate(const char* cmdLine) {
    const char* p = cmdLine ? strstr(cmdLine, "--updated") : nullptr;
    if (!p) {
        DeleteFileW((SelfPath() + L".old").c_str());  // залишок минулого оновлення, якщо є
        return false;
    }
    DWORD parent = (DWORD)strtoul(p + 9, nullptr, 10);
    if (parent) {
        HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, parent);
        if (h) {
            WaitForSingleObject(h, 20000);
            CloseHandle(h);
        }
    }
    std::wstring old = SelfPath() + L".old";
    for (int i = 0; i < 20 && GetFileAttributesW(old.c_str()) != INVALID_FILE_ATTRIBUTES && !DeleteFileW(old.c_str()); ++i) Sleep(250);
    return true;
}

}  // namespace upd
