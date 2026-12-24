// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#include "../AuroraHostSecurityRequest.h"

#include <bit>
#include <cstdio>

namespace {

using namespace Aurora::HostService;

struct ServiceRun {
    SERVICE_STATUS_HANDLE status{};
    HANDLE stop{};
    HANDLE sessionChanged{};
};

DWORD WINAPI control(DWORD command, DWORD, void*, void* context)
{
    const auto& run = *static_cast<const ServiceRun*>(context);
    if (command == SERVICE_CONTROL_STOP || command == SERVICE_CONTROL_SHUTDOWN)
        SetEvent(run.stop);
    if (command == SERVICE_CONTROL_SESSIONCHANGE)
        SetEvent(run.sessionChanged);
    return NO_ERROR;
}

void report(SERVICE_STATUS_HANDLE controller, DWORD phase, DWORD error = ERROR_SUCCESS)
{
    SERVICE_STATUS status{};
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = phase;
    status.dwControlsAccepted = phase == SERVICE_RUNNING
        ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_SESSIONCHANGE : 0;
    status.dwWin32ExitCode = error;
    if (phase == SERVICE_STOP_PENDING) {
        status.dwWaitHint = 15000;
        status.dwCheckPoint = 1;
    }
    SetServiceStatus(controller, &status);
}

Handle protectedEvent(const wchar_t* name, std::wstring_view reader = {}, bool privateSignal = false)
{
    std::wstring acl = privateSignal ? L"O:SYD:P(A;;GA;;;SY)" : L"O:SYD:P(A;;GA;;;SY)(A;;GA;;;BA)";
    if (!reader.empty()) {
        acl += L"(A;;0x00100000;;;";
        acl += reader;
        acl += L")";
    }
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            acl.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
        return {};
    SECURITY_ATTRIBUTES security{sizeof(security), descriptor, FALSE};
    SetLastError(ERROR_SUCCESS);
    Handle stop(CreateEventW(&security, !privateSignal, FALSE, name));
    const auto error = GetLastError();
    LocalFree(descriptor);
    if (error == ERROR_ALREADY_EXISTS)
        return {};
    return stop;
}

struct Worker {
    Handle process;
    Handle job;
    Handle request;
    Handle submitted;
    Handle rejected;
};

bool submitSecurityRequest()
{
    const auto module = LoadLibraryExW(L"sas.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) return false;
    struct module_guard_t {
      HMODULE handle;
      ~module_guard_t() { FreeLibrary(handle); }
    } module_guard {module};

    using send_sas_t = void (WINAPI *)(BOOL);
    const auto send = std::bit_cast<send_sas_t>(GetProcAddress(module, "SendSAS"));
    if (!send) return false;

    send(FALSE);
    return true;
}

void serviceSecurityRequest(const Worker& worker, DWORD bound, const std::wstring& owner, HANDLE stop)
{
    const bool permitted = WaitForSingleObject(stop, 0) == WAIT_TIMEOUT &&
        WaitForSingleObject(worker.process.get(), 0) == WAIT_TIMEOUT &&
        WTSGetActiveConsoleSessionId() == bound && sessionOwnedBy(bound, owner) &&
        readConsoleLockFlag(bound) == false && serviceSasAllowed();
    const bool submitted = permitted && submitSecurityRequest();
    SetEvent(submitted ? worker.submitted.get() : worker.rejected.get());
}

Worker startWorker(DWORD session)
{
    const auto directory = binaryDirectory();
    if (directory.empty()) return {};
    const auto image = directory / L"AuroraHost.exe";
    if (!protectedPath(image, false) || !protectedPath(directory / L"zlib1.dll", false) ||
        !protectedPath(directory / L"assets", true))
        return {};

    HANDLE value = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE, &value))
        return {};
    Handle source(value);
    HANDLE workerToken = nullptr;
    constexpr DWORD access = TOKEN_ASSIGN_PRIMARY | TOKEN_DUPLICATE | TOKEN_QUERY |
        TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID;
    if (!DuplicateTokenEx(source.get(), access, nullptr, SecurityImpersonation, TokenPrimary, &workerToken))
        return {};
    Handle token(workerToken);
    if (!SetTokenInformation(token.get(), TokenSessionId, &session, sizeof(session)))
        return {};

    Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        return {};

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    wchar_t desktop[] = L"WinSta0\\Default";
    startup.lpDesktop = desktop;
    PROCESS_INFORMATION child{};
    auto command = L"\"" + image.native() + L"\" " + WorkerArgument;
    if (!CreateProcessAsUserW(token.get(), image.c_str(), command.data(), nullptr, nullptr, FALSE,
                             CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, directory.c_str(),
                             &startup, &child))
        return {};
    Handle process(child.hProcess);
    Handle thread(child.hThread);
    // Create the SYSTEM-only signals before the child can issue requests.
    auto signal = [&](const wchar_t* kind) {
        return protectedEvent(securityEventName(child.dwProcessId, kind).c_str(), {}, true);
    };
    auto request = signal(L"Request");
    auto submitted = signal(L"Submitted");
    auto rejected = signal(L"Rejected");
    if (!submitted || !rejected) request.reset();
    if (!AssignProcessToJobObject(job.get(), process.get()) || ResumeThread(thread.get()) == MAXDWORD) {
        TerminateProcess(process.get(), ERROR_ACCESS_DENIED);
        return {};
    }
    return {std::move(process), std::move(job), std::move(request),
            std::move(submitted), std::move(rejected)};
}

