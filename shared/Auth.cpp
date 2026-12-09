#define _CRT_SECURE_NO_WARNINGS
#include "Auth.h"

#include <windows.h>
#include <shlobj.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <dpapi.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "shlwapi.lib")

namespace auth {
std::wstring Widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

namespace {

struct Config {
    std::string url = "https://keyauth.win/api/1.2/";
    std::string appId;
    std::string ownerId;
    std::string name;
    std::string version;
    std::string username;   // account name the license is attached to
    bool        required = false;
    bool        loaded = false;
};

Config& Cfg() {
    static Config c;
    return c;
}

std::string IniPath() {
    char buf[MAX_PATH] = {0};
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    std::string p(buf);
    size_t slash = p.find_last_of("\\/");
    p = (slash == std::string::npos) ? std::string(".") : p.substr(0, slash);
    return p + "\\mlesp_auth.ini";
}

std::string Trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

const Config& Load() {
    Config& c = Cfg();
    if (c.loaded) return c;
    c.loaded = true;

    FILE* f = fopen(IniPath().c_str(), "r");
    if (!f) return c;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        std::string s = Trim(line);
        if (s.empty() || s[0] == '#' || s[0] == ';') continue;
        size_t eq = s.find('=');
        if (eq == std::string::npos) continue;
        std::string k = Trim(s.substr(0, eq));
        std::string v = Trim(s.substr(eq + 1));
        std::string lv;
        for (char ch : v) lv += (char)tolower((unsigned char)ch);
        if (k == "url") c.url = v;
        else if (k == "appid") c.appId = v;
        else if (k == "ownerid") c.ownerId = v;
        else if (k == "version") c.version = v;
        else if (k == "name") c.name = v;
        else if (k == "username") c.username = v;
        else if (k == "require_auth") c.required = (lv == "1" || lv == "true" || lv == "yes");
    }
    fclose(f);
    return c;
}

// --------------------------------------------------------------- machine id
std::string Sha256Hex(const std::string& in) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hsh = nullptr;
    std::vector<unsigned char> hash(32);
    DWORD written = 0;

    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr,
                                     BCRYPT_ALG_HANDLE_HMAC_FLAG) >= 0) {
        if (BCryptCreateHash(alg, &hsh, nullptr, 0, nullptr, 0, 0) >= 0) {
            BCryptHashData(hsh, (PUCHAR)in.data(), (ULONG)in.size(), 0);
            BCryptFinishHash(hsh, hash.data(), 32, 0);
            BCryptDestroyHash(hsh);
        }
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    char hex[65] = {0};
    for (int i = 0; i < 32; ++i)
        snprintf(hex + i * 2, 3, "%02x", hash[i]);
    return hex;
}

std::string MachineGuid() {
    HKEY k = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                      "SOFTWARE\\Microsoft\\Cryptography", 0, KEY_READ | KEY_WOW64_64KEY,
                      &k) != ERROR_SUCCESS)
        return "";
    char buf[256] = {0};
    DWORD sz = sizeof buf, type = 0;
    LONG r = RegQueryValueExA(k, "MachineGuid", nullptr, &type, (LPBYTE)buf, &sz);
    RegCloseKey(k);
    return (r == ERROR_SUCCESS) ? Trim(buf) : "";
}

std::string VolumeSerial() {
    DWORD serial = 0;
    if (!GetVolumeInformationA("C:\\", nullptr, 0, &serial, nullptr, nullptr, nullptr, 0))
        return "";
    char b[32] = {0};
    snprintf(b, sizeof b, "%08lX", serial);
    return b;
}
}  // namespace


std::string Hwid() {
    static std::string cached;
    if (!cached.empty()) return cached;
    std::string raw = MachineGuid() + "|" + VolumeSerial();
    if (raw == "|") raw = "fallback";
    cached = Sha256Hex(raw).substr(0, 32);
    return cached;
}

bool Configured() {
    const Config& c = Load();
    // appid is legacy for this endpoint; name + ownerid identify the app.
    return !c.url.empty() && (!c.name.empty() || !c.ownerId.empty());

}
bool Required() {
    return Load().required;
}

// ------------------------------------------------------------- DPAPI cache
std::string CachePath() {
    char appdata[MAX_PATH] = {0};
    std::string dir = ".";
    if (appdata[0] == 0 && SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_APPDATA, nullptr, 0, appdata)))
        dir = std::string(appdata) + "\\MLESP";

    CreateDirectoryA(dir.c_str(), nullptr);
    return dir + "\\license.bin";
}

