#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <commctrl.h>
#include <sddl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <taskschd.h>
#include <tlhelp32.h>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>
#include "service_common.h"
#include "setup_ids.h"

namespace fs = std::filesystem;
using std::string;
using std::wstring;

namespace {

constexpr wchar_t kVersionW[] = L"2.1.0";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kUninstallKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\NekoFPS";
constexpr CLSID kTaskSchedulerClsid{0x0f87369f, 0xa4e5, 0x4cfc, {0xbd, 0x3e, 0x73, 0xe6, 0x15, 0x45, 0x72, 0xdd}};
constexpr IID kTaskServiceIid{0x2faba4c7, 0x4da9, 0x4013, {0x96, 0x97, 0x20, 0xcc, 0x3f, 0xd4, 0x0f, 0x85}};

wstring wide(const string &s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    wstring out(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
    if (n)
        out.pop_back();
    return out;
}

fs::path selfPath() {
    wchar_t buf[32768]{};
    GetModuleFileNameW(nullptr, buf, 32768);
    return buf;
}

fs::path knownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &raw)))
        throw std::runtime_error("Cannot resolve Windows folder");
    fs::path result(raw);
    CoTaskMemFree(raw);
    return result;
}

fs::path installDir() { return knownFolder(FOLDERID_ProgramFiles) / L"Neko FPS"; }

string loadResource(int id) {
    HRSRC entry = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!entry)
        throw std::runtime_error("Installer payload is missing");
    HGLOBAL loaded = LoadResource(nullptr, entry);
    void *data = LockResource(loaded);
    return string(static_cast<const char *>(data), SizeofResource(nullptr, entry));
}

void writeAll(const fs::path &target, const string &bytes) {
    fs::create_directories(target.parent_path());
    auto temp = target;
    temp += L".new";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Could not write file: " + target.filename().string());
    DWORD written = 0;
    bool ok = WriteFile(file, bytes.data(), DWORD(bytes.size()), &written, nullptr) &&
              written == bytes.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok || !MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        throw std::runtime_error("Could not replace file: " + target.filename().string());
    }
}

void writeRegString(HKEY root, const wchar_t *subkey, const wchar_t *name, const wstring &value) {
    RegSetKeyValueW(root, subkey, name, REG_SZ, value.c_str(), DWORD((value.size() + 1) * sizeof(wchar_t)));
}

void writeRegDword(HKEY root, const wchar_t *subkey, const wchar_t *name, DWORD value) {
    RegSetKeyValueW(root, subkey, name, REG_DWORD, &value, sizeof(value));
}

bool isAlreadyInstalled() {
    return fs::exists(installDir() / L"Neko FPS.exe") || fs::exists(installDir() / L"NekoFPSService.exe");
}

void stopOverlayApp() {
    for (auto cls : {L"NekoFPSOverlay", L"NekoFPSDemo"}) {
        if (HWND hwnd = FindWindowW(cls, nullptr))
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
    Sleep(350);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return;
    PROCESSENTRY32W entry{sizeof(entry)};
    DWORD selfPid = GetCurrentProcessId();
    if (Process32FirstW(snap, &entry)) {
        do {
            if (entry.th32ProcessID == selfPid)
                continue;
            if (_wcsicmp(entry.szExeFile, L"Neko FPS.exe") == 0 ||
                _wcsicmp(entry.szExeFile, L"PresentMon.exe") == 0) {
                if (HANDLE proc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, entry.th32ProcessID)) {
                    TerminateProcess(proc, 0);
                    WaitForSingleObject(proc, 1500);
                    CloseHandle(proc);
                }
            }
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);
}

void stopServiceIfRunning(SC_HANDLE svc) {
    SERVICE_STATUS status{};
    ControlService(svc, SERVICE_CONTROL_STOP, &status);
    for (int i = 0; i < 40; ++i) {
        SERVICE_STATUS_PROCESS ssp{};
        DWORD needed = 0;
        if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp),
                                  &needed) ||
            ssp.dwCurrentState == SERVICE_STOPPED)
            return;
        Sleep(150);
    }
}

void removeLegacyTask() {
    ITaskService *service = nullptr;
    if (FAILED(CoCreateInstance(kTaskSchedulerClsid, nullptr, CLSCTX_INPROC_SERVER, kTaskServiceIid,
                                reinterpret_cast<void **>(&service))))
        return;
    VARIANT empty{};
    VariantInit(&empty);
    if (SUCCEEDED(service->Connect(empty, empty, empty, empty))) {
        ITaskFolder *root = nullptr;
        BSTR rootPath = SysAllocString(L"\\");
        if (SUCCEEDED(service->GetFolder(rootPath, &root)) && root) {
            BSTR taskName = SysAllocString(L"NekoFPS");
            root->DeleteTask(taskName, 0);
            SysFreeString(taskName);
            root->Release();
        }
        SysFreeString(rootPath);
    }
    service->Release();
}

