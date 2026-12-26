#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <sddl.h>
#include <filesystem>
#include <string>
#include "service_common.h"

namespace fs = std::filesystem;
using std::wstring;

namespace {

SERVICE_STATUS_HANDLE gStatusHandle = nullptr;
SERVICE_STATUS gStatus{};
HANDLE gStopEvent = nullptr;
HANDLE gResetEvent = nullptr;

void setStatus(DWORD state, DWORD exitCode = NO_ERROR, DWORD waitHint = 0) {
    static DWORD checkPoint = 1;
    gStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    gStatus.dwCurrentState = state;
    gStatus.dwWin32ExitCode = exitCode;
    gStatus.dwWaitHint = waitHint;
    gStatus.dwControlsAccepted =
        (state == SERVICE_RUNNING) ? (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_POWEREVENT)
                                   : 0;
    gStatus.dwCheckPoint = (state == SERVICE_RUNNING || state == SERVICE_STOPPED) ? 0 : checkPoint++;
    if (gStatusHandle)
        SetServiceStatus(gStatusHandle, &gStatus);
}

DWORD WINAPI serviceCtrlHandler(DWORD control, DWORD eventType, LPVOID, LPVOID) {
    switch (control) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        setStatus(SERVICE_STOP_PENDING, NO_ERROR, 5000);
        if (gStopEvent)
            SetEvent(gStopEvent);
        return NO_ERROR;
    case SERVICE_CONTROL_POWEREVENT:
        if (eventType == PBT_APMRESUMEAUTOMATIC || eventType == PBT_APMRESUMESUSPEND) {
            if (gResetEvent)
                SetEvent(gResetEvent);
        }
        return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
        return NO_ERROR;
    default:
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

fs::path serviceDir() {
    wchar_t path[32768]{};
    GetModuleFileNameW(nullptr, path, 32768);
    return fs::path(path).parent_path();
}

HANDLE launchHelper(const fs::path &helper, const wstring &options, HANDLE output = nullptr) {
    wstring cmd = L"\"" + helper.wstring() + L"\" --session_name NekoFPS-Service " + options;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    if (output) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = si.hStdError = output;
    }
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(helper.c_str(), cmd.data(), nullptr, nullptr, output != nullptr, CREATE_NO_WINDOW,
                        nullptr, helper.parent_path().c_str(), &si, &pi))
        return nullptr;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

void stopHelper(const fs::path &helper, HANDLE &proc, HANDLE &readPipe) {
    if (proc) {
        if (WaitForSingleObject(proc, 0) == WAIT_TIMEOUT) {
            if (auto stop = launchHelper(helper, L"--terminate_existing_session")) {
                WaitForSingleObject(stop, 1800);
                CloseHandle(stop);
            }
            if (readPipe) {
                CloseHandle(readPipe);
                readPipe = nullptr;
            }
            if (WaitForSingleObject(proc, 1500) == WAIT_TIMEOUT)
                TerminateProcess(proc, 0);
            WaitForSingleObject(proc, 500);
        }
        CloseHandle(proc);
        proc = nullptr;
    }
    if (readPipe) {
        CloseHandle(readPipe);
        readPipe = nullptr;
    }
}

bool startPresentMon(const fs::path &helper, HANDLE &proc, HANDLE &readPipe) {
    stopHelper(helper, proc, readPipe);
    if (!fs::exists(helper))
        return false;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 262144))
        return false;
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
    proc = launchHelper(helper,
                        L"--output_stdout --v1_metrics --no_console_stats --no_track_input "
                        L"--no_track_display --no_track_gpu --stop_existing_session",
                        writePipe);
    CloseHandle(writePipe);
    if (!proc) {
        CloseHandle(readPipe);
        readPipe = nullptr;
        return false;
    }
    return true;
}

bool writeClient(HANDLE pipe, const void *data, DWORD len, HANDLE writeEvent) {
    DWORD written = 0;
    OVERLAPPED ov{};
    ov.hEvent = writeEvent;
    ResetEvent(writeEvent);
    if (WriteFile(pipe, data, len, &written, &ov))
        return written == len;
    if (GetLastError() != ERROR_IO_PENDING)
        return false;
    HANDLE waits[2] = {gStopEvent, writeEvent};
    DWORD r = WaitForMultipleObjects(2, waits, FALSE, 5000);
    if (r != WAIT_OBJECT_0 + 1) {
        CancelIo(pipe);
        return false;
    }
    return GetOverlappedResult(pipe, &ov, &written, FALSE) && written == len;
}