void stopWorker(Worker& worker, HANDLE stop)
{
    if (!worker.process)
        return;
    SetEvent(stop);
    if (WaitForSingleObject(worker.process.get(), 11000) != WAIT_OBJECT_0) {
        TerminateProcess(worker.process.get(), ERROR_PROCESS_ABORTED);
        WaitForSingleObject(worker.process.get(), 1000);
    }
    worker = {};
}

void WINAPI serviceMain(DWORD, wchar_t**)
{
    Handle stop(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    Handle changed(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    ServiceRun run{nullptr, stop.get(), changed.get()};
    run.status = RegisterServiceCtrlHandlerExW(Name, control, &run);
    if (!run.status)
        return;
    DWORD session = MAXDWORD;
    const auto owner = readOwnerSid();
    auto workerStop = protectedEvent(StopEvent);
    auto workerReady = protectedEvent(ReadyEvent, owner);
    auto companionReady = protectedEvent(CompanionReadyEvent, owner);
    if (!stop || !changed || !workerStop || !workerReady || !companionReady || !ownTokenIsSystem() || owner.empty() ||
        !ProcessIdToSessionId(GetCurrentProcessId(), &session) || session != 0 ||
        !installedImage(L"AuroraHostService.exe") ||
        !SetEnvironmentVariableW(L"AURORA_SUNSHINE_PROFILE", profileDirectory().c_str())) {
        report(run.status, SERVICE_STOPPED, ERROR_ACCESS_DENIED);
        return;
    }
    report(run.status, SERVICE_RUNNING);
    Worker worker;
    DWORD bound = MAXDWORD;
    while (WaitForSingleObject(stop.get(), 0) == WAIT_TIMEOUT) {
        const auto active = WTSGetActiveConsoleSessionId();
        const bool allowed = sessionOwnedBy(active, owner);
        if (worker.process && (bound != active || !allowed || WaitForSingleObject(worker.process.get(), 0) != WAIT_TIMEOUT)) {
            ResetEvent(workerReady.get());
            ResetEvent(companionReady.get());
            stopWorker(worker, workerStop.get());
        }
        if (!worker.process && allowed) {
            ResetEvent(workerReady.get());
            ResetEvent(companionReady.get());
            ResetEvent(workerStop.get());
            worker = startWorker(active);
            bound = active;
        }
        const HANDLE wait[] = {stop.get(), changed.get(), worker.request.get()};
        const auto event = WaitForMultipleObjects(worker.request ? 3 : 2, wait, FALSE, 1500);
        if (event == WAIT_OBJECT_0 + 2)
            serviceSecurityRequest(worker, bound, owner, stop.get());
    }
    report(run.status, SERVICE_STOP_PENDING);
    ResetEvent(workerReady.get());
    ResetEvent(companionReady.get());
    stopWorker(worker, workerStop.get());
    report(run.status, SERVICE_STOPPED);
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32))
        return static_cast<int>(GetLastError());
    if (argc == 2 && std::wstring_view(argv[1]) == L"--aurora-runtime-info") {
        std::puts("aurora-host-service/1");
        return 0;
    }
    if (argc != 1)
        return ERROR_INVALID_PARAMETER;
    wchar_t name[] = L"AuroraHostService";
    SERVICE_TABLE_ENTRYW table[] = {{name, serviceMain}, {nullptr, nullptr}};
    return StartServiceCtrlDispatcherW(table) ? 0 : static_cast<int>(GetLastError());
}
