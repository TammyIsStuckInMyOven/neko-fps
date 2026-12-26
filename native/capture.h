#pragma once
#include "core.h"

class Capture {
    HANDLE reader = nullptr, process = nullptr;
    fs::path folder, helper;
    wstring session;
    string pending;
    int pidIndex = -1, chainIndex = -1, timeIndex = -1;
    std::map<string, Frames> chains;
    DWORD selected = 0;

    HANDLE startProcess(wstring options, HANDLE output = nullptr) {
        wstring cmd = L"\"" + helper.wstring() + L"\" --session_name " + session + L" " + options;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        if (output) {
            startup.dwFlags = STARTF_USESTDHANDLES;
            startup.hStdOutput = startup.hStdError = output;
        }
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(helper.c_str(), cmd.data(), nullptr, nullptr, output != nullptr, CREATE_NO_WINDOW,
                            nullptr, folder.c_str(), &startup, &child))
            return nullptr;
        CloseHandle(child.hThread);
        return child.hProcess;
    }

    void stopProcess() {
        if (process) {
            if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
                if (auto stop = startProcess(L"--terminate_existing_session")) {
                    WaitForSingleObject(stop, 1800);
                    CloseHandle(stop);
                }
                if (reader) {
                    CloseHandle(reader);
                    reader = nullptr;
                }
                if (WaitForSingleObject(process, 1500) == WAIT_TIMEOUT)
                    TerminateProcess(process, 0);
                WaitForSingleObject(process, 500);
            }
            CloseHandle(process);
            process = nullptr;
        }
        if (reader) {
            CloseHandle(reader);
            reader = nullptr;
        }
    }

    HANDLE connectServicePipe() {
        if (!ensureServiceRunning())
            return INVALID_HANDLE_VALUE;
        for (int attempt = 0; attempt < 10; ++attempt) {
            HANDLE pipe = CreateFileW(kCapturePipeName, GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (pipe != INVALID_HANDLE_VALUE)
                return pipe;
            DWORD err = GetLastError();
            if (err == ERROR_PIPE_BUSY) {
                WaitNamedPipeW(kCapturePipeName, 400);
            } else if (err == ERROR_FILE_NOT_FOUND) {
                Sleep(150);
            } else {
                break;
            }
        }
        return INVALID_HANDLE_VALUE;
    }

  public:
    bool denied = false, stopped = false, usingService = false;

    void start() {
        session = L"NekoFPS-" + std::to_wstring(GetCurrentProcessId());
        if (serviceInstalled()) {
            usingService = true;
            restart();
            return;
        }
        if (folder.empty()) {
            GUID id{};
            CoCreateGuid(&id);
            wchar_t guid[48]{};
            StringFromGUID2(id, guid, 48);
            folder = fs::temp_directory_path() / (L"NekoFPS-" + wstring(guid));
            if (!fs::create_directory(folder))
                throw std::runtime_error("Cannot create capture folder");
            helper = folder / L"PresentMon.exe";
        }
        if (!fs::exists(helper))
            saveFile(helper, resource(CAPTURE));
        restart();
    }

    void restart() {
        stopProcess();
        pending.clear();
        chains.clear();
        pidIndex = chainIndex = timeIndex = -1;
        denied = false;
        stopped = false;
        if (usingService || serviceInstalled()) {
            usingService = true;
            HANDLE pipe = connectServicePipe();
            if (pipe != INVALID_HANDLE_VALUE) {
                reader = pipe;
                stopped = false;
            } else {
                stopped = true;
            }
            return;
        }
        if (helper.empty()) {
            start();
            return;
        }
        if (!fs::exists(helper))
            saveFile(helper, resource(CAPTURE));
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE writer{};
        if (!CreatePipe(&reader, &writer, &sa, 262144))
            throw std::runtime_error("Capture pipe failed");
        SetHandleInformation(reader, HANDLE_FLAG_INHERIT, 0);
        process = startProcess(L"--output_stdout --v1_metrics --no_console_stats --no_track_input "
                               L"--no_track_display --no_track_gpu --stop_existing_session",
                               writer);
        CloseHandle(writer);
        stopped = !process;
    }

    void select(DWORD pid) {
        if (pid != selected) {
            chains.clear();
            selected = pid;
        }
    }

    void parse(const string &line, ULONGLONG now) {
        if (line.empty() || line[0] == '#')
            return;
        string lower = line;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return char(std::tolower(c)); });
        if (lower.find("access denied") != string::npos ||
            lower.find("performance log users") != string::npos)
            denied = true;
        bool header = line.starts_with("Application,");
        if (!header && (!selected || timeIndex < 0))
            return;
        // Process names may contain commas. Read the remaining fields from the right.
        int index = 0;
        string chain;
        unsigned long pid = 0;
        double stamp = 0;
        size_t end = line.size();
        while (end) {
            size_t start = line.rfind(',', end - 1);
            if (start == string::npos)
                break;
            auto field = std::string_view(line).substr(start + 1, end - start - 1);
            if (header) {
                if (field == "ProcessID")
                    pidIndex = index;
                if (field == "SwapChainAddress")
                    chainIndex = index;
                if (field == "TimeInSeconds" || field == "CPUStartTime")
                    timeIndex = index;
            } else {
                if (index == timeIndex)
                    stamp = strtod(line.c_str() + start + 1, nullptr);
                if (index == chainIndex)
                    chain = field;
                if (index == pidIndex)
                    pid = strtoul(line.c_str() + start + 1, nullptr, 10);
            }
            end = start;
            ++index;
        }
        if (!header && pid == selected && !chain.empty())
            chains[chain].add(stamp, now);
    }

    Stats poll(ULONGLONG now, bool low) {
        if (stopped)
            return {};
        DWORD available = 0, count = 0;
        char buffer[32768];
        bool broken = false;
        for (int i = 0; reader && i < 64; i++) {
            if (!PeekNamedPipe(reader, nullptr, 0, nullptr, &available, nullptr)) {
                broken = true;
                break;
            }
            if (!available)
                break;
            if (!ReadFile(reader, buffer, std::min<DWORD>(available, sizeof(buffer)), &count, nullptr) ||
                !count) {
                broken = true;
                break;
            }
            pending.append(buffer, count);
        }
        size_t cursor = 0, end;
        while ((end = pending.find('\n', cursor)) != string::npos) {
            auto line = pending.substr(cursor, end - cursor);
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            parse(line, now);
            cursor = end + 1;
        }
        pending.erase(0, cursor);
        if (pending.size() > 65536)
            pending.clear();
        if (usingService)
            stopped = !reader || broken;
        else
            stopped = process && WaitForSingleObject(process, 0) != WAIT_TIMEOUT;
        std::erase_if(chains, [now](auto &item) { return now - item.second.received > 1500; });
        Stats best{};
        for (auto &[key, frames] : chains) {
            Stats candidate = frames.read(low);
            if (candidate.fps > best.fps)
                best = candidate;
        }
        return best;
    }

    ~Capture() {
        stopProcess();
        if (!helper.empty())
            DeleteFileW(helper.c_str());
        if (!folder.empty())
            RemoveDirectoryW(folder.c_str());
    }
};

