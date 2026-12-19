// Panda portable direct-launch bootstrapper for Windows.
//
// Deployed as <Panda folder>\panda_desktop.exe, this tiny GUI-subsystem
// program lets users double-click the main exe instead of Start-Panda.cmd:
//   * locates the Panda folder from its own image path (never from cwd);
//   * validates the payload, runtime and model sentinels and explains in a
//     Chinese MessageBox which ZIP has to be extracted into that folder;
//   * builds the same package-first child environment as Start-Panda.cmd,
//     overriding polluted PATH / QT_* / QML_* / PANDA_* values;
//   * starts <Panda folder>\panda_desktop_app.exe with cwd set to the Panda
//     folder and the launcher's arguments forwarded verbatim, then waits for
//     it and propagates its exit code.
//
// Deliberately independent of Qt, LibTorch, ONNX Runtime and VC++ runtime
// DLLs: it links only kernel32/user32 and the static CRT, and spawns no
// console window. The real Qt GUI keeps the name panda_desktop_app.exe;
// Start-Panda.cmd remains an equivalent convenience entry point.
//
// Launcher exit codes:
//   2  panda_desktop_app.exe or panda_host.exe missing (main package);
//   3  runtime\qt\bin\Qt6Core.dll missing (extract the runtime ZIP);
//   4  models\preprocess\ckpts\fastu2pp_160ms.pt missing (extract models);
//   5  CreateProcessW failed;  6  waiting for the child failed;
//   7  could not determine the launcher's own folder.
//   Otherwise the exit code of panda_desktop_app.exe is returned unchanged.
// When several packages are missing, 2 takes priority over 3 over 4.

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

constexpr wchar_t kAppExe[] = L"panda_desktop_app.exe";
constexpr wchar_t kHostExe[] = L"panda_host.exe";
constexpr wchar_t kRuntimeQtCore[] = L"runtime\\qt\\bin\\Qt6Core.dll";
constexpr wchar_t kPreprocessModel[] =
    L"models\\preprocess\\ckpts\\fastu2pp_160ms.pt";
constexpr wchar_t kMissingTitle[] = L"熊猫变声器 - 缺少运行文件";
constexpr wchar_t kErrorTitle[] = L"熊猫变声器 - 无法启动";

struct EnvironmentVariable {
    std::wstring name;
    std::wstring value;
};

// MessageBoxW is the only feedback channel available to a console-less GUI
// launcher, so every early failure has to end here with a readable reason.
void ShowError(const wchar_t* title, const std::wstring& message) {
    MessageBoxW(nullptr, message.c_str(), title,
                MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

// Formats a Win32 error code using the system message table. Never throws
// because it is only used on paths that are already about to fail.
std::wstring FormatWin32Error(DWORD error) {
    LPWSTR buffer = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, error, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::wstring text;
    if (length != 0 && buffer != nullptr) {
        text.assign(buffer, length);
        LocalFree(buffer);
        while (!text.empty() &&
               (text.back() == L'\r' || text.back() == L'\n' ||
                text.back() == L' ')) {
            text.pop_back();
        }
    }
    if (text.empty()) {
        text = L"系统错误代码 " + std::to_wstring(error);
    }
    return text;
}

// Returns the fully qualified launcher path, growing the buffer instead of
// silently truncating paths longer than MAX_PATH. GetModuleFileNameW writes
// the image path even when the launcher was started through \\?\ or a UNC
// share; normalize the extended prefix away so the folder can be used in
// environment variables, command lines and messages.
std::wstring ExecutablePath() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        SetLastError(ERROR_SUCCESS);
        const DWORD length = GetModuleFileNameW(
            nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return {};
        }
        if (length < buffer.size()) {
            buffer.resize(length);
            break;
        }
        if (buffer.size() >= 32768) {
            return {};
        }
        buffer.resize(
            std::min<std::size_t>(buffer.size() * 2, 32768));
    }
    if (buffer.rfind(L"\\\\?\\UNC\\", 0) == 0) {
        buffer = L"\\\\" + buffer.substr(8);
    } else if (buffer.rfind(L"\\\\?\\", 0) == 0) {
        buffer.erase(0, 4);
    }
    return buffer;
}

// Converts a normal absolute path (drive or UNC) to an extended-length path
// accepted by GetFileAttributesW/CreateProcessW beyond MAX_PATH.
std::wstring ExtendedPath(const std::wstring& path) {
    if (path.rfind(L"\\\\?\\", 0) == 0 ||
        path.rfind(L"\\\\.\\", 0) == 0) {
        return path;
    }
    if (path.rfind(L"\\\\", 0) == 0) {
        return L"\\\\?\\UNC\\" + path.substr(2);
    }
    return L"\\\\?\\" + path;
}

