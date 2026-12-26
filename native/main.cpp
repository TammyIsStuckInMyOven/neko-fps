#include "core.h"
#include "capture.h"
#include "render.h"
#include "update.h"
#include <taskschd.h>

constexpr UINT trayEvent = WM_APP + 1;
constexpr UINT editPrefs = 301, showHide = 302, cycleCorner = 303, quitApp = 304, drag = 305;
constexpr UINT quickMood = 400, quickTint = 410, quickSize = 420, quickOpacity = 430;
const vector<UINT> hotActions{drag, cycleCorner, showHide, quitApp};
const vector<string> sizeLabels{"Small", "Medium", "Large", "Extra large"};
const vector<string> opacityLabels{"60%", "75%", "90%", "100%"};
const vector<string> metricLabels{"FPS", "FPS and 1% low", "FPS and frame time",
                                  "FPS, 1% low and frame time"};
constexpr wchar_t runKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t startupTaskName[] = L"NekoFPS";
constexpr CLSID kTaskSchedulerClsid{0x0f87369f, 0xa4e5, 0x4cfc, {0xbd, 0x3e, 0x73, 0xe6, 0x15, 0x45, 0x72, 0xdd}};
constexpr IID kTaskServiceIid{0x2faba4c7, 0x4da9, 0x4013, {0x96, 0x97, 0x20, 0xcc, 0x3f, 0xd4, 0x0f, 0x85}};
constexpr IID kLogonTriggerIid{0x72dade38, 0xfae4, 0x4b3e, {0xba, 0xf4, 0x5d, 0x00, 0x9a, 0xf0, 0x2b, 0x1c}};
constexpr IID kExecActionIid{0x4c3d624d, 0xfd6b, 0x49a3, {0xb9, 0xb7, 0x09, 0xcb, 0x3c, 0xd3, 0xf0, 0x47}};

template <class T> class ComPtr {
    T *ptr = nullptr;

  public:
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr &) = delete;
    ComPtr &operator=(const ComPtr &) = delete;
    void reset() {
        if (ptr) {
            ptr->Release();
            ptr = nullptr;
        }
    }
    T **put() {
        reset();
        return &ptr;
    }
    T *get() const { return ptr; }
    T *operator->() const { return ptr; }
    explicit operator bool() const { return ptr != nullptr; }
};

struct BStr {
    BSTR value = nullptr;
    explicit BStr(const wstring &s) : value(SysAllocString(s.c_str())) {}
    ~BStr() {
        if (value)
            SysFreeString(value);
    }
    BStr(const BStr &) = delete;
    BStr &operator=(const BStr &) = delete;
    operator BSTR() const { return value; }
};

VARIANT emptyVariant() {
    VARIANT v{};
    VariantInit(&v);
    return v;
}

bool openTaskRoot(ComPtr<ITaskService> &service, ComPtr<ITaskFolder> &root) {
    if (FAILED(CoCreateInstance(kTaskSchedulerClsid, nullptr, CLSCTX_INPROC_SERVER, kTaskServiceIid,
                                reinterpret_cast<void **>(service.put()))))
        return false;
    VARIANT empty = emptyVariant();
    if (FAILED(service->Connect(empty, empty, empty, empty)))
        return false;
    return SUCCEEDED(service->GetFolder(BStr(L"\\"), root.put()));
}

bool hasRunKey(wstring *value = nullptr) {
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, runKey, L"NekoFPS", RRF_RT_REG_SZ, nullptr, nullptr, &bytes) !=
        ERROR_SUCCESS)
        return false;
    if (value && bytes >= sizeof(wchar_t)) {
        value->resize(bytes / sizeof(wchar_t));
        if (RegGetValueW(HKEY_CURRENT_USER, runKey, L"NekoFPS", RRF_RT_REG_SZ, nullptr, value->data(),
                         &bytes) == ERROR_SUCCESS) {
            while (!value->empty() && value->back() == L'\0')
                value->pop_back();
        }
    }
    return true;
}

