#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objidl.h>
#include <gdiplus.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <deque>
#include <numeric>
#include <map>
#include <future>
#include "json.hpp"
#include "ids.h"
#include "service_common.h"

using std::string;
using std::vector;
using std::wstring;
using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;

constexpr char version[] = "2.1.0";
#ifdef _M_ARM64
constexpr char platform[] = "arm64";
#else
constexpr char platform[] = "x64";
#endif

bool isElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    bool ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) &&
              elevation.TokenIsElevated;
    CloseHandle(token);
    return ok;
}

bool inPerfLogUsers() {
    SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
    PSID sid = nullptr;
    if (!AllocateAndInitializeSid(&ntAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, 559, 0, 0, 0, 0, 0, 0, &sid))
        return false;
    BOOL member = FALSE;
    bool ok = CheckTokenMembership(nullptr, sid, &member) && member;
    FreeSid(sid);
    return ok;
}

bool serviceInstalled() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm)
        return false;
    SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS);
    bool exists = svc != nullptr;
    if (svc)
        CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return exists;
}

bool ensureServiceRunning() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm)
        return false;
    SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS | SERVICE_START);
    if (!svc)
        svc = OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS);
    if (!svc) {
        CloseServiceHandle(scm);
        return false;
    }
    SERVICE_STATUS_PROCESS ssp{};
    DWORD needed = 0;
    bool ok = false;
    if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp),
                             &needed)) {
        if (ssp.dwCurrentState == SERVICE_RUNNING) {
            ok = true;
        } else if ((ssp.dwCurrentState == SERVICE_STOPPED && StartServiceW(svc, 0, nullptr)) ||
                   ssp.dwCurrentState == SERVICE_START_PENDING) {
            for (int i = 0; i < 30; ++i) {
                Sleep(100);
                if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp),
                                         sizeof(ssp), &needed) &&
                    ssp.dwCurrentState == SERVICE_RUNNING) {
                    ok = true;
                    break;
                }
            }
        }
    }
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok;
}

wstring currentUserAccount() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return {};
    DWORD needed = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    vector<BYTE> buf(needed);
    wstring account;
    if (needed && GetTokenInformation(token, TokenUser, buf.data(), needed, &needed)) {
        auto *user = reinterpret_cast<TOKEN_USER *>(buf.data());
        DWORD nameLen = 0, domainLen = 0;
        SID_NAME_USE use{};
        LookupAccountSidW(nullptr, user->User.Sid, nullptr, &nameLen, nullptr, &domainLen, &use);
        if (nameLen) {
            wstring name(nameLen, 0), domain(domainLen, 0);
            if (LookupAccountSidW(nullptr, user->User.Sid, name.data(), &nameLen, domain.data(), &domainLen,
                                  &use)) {
                name.resize(nameLen);
                domain.resize(domainLen);
                account = domain.empty() ? name : (domain + L"\\" + name);
            }
        }
    }
    CloseHandle(token);
    return account;
}

wstring wide(const string &s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    wstring result(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, result.data(), n);
    if (n)
        result.pop_back();
    return result;
}

string resource(int id) {
    auto entry = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!entry)
        throw std::runtime_error("Missing application resource");
    auto data = LockResource(LoadResource(nullptr, entry));
    return string(static_cast<const char *>(data), SizeofResource(nullptr, entry));
}

fs::path executable() {
    wchar_t path[32768]{};
    GetModuleFileNameW(nullptr, path, 32768);
    return path;
}

fs::path settingsFile() {
    PWSTR root = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &root)))
        throw std::runtime_error("Cannot locate LocalAppData");
    fs::path path = fs::path(root) / L"NekoFPS" / L"settings.json";
    CoTaskMemFree(root);
    return path;
}

void saveFile(const fs::path &target, const string &bytes) {
    auto temp = target;
    temp += L"." + std::to_wstring(GetCurrentProcessId()) + L".new";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot create temporary file");
    DWORD count = 0;
    bool ok = WriteFile(file, bytes.data(), (DWORD)bytes.size(), &count, nullptr) && count == bytes.size() &&
              FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok ||
        !MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        throw std::runtime_error("Cannot save file");
    }
}

Json styles;
const vector<int> sizes{12, 15, 19, 24}, opacityLevels{60, 75, 90, 100};
const vector<string> moods{"Classic", "Sleepy", "Chaos"};
const vector<string> tints{"Adaptive", "Mint", "Ice", "Lilac", "Rose", "Gold", "White"};
const vector<int> defaultKeys{0x675, 0x676, 0x677, 0x678}; // Ctrl+Alt + VK_F6 through VK_F9
const Json defaults = {{"size", 15},
                       {"opacity", 90},
                       {"corner", 0},
                       {"personality", "Classic"},
                       {"color", "Adaptive"},
                       {"metrics", 0},
                       {"transparent", false},
                       {"x", -1},
                       {"y", -1}};