bool SaveCache(const std::string& key, const std::string& user) {
    std::string blob = user + "\n" + key;
    DATA_BLOB in, out;
    in.pbData = (BYTE*)blob.data();
    in.cbData = (DWORD)blob.size();
    if (!CryptProtectData(&in, L"MLESP", nullptr, nullptr, nullptr, 0, &out)) return false;
    bool ok = false;
    HANDLE f = CreateFileA(CachePath().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_HIDDEN, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD wrote = 0;
        ok = WriteFile(f, out.pbData, out.cbData, &wrote, nullptr) && wrote == out.cbData;
        CloseHandle(f);
    }
    LocalFree(out.pbData);
    return ok;
}

bool LoadCache(std::string* key, std::string* user) {
    HANDLE f = CreateFileA(CachePath().c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_HIDDEN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    std::vector<BYTE> buf(4096);
    DWORD got = 0;
    if (!ReadFile(f, buf.data(), (DWORD)buf.size(), &got, nullptr)) {
        CloseHandle(f);
        return false;
    }
    CloseHandle(f);
    DATA_BLOB in, out;
    in.pbData = buf.data();
    in.cbData = got;
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, 0, &out)) return false;
    std::string blob((char*)out.pbData, out.cbData);
    LocalFree(out.pbData);
    size_t nl = blob.find('\n');
    if (nl == std::string::npos) return false;
    *user = blob.substr(0, nl);
    *key = blob.substr(nl + 1);
    return !user->empty();
}

void Forget() {
    DeleteFileA(CachePath().c_str());
}

bool HasCachedLicense() {
    std::string k, u;
    return LoadCache(&k, &u);
}

// -------------------------------------------------------------------- HTTP
namespace {

std::string UrlEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char ch : s) {
        if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
            out += (char)ch;
        } else {
            out += '%';
            out += hex[ch >> 4];
            out += hex[ch & 0xF];
        }
    }
    return out;
}

// Minimal extraction of a string field from a flat JSON object.
bool JsonField(const std::string& json, const std::string& key, std::string* out) {
    std::string needle = "\"" + key + "\"";
    size_t p = json.find(needle);
    if (p == std::string::npos) return false;
    p = json.find(':', p + needle.size());
    if (p == std::string::npos) return false;
    ++p;
    while (p < json.size() && isspace((unsigned char)json[p])) ++p;
    if (p >= json.size()) return false;
    if (json[p] == '"') {
        ++p;
        size_t e = json.find('"', p);
        if (e == std::string::npos) return false;
        *out = json.substr(p, e - p);
        return true;
    }
    size_t e = p;
    while (e < json.size() && json[e] != ',' && json[e] != '}' && json[e] != '}')
        ++e;
    *out = json.substr(p, e - p);
    return true;
}

bool PostRequest(const std::string& url, const std::string& body,
                  const wchar_t* verb, const wchar_t* contentType,
                  const std::string& extraHeaders, std::string* response) {
    // Split URL; anything from the first '/' onwards is the path (and may
    // already carry a query string, which is what the GET variant relies on).
    size_t schemeEnd = url.find("://");
    if (schemeEnd == std::string::npos) return false;
    bool https = (url.compare(0, schemeEnd, "https") == 0);
    size_t hostStart = schemeEnd + 3;
    size_t pathStart = url.find('/', hostStart);
    std::string host = (pathStart == std::string::npos)
                           ? url.substr(hostStart)
                           : url.substr(hostStart, pathStart - hostStart);
    std::string path = (pathStart == std::string::npos) ? "/" : url.substr(pathStart);

    HINTERNET hSession = WinHttpOpen(L"MLESP/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;
    WinHttpSetTimeouts(hSession, 10000, 10000, 15000, 20000);

    HINTERNET hConn = WinHttpConnect(hSession, Widen(host).c_str(),
                                     https ? INTERNET_DEFAULT_HTTPS_PORT
                                           : INTERNET_DEFAULT_HTTP_PORT, 0);
    if (!hConn) {
        WinHttpCloseHandle(hSession);
        return false;
    }

    HINTERNET hReq = WinHttpOpenRequest(hConn, verb, Widen(path).c_str(), nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        https ? WINHTTP_FLAG_SECURE : 0);
    if (!hReq) {
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSession);
        return false;
    }

    std::wstring hdr = std::wstring(contentType);
    hdr += L"\r\n";
    hdr += Widen(extraHeaders);
    hdr += L"\r\n";

    bool ok = WinHttpSendRequest(hReq, hdr.c_str(), (DWORD)-1, (LPVOID)body.data(),
                                 (DWORD)body.size(), (DWORD)body.size(), 0) &&
              WinHttpReceiveResponse(hReq, nullptr);

    if (ok) {
        std::string acc;
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hReq, &avail) && avail) {
            std::vector<char> buf(avail);
            DWORD got = 0;
            if (!WinHttpReadData(hReq, buf.data(), avail, &got)) break;
            acc.append(buf.data(), got);
            if (acc.size() > (1u << 20)) break;
        }
        *response = acc;
        ok = !acc.empty();
    }

    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSession);
    return ok;
}