bool setRunKey(bool enabled) {
    if (!enabled) {
        LONG r = RegDeleteKeyValueW(HKEY_CURRENT_USER, runKey, L"NekoFPS");
        return r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND;
    }
    wstring cmd = L"\"" + executable().wstring() + L"\"";
    return RegSetKeyValueW(HKEY_CURRENT_USER, runKey, L"NekoFPS", REG_SZ, cmd.c_str(),
                           DWORD((cmd.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool hasStartupTask() {
    ComPtr<ITaskService> service;
    ComPtr<ITaskFolder> root;
    ComPtr<IRegisteredTask> task;
    return openTaskRoot(service, root) &&
           SUCCEEDED(root->GetTask(BStr(startupTaskName), task.put())) && task;
}

bool setStartupTask(bool enabled, HRESULT *errOut = nullptr) {
    ComPtr<ITaskService> service;
    ComPtr<ITaskFolder> root;
    if (!openTaskRoot(service, root)) {
        if (errOut)
            *errOut = E_FAIL;
        return false;
    }
    if (!enabled) {
        HRESULT hr = root->DeleteTask(BStr(startupTaskName), 0);
        if (errOut)
            *errOut = hr;
        return SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ||
               hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
    }
    ComPtr<ITaskDefinition> def;
    ComPtr<IRegistrationInfo> regInfo;
    ComPtr<IPrincipal> principal;
    ComPtr<ITaskSettings> taskSettings;
    ComPtr<ITriggerCollection> triggers;
    ComPtr<ITrigger> trigger;
    ComPtr<ILogonTrigger> logon;
    ComPtr<IActionCollection> actions;
    ComPtr<IAction> action;
    ComPtr<IExecAction> exec;
    ComPtr<IRegisteredTask> registered;
    HRESULT hr = service->NewTask(0, def.put());
    if (SUCCEEDED(hr) && SUCCEEDED(def->get_RegistrationInfo(regInfo.put())))
        regInfo->put_Description(BStr(L"Start Neko FPS at sign-in with frame capture permissions"));
    if (SUCCEEDED(hr))
        hr = def->get_Principal(principal.put());
    if (SUCCEEDED(hr))
        hr = principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN);
    if (SUCCEEDED(hr))
        hr = principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST);
    if (SUCCEEDED(hr))
        hr = def->get_Settings(taskSettings.put());
    if (SUCCEEDED(hr)) {
        taskSettings->put_DisallowStartIfOnBatteries(VARIANT_FALSE);
        taskSettings->put_StopIfGoingOnBatteries(VARIANT_FALSE);
        taskSettings->put_ExecutionTimeLimit(BStr(L"PT0S"));
        taskSettings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW);
        taskSettings->put_AllowDemandStart(VARIANT_TRUE);
        taskSettings->put_StartWhenAvailable(VARIANT_TRUE);
        taskSettings->put_Enabled(VARIANT_TRUE);
    }
    if (SUCCEEDED(hr))
        hr = def->get_Triggers(triggers.put());
    if (SUCCEEDED(hr))
        hr = triggers->Create(TASK_TRIGGER_LOGON, trigger.put());
    if (SUCCEEDED(hr))
        hr = trigger->QueryInterface(kLogonTriggerIid, reinterpret_cast<void **>(logon.put()));
    if (SUCCEEDED(hr)) {
        wstring account = currentUserAccount();
        if (!account.empty())
            logon->put_UserId(BStr(account));
        logon->put_Enabled(VARIANT_TRUE);
    }
    if (SUCCEEDED(hr))
        hr = def->get_Actions(actions.put());
    if (SUCCEEDED(hr))
        hr = actions->Create(TASK_ACTION_EXEC, action.put());
    if (SUCCEEDED(hr))
        hr = action->QueryInterface(kExecActionIid, reinterpret_cast<void **>(exec.put()));
    if (SUCCEEDED(hr))
        hr = exec->put_Path(BStr(executable().wstring()));
    if (SUCCEEDED(hr))
        exec->put_WorkingDirectory(BStr(executable().parent_path().wstring()));
    VARIANT empty = emptyVariant();
    if (SUCCEEDED(hr))
        hr = root->RegisterTaskDefinition(BStr(startupTaskName), def.get(), TASK_CREATE_OR_UPDATE, empty,
                                          empty, TASK_LOGON_INTERACTIVE_TOKEN, empty, registered.put());
    if (errOut)
        *errOut = hr;
    if (SUCCEEDED(hr))
        setRunKey(false);
    return SUCCEEDED(hr);
}

bool startup() { return hasStartupTask() || hasRunKey(); }

void syncStartupOnLaunch(const wstring &flag) {
    bool svc = serviceInstalled();
    if (flag == L"--enable-startup") {
        if (!svc && isElevated())
            setStartupTask(true);
        else
            setRunKey(true);
        return;
    }
    if (flag == L"--disable-startup") {
        setRunKey(false);
        setStartupTask(false);
        return;
    }
    if (svc) {
        wstring existing;
        if (hasRunKey(&existing)) {
            wstring desired = L"\"" + executable().wstring() + L"\"";
            if (_wcsicmp(existing.c_str(), desired.c_str()) != 0)
                setRunKey(true);
        }
        return;
    }
    if (isElevated()) {
        if (hasRunKey() || hasStartupTask())
            setStartupTask(true);
    } else if (!hasStartupTask()) {
        wstring existing;
        if (hasRunKey(&existing)) {
            wstring desired = L"\"" + executable().wstring() + L"\"";
            if (_wcsicmp(existing.c_str(), desired.c_str()) != 0)
                setRunKey(true);
        }
    }
}

RECT monitorArea(HWND window) {
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info);
    return info.rcMonitor;
}