void installAndStartService(const fs::path &serviceExe) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scm)
        throw std::runtime_error("Could not open Windows Service Control Manager");
    wstring binPath = L"\"" + serviceExe.wstring() + L"\"";
    SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_ALL_ACCESS);
    if (svc) {
        stopServiceIfRunning(svc);
        if (!ChangeServiceConfigW(svc, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                                  binPath.c_str(), nullptr, nullptr, nullptr, L"LocalSystem", L"",
                                  kServiceDisplayName)) {
            CloseServiceHandle(svc);
            CloseServiceHandle(scm);
            throw std::runtime_error("Could not update capture service configuration");
        }
    } else {
        svc = CreateServiceW(scm, kServiceName, kServiceDisplayName, SERVICE_ALL_ACCESS,
                             SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                             binPath.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr);
        if (!svc) {
            CloseServiceHandle(scm);
            throw std::runtime_error("Could not install Neko FPS capture service");
        }
    }

    SERVICE_DESCRIPTIONW desc{const_cast<LPWSTR>(kServiceDesc)};
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &desc);

    SC_ACTION actions[3] = {
        {SC_ACTION_RESTART, 3000},
        {SC_ACTION_RESTART, 5000},
        {SC_ACTION_NONE, 0},
    };
    SERVICE_FAILURE_ACTIONSW failure{};
    failure.dwResetPeriod = 86400;
    failure.cActions = 3;
    failure.lpsaActions = actions;
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, &failure);

    PSECURITY_DESCRIPTOR sd = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(kServiceDaclSddl, SDDL_REVISION_1, &sd,
                                                             nullptr)) {
        SetServiceObjectSecurity(svc, DACL_SECURITY_INFORMATION, sd);
        LocalFree(sd);
    }

    if (!StartServiceW(svc, 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) {
        CloseServiceHandle(svc);
        CloseServiceHandle(scm);
        throw std::runtime_error("Installed capture service, but it failed to start");
    }
    for (int i = 0; i < 40; ++i) {
        SERVICE_STATUS_PROCESS ssp{};
        DWORD needed = 0;
        if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp),
                                 &needed) &&
            ssp.dwCurrentState == SERVICE_RUNNING)
            break;
        Sleep(125);
    }
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
}

void uninstallService() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scm)
        return;
    if (SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_ALL_ACCESS)) {
        stopServiceIfRunning(svc);
        DeleteService(svc);
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

void createShortcut(const fs::path &linkPath, const fs::path &targetExe) {
    IShellLinkW *link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                reinterpret_cast<void **>(&link))))
        return;
    link->SetPath(targetExe.c_str());
    link->SetWorkingDirectory(targetExe.parent_path().c_str());
    link->SetIconLocation(targetExe.c_str(), 0);
    link->SetDescription(L"Neko FPS frame rate overlay");
    IPersistFile *file = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void **>(&file))) && file) {
        file->Save(linkPath.c_str(), TRUE);
        file->Release();
    }
    link->Release();
}

void removeShortcuts() {
    std::error_code ec;
    fs::remove(knownFolder(FOLDERID_CommonPrograms) / L"Neko FPS.lnk", ec);
    fs::remove(knownFolder(FOLDERID_Programs) / L"Neko FPS.lnk", ec);
}

bool launchUnelevated(const fs::path &exePath) {
    HWND shell = GetShellWindow();
    DWORD shellPid = 0;
    if (shell)
        GetWindowThreadProcessId(shell, &shellPid);
    bool launched = false;
    if (shellPid) {
        if (HANDLE shellProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, shellPid)) {
            HANDLE shellToken = nullptr;
            if (OpenProcessToken(shellProc, TOKEN_DUPLICATE, &shellToken)) {
                HANDLE primaryToken = nullptr;
                if (DuplicateTokenEx(shellToken, TOKEN_ASSIGN_PRIMARY | TOKEN_DUPLICATE | TOKEN_QUERY |
                                                     TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID,
                                     nullptr, SecurityImpersonation, TokenPrimary, &primaryToken)) {
                    STARTUPINFOW si{};
                    si.cb = sizeof(si);
                    PROCESS_INFORMATION pi{};
                    wstring cmd = L"\"" + exePath.wstring() + L"\"";
                    if (CreateProcessWithTokenW(primaryToken, LOGON_WITH_PROFILE, exePath.c_str(),
                                                cmd.data(), 0, nullptr, exePath.parent_path().c_str(), &si,
                                                &pi)) {
                        CloseHandle(pi.hThread);
                        CloseHandle(pi.hProcess);
                        launched = true;
                    }
                    CloseHandle(primaryToken);
                }
                CloseHandle(shellToken);
            }
            CloseHandle(shellProc);
        }
    }
    if (!launched) {
        ShellExecuteW(nullptr, L"open", exePath.c_str(), nullptr, exePath.parent_path().c_str(),
                      SW_SHOWNORMAL);
    }
    return launched;
}