bool PostJson(const std::string& url, const std::string& body, std::string* response) {
    return PostRequest(url, body, L"POST", L"Content-Type: application/json", "",
                       response);
}

}  // namespace
// One KeyAuth call.
//
// Two things this endpoint is picky about, both learned the hard way:
//  - it identifies the application by name + ownerid, not by an "appid";
//  - it only parses form-encoded bodies, so a JSON body comes back with every
//    field unread ("No OwnerID specified").
// Any call after init must echo back the sessionid it handed out.
Status CallEndpoint(const std::string& type, const std::string& key,
                    const std::string& username, const std::string& sid,
                    std::string* message, std::string* sessionOut) {
    const Config& c = Load();
    if (c.name.empty() && c.ownerId.empty()) return Status::NotConfigured;

    std::string f = "type=" + type;
    if (!c.name.empty()) f += "&name=" + UrlEncode(c.name);
    if (!c.ownerId.empty()) f += "&ownerid=" + UrlEncode(c.ownerId);
    if (!c.version.empty()) f += "&ver=" + UrlEncode(c.version);
    f += "&hwid=" + UrlEncode(Hwid());
    f += "&username=" + UrlEncode(username);
    f += "&sessionid=" + UrlEncode(sid);
    if (!key.empty()) f += "&key=" + UrlEncode(key);

    std::string resp;
    if (!PostRequest(c.url, f, L"POST",
                     L"Content-Type: application/x-www-form-urlencoded", "", &resp)) {
        *message = "Cannot reach the license server.";
        return Status::NetworkError;
    }

    std::string s;
    if (sessionOut && JsonField(resp, "sessionid", &s)) *sessionOut = Trim(s);

    std::string msg;
    if (!JsonField(resp, "message", &msg)) msg = Trim(resp);
    *message = msg;

    std::string low = msg;
    for (char& ch : low) ch = (char)tolower((unsigned char)ch);

    if (low.find("invalid") != std::string::npos ||
        low.find("expired") != std::string::npos ||
        low.find("mismatch") != std::string::npos ||
        low.find("disabled") != std::string::npos ||
        low.find("no license") != std::string::npos ||
        low.find("not found") != std::string::npos ||
        low.find("username already") != std::string::npos) {
        return Status::Rejected;
    }
    return Status::Ok;
}

Status Verify(const std::string& key, std::string* message) {
    const Config& c = Load();
    if (c.name.empty() && c.ownerId.empty()) {
        *message = "Licensing is not configured (set name/ownerid in mlesp_auth.ini).";
        return Status::NotConfigured;
    }
    std::string keyTrim = Trim(key);
    if (keyTrim.empty()) {
        *message = "Enter your license key.";
        return Status::Rejected;
    }

    std::string user = c.username.empty() ? ("mlesp-" + Hwid().substr(0, 12)) : c.username;

    std::string sid, m1;
    Status s = CallEndpoint("init", "", user, "", &m1, &sid);
    if (s != Status::Ok) {
        *message = m1;
        return s;
    }
    if (sid.empty()) {
        *message = "License server did not return a session.";
        return Status::Rejected;
    }

    std::string m2;
    s = CallEndpoint("license", keyTrim, user, sid, &m2, nullptr);
    if (s != Status::Ok) {
        *message = m2;
        return s;
    }

    SaveCache(keyTrim, user);
    *message = m2.empty() ? "Licensed." : m2;
    return Status::Ok;
}