template <class T> int indexOf(const vector<T> &options, const Json &value) {
    return int(std::find(options.begin(), options.end(), value.get<T>()) - options.begin());
}

class App;
App *app = nullptr;
INT_PTR CALLBACK dialogProc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK windowProc(HWND, UINT, WPARAM, LPARAM);

class App {
    fs::path settings = settingsFile();
    Json config = loadConfig(settings);
    HWND window{}, dialog{}, foreground{};
    std::unique_ptr<Hud> hud;
    NOTIFYICONDATAW tray{};
    Capture capture;
    bool demo = false, hidden = false, dragging = false, moving = false, errorShown = false;
    bool captureNeedRestart = false;
    int captureRetries = 0;
    POINT offset{};
    DWORD pid = 0;
    wstring path, lastTip;
    string selected, current, dragProfile;
    vector<string> profileNames;
    Neko neko;
    std::map<string, int> records;
    ULONGLONG begin = GetTickCount64(), ready = begin + 3000, nextCheck = begin + 6000, nextRetry = 0;
    std::future<Release> update;
    bool manual = false, installed = false;
    UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    void updateTrayTip() {
        wstring tip = L"Neko FPS " + wide(version);
        if (demo)
            tip += L" · Preview";
        else if (capture.denied)
            tip += L" · Click Enable FPS";
        else if (capture.stopped && captureRetries >= 3)
            tip += L" · Capture stopped";
        if (tip == lastTip)
            return;
        lastTip = tip;
        lstrcpynW(tray.szTip, tip.c_str(), 128);
        tray.uFlags = NIF_TIP;
        Shell_NotifyIconW(NIM_MODIFY, &tray);
        tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    }

    Json &profile(const string &name) {
        auto &profiles = config["profiles"];
        if (!name.empty() && profiles.contains(name))
            return profiles[name];
        return config;
    }

    void message(const wstring &text) {
        if (dialog)
            SetDlgItemTextW(dialog, MESSAGE, text.c_str());
        else {
            tray.uFlags = NIF_INFO;
            lstrcpynW(tray.szInfoTitle, L"Neko FPS", 64);
            lstrcpynW(tray.szInfo, text.c_str(), 256);
            tray.dwInfoFlags = NIIF_INFO;
            Shell_NotifyIconW(NIM_MODIFY, &tray);
            tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        }
    }

    void save() {
        try {
            fs::create_directories(settings.parent_path());
            saveFile(settings, config.dump(2));
        } catch (...) {
            message(L"Could not save preferences in LocalAppData.");
        }
        if (dialog)
            InvalidateRect(GetDlgItem(dialog, PREVIEW), nullptr, FALSE);
    }

    bool bindKeys(const vector<int> &keys) {
        for (auto id : hotActions)
            UnregisterHotKey(window, id);
        bool success = true;
        for (size_t i = 0; i < keys.size(); i++) {
            int key = LOBYTE(keys[i]), mods = HIBYTE(keys[i]);
            UINT flags = MOD_NOREPEAT;
            if (mods & HOTKEYF_ALT)
                flags |= MOD_ALT;
            if (mods & HOTKEYF_CONTROL)
                flags |= MOD_CONTROL;
            if (mods & HOTKEYF_SHIFT)
                flags |= MOD_SHIFT;
            if (!key || !(flags & (MOD_ALT | MOD_CONTROL | MOD_SHIFT)) ||
                !RegisterHotKey(window, hotActions[i], flags, key))
                success = false;
        }
        return success;
    }

    void check(bool userRequest) {
        if (demo || update.valid() || installed)
            return;
        manual = userRequest;
        nextCheck = GetTickCount64() + 86400000;
        if (manual)
            message(L"Checking for updates…");
        update = std::async(std::launch::async, [] { return downloadUpdate(); });
    }