void performInstall(bool addStartup, bool launchAfter) {
    const fs::path dir = installDir();
    const fs::path appExe = dir / L"Neko FPS.exe";
    const fs::path svcExe = dir / L"NekoFPSService.exe";
    const fs::path pmExe = dir / L"PresentMon.exe";
    const fs::path uninstallExe = dir / L"Uninstall.exe";

    stopOverlayApp();
    if (SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS)) {
        if (SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_ALL_ACCESS)) {
            stopServiceIfRunning(svc);
            CloseServiceHandle(svc);
        }
        CloseServiceHandle(scm);
    }
    removeLegacyTask();

    const string appBytes = loadResource(PAY_APP);
    const string svcBytes = loadResource(PAY_SVC);
    const string pmBytes = loadResource(PAY_PM);
    writeAll(appExe, appBytes);
    writeAll(svcExe, svcBytes);
    writeAll(pmExe, pmBytes);
    writeAll(dir / L"LICENSE", loadResource(PAY_LICENSE));
    writeAll(dir / L"Quick start.txt", loadResource(PAY_QUICKSTART));
    writeAll(dir / L"notices" / L"PresentMon.txt", loadResource(PAY_NOTICE_PM));
    writeAll(dir / L"notices" / L"PresentMon-third-party.txt", loadResource(PAY_NOTICE_PM3));
    writeAll(dir / L"notices" / L"json-license.txt", loadResource(PAY_NOTICE_JSON));
    writeAll(dir / L"notices" / L"llvm.txt", loadResource(PAY_NOTICE_LLVM));

    fs::path me = selfPath();
    std::error_code ec;
    if (!fs::equivalent(me, uninstallExe, ec)) {
        CopyFileW(me.c_str(), uninstallExe.c_str(), FALSE);
    }

    installAndStartService(svcExe);

    removeShortcuts();
    createShortcut(knownFolder(FOLDERID_CommonPrograms) / L"Neko FPS.lnk", appExe);

    DWORD sizeKb = DWORD((appBytes.size() + svcBytes.size() + pmBytes.size()) / 1024 + 512);
    writeRegString(HKEY_LOCAL_MACHINE, kUninstallKey, L"DisplayName", L"Neko FPS");
    writeRegString(HKEY_LOCAL_MACHINE, kUninstallKey, L"DisplayVersion", kVersionW);
    writeRegString(HKEY_LOCAL_MACHINE, kUninstallKey, L"Publisher", L"TammyIsStuckInMyOven");
    writeRegString(HKEY_LOCAL_MACHINE, kUninstallKey, L"DisplayIcon", appExe.wstring() + L",0");
    writeRegString(HKEY_LOCAL_MACHINE, kUninstallKey, L"InstallLocation", dir.wstring());
    writeRegString(HKEY_LOCAL_MACHINE, kUninstallKey, L"UninstallString",
                   L"\"" + uninstallExe.wstring() + L"\" --uninstall");
    writeRegString(HKEY_LOCAL_MACHINE, kUninstallKey, L"QuietUninstallString",
                   L"\"" + uninstallExe.wstring() + L"\" --uninstall --silent");
    writeRegString(HKEY_LOCAL_MACHINE, kUninstallKey, L"URLInfoAbout", L"https://abdulla.one/neko/");
    writeRegDword(HKEY_LOCAL_MACHINE, kUninstallKey, L"NoModify", 1);
    writeRegDword(HKEY_LOCAL_MACHINE, kUninstallKey, L"NoRepair", 1);
    writeRegDword(HKEY_LOCAL_MACHINE, kUninstallKey, L"EstimatedSize", sizeKb);

    if (addStartup) {
        writeRegString(HKEY_CURRENT_USER, kRunKey, L"NekoFPS", L"\"" + appExe.wstring() + L"\"");
    } else {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, L"NekoFPS");
    }

    if (launchAfter)
        launchUnelevated(appExe);
}