Json loadConfig(const fs::path &path) {
    Json config = Json::object();
    if (std::ifstream input{path}; input)
        config = Json::parse(input, nullptr, false);
    if (!config.is_object())
        config = Json::object();
    auto normalize = [](Json &obj) {
        if (!obj.is_object())
            obj = Json::object();
        for (auto &[key, value] : defaults.items()) {
            if (!obj.contains(key) || obj[key].type() != value.type()) {
                if (!(value.is_number_integer() && obj[key].is_number_integer()))
                    obj[key] = value;
            }
        }
        auto check = [&](const char *key, const auto &valid) {
            using Value = typename std::decay_t<decltype(valid)>::value_type;
            if (std::find(valid.begin(), valid.end(), obj[key].get<Value>()) == valid.end())
                obj[key] = defaults[key];
        };
        check("size", sizes);
        check("opacity", opacityLevels);
        check("personality", moods);
        check("color", tints);
        for (string key : {"corner", "metrics"}) {
            if (obj[key] < 0 || obj[key] > 3)
                obj[key] = 0;
        }
        for (string key : {"x", "y"}) {
            if (obj[key] < -1 || obj[key] > 10000)
                obj[key] = -1;
        }
    };
    normalize(config);
    for (string key : {"games", "updates", "notify"})
        if (!config[key].is_boolean())
            config[key] = true;
    if (!config["profiles"].is_object())
        config["profiles"] = Json::object();
    for (auto &profile : config["profiles"])
        normalize(profile);
    auto &keys = config["keys"];
    if (!keys.is_array() || keys.size() != 4 || !std::all_of(keys.begin(), keys.end(), [](const Json &k) {
            return k.is_number_integer() && k > 0 && k <= 65535;
        }))
        keys = defaultKeys;
    return config;
}

struct Stats {
    int fps = 0, low = 0;
    double ms = 0;
};

struct Frames {
    std::deque<double> times;
    ULONGLONG received = 0;

    void add(double timestamp, ULONGLONG now) {
        if (!std::isfinite(timestamp) || (!times.empty() && timestamp <= times.back()))
            return;
        times.push_back(timestamp);
        received = now;
        while (times.size() > 4096 || times.front() < timestamp - 1)
            times.pop_front();
    }

    Stats read(bool low) const {
        if (times.size() < 2)
            return {};
        double duration = (times.back() - times.front()) * 1000;
        double mean = duration / (times.size() - 1);
        Stats stats{(int)std::round(1000 / mean), 0, mean};
        if (low) {
            vector<double> gaps;
            for (size_t i = 1; i < times.size(); ++i)
                gaps.push_back((times[i] - times[i - 1]) * 1000);
            size_t count = (gaps.size() + 99) / 100;
            std::partial_sort(gaps.begin(), gaps.begin() + count, gaps.end(), std::greater<double>());
            stats.low =
                (int)std::round(1000 * count / std::accumulate(gaps.begin(), gaps.begin() + count, 0.0));
        }
        return stats;
    }
};

struct Expression {
    wstring face;
    DWORD colour;
};

DWORD rgb(const string &hex) { return std::stoul(hex.substr(1), nullptr, 16); }

struct Neko {
    int current = -1, candidate = -1;
    ULONGLONG since = 0, shock = 0, celebrate = 0, lastRecord = 0, started = 0, fade = 0;
    DWORD from = 0, displayed = 0;
    std::deque<std::pair<ULONGLONG, int>> history;

    Expression react(Stats stats, const Json &style, ULONGLONG now, bool idle, int &record) {
        int band = 0;
        for (int limit : styles["cutoffs"])
            if (stats.fps > limit)
                ++band;
        if (current < 0) {
            current = band;
            started = now;
        }
        if (band != candidate) {
            candidate = band;
            since = now;
        }
        if (current != candidate && now - since >= 1000) {
            current = candidate;
            from = displayed;
            fade = now;
        }
        while (!history.empty() && now - history.front().first > 850)
            history.pop_front();
        int peak = 0;
        for (auto [time, rate] : history)
            peak = std::max(peak, rate);
        if (now >= shock && peak >= 45 && stats.fps < peak * 0.55) {
            shock = now + 750;
            history.clear();
        }
        history.emplace_back(now, stats.fps);
        if (now - started >= 1500 && stats.fps > record && !idle) {
            if (record && now - lastRecord > 10000) {
                celebrate = now + 1400;
                lastRecord = now;
            }
            record = stats.fps;
        }
        string mode = style.at("personality"), tint = style.at("color");
        auto &faces = styles.at("personalities").at(mode);
        DWORD target = rgb(styles["adaptive"][current]);
        displayed = target;
        if (fade && now - fade < 400) {
            displayed = 0;
            for (int shift : {0, 8, 16}) {
                int a = (from >> shift) & 255, b = (target >> shift) & 255;
                displayed |= (a + (b - a) * int(now - fade) / 400) << shift;
            }
        }
        Expression out{wide(faces[current]), displayed};
        if (idle)
            out = {L"(=-ω-=)", 0xaab6cb};
        else if (now < shock)
            out = {L"(=°Д°=)", 0xffabb9};
        else if (now < celebrate)
            out = {L"(=★ω★=)", 0xffda85};
        else if (current == 5 && now % 1600 < 320)
            out = {wide(faces[4]), 0xfff1a3};
        else if (now % 5000 < (mode == "Sleepy" ? 650 : mode == "Chaos" ? 100 : 160))
            out.face = L"(=-ω-=)";
        if (tint != "Adaptive")
            out.colour = rgb(styles["colors"][tint]);
        return out;
    }
};