    void handleUpdate(ULONGLONG now) {
        if (config["updates"] && now >= nextCheck)
            check(false);
        if (!update.valid() || update.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        try {
            auto release = update.get();
            if (!manual && !config["updates"])
                return;
            if (release.tag.empty()) {
                if (manual)
                    message(L"You're up to date.");
                return;
            }
            installUpdate(release.data);
            installed = true;
            if (manual || config["notify"])
                message(L"Installed v" + wide(release.tag) + L". Reopen Neko FPS to use it.");
        } catch (const std::exception &e) {
            if (manual)
                message(L"Update failed. " + wide(e.what()));
        }
    }

    void preview() {
        hidden = false;
        ready = GetTickCount64() + 3000;
    }

    void toggleDrag() {
        dragging = !dragging;
        if (dragging) {
            dragProfile = dialog ? selected : current;
            hidden = false;
        } else {
            moving = false;
            if (GetCapture() == window)
                ReleaseCapture();
        }
        auto ex = GetWindowLongPtrW(window, GWL_EXSTYLE);
        SetWindowLongPtrW(window, GWL_EXSTYLE, dragging ? ex & ~WS_EX_TRANSPARENT : ex | WS_EX_TRANSPARENT);
        SetCursor(LoadCursorW(nullptr, dragging ? IDC_SIZEALL : IDC_ARROW));
        if (dialog)
            SetDlgItemTextW(dialog, POSITION, dragging ? L"Cancel drag" : L"Drag overlay");
        hud->hide();
    }

    void releaseDrag() {
        RECT area = monitorArea(window), r{};
        GetWindowRect(window, &r);
        auto &prefs = profile(dragProfile);
        prefs["x"] = std::clamp(
            MulDiv(r.left - area.left, 10000, std::max(1L, area.right - area.left - r.right + r.left)), 0,
            10000);
        prefs["y"] = std::clamp(
            MulDiv(r.top - area.top, 10000, std::max(1L, area.bottom - area.top - r.bottom + r.top)), 0,
            10000);
        toggleDrag();
        save();
        preview();
    }

    void tick() {
        ULONGLONG now = GetTickCount64();
        if (!demo && captureNeedRestart && now >= nextRetry) {
            captureNeedRestart = false;
            errorShown = false;
            try {
                capture.restart();
            } catch (...) {
                capture.stopped = true;
            }
            updateTrayTip();
            if (dialog)
                refreshSettings();
        }
        HWND focus = GetForegroundWindow();
        DWORD owner = foregroundPid(focus);
        bool own = owner == GetCurrentProcessId();
        bool focusChanged = false;
        if (!own && (focus != foreground || pid != owner)) {
            foreground = focus;
            pid = owner;
            path = processPath(pid);
            current = gameKey(path);
            neko = Neko{};
            focusChanged = true;
        }
        RECT area = monitorArea(dialog && (own || dragging) ? dialog : foreground);
        bool eligible =
            !hidden && !own && focus &&
            (config["profiles"].contains(current) || gameWindow(focus, path, area, config["games"]));
        auto &prefs = profile(dragging ? dragProfile : (dialog && own ? selected : current));
        Stats stats{};
        if (demo) {
            int fps = 120 + int(10 * sin(now / 500.0));
            stats = {fps, 89, 1000. / fps};
        } else {
            capture.select(eligible ? pid : 0);
            stats = capture.poll(now, prefs["metrics"].get<int>() & 1);
            if (stats.fps > 0)
                captureRetries = 0;
            if (capture.stopped) {
                if (!capture.denied && captureRetries < 3 && !captureNeedRestart) {
                    static constexpr ULONGLONG backoffs[] = {2000, 5000, 10000};
                    captureNeedRestart = true;
                    nextRetry = now + backoffs[captureRetries++];
                } else if ((capture.denied || captureRetries >= 3) && !errorShown) {
                    errorShown = true;
                    updateTrayTip();
                    openSettings();
                    return;
                }
            }
            updateTrayTip();
            handleUpdate(now);
        }
        if (hidden) {
            hud->hide();
            return;
        }
        if (!dragging && stats.fps > 0) {
            LASTINPUTINFO last{sizeof(last)};
            bool idle = GetLastInputInfo(&last) && DWORD(now - last.dwTime) > 60000;
            auto cat = neko.react(stats, prefs, now, idle, records[current]);
            hud->draw(area, prefs, cat, stats, false, L"", focusChanged);
        } else if (dragging || now < ready) {
            auto cat = Neko{}.react({120, 0, 0}, prefs, 1250, false, records[current]);
            hud->draw(area, prefs, cat, {}, dragging, dragging ? L"Drag me" : L"Ready", focusChanged);
        } else
            hud->hide();
    }

    void combo(int id, const vector<string> &items, int index) {
        HWND box = GetDlgItem(dialog, id);
        ComboBox_ResetContent(box);
        for (auto &item : items)
            ComboBox_AddString(box, wide(item).c_str());
        ComboBox_SetCurSel(box, index);
    }

    void refreshSettings() {
        auto &style = profile(selected);
        profileNames = {""};
        vector<string> labels{"All games"};
        for (auto &[key, entry] : config["profiles"].items()) {
            profileNames.push_back(key);
            labels.push_back(key);
        }
        combo(PROFILE, labels, indexOf(profileNames, selected));
        EnableWindow(GetDlgItem(dialog, REMOVE_GAME), !selected.empty());
        combo(PERSONALITY, moods, indexOf(moods, style["personality"]));
        combo(COLOUR, tints, indexOf(tints, style["color"]));
        combo(SIZEBOX, sizeLabels, indexOf(sizes, style["size"]));
        combo(OPACITY, opacityLabels, indexOf(opacityLevels, style["opacity"]));
        combo(METRICS, metricLabels, style["metrics"]);
        CheckDlgButton(dialog, TRANSPARENT_BG, style["transparent"] ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, FILTER, config["games"] ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, UPDATES, config["updates"] ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, NOTIFY, config["notify"] ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, STARTUP, startup() ? BST_CHECKED : BST_UNCHECKED);
        for (int i = 0; i < 4; i++)
            SendDlgItemMessageW(dialog, HK_MOVE + i, HKM_SETHOTKEY, config["keys"][i].get<int>(), 0);
        SetDlgItemTextW(dialog, CAPTURE_STATUS,
                        demo ? L"Preview mode · simulated frames"
                        : capture.denied
                            ? L"Windows needs permission for frame capture. Click Enable FPS once."
                        : capture.stopped
                            ? (capture.usingService
                                   ? L"Capture service is not running. Reopen Neko FPS or run the installer."
                                   : L"Capture stopped. Click Enable FPS or restart to retry.")
                        : capture.usingService
                            ? L"Frame capture active (service). Drag once to place the counter."
                            : L"Frame capture active. Drag once to place the counter.");
        ShowWindow(GetDlgItem(dialog, RETRY),
                   capture.denied || (capture.stopped && !capture.usingService) ? SW_SHOW : SW_HIDE);
        EnableWindow(GetDlgItem(dialog, CHECK_UPDATE), !demo && !installed);
        InvalidateRect(GetDlgItem(dialog, PREVIEW), nullptr, FALSE);
    }

    void openSettings() {
        if (!dialog) {
            selected = config["profiles"].contains(current) ? current : "";
            dialog = CreateDialogW(GetModuleHandle(nullptr), MAKEINTRESOURCE(CONFIG), nullptr, dialogProc);
            if (!dialog)
                throw std::runtime_error("Cannot create settings window");
            SetWindowTextW(dialog, (L"Neko FPS   ·   " + wide(version)).c_str());
            SendMessageW(dialog, WM_SETICON, ICON_SMALL, (LPARAM)tray.hIcon);
            SetTimer(dialog, 1, 180, nullptr);
        }
        refreshSettings();
        ShowWindow(dialog, SW_RESTORE);
        SetForegroundWindow(dialog);
    }

    void addGame() {
        wchar_t file[32768]{};
        OPENFILENAMEW info{sizeof(info)};
        info.hwndOwner = dialog;
        info.lpstrFilter = L"Game executable\0*.exe\0\0";
        info.lpstrFile = file;
        info.nMaxFile = 32768;
        info.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameW(&info))
            return;
        CharLowerBuffW(file, lstrlenW(file));
        selected = gameKey(file);
        if (!config["profiles"].contains(selected)) {
            Json prefs = defaults;
            for (auto &[key, value] : prefs.items())
                value = config[key];
            config["profiles"][selected] = prefs;
        }
        refreshSettings();
        save();
        message(L"Changes apply to games named " + wide(selected) + L".");
    }