void performUninstall() {
    const fs::path dir = installDir();
    stopOverlayApp();
    uninstallService();
    removeLegacyTask();
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, L"NekoFPS");
    removeShortcuts();
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kUninstallKey);

    std::error_code ec;
    fs::path me = selfPath();
    if (fs::exists(dir, ec)) {
        for (auto &entry : fs::recursive_directory_iterator(dir, ec)) {
            if (!entry.is_directory() && !fs::equivalent(entry.path(), me, ec))
                fs::remove(entry.path(), ec);
        }
        fs::remove_all(dir / L"notices", ec);
    }

    if (fs::exists(dir, ec)) {
        wstring cmd = L"/c ping 127.0.0.1 -n 2 >nul & rmdir /s /q \"" + dir.wstring() + L"\"";
        wchar_t comspec[MAX_PATH]{};
        GetEnvironmentVariableW(L"COMSPEC", comspec, MAX_PATH);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        wstring fullCmd = wstring(comspec[0] ? comspec : L"cmd.exe") + L" " + cmd;
        if (CreateProcessW(nullptr, fullCmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                           nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        MoveFileExW(me.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
}

INT_PTR CALLBACK setupDialogProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM) {
    switch (msg) {
    case WM_INITDIALOG: {
        HICON icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(SETUP_ICON));
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
        bool installed = isAlreadyInstalled();
        SetDlgItemTextW(hwnd, CTL_PATH, (L"Install folder: " + installDir().wstring()).c_str());
        CheckDlgButton(hwnd, CTL_STARTUP, BST_CHECKED);
        CheckDlgButton(hwnd, CTL_LAUNCH, BST_CHECKED);
        SetDlgItemTextW(hwnd, BTN_INSTALL, installed ? L"Update" : L"Install");
        ShowWindow(GetDlgItem(hwnd, BTN_UNINSTALL), installed ? SW_SHOW : SW_HIDE);
        return TRUE;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == IDCANCEL) {
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        }
        if (id == BTN_INSTALL) {
            bool addStartup = IsDlgButtonChecked(hwnd, CTL_STARTUP) == BST_CHECKED;
            bool launchAfter = IsDlgButtonChecked(hwnd, CTL_LAUNCH) == BST_CHECKED;
            EnableWindow(GetDlgItem(hwnd, BTN_INSTALL), FALSE);
            EnableWindow(GetDlgItem(hwnd, BTN_UNINSTALL), FALSE);
            SetDlgItemTextW(hwnd, CTL_STATUS, L"Installing Neko FPS and capture service…");
            UpdateWindow(hwnd);
            try {
                performInstall(addStartup, launchAfter);
                EndDialog(hwnd, IDOK);
            } catch (const std::exception &e) {
                SetDlgItemTextW(hwnd, CTL_STATUS, wide(e.what()).c_str());
                EnableWindow(GetDlgItem(hwnd, BTN_INSTALL), TRUE);
                EnableWindow(GetDlgItem(hwnd, BTN_UNINSTALL), TRUE);
                MessageBoxW(hwnd, wide(e.what()).c_str(), L"Neko FPS Setup", MB_ICONERROR);
            }
            return TRUE;
        }
        if (id == BTN_UNINSTALL) {
            if (MessageBoxW(hwnd, L"Uninstall Neko FPS and remove its background capture service?",
                            L"Neko FPS Setup", MB_YESNO | MB_ICONQUESTION) != IDYES)
                return TRUE;
            SetDlgItemTextW(hwnd, CTL_STATUS, L"Removing Neko FPS…");
            UpdateWindow(hwnd);
            performUninstall();
            MessageBoxW(hwnd, L"Neko FPS has been uninstalled.", L"Neko FPS Setup", MB_ICONINFORMATION);
            EndDialog(hwnd, IDOK);
            return TRUE;
        }
        break;
    }
    case WM_CLOSE:
        EndDialog(hwnd, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command, int) {
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_WIN95_CLASSES};
    InitCommonControlsEx(&controls);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    wstring args(command ? command : L"");
    bool uninstall = args.find(L"--uninstall") != wstring::npos || args.find(L"/uninstall") != wstring::npos;
    bool silent = args.find(L"--silent") != wstring::npos || args.find(L"/S") != wstring::npos ||
                  args.find(L"/s") != wstring::npos;

    int exitCode = 0;
    try {
        if (uninstall) {
            if (silent ||
                MessageBoxW(nullptr, L"Uninstall Neko FPS and remove its background capture service?",
                            L"Neko FPS", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                performUninstall();
                if (!silent)
                    MessageBoxW(nullptr, L"Neko FPS has been uninstalled.", L"Neko FPS", MB_ICONINFORMATION);
            }
        } else if (silent) {
            performInstall(true, false);
        } else {
            DialogBoxW(instance, MAKEINTRESOURCEW(DLG_SETUP), nullptr, setupDialogProc);
        }
    } catch (const std::exception &e) {
        if (!silent)
            MessageBoxW(nullptr, wide(e.what()).c_str(), L"Neko FPS Setup", MB_ICONERROR);
        exitCode = 1;
    }

    CoUninitialize();
    return exitCode;
}