bool IsRegularFile(const std::wstring& normalPath) {
    const std::wstring path = ExtendedPath(normalPath);
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool EqualsIgnoreCase(std::wstring_view left, std::wstring_view right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t i = 0; i < left.size(); ++i) {
        wchar_t a = left[i];
        wchar_t b = right[i];
        if (a >= L'A' && a <= L'Z') a = static_cast<wchar_t>(a + (L'a' - L'A'));
        if (b >= L'A' && b <= L'Z') b = static_cast<wchar_t>(b + (L'a' - L'A'));
        if (a != b) {
            return false;
        }
    }
    return true;
}

std::wstring_view EnvironmentName(std::wstring_view entry) {
    // Hidden per-drive variables look like "=C:=C:\\...": their name is
    // "=C:", so the second '=' terminates it.
    const std::size_t start =
        (!entry.empty() && entry.front() == L'=') ? 1 : 0;
    const std::size_t equals = entry.find(L'=', start);
    return entry.substr(0, equals == std::wstring_view::npos ? entry.size()
                                                             : equals);
}

std::vector<std::wstring> ReadParentEnvironment() {
    std::vector<std::wstring> entries;
    LPWCH block = GetEnvironmentStringsW();
    if (block == nullptr) {
        return entries;
    }
    for (const wchar_t* cursor = block; *cursor != L'\0';
         cursor += std::wcslen(cursor) + 1) {
        entries.emplace_back(cursor);
    }
    FreeEnvironmentStringsW(block);
    return entries;
}

std::wstring LookupEnvironment(const std::vector<std::wstring>& entries,
                               std::wstring_view name) {
    for (const std::wstring& entry : entries) {
        const std::wstring_view entryName = EnvironmentName(entry);
        if (EqualsIgnoreCase(entryName, name) &&
            entry.size() > entryName.size()) {
            return entry.substr(entryName.size() + 1);
        }
    }
    return {};
}

// Mirrors scripts/Start-Panda.cmd: package directories always come first and
// every Qt/QML/Panda variable is overridden with the values for this folder,
// no matter what a developer shell or system-wide environment left behind.
std::vector<EnvironmentVariable> PackageEnvironment(const std::wstring& root) {
    const std::wstring qtBin = root + L"runtime\\qt\\bin";
    return {
        {L"QT_PLUGIN_PATH", qtBin},
        {L"QT_QPA_PLATFORM_PLUGIN_PATH", qtBin + L"\\platforms"},
        {L"QML2_IMPORT_PATH", qtBin + L"\\qml"},
        {L"QML_IMPORT_PATH", qtBin + L"\\qml"},
        {L"PANDA_MEANVC2_ROOT", root + L"models"},
        {L"PANDA_VOICES_ROOT", root + L"voices"},
        {L"PANDA_HOST", root + kHostExe},
    };
}