    void keyEdited() {
        vector<int> keys;
        for (int i = 0; i < 4; i++)
            keys.push_back(SendDlgItemMessageW(dialog, HK_MOVE + i, HKM_GETHOTKEY, 0, 0));
        if (keys == config["keys"].get<vector<int>>())
            return;
        if (bindKeys(keys)) {
            config["keys"] = keys;
            save();
            message(L"Shortcuts saved.");
        } else {
            bindKeys(config["keys"].get<vector<int>>());
            refreshSettings();
            message(L"Use a free shortcut with Ctrl, Alt or Shift.");
        }
    }

    void menu() {
        HMENU popup = CreatePopupMenu();
        if (!demo && (capture.denied || capture.stopped)) {
            AppendMenuW(popup, MF_STRING, RETRY, L"Enable FPS (Admin)…");
            AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
        }
        AppendMenuW(popup, MF_STRING, editPrefs, L"Settings…");
        SetMenuDefaultItem(popup, editPrefs, FALSE);
        AppendMenuW(popup, hidden ? 0 : MF_CHECKED, showHide, L"Show overlay");
        AppendMenuW(popup, 0, TEST_OVERLAY, L"Test overlay");
        AppendMenuW(popup, 0, drag, dragging ? L"Cancel drag" : L"Drag overlay");
        AppendMenuW(popup, 0, cycleCorner, L"Next corner");
        AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
        auto sub = [&](LPCWSTR label, int first, const vector<string> &items, int chosen) {
            HMENU group = CreatePopupMenu();
            for (int i = 0; i < (int)items.size(); i++)
                AppendMenuW(group, i == chosen ? MF_CHECKED : 0, first + i, wide(items[i]).c_str());
            AppendMenuW(popup, MF_POPUP, (UINT_PTR)group, label);
        };
        auto &prefs = profile(current);
        sub(L"Personality", quickMood, moods, indexOf(moods, prefs["personality"]));
        sub(L"Colour", quickTint, tints, indexOf(tints, prefs["color"]));
        sub(L"Size", quickSize, sizeLabels, indexOf(sizes, prefs["size"]));
        sub(L"Opacity", quickOpacity, opacityLabels, indexOf(opacityLevels, prefs["opacity"]));
        AppendMenuW(popup, config["games"] ? MF_CHECKED : 0, FILTER, L"Games only");
        AppendMenuW(popup, startup() ? MF_CHECKED : 0, STARTUP, L"Start with Windows");
        AppendMenuW(popup, config["updates"] ? MF_CHECKED : 0, UPDATES, L"Automatic updates");
        AppendMenuW(popup, installed || update.valid() || demo ? MF_GRAYED : 0, CHECK_UPDATE,
                    installed ? L"Reopen to use the new version" : L"Check for updates");
        AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(popup, 0, quitApp, L"Quit");
        POINT pt;
        GetCursorPos(&pt);
        SetForegroundWindow(window);
        auto choice = TrackPopupMenu(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, window, nullptr);
        DestroyMenu(popup);
        if (choice)
            action(choice);
    }