void runClientSession(HANDLE pipe, const fs::path &helper) {
    HANDLE writeEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!writeEvent)
        return;
    HANDLE pmProc = nullptr, pmRead = nullptr;
    ResetEvent(gResetEvent);
    startPresentMon(helper, pmProc, pmRead);

    char buffer[32768];
    ULONGLONG lastWrite = GetTickCount64();
    int retries = 0;
    while (WaitForSingleObject(gStopEvent, 0) == WAIT_TIMEOUT) {
        if (WaitForSingleObject(gResetEvent, 0) == WAIT_OBJECT_0) {
            ResetEvent(gResetEvent);
            retries = 0;
            // Wait briefly for graphics subsystem after wake.
            if (WaitForSingleObject(gStopEvent, 1200) != WAIT_TIMEOUT)
                break;
            startPresentMon(helper, pmProc, pmRead);
            continue;
        }
        bool sent = false;
        DWORD avail = 0, count = 0;
        for (int i = 0; pmRead && i < 32 && PeekNamedPipe(pmRead, nullptr, 0, nullptr, &avail, nullptr) && avail;
             ++i) {
            if (!ReadFile(pmRead, buffer, std::min<DWORD>(avail, sizeof(buffer)), &count, nullptr) || !count)
                break;
            if (!writeClient(pipe, buffer, count, writeEvent)) {
                stopHelper(helper, pmProc, pmRead);
                CloseHandle(writeEvent);
                return;
            }
            sent = true;
            retries = 0;
            lastWrite = GetTickCount64();
        }
        if (sent)
            continue;

        if (!pmProc || WaitForSingleObject(pmProc, 0) != WAIT_TIMEOUT) {
            stopHelper(helper, pmProc, pmRead);
            if (retries < 5) {
                ++retries;
                if (WaitForSingleObject(gStopEvent, 1500) != WAIT_TIMEOUT)
                    break;
                startPresentMon(helper, pmProc, pmRead);
            }
        }

        ULONGLONG now = GetTickCount64();
        if (now - lastWrite >= 2000) {
            static constexpr char ping[] = "#ping\n";
            if (!writeClient(pipe, ping, sizeof(ping) - 1, writeEvent))
                break;
            lastWrite = now;
        }

        HANDLE waits[2] = {gStopEvent, gResetEvent};
        WaitForMultipleObjects(2, waits, FALSE, 20);
    }

    stopHelper(helper, pmProc, pmRead);
    CloseHandle(writeEvent);
}

void runServiceLoop() {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(kServicePipeSddl, SDDL_REVISION_1, &sd, nullptr))
        return;
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    HANDLE connectEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const fs::path helper = serviceDir() / L"PresentMon.exe";

    while (connectEvent && WaitForSingleObject(gStopEvent, 0) == WAIT_TIMEOUT) {
        HANDLE pipe = CreateNamedPipeW(kCapturePipeName, PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED,
                                       PIPE_TYPE_BYTE | PIPE_WAIT, 1, 262144, 0, 0, &sa);
        if (pipe == INVALID_HANDLE_VALUE) {
            WaitForSingleObject(gStopEvent, 500);
            continue;
        }
        OVERLAPPED ov{};
        ov.hEvent = connectEvent;
        ResetEvent(connectEvent);
        bool connected = ConnectNamedPipe(pipe, &ov) != FALSE;
        if (!connected) {
            DWORD err = GetLastError();
            if (err == ERROR_PIPE_CONNECTED) {
                connected = true;
            } else if (err == ERROR_IO_PENDING) {
                HANDLE waits[2] = {gStopEvent, connectEvent};
                DWORD waitRes = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
                if (waitRes == WAIT_OBJECT_0 + 1) {
                    DWORD dummy = 0;
                    connected = GetOverlappedResult(pipe, &ov, &dummy, FALSE) != FALSE;
                } else {
                    CancelIo(pipe);
                }
            }
        }
        if (connected && WaitForSingleObject(gStopEvent, 0) == WAIT_TIMEOUT) {
            runClientSession(pipe, helper);
        }
        DisconnectNamedPipe(pipe);
        CloseHandle(pipe);
    }

    if (connectEvent)
        CloseHandle(connectEvent);
    LocalFree(sd);
}

void WINAPI serviceMain(DWORD, LPWSTR *) {
    gStatusHandle = RegisterServiceCtrlHandlerExW(kServiceName, serviceCtrlHandler, nullptr);
    if (!gStatusHandle)
        return;
    setStatus(SERVICE_START_PENDING, NO_ERROR, 3000);
    gStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    gResetEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!gStopEvent || !gResetEvent) {
        setStatus(SERVICE_STOPPED, GetLastError());
        return;
    }
    setStatus(SERVICE_RUNNING);
    runServiceLoop();
    CloseHandle(gResetEvent);
    CloseHandle(gStopEvent);
    gResetEvent = gStopEvent = nullptr;
    setStatus(SERVICE_STOPPED);
}

} // namespace

int wmain() {
    SERVICE_TABLE_ENTRYW table[] = {
        {const_cast<LPWSTR>(kServiceName), serviceMain},
        {nullptr, nullptr},
    };
    if (!StartServiceCtrlDispatcherW(table))
        return int(GetLastError());
    return 0;
}