// Builds a Unicode environment block for CreateProcessW from the parent
// block: parent entries whose names we manage are replaced, unrelated user
// variables are preserved, and the result is sorted case-insensitively as
// Windows expects for environment blocks.
std::wstring BuildChildEnvironment(const std::wstring& root) {
    std::vector<std::wstring> parent = ReadParentEnvironment();
    std::vector<EnvironmentVariable> managed = PackageEnvironment(root);

    const std::wstring parentPath = LookupEnvironment(parent, L"PATH");
    const std::wstring runtimePath = root + L"runtime\\qt\\bin;" +
        root + L"runtime\\torch;" + root + L"runtime\\ort;" +
        root + L"runtime\\crt;";
    managed.push_back({L"PATH", runtimePath + parentPath});

    std::vector<std::wstring> entries;
    entries.reserve(parent.size() + managed.size());
    for (std::wstring& entry : parent) {
        const std::wstring_view name = EnvironmentName(entry);
        const bool replaced = std::any_of(
            managed.begin(), managed.end(),
            [name](const EnvironmentVariable& variable) {
                return EqualsIgnoreCase(variable.name, name);
            });
        if (!replaced) {
            entries.push_back(std::move(entry));
        }
    }
    for (const EnvironmentVariable& variable : managed) {
        entries.push_back(variable.name + L"=" + variable.value);
    }
    std::sort(entries.begin(), entries.end(),
              [](const std::wstring& left, const std::wstring& right) {
                  return CompareStringOrdinal(
                             left.c_str(), static_cast<int>(left.size()),
                             right.c_str(), static_cast<int>(right.size()),
                             TRUE) == CSTR_LESS_THAN;
              });

    std::wstring block;
    for (const std::wstring& entry : entries) {
        block += entry;
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

// Reuses the launcher's own command line verbatim after argv[0], so every
// argument (including spaces, quotes, Chinese text and empty arguments)
// reaches the Qt application exactly as the shell passed it to us.
std::wstring BuildChildCommandLine(const std::wstring& applicationPath) {
    const wchar_t* raw = GetCommandLineW();
    const wchar_t* cursor = raw != nullptr ? raw : L"";
    while (*cursor == L' ' || *cursor == L'\t') {
        ++cursor;
    }
    if (*cursor == L'"') {
        ++cursor;
        while (*cursor != L'\0' && *cursor != L'"') {
            ++cursor;
        }
        if (*cursor == L'"') {
            ++cursor;
        }
    } else {
        while (*cursor != L'\0' && *cursor != L' ' && *cursor != L'\t') {
            ++cursor;
        }
    }

    std::wstring commandLine;
    commandLine.reserve(applicationPath.size() + 2 + std::wcslen(cursor));
    commandLine.push_back(L'"');
    commandLine += applicationPath;
    commandLine.push_back(L'"');
    commandLine += cursor;
    return commandLine;
}

std::wstring MissingFilesMessage(
    const std::wstring& root, bool missingMain, bool missingHost,
    bool missingRuntime, bool missingModels) {
    std::wstring message =
        L"无法启动熊猫变声器：程序文件不完整。\n\n"
        L"当前 Panda 文件夹：\n" + root + L"\n\n缺少以下必要文件：\n";
    if (missingMain) {
        message += L"  - panda_desktop_app.exe（熊猫变声器主程序）\n";
    }
    if (missingHost) {
        message += L"  - panda_host.exe（原生音频与推理宿主）\n";
    }
    if (missingRuntime) {
        message += L"  - runtime\\qt\\bin\\Qt6Core.dll（Qt 运行库）\n";
    }
    if (missingModels) {
        message +=
            L"  - models\\preprocess\\ckpts\\fastu2pp_160ms.pt（变声模型）\n";
    }
    message += L"\n解决方法（把缺少的压缩包解压到上面的 Panda 文件夹，与已有文件合并）：\n";
    if (missingMain || missingHost) {
        message +=
            L"  * 缺少主程序文件：请重新完整解压主程序压缩包（文件名含 portable.zip），"
            L"确保 panda_desktop.exe、panda_desktop_app.exe 和 panda_host.exe 在同一个文件夹。\n";
    }
    if (missingRuntime) {
        message +=
            L"  * 缺少 runtime：请把运行库压缩包（文件名含 runtime.zip）解压到上面的 Panda 文件夹，"
            L"使 runtime\\qt\\bin\\Qt6Core.dll 等文件就位。\n";
    }
    if (missingModels) {
        message +=
            L"  * 缺少 models：请把模型压缩包（文件名含 models.zip）解压到上面的 Panda 文件夹，"
            L"使 models\\preprocess\\ckpts\\fastu2pp_160ms.pt 等文件就位。\n";
    }
    message +=
        L"\n解压完成后，再双击本文件夹里的 panda_desktop.exe 即可启动。"
        L"请不要在压缩包内直接双击运行。\n";
    return message;
}

// Returns the process exit code that wWinMain should return. Having the
// launcher wait for the Qt process is cheap (one sleeping process without a
// window, so no extra taskbar button) and makes double-clicking the exe
// behave like the real application for callers that inspect exit status.
int LaunchApplication(const std::wstring& root) {
    const std::wstring applicationPath = root + kAppExe;
    const std::wstring extendedApplicationPath = ExtendedPath(applicationPath);
    const wchar_t* applicationName =
        applicationPath.size() >= MAX_PATH ? extendedApplicationPath.c_str()
                                           : applicationPath.c_str();

    // Best-effort parity with Start-Panda.cmd (`mkdir voices`); failures are
    // intentionally ignored because the Qt app also creates the folder.
    CreateDirectoryW(ExtendedPath(root + L"voices").c_str(), nullptr);

    std::wstring environment = BuildChildEnvironment(root);

    // For ordinary paths, make the Panda folder the launcher's own working
    // directory so the child inherits it through lpCurrentDirectory=nullptr.
    // Current Windows rejects every >MAX_PATH current-directory form in
    // CreateProcessW (normal, extended or inherited), so long roots keep the
    // launcher's original cwd: first try an explicit cwd anyway, then fall
    // back below without changing the parent's directory.
    const bool cwdIsRoot =
        root.size() < MAX_PATH && SetCurrentDirectoryW(root.c_str()) != FALSE;

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_SHOWNORMAL;
    PROCESS_INFORMATION process{};

    DWORD launchError = ERROR_SUCCESS;
    const auto tryCreate = [&](const wchar_t* currentDirectory) {
        // CreateProcessW may modify lpCommandLine, so rebuild it every time.
        std::wstring commandLine = BuildChildCommandLine(applicationPath);
        SetLastError(ERROR_SUCCESS);
        const BOOL ok = CreateProcessW(
            applicationName, commandLine.data(), nullptr, nullptr, FALSE,
            CREATE_UNICODE_ENVIRONMENT, environment.data(), currentDirectory,
            &startup, &process);
        if (!ok) {
            launchError = GetLastError();
        }
        return ok != FALSE;
    };
    const auto isCwdError = [](DWORD error) {
        return error == ERROR_DIRECTORY ||
               error == ERROR_FILENAME_EXCED_RANGE ||
               error == ERROR_PATH_NOT_FOUND;
    };

    // 1) Ordinary path: the child inherits the root cwd set above.
    BOOL created = cwdIsRoot ? tryCreate(nullptr) : FALSE;
    // 2) Explicit cwd as a fallback for ordinary paths, and as the first strict
    //    attempt for >MAX_PATH roots (works if a future Windows lifts the
    //    CreateProcessW current-directory limit).
    if (!created && (!cwdIsRoot || isCwdError(launchError))) {
        created = tryCreate(root.c_str());
        if (created) {
            launchError = ERROR_SUCCESS;
        }
    }
    // 3) Long-root fallback: current Windows rejects lpCurrentDirectory past
    //    MAX_PATH, so keep the extended application path and start the app
    //    with the launcher's inherited cwd (normally short) instead of failing.
    if (!created && root.size() >= MAX_PATH && isCwdError(launchError)) {
        created = tryCreate(nullptr);
        if (created) {
            launchError = ERROR_SUCCESS;
        }
    }
    if (!created) {
        ShowError(kErrorTitle,
                  L"无法启动熊猫变声器主程序。\n\n要启动的程序：\n"
                  + applicationPath + L"\n\n系统错误 " +
                  std::to_wstring(launchError) + L"：" + FormatWin32Error(launchError) +
                  L"\n\n请确认已完整解压主程序和 runtime 运行库压缩包，"
                  L"且安全软件没有隔离 panda_desktop_app.exe，然后重试。\n");
        return 5;
    }
    CloseHandle(process.hThread);

    const DWORD waitResult = WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = 6;
    int result = 6;
    if (waitResult == WAIT_OBJECT_0 &&
        GetExitCodeProcess(process.hProcess, &exitCode)) {
        result = static_cast<int>(exitCode);
    } else {
        const DWORD error = GetLastError();
        ShowError(kErrorTitle,
                  L"熊猫变声器已启动，但等待主程序退出时出错。\n\n系统错误 " +
                  std::to_wstring(error) + L"：" + FormatWin32Error(error) +
                  L"\n");
        result = 6;
    }
    CloseHandle(process.hProcess);
    return result;
}

}  // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE previous,
                    _In_ LPWSTR commandLine, _In_ int showCommand) {
    static_cast<void>(instance);
    static_cast<void>(previous);
    static_cast<void>(commandLine);
    static_cast<void>(showCommand);

    const std::wstring executable = ExecutablePath();
    const std::size_t separator = executable.find_last_of(L"\\/");
    if (executable.empty() || separator == std::wstring::npos) {
        ShowError(kErrorTitle,
                  L"无法确定熊猫变声器所在的文件夹，启动已取消。\n\n"
                  L"请把整个 Panda 文件夹完整解压到本机磁盘后再运行 panda_desktop.exe。\n");
        return 7;
    }
    // Root is the folder containing this exe, with its trailing separator,
    // exactly like %~dp0 in Start-Panda.cmd. cwd is deliberately ignored.
    const std::wstring root = executable.substr(0, separator + 1);

    const bool missingMain = !IsRegularFile(root + kAppExe);
    const bool missingHost = !IsRegularFile(root + kHostExe);
    const bool missingRuntime = !IsRegularFile(root + kRuntimeQtCore);
    const bool missingModels = !IsRegularFile(root + kPreprocessModel);
    if (missingMain || missingHost || missingRuntime || missingModels) {
        ShowError(kMissingTitle,
                  MissingFilesMessage(root, missingMain, missingHost,
                                      missingRuntime, missingModels));
        if (missingMain) return 2;
        if (missingRuntime) return 3;
        if (missingModels) return 4;
        return 2;  // only panda_host.exe was missing
    }

    return LaunchApplication(root);
}