    void action(int id) {
        auto &prefs = profile(current);
        switch (id) {
        case quitApp:
            PostQuitMessage(0);
            return;
        case editPrefs:
            openSettings();
            return;
        case drag:
        case POSITION:
            toggleDrag();
            return;
        case showHide:
            if (dragging)
                toggleDrag();
            hidden = !hidden;
            if (!hidden)
                preview();
            return;
        case cycleCorner:
            prefs["corner"] = (prefs["corner"].get<int>() + 1) % 4;
            prefs["x"] = prefs["y"] = -1;
            break;
        case CHECK_UPDATE:
            check(true);
            return;
        case FILTER:
            config["games"] = !config["games"].get<bool>();
            break;
        case UPDATES:
            config["updates"] = !config["updates"].get<bool>();
            break;
        case NOTIFY:
            config["notify"] = !config["notify"].get<bool>();
            break;
        case STARTUP:
            if (!startup()) {
                if (serviceInstalled()) {
                    if (!setRunKey(true))
                        message(L"Windows couldn't enable startup.");
                } else if (isElevated()) {
                    if (!setStartupTask(true))
                        message(L"Windows couldn't enable startup.");
                } else if (!capture.denied && !capture.stopped) {
                    if (!setRunKey(true))
                        message(L"Windows couldn't enable startup.");
                } else {
                    restart = true;
                    restartArgs = L"--enable-startup";
                    PostQuitMessage(0);
                    return;
                }
            } else {
                setRunKey(false);
                if (hasStartupTask()) {
                    HRESULT hr = S_OK;
                    if (!setStartupTask(false, &hr)) {
                        if (!isElevated()) {
                            restart = true;
                            restartArgs = L"--disable-startup";
                            PostQuitMessage(0);
                            return;
                        }
                        message(L"Windows couldn't remove the startup task.");
                    }
                }
            }
            if (dialog)
                refreshSettings();
            return;
        case RETRY:
            restart = true;
            restartArgs.clear();
            PostQuitMessage(0);
            return;
        case TEST_OVERLAY:
            preview();
            return;
        default:
            if (id >= quickMood && id < quickMood + 3)
                prefs["personality"] = moods[id - quickMood];
            else if (id >= quickTint && id < quickTint + 7)
                prefs["color"] = tints[id - quickTint];
            else if (id >= quickSize && id < quickSize + 4)
                prefs["size"] = sizes[id - quickSize];
            else if (id >= quickOpacity && id < quickOpacity + 4)
                prefs["opacity"] = opacityLevels[id - quickOpacity];
            else
                return;
        }
        if (dialog)
            refreshSettings();
        save();
        preview();
    }

  public:
    bool restart = false;
    wstring restartArgs;

