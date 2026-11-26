#include "utils/AutoStart.h"
#include "utils/PathUtil.h"
#include <windows.h>
#include <taskschd.h>
#include <filesystem>

#pragma comment(lib, "taskschd.lib")

namespace Wincast::Util::AutoStart {

namespace {

constexpr const wchar_t* kTaskName = L"Wincast";

template <class T>
struct Com {
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T** operator&() { return &p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

std::wstring CurrentUser() {
    wchar_t name[512] = {};
    DWORD n = ARRAYSIZE(name);
    // DOMAIN\user, the form the logon trigger expects
    if (!GetEnvironmentVariableW(L"USERDOMAIN", name, n)) return {};
    std::wstring user = name;
    wchar_t u[256] = {};
    DWORD un = ARRAYSIZE(u);
    if (!GetUserNameW(u, &un)) return {};
    return user + L"\\" + u;
}

bool Connect(Com<ITaskService>& service, Com<ITaskFolder>& folder) {
    if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskService, reinterpret_cast<void**>(&service))))
        return false;
    VARIANT empty;
    VariantInit(&empty);
    if (FAILED(service->Connect(empty, empty, empty, empty))) return false;
    BSTR root = SysAllocString(L"\\");
    const HRESULT hr = service->GetFolder(root, &folder);
    SysFreeString(root);
    return SUCCEEDED(hr) && folder;
}

// The program the existing task starts, or empty when there is no task
std::wstring TaskProgram(ITaskFolder* folder, bool& exists) {
    exists = false;
    Com<IRegisteredTask> task;
    BSTR name = SysAllocString(kTaskName);
    const HRESULT hr = folder->GetTask(name, &task);
    SysFreeString(name);
    if (FAILED(hr) || !task) return {};
    exists = true;
    Com<ITaskDefinition> def;
    Com<IActionCollection> actions;
    Com<IAction> action;
    Com<IExecAction> exec;
    if (FAILED(task->get_Definition(&def)) || FAILED(def->get_Actions(&actions)) || FAILED(actions->get_Item(1, &action)) ||
        FAILED(action->QueryInterface(IID_IExecAction, reinterpret_cast<void**>(&exec))))
        return {};
    BSTR path = nullptr;
    exec->get_Path(&path);
    std::wstring out = path ? path : L"";
    SysFreeString(path);
    if (out.size() >= 2 && out.front() == L'"' && out.back() == L'"') out = out.substr(1, out.size() - 2);
    return out;
}

bool SamePath(const std::wstring& a, const std::wstring& b) {
    std::error_code ec;
    if (std::filesystem::equivalent(a, b, ec)) return true;
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

int Register(ITaskService* service, ITaskFolder* folder) {
    const std::wstring exe = GetExePath(), dir = GetExeDir(), user = CurrentUser();
    Com<ITaskDefinition> def;
    if (FAILED(service->NewTask(0, &def))) return 3;

    Com<IRegistrationInfo> info;
    if (SUCCEEDED(def->get_RegistrationInfo(&info))) {
        BSTR d = SysAllocString(L"Starts Wincast in the background when you sign in.");
        info->put_Description(d);
        SysFreeString(d);
    }
    Com<IPrincipal> principal;
    if (SUCCEEDED(def->get_Principal(&principal))) {
        principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN);
        principal->put_RunLevel(TASK_RUNLEVEL_LUA);
    }
    Com<ITaskSettings> settings;
    if (SUCCEEDED(def->get_Settings(&settings))) {
        // Same as install.ps1: normal priority, no time limit, on battery too, catch up a missed sign-in, retry 3 times
        settings->put_StartWhenAvailable(VARIANT_TRUE);
        settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE);
        settings->put_StopIfGoingOnBatteries(VARIANT_FALSE);
        BSTR none = SysAllocString(L"PT0S");
        settings->put_ExecutionTimeLimit(none);
        SysFreeString(none);
        settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW);
        settings->put_Priority(4);
        settings->put_RestartCount(3);
        BSTR minute = SysAllocString(L"PT1M");
        settings->put_RestartInterval(minute);
        SysFreeString(minute);
    }
    Com<ITriggerCollection> triggers;
    Com<ITrigger> trigger;
    Com<ILogonTrigger> logon;
    if (FAILED(def->get_Triggers(&triggers)) || FAILED(triggers->Create(TASK_TRIGGER_LOGON, &trigger)) ||
        FAILED(trigger->QueryInterface(IID_ILogonTrigger, reinterpret_cast<void**>(&logon))))
        return 3;
    if (!user.empty()) {
        BSTR u = SysAllocString(user.c_str());
        logon->put_UserId(u);
        SysFreeString(u);
    }
    Com<IActionCollection> actions;
    Com<IAction> action;
    Com<IExecAction> exec;
    if (FAILED(def->get_Actions(&actions)) || FAILED(actions->Create(TASK_ACTION_EXEC, &action)) ||
        FAILED(action->QueryInterface(IID_IExecAction, reinterpret_cast<void**>(&exec))))
        return 3;
    BSTR path = SysAllocString(exe.c_str()), args = SysAllocString(L"--hidden"), wd = SysAllocString(dir.c_str());
    exec->put_Path(path);
    exec->put_Arguments(args);
    exec->put_WorkingDirectory(wd);
    SysFreeString(path);
    SysFreeString(args);
    SysFreeString(wd);

    VARIANT empty;
    VariantInit(&empty);
    Com<IRegisteredTask> registered;
    BSTR name = SysAllocString(kTaskName);
    const HRESULT hr = folder->RegisterTaskDefinition(name, def.p, TASK_CREATE_OR_UPDATE, empty, empty, TASK_LOGON_INTERACTIVE_TOKEN,
                                                      empty, &registered);
    SysFreeString(name);
    if (FAILED(hr)) return 3;
    // One start-up path, not two: the old Run key entry goes
    HKEY run = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &run) == ERROR_SUCCESS) {
        RegDeleteValueW(run, L"Wincast");
        RegCloseKey(run);
    }
    return 0;
}

} // namespace