Status VerifyCached(std::string* message) {
    if (!Configured()) {
        *message = "Licensing is not configured.";
        return Status::NotConfigured;
    }
    std::string key, user;
    if (!LoadCache(&key, &user)) {
        *message = "No license saved on this machine.";
        return Status::Rejected;
    }

    std::string sid, m1;
    Status s = CallEndpoint("init", "", user, "", &m1, &sid);
    if (s != Status::Ok) {
        *message = m1;
        return s;
    }
    if (sid.empty()) {
        *message = "License server did not return a session.";
        return Status::Rejected;
    }

    std::string m2;
    s = CallEndpoint("check", "", user, sid, &m2, nullptr);
    if (s != Status::Ok) {
        *message = m2;
        return s;
    }
    *message = m2.empty() ? "Licensed." : m2;
    return Status::Ok;
}
std::string DescribeConfig() {
    const Config& c = Load();
    std::string out;
    out += "url        : " + c.url + "\n";
    out += "name       : " + (c.name.empty() ? "(empty)" : c.name) + "\n";
    out += "ownerid    : " + (c.ownerId.empty() ? "(empty)" : c.ownerId) + "\n";
    out += "ver        : " + (c.version.empty() ? "(empty)" : c.version) + "\n";
    out += "appid      : " + (c.appId.empty() ? "(unused)" : c.appId) + "\n";
    out += "username   : " + (c.username.empty() ? "(auto)" : c.username) + "\n";
    out += "require_auth: " + std::string(c.required ? "1" : "0") + "\n";
    out += "hwid       : " + Hwid() + "\n";
    return out;
}

std::string ProbeTranscript(const std::string& key) {
    const Config& c = Load();
    std::string out = DescribeConfig();
    out += "\n";

    if (c.name.empty() && c.ownerId.empty() && c.appId.empty()) {
        out += "Nothing to probe: set name / ownerid in mlesp_auth.ini.\n";
        return out;
    }

    std::string user = c.username.empty() ? ("mlesp-" + Hwid().substr(0, 12)) : c.username;
    std::string k = Trim(key);

    // This endpoint identifies the application by name + owner id rather than an
    // "appid", and only parses form-encoded bodies - a JSON body comes back
    // with the fields unread.
    auto form = [&](bool withKey, const std::string& sid) {
        std::string f = "type=init";
        if (!c.name.empty()) f += "&name=" + UrlEncode(c.name);
        if (!c.ownerId.empty()) f += "&ownerid=" + UrlEncode(c.ownerId);
        if (!c.version.empty()) f += "&ver=" + UrlEncode(c.version);
        if (!c.appId.empty()) f += "&appid=" + UrlEncode(c.appId);
        f += "&hwid=" + UrlEncode(Hwid());
        f += "&username=" + UrlEncode(user);
        f += "&sessionid=" + UrlEncode(sid);
        if (withKey) f += "&key=" + UrlEncode(k);
        return f;
    };

    const wchar_t* kForm = L"Content-Type: application/x-www-form-urlencoded";
    std::string resp, sid, working;

    // 1) init via form POST
    if (PostRequest(c.url, form(false, ""), L"POST", kForm, "", &resp) && !resp.empty()) {
        out += "--- init (form POST) ---\n" + resp + "\n\n";
        std::string s;
        if (JsonField(resp, "sessionid", &s) && !Trim(s).empty()) {
            sid = Trim(s);
            working = "form POST";
        }
    } else {
        out += "--- init (form POST) ---\n(no response)\n\n";
    }

    if (working.empty()) {
        // 2) fall back to GET with a query string
        std::string url = c.url;
        url += (url.find('?') == std::string::npos) ? "?" : "&";
        url += form(false, "");
        std::string r2;
        if (PostRequest(url, "", L"GET", kForm, "", &r2) && !r2.empty()) {
            out += "--- init (GET query) ---\n" + r2 + "\n\n";
            std::string s;
            if (JsonField(r2, "sessionid", &s) && !Trim(s).empty()) {
                sid = Trim(s);
                working = "GET query";
            }
        } else {
            out += "--- init (GET query) ---\n(no response)\n\n";
        }
    }

    if (sid.empty()) {
        out += "No session id yet, so nothing else can be tried.\n";
        return out;
    }

    out += "Working encoding: " + working + "\n";
    out += "sessionid: " + sid + "\n";

    if (k.empty()) {
        out += "No key supplied, stopping after init.\n";
        return out;
    }

    std::string licForm = form(true, sid);
    // The license call has to say type=license, not type=init.
    size_t amp = licForm.find('&');
    licForm = "type=license" + (amp == std::string::npos ? std::string() : licForm.substr(amp));

    std::string licResp;
    if (PostRequest(c.url, licForm, L"POST", kForm, "", &licResp) && !licResp.empty()) {
        out += "\n--- license (form POST) ---\n" + licResp + "\n";
    } else {
        out += "\n--- license (form POST) ---\n(no response)\n";
    }
    return out;
}
}  // namespace auth