    INT_PTR onDialog(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_CLOSE || (msg == WM_COMMAND && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL))) {
            KillTimer(window, 3);
            if (!demo)
                keyEdited();
            if (dragging)
                toggleDrag();
            DestroyWindow(hwnd);
            dialog = nullptr;
            return TRUE;
        }
        if (msg == WM_TIMER) {
            InvalidateRect(GetDlgItem(hwnd, PREVIEW), nullptr, FALSE);
            return TRUE;
        }
        if (msg == WM_DRAWITEM && wp == PREVIEW) {
            auto item = (DRAWITEMSTRUCT *)lp;
            auto &style = profile(selected);
            Gdiplus::Graphics graphics(item->hDC);
            graphics.Clear(Gdiplus::Color(255, 38, 42, 55));
            const int rates[] = {120, 188, 268, 346, 26, 53};
            auto now = GetTickCount64() - begin;
            int fps = rates[(now / 2400) % 6], record = 0;
            Stats stats{fps, int(fps * .82), 1000. / fps};
            int h = 2 * style["size"].get<int>(), metrics = style["metrics"];
            int w = MulDiv(136 + ((metrics & 1) ? 87 : 0) + ((metrics & 2) ? 68 : 0), h, 30);
            float fit = std::min(1.f, (item->rcItem.right - 8.f) / w);
            graphics.TranslateTransform((item->rcItem.right - fit * w) / 2,
                                        (item->rcItem.bottom - fit * h) / 2);
            graphics.ScaleTransform(fit, fit);
            paintBadge(graphics, Neko{}.react(stats, style, now, false, record), stats, style, w, h, false);
            int alpha = 255 * (100 - style["opacity"].get<int>()) / 100;
            Gdiplus::SolidBrush veil(Gdiplus::Color(alpha, 38, 42, 55));
            graphics.FillRectangle(&veil, 0, 0, w, h);
            return TRUE;
        }
        if (msg != WM_COMMAND || !dialog)
            return FALSE;
        int id = LOWORD(wp);
        if (id >= HK_MOVE && id <= HK_QUIT) {
            if (HIWORD(wp) == EN_CHANGE && GetFocus() == GetDlgItem(dialog, id))
                SetTimer(window, 3, 650, nullptr);
            return TRUE;
        }
        if (id >= PROFILE && id <= METRICS) {
            if (HIWORD(wp) != CBN_SELCHANGE)
                return FALSE;
            int idx = ComboBox_GetCurSel(GetDlgItem(hwnd, id));
            if (idx < 0)
                return TRUE;
            auto &prefs = profile(selected);
            switch (id) {
            case PROFILE:
                selected = profileNames.at(idx);
                refreshSettings();
                return TRUE;
            case PERSONALITY:
                prefs["personality"] = moods.at(idx);
                break;
            case COLOUR:
                prefs["color"] = tints.at(idx);
                break;
            case SIZEBOX:
                prefs["size"] = sizes.at(idx);
                break;
            case OPACITY:
                prefs["opacity"] = opacityLevels.at(idx);
                break;
            case METRICS:
                prefs["metrics"] = idx;
                break;
            }
            save();
            return TRUE;
        }
        switch (id) {
        case TRANSPARENT_BG:
            profile(selected)["transparent"] = IsDlgButtonChecked(dialog, id) == BST_CHECKED;
            save();
            break;
        case DEFAULT_KEYS:
            if (bindKeys(defaultKeys)) {
                config["keys"] = defaultKeys;
                save();
                refreshSettings();
            } else {
                bindKeys(config["keys"].get<vector<int>>());
                message(L"A default shortcut is already in use.");
            }
            break;
        case ADD_GAME:
            addGame();
            break;
        case REMOVE_GAME:
            config["profiles"].erase(selected);
            selected.clear();
            save();
            refreshSettings();
            break;
        case RETRY:
            restart = true;
            PostQuitMessage(0);
            break;
        default:
            action(id);
        }
        return TRUE;
    }

    LRESULT onWindow(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == taskbarCreated)
            Shell_NotifyIconW(NIM_ADD, &tray);
        switch (msg) {
        case WM_TIMER:
            if (wp == 1)
                tick();
            if (wp == 3) {
                KillTimer(window, 3);
                if (dialog)
                    keyEdited();
            }
            return 0;
        case WM_HOTKEY:
            action(int(wp));
            return 0;
        case trayEvent:
            if (lp == WM_RBUTTONUP)
                menu();
            if (lp == WM_LBUTTONUP)
                openSettings();
            return 0;
        case WM_SETCURSOR:
            if (dragging) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN:
            if (dragging) {
                moving = true;
                offset = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                SetCapture(hwnd);
            }
            return 0;
        case WM_MOUSEMOVE:
            if (moving) {
                POINT cursor;
                GetCursorPos(&cursor);
                SetWindowPos(hwnd, nullptr, cursor.x - offset.x, cursor.y - offset.y, 0, 0,
                             SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
            }
            return 0;
        case WM_LBUTTONUP:
            if (moving)
                releaseDrag();
            return 0;
        case WM_CAPTURECHANGED:
            if (moving)
                toggleDrag();
            return 0;
        case WM_POWERBROADCAST:
            if (!demo && (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND)) {
                captureRetries = 0;
                captureNeedRestart = true;
                nextRetry = GetTickCount64() + 1500;
            }
            return TRUE;
        case WM_CLOSE:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    void run(bool previewOnly, const wstring &flag) {
        demo = previewOnly;
        auto module = GetModuleHandle(nullptr);
        WNDCLASSW wc{};
        wc.hInstance = module;
        wc.lpszClassName = demo ? L"NekoFPSDemo" : L"NekoFPSOverlay";
        wc.lpfnWndProc = windowProc;
        wc.hIcon = LoadIconW(module, MAKEINTRESOURCE(APPICON));
        RegisterClassW(&wc);
        window = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
            wc.lpszClassName, L"Neko FPS", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, module, nullptr);
        if (!window)
            throw std::runtime_error("Could not create the overlay");
        hud = std::make_unique<Hud>(window);
        tray.cbSize = sizeof(tray);
        tray.hWnd = window;
        tray.uID = 1;
        tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        tray.hIcon = wc.hIcon;
        tray.uCallbackMessage = trayEvent;
        lastTip = L"Neko FPS " + wide(version);
        lstrcpynW(tray.szTip, lastTip.c_str(), 128);
        Shell_NotifyIconW(NIM_ADD, &tray);
        if (!demo) {
            syncStartupOnLaunch(flag);
            capture.start();
            if (!bindKeys(config["keys"].get<vector<int>>()))
                message(L"One or more shortcuts are in use. Pick a different shortcut in Settings.");
        } else
            openSettings();
        SetTimer(window, 1, 80, nullptr);
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (dialog && IsDialogMessageW(dialog, &msg))
                continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (dialog)
            DestroyWindow(dialog);
        Shell_NotifyIconW(NIM_DELETE, &tray);
        DestroyWindow(window);
    }
};