DWORD foregroundPid(HWND hwnd) {
    DWORD owner = 0;
    GetWindowThreadProcessId(hwnd, &owner);
    if (!owner)
        return 0;
    wchar_t name[128]{};
    GetClassNameW(hwnd, name, 128);
    if (wstring(name) == L"ApplicationFrameWindow") {
        struct Probe {
            DWORD host;
            DWORD child = 0;
        } probe{owner};
        EnumChildWindows(
            hwnd,
            [](HWND child, LPARAM lp) -> BOOL {
                auto *p = reinterpret_cast<Probe *>(lp);
                DWORD pid = 0;
                GetWindowThreadProcessId(child, &pid);
                if (pid && pid != p->host) {
                    p->child = pid;
                    return FALSE;
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&probe));
        if (probe.child)
            return probe.child;
    }
    return owner;
}

wstring processPath(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return {};
    DWORD size = 32768;
    wstring path(size, 0);
    if (!QueryFullProcessImageNameW(process, 0, path.data(), &size))
        size = 0;
    CloseHandle(process);
    path.resize(size);
    CharLowerBuffW(path.data(), size);
    return path;
}

string gameKey(const wstring &path) {
    auto utf8 = fs::path(path).filename().u8string();
    return string(utf8.begin(), utf8.end());
}

bool gameMatch(const wstring &cls, const wstring &path, RECT area, RECT monitor, bool filter) {
    if (cls == L"Progman" || cls == L"WorkerW" || cls == L"Shell_TrayWnd" || cls == L"Shell_SecondaryTrayWnd")
        return false;
    if (!filter)
        return true;
    const auto exe = gameKey(path);
    static const vector<string> ignored = {"chrome.exe",
                                           "msedge.exe",
                                           "firefox.exe",
                                           "brave.exe",
                                           "opera.exe",
                                           "vivaldi.exe",
                                           "discord.exe",
                                           "discordptb.exe",
                                           "discordcanary.exe",
                                           "steam.exe",
                                           "steamwebhelper.exe",
                                           "explorer.exe",
                                           "obs64.exe",
                                           "spotify.exe",
                                           "code.exe",
                                           "t3 code.exe",
                                           "msedgewebview2.exe",
                                           "epicgameslauncher.exe",
                                           "galaxyclient.exe",
                                           "applicationframehost.exe",
                                           "dwm.exe",
                                           "riotclientux.exe",
                                           "riotclientservices.exe",
                                           "battle.net.exe"};
    if (!exe.empty() && std::find(ignored.begin(), ignored.end(), exe) != ignored.end())
        return false;
    if (cls == L"UnityWndClass" || cls == L"UnrealWindow" || cls == L"Valve001" || cls == L"SDL_app" ||
        cls == L"GLFW30" || cls == L"LWJGL" || cls == L"WINDOWSCLIENT" || cls == L"RiotWindowClass" ||
        cls == L"TankWindowClass" || cls == L"Respawn001" || cls == L"CryENGINE" ||
        cls == L"LaunchUnrealUWindowsClient" || cls == L"R6Game" || exe.ends_with("-shipping.exe") ||
        exe == "robloxplayerbeta.exe" || exe == "robloxplayer.exe" || exe == "minecraft.windows.exe")
        return true;
    for (auto dir : {L"\\steamapps\\",
                     L"\\games\\",
                     L"\\gog games\\",
                     L"\\epic games\\",
                     L"\\xboxgames\\",
                     L"\\myvideogames\\",
                     L"\\riot games\\",
                     L"\\ubisoft game launcher\\games\\",
                     L"\\ea games\\",
                     L"\\ea desktop\\",
                     L"\\origin games\\",
                     L"\\battle.net\\",
                     L"\\blizzard\\",
                     L"\\overwatch\\",
                     L"\\rockstar games\\",
                     L"\\hoyoverse\\",
                     L"\\roblox\\",
                     L"\\.lunarclient\\",
                     L"\\.minecraft\\",
                     L"\\prismlauncher\\",
                     L"\\badlion\\",
                     L"\\modrinth\\",
                     L"\\curseforge\\"})
        if (path.find(dir) != wstring::npos)
            return true;
    return area.right > area.left && area.bottom > area.top && area.left <= monitor.left + 2 &&
           area.top <= monitor.top + 2 && area.right >= monitor.right - 2 && area.bottom >= monitor.bottom - 2;
}

bool gameWindow(HWND hwnd, const wstring &path, RECT monitor, bool filter) {
    wchar_t name[128]{};
    GetClassNameW(hwnd, name, 128);
    RECT area{};
    GetWindowRect(hwnd, &area);
    return gameMatch(name, path, area, monitor, filter);
}