int HelperMain(const std::wstring& verb) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 3;
    int code = 3;
    {
        Com<ITaskService> service;
        Com<ITaskFolder> folder;
        if (Connect(service, folder)) {
            bool exists = false;
            const std::wstring program = TaskProgram(folder.p, exists);
            const bool mine = exists && SamePath(program, GetExePath());
            if (verb == L"query") {
                code = !exists ? 1 : mine ? 0 : 2;
            } else if (verb == L"on") {
                code = Register(service.p, folder.p);
            } else if (verb == L"off") {
                if (!exists) code = 0;
                else if (!mine) code = 2;   // never remove another copy's task
                else {
                    BSTR name = SysAllocString(kTaskName);
                    code = SUCCEEDED(folder->DeleteTask(name, 0)) ? 0 : 3;
                    SysFreeString(name);
                }
            }
        }
    }
    CoUninitialize();
    return code;
}

namespace {

int RunHelper(const wchar_t* verb) {
    // A Store install: the package's StartupTask, through the WinRT helper; otherwise the Task Scheduler task
    std::wstring cmd = IsPackaged() ? L"\"" + GetExeDir() + L"\\WincastOcr.exe\" --startup " + verb
                                    : L"\"" + GetExePath() + L"\" --autostart " + verb;
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return 3;
    DWORD code = 3;
    if (WaitForSingleObject(pi.hProcess, 5000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    else TerminateProcess(pi.hProcess, 3);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

} // namespace

State Query() {
    switch (RunHelper(L"query")) {
        case 0: return State::On;
        case 1: return State::Off;
        case 2: return State::OtherCopy;
        case 4: return State::OffByUser;
        default: return State::Unknown;
    }
}

bool Set(bool on) { return RunHelper(on ? L"on" : L"off") == 0; }

} // namespace Wincast::Util::AutoStart