INT_PTR CALLBACK dialogProc(HWND h, UINT m, WPARAM w, LPARAM l) { return app->onDialog(h, m, w, l); }
LRESULT CALLBACK windowProc(HWND h, UINT m, WPARAM w, LPARAM l) { return app->onWindow(h, m, w, l); }

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR command, int) {
    wstring arg(command ? command : L"");
    while (!arg.empty() && iswspace(arg.front()))
        arg.erase(arg.begin());
    while (!arg.empty() && iswspace(arg.back()))
        arg.pop_back();
    bool demo = arg == L"--preview";
    bool noElevate = arg == L"--no-elevate";
    const wchar_t *mutexName = demo ? L"Local\\NekoFPS.Preview" : L"Local\\NekoFPS.Overlay";
    HANDLE mutex = CreateMutexW(nullptr, FALSE, mutexName);
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex)
            CloseHandle(mutex);
        return 0;
    }
    if (!demo && !noElevate && !isElevated() && !inPerfLogUsers() && !serviceInstalled()) {
        CloseHandle(mutex);
        HINSTANCE launched =
            ShellExecuteW(nullptr, L"runas", executable().c_str(), arg.empty() ? nullptr : arg.c_str(),
                          nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(launched) > 32)
            return 0;
        mutex = CreateMutexW(nullptr, FALSE, mutexName);
        if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
            if (mutex)
                CloseHandle(mutex);
            return 0;
        }
    }
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token;
    Gdiplus::GdiplusStartup(&token, &input, nullptr);
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_WIN95_CLASSES};
    InitCommonControlsEx(&controls);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool restart = false;
    wstring restartArgs;
    int result = 0;
    try {
        styles = Json::parse(resource(STYLES));
        App instance;
        app = &instance;
        instance.run(demo, arg);
        restart = instance.restart;
        restartArgs = instance.restartArgs;
    } catch (const std::exception &error) {
        MessageBoxW(nullptr, wide(error.what()).c_str(), L"Neko FPS", MB_ICONERROR);
        result = 1;
    }
    CloseHandle(mutex);
    if (restart)
        ShellExecuteW(nullptr, L"runas", executable().c_str(),
                      restartArgs.empty() ? nullptr : restartArgs.c_str(), nullptr, SW_SHOWNORMAL);
    CoUninitialize();
    Gdiplus::GdiplusShutdown(token);
    return result;
}
