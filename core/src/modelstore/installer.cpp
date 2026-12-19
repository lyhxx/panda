#include "panda/modelstore/installer.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <functional>
#include <random>
#include <set>
#include <sstream>
#include <system_error>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace panda::modelstore {

namespace {

class StagingGuard {
public:
    explicit StagingGuard(std::filesystem::path path_value)
        : path(std::move(path_value)) {}

    ~StagingGuard() {
        if (!released) {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    }

    void release() noexcept {
        released = true;
    }

private:
    std::filesystem::path path;
    bool released{false};
};

std::string random_suffix() {
    const auto now = std::chrono::high_resolution_clock::now().time_since_epoch().count();
    std::random_device device;
    std::ostringstream stream;
    stream << std::hex << now << '-' << device();
    return stream.str();
}

std::filesystem::path utf8_path(const std::string& value) {
    const auto* begin = reinterpret_cast<const char8_t*>(value.data());
    return std::filesystem::path(std::u8string(begin, begin + value.size()));
}

std::string normalize_archive_entry(std::string value) {
    while (value.size() >= 2 && value[0] == '.' && value[1] == '/') {
        value.erase(0, 2);
    }
    while (!value.empty() && value.back() == '/') {
        value.pop_back();
    }
    return value;
}

Status cancelled_status() {
    return Status::error(
        ErrorCode::cancelled,
        "voice pack installation was cancelled"
    );
}

bool is_cancelled(const InstallOptions& options) {
    return options.hooks.cancelled && options.hooks.cancelled();
}

std::string lower_ascii(std::string value) {
    std::transform(
        value.begin(),
        value.end(),
        value.begin(),
        [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); }
    );
    return value;
}

std::string base_name(const std::string& entry) {
    const auto slash = entry.rfind('/');
    return slash == std::string::npos ? entry : entry.substr(slash + 1);
}

bool has_prefix(const std::string& value, const std::string& prefix) {
    return value.size() >= prefix.size() &&
           value.compare(0, prefix.size(), prefix) == 0;
}

bool has_suffix(const std::string& value, const std::string& suffix) {
    return value.size() >= suffix.size() &&
           value.compare(value.size() - suffix.size(), suffix.size(), suffix) ==
               0;
}

// Operating-system metadata that archive tools and file managers add around
// the real payload. These never belong to a voice pack, so they are ignored
// while deciding the archive layout and removed before the pack is checked.
bool is_noise_entry(const std::string& entry) {
    const auto slash = entry.find('/');
    const auto first = lower_ascii(entry.substr(0, slash));
    if (first == "__macosx" || first == ".spotlight-v100" ||
        first == ".trashes" || first == ".fseventsd" ||
        first == ".temporaryitems") {
        return true;
    }
    if (entry.find('/') != std::string::npos) {
        // __MACOSX nested under a payload folder (rare, but seen when two
        // archives are merged by hand) is metadata wherever it appears.
        const auto lowered = lower_ascii(entry);
        if (lowered.find("/__macosx/") != std::string::npos ||
            has_suffix(lowered, "/__macosx")) {
            return true;
        }
    }
    const auto base = lower_ascii(base_name(entry));
    if (base == ".ds_store" || base == "thumbs.db" || base == "desktop.ini") {
        return true;
    }
    // AppleDouble resource forks (".._name" / "._name") carry no pack data.
    return has_prefix(base, "._");
}

struct ArchiveLayout {
    enum class Kind {
        flat,
        single_folder,
        unsupported,
    };

    Kind kind{Kind::unsupported};
    // Present for single_folder only: the one top-level directory name.
    std::string folder;
    std::string detail;
};

// Decides how the archive payload is rooted. Accepted shapes:
//   * manifest.json directly at the archive root (the format panda_pack
//     writes), with OS metadata ignored; and
//   * exactly one top-level folder that directly contains manifest.json (what
//     a file manager produces when the user compresses the voice folder).
// Anything else -- several top-level items, or manifest.json deeper than one
// folder -- is refused instead of guessed at: an archive must never be
// scanned recursively for something that looks like a pack root.
ArchiveLayout analyze_layout(const std::vector<std::string>& entries) {
    ArchiveLayout layout;
    std::vector<std::string> meaningful;
    meaningful.reserve(entries.size());
    for (const auto& entry : entries) {
        if (!is_noise_entry(entry)) {
            meaningful.push_back(entry);
        }
    }
    if (meaningful.empty()) {
        layout.detail = "archive contains no voice pack files";
        return layout;
    }
    for (const auto& entry : meaningful) {
        if (entry == "manifest.json") {
            layout.kind = ArchiveLayout::Kind::flat;
            return layout;
        }
    }

    std::set<std::string> top_level;
    for (const auto& entry : meaningful) {
        const auto slash = entry.find('/');
        top_level.insert(
            slash == std::string::npos ? entry : entry.substr(0, slash)
        );
    }
    if (top_level.size() != 1) {
        layout.detail =
            "manifest.json is not at the archive root, and the archive has " +
            std::to_string(top_level.size()) +
            " top-level items instead of a single voice pack folder";
        return layout;
    }

    const auto& folder = *top_level.begin();
    const auto manifest_entry = folder + "/manifest.json";
    for (const auto& entry : meaningful) {
        if (entry == manifest_entry) {
            layout.kind = ArchiveLayout::Kind::single_folder;
            layout.folder = folder;
            return layout;
        }
    }

    bool deeper_manifest = false;
    for (const auto& entry : meaningful) {
        if (has_suffix(entry, "/manifest.json")) {
            deeper_manifest = true;
            break;
        }
    }
    if (deeper_manifest) {
        layout.detail =
            "manifest.json is nested more than one folder deep; open the "
            "voice folder and compress its contents, or compress the single "
            "voice folder itself";
    } else {
        layout.detail =
            "manifest.json is neither at the archive root nor inside the "
            "single top-level folder '" +
            folder + "'";
    }
    return layout;
}

#ifdef _WIN32

std::wstring quote_argument(const std::wstring& value) {
    std::wstring result = L"\"";
    for (const auto ch : value) {
        if (ch == L'"') {
            result += L"\\\"";
        } else {
            result.push_back(ch);
        }
    }
    result += L"\"";
    return result;
}

Status run_tar(
    const std::vector<std::wstring>& arguments,
    const std::filesystem::path& output_path,
    const std::function<bool()>& cancelled = {},
    const std::function<void()>& on_tick = {}
) {
    wchar_t system_directory[MAX_PATH]{};
    const auto length = GetSystemDirectoryW(system_directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return Status::error(ErrorCode::install_failed, "failed to locate System32");
    }

    const std::filesystem::path tar_path =
        std::filesystem::path(system_directory) / L"tar.exe";
    std::error_code probe_error;
    if (!std::filesystem::is_regular_file(tar_path, probe_error)) {
        return Status::error(ErrorCode::install_failed, "tar.exe is not available");
    }

    SECURITY_ATTRIBUTES security_attributes{};
    security_attributes.nLength = sizeof(security_attributes);
    security_attributes.bInheritHandle = TRUE;

    const HANDLE output = CreateFileW(
        output_path.wstring().c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ,
        &security_attributes,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    if (output == INVALID_HANDLE_VALUE) {
        return Status::error(ErrorCode::io_error, "failed to create process output file");
    }

    std::wstring command_line = quote_argument(tar_path.wstring());
    for (const auto& argument : arguments) {
        command_line.push_back(L' ');
        command_line += quote_argument(argument);
    }

    STARTUPINFOW startup_info{};
    startup_info.cb = sizeof(startup_info);
    startup_info.dwFlags = STARTF_USESTDHANDLES;
    startup_info.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup_info.hStdOutput = output;
    startup_info.hStdError = output;

    PROCESS_INFORMATION process_info{};
    const BOOL created = CreateProcessW(
        nullptr,
        command_line.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &startup_info,
        &process_info
    );

    if (!created) {
        CloseHandle(output);
        return Status::error(ErrorCode::install_failed, "failed to start tar.exe");
    }

    // Generous for a 2 GiB extraction on a cold disk, but bounded: a wedged
    // archiver must never hang the GUI event loop forever. Waiting in short
    // slices lets a cooperative cancel terminate tar.exe promptly and lets
    // the caller sample progress from the staging directory.
    constexpr ULONGLONG kTarTimeoutMs = 10ULL * 60ULL * 1000ULL;
    const auto started = GetTickCount64();
    bool timed_out = false;
    for (;;) {
        const DWORD wait = WaitForSingleObject(process_info.hProcess, 100);
        if (wait == WAIT_OBJECT_0) {
            break;
        }
        if (wait != WAIT_TIMEOUT) {
            TerminateProcess(process_info.hProcess, 1);
            WaitForSingleObject(process_info.hProcess, 5000);
            CloseHandle(process_info.hThread);
            CloseHandle(process_info.hProcess);
            CloseHandle(output);
            return Status::error(
                ErrorCode::io_error,
                "failed while waiting for tar.exe"
            );
        }
        if (cancelled && cancelled()) {
            TerminateProcess(process_info.hProcess, 1);
            WaitForSingleObject(process_info.hProcess, 5000);
            CloseHandle(process_info.hThread);
            CloseHandle(process_info.hProcess);
            CloseHandle(output);
            return cancelled_status();
        }
        if (GetTickCount64() - started >= kTarTimeoutMs) {
            timed_out = true;
            break;
        }
        if (on_tick) {
            on_tick();
        }
    }
    if (timed_out) {
        TerminateProcess(process_info.hProcess, 1);
        WaitForSingleObject(process_info.hProcess, 5000);
        CloseHandle(process_info.hThread);
        CloseHandle(process_info.hProcess);
        CloseHandle(output);
        return Status::error(ErrorCode::io_error, "tar.exe timed out");
    }
    DWORD exit_code = 1;
    GetExitCodeProcess(process_info.hProcess, &exit_code);
    CloseHandle(process_info.hThread);
    CloseHandle(process_info.hProcess);
    CloseHandle(output);

    if (exit_code != 0) {
        return Status::error(
            ErrorCode::invalid_archive,
            "tar.exe failed while processing the archive"
        );
    }
    return Status::success();
}

#else

Status run_tar(
    const std::vector<std::wstring>&,
    const std::filesystem::path&,
    const std::function<bool()>& = {},
    const std::function<void()>& = {}
) {
    return Status::error(
        ErrorCode::install_failed,
        "archive backend is currently implemented only on Windows"
    );
}

#endif

Status read_lines(
    const std::filesystem::path& path,
    std::vector<std::string>& lines
) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return Status::error(ErrorCode::io_error, "failed to read archive listing");
    }
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(std::move(line));
    }
    return Status::success();
}

bool has_reparse_point(const std::filesystem::path& path) {
#ifdef _WIN32
    const auto attributes = GetFileAttributesW(path.wstring().c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return std::filesystem::is_symlink(path);
#endif
}

bool has_symlink_in_tree(const std::filesystem::path& root) {
    // A traversal that cannot be completed cannot be certified clean: answer
    // "yes" and let the install refuse, rather than let an uncaught
    // filesystem_error escape into the Qt event loop and terminate the app.
    std::error_code error;
    std::filesystem::recursive_directory_iterator it(root, error);
    if (error) {
        return true;
    }
    const std::filesystem::recursive_directory_iterator finish;
    while (it != finish) {
        std::error_code item_error;
        if (it->is_symlink(item_error) || has_reparse_point(it->path())) {
            return true;
        }
        it.increment(error);
        if (error) {
            return true;
        }
    }
    return false;
}

Status validate_extracted_tree(
    const std::filesystem::path& root
) {
    if (has_symlink_in_tree(root)) {
        return Status::error(
            ErrorCode::unsafe_path,
            "archive contains a symbolic link or reparse point"
        );
    }
    return Status::success();
}

// Best-effort byte count of what extraction has produced so far. Used only
// for the progress estimate, so unreadable entries are skipped rather than
// failing an otherwise healthy install.
std::uintmax_t directory_size_bounded(const std::filesystem::path& root) {
    std::error_code error;
    std::filesystem::recursive_directory_iterator it(root, error);
    if (error) {
        return 0;
    }
    const std::filesystem::recursive_directory_iterator finish;
    std::uintmax_t total = 0;
    while (it != finish) {
        std::error_code item_error;
        if (it->is_regular_file(item_error) && !item_error) {
            const auto size = it->file_size(item_error);
            if (!item_error) {
                total += size;
            }
        }
        it.increment(error);
        if (error) {
            break;
        }
    }
    return total;
}

// Deletes OS metadata entries from the extracted staging tree. Only names
// classified by is_noise_entry() are removed; symlinks were already refused
// by validate_extracted_tree(), so remove_all never follows a link out.
Status remove_noise_entries(const std::filesystem::path& root) {
    std::error_code error;
    std::vector<std::filesystem::path> targets;
    std::filesystem::recursive_directory_iterator it(root, error);
    if (error) {
        return Status::error(
            ErrorCode::io_error,
            "failed to walk the extracted voice pack"
        );
    }
    const std::filesystem::recursive_directory_iterator finish;
    while (it != finish) {
        const auto relative = it->path().lexically_relative(root).generic_u8string();
        const std::string text(
            reinterpret_cast<const char*>(relative.data()),
            relative.size()
        );
        if (is_noise_entry(text)) {
            targets.push_back(it->path());
            std::error_code directory_error;
            if (it->is_directory(directory_error) && !directory_error) {
                it.disable_recursion_pending();
            }
        }
        it.increment(error);
        if (error) {
            return Status::error(
                ErrorCode::io_error,
                "failed to walk the extracted voice pack"
            );
        }
    }
    for (const auto& target : targets) {
        std::filesystem::remove_all(target, error);
        if (error) {
            return Status::error(
                ErrorCode::io_error,
                "failed to remove metadata from the extracted voice pack"
            );
        }
    }
    return Status::success();
}

Status move_directory(
    const std::filesystem::path& from,
    const std::filesystem::path& to
) {
    std::error_code error;
    std::filesystem::rename(from, to, error);
    if (!error) {
        return Status::success();
    }

    error.clear();
    std::filesystem::copy(
        from,
        to,
        std::filesystem::copy_options::recursive,
        error
    );
    if (error) {
        return Status::error(ErrorCode::install_failed, "failed to move staged voice pack");
    }

    std::filesystem::remove_all(from, error);
    if (error) {
        return Status::error(
            ErrorCode::install_failed,
            "voice pack installed but staging cleanup failed"
        );
    }
    return Status::success();
}

std::uint16_t le16(const char* data) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(data);
    return static_cast<std::uint16_t>(bytes[0]) |
           (static_cast<std::uint16_t>(bytes[1]) << 8U);
}

std::uint32_t le32(const char* data) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(data);
    return static_cast<std::uint32_t>(bytes[0]) |
           (static_cast<std::uint32_t>(bytes[1]) << 8U) |
           (static_cast<std::uint32_t>(bytes[2]) << 16U) |
           (static_cast<std::uint32_t>(bytes[3]) << 24U);
}

// Declared uncompressed size of every entry, read from the zip central
// directory. This is the only way to enforce the expansion limits *before*
// extracting: the archive list (`tar -tf`) carries names but no sizes, and
// checking afterwards means a high-ratio bomb already filled the disk. The
// product contract is a ZIP (every error message and the file dialog say
// so), and the archive size cap keeps us clear of zip64 records.
Status declared_zip_sizes(
    const std::filesystem::path& archive,
    std::vector<std::uintmax_t>& sizes
) {
    sizes.clear();

    std::ifstream input(archive, std::ios::binary);
    if (!input) {
        return Status::error(
            ErrorCode::io_error,
            "failed to open the voice pack archive"
        );
    }
    input.seekg(0, std::ios::end);
    const auto length = static_cast<std::uint64_t>(input.tellg());
    // End-of-central-directory record: fixed 22 bytes plus up to 64 KiB of
    // comment, so it lives within the last 65557 bytes of the file.
    if (length < 22) {
        return Status::error(ErrorCode::invalid_archive, "truncated zip archive");
    }
    const auto tail_length = std::min<std::uint64_t>(length, 65557U);
    input.seekg(static_cast<std::streamoff>(length - tail_length));
    std::string tail(static_cast<std::size_t>(tail_length), '\0');
    input.read(tail.data(), static_cast<std::streamsize>(tail_length));
    if (input.gcount() != static_cast<std::streamsize>(tail_length)) {
        return Status::error(ErrorCode::invalid_archive, "truncated zip archive");
    }

    const std::string eocd_signature("\x50\x4B\x05\x06", 4);
    std::size_t eocd = std::string::npos;
    for (std::size_t at = tail.size() - 22;; --at) {
        if (tail.compare(at, 4, eocd_signature) == 0) {
            const auto comment = le16(tail.data() + at + 20);
            if (at + 22 + comment <= tail.size()) {
                eocd = at;
                break;
            }
        }
        if (at == 0) {
            break;
        }
    }
    if (eocd == std::string::npos) {
        return Status::error(
            ErrorCode::invalid_archive,
            "voice pack is not a zip archive"
        );
    }

    const auto directory_size = le32(tail.data() + eocd + 12);
    const auto directory_offset = le32(tail.data() + eocd + 16);
    if (directory_offset > length ||
        static_cast<std::uint64_t>(directory_size) > length - directory_offset) {
        return Status::error(
            ErrorCode::invalid_archive,
            "zip central directory is out of range"
        );
    }

    std::string directory(directory_size, '\0');
    input.seekg(static_cast<std::streamoff>(directory_offset));
    input.read(directory.data(), static_cast<std::streamsize>(directory_size));
    if (input.gcount() != static_cast<std::streamsize>(directory_size)) {
        return Status::error(ErrorCode::invalid_archive, "truncated zip central directory");
    }

    std::size_t at = 0;
    while (at + 46 <= directory.size()) {
        if (le32(directory.data() + at) != 0x02014B50U) {
            return Status::error(
                ErrorCode::invalid_archive,
                "corrupt zip central directory"
            );
        }
        const auto name_length = le16(directory.data() + at + 28);
        const auto extra_length = le16(directory.data() + at + 30);
        const auto comment_length = le16(directory.data() + at + 32);
        // 0xFFFFFFFF marks a zip64 record: the file exceeds 4 GiB, far past
        // any cap, and is rejected downstream as such.
        sizes.push_back(le32(directory.data() + at + 24));
        at += 46U + name_length + extra_length + comment_length;
    }
    if (at != directory.size()) {
        return Status::error(
            ErrorCode::invalid_archive,
            "corrupt zip central directory"
        );
    }
    return Status::success();
}

}  // namespace

namespace {

Status list_archive_entries_impl(
    const std::filesystem::path& archive,
    std::vector<std::string>& entries,
    const std::function<bool()>& cancelled,
    const std::function<void()>& on_tick
) {
    entries.clear();
    std::error_code error;
    if (!std::filesystem::is_regular_file(archive, error)) {
        return Status::error(ErrorCode::io_error, "archive does not exist");
    }

    const auto temp_name =
        archive.parent_path() /
        (".panda-tar-list-" + random_suffix() + ".txt");
    StagingGuard cleanup(temp_name);

    const auto status = run_tar(
        {L"-tf", archive.wstring()},
        temp_name,
        cancelled,
        on_tick
    );
    if (!status.ok()) {
        return status;
    }

    std::vector<std::string> lines;
    const auto read_status = read_lines(temp_name, lines);
    if (!read_status.ok()) {
        return read_status;
    }

    for (auto line : lines) {
        line = normalize_archive_entry(std::move(line));
        if (line.empty() || line == ".") {
            continue;
        }
        const auto path_status = validate_manifest_path(line);
        if (!path_status.ok()) {
            return Status::error(
                ErrorCode::unsafe_path,
                "unsafe archive path: " + line
            );
        }
        entries.push_back(std::move(line));
    }
    return Status::success();
}

}  // namespace

Status list_archive_entries(
    const std::filesystem::path& archive,
    std::vector<std::string>& entries
) {
    return list_archive_entries_impl(archive, entries, {}, {});
}

Status install_voice_pack(
    const std::filesystem::path& archive,
    const std::filesystem::path& voices_root,
    const InstallOptions& options,
    InstallResult& result
) {
    InstallProgress last_progress{InstallStage::preparing, -1};
    const auto progress = [&](InstallStage stage, int percent) {
        if (!options.hooks.progress) {
            return;
        }
        percent = std::clamp(percent, 0, 100);
        if (last_progress.stage == stage && last_progress.percent == percent) {
            return;
        }
        last_progress = InstallProgress{stage, percent};
        options.hooks.progress(last_progress);
    };
    const auto abort_if_cancelled = [&]() -> Status {
        if (is_cancelled(options)) {
            return cancelled_status();
        }
        return Status::success();
    };

    progress(InstallStage::preparing, 0);
    if (auto cancel_status = abort_if_cancelled(); !cancel_status.ok()) {
        return cancel_status;
    }

    std::error_code error;
    if (!std::filesystem::is_regular_file(archive, error)) {
        return Status::error(ErrorCode::io_error, "voice pack archive does not exist");
    }
    if (std::filesystem::file_size(archive, error) > options.max_archive_bytes) {
        return Status::error(ErrorCode::limit_exceeded, "voice pack archive is too large");
    }

    progress(InstallStage::inspecting, 2);
    std::vector<std::string> entries;
    auto status = list_archive_entries_impl(
        archive,
        entries,
        options.hooks.cancelled,
        {}
    );
    if (!status.ok()) {
        return status;
    }
    if (auto cancel_status = abort_if_cancelled(); !cancel_status.ok()) {
        return cancel_status;
    }
    if (entries.size() > options.max_file_count) {
        return Status::error(ErrorCode::limit_exceeded, "voice pack contains too many entries");
    }

    const auto layout = analyze_layout(entries);
    if (layout.kind == ArchiveLayout::Kind::unsupported) {
        return Status::error(
            ErrorCode::invalid_archive_layout,
            "unrecognised voice pack archive layout: " + layout.detail
        );
    }

    // Enforce the declared expansion limits before extracting anything: a
    // small high-ratio archive must not get the chance to fill the disk
    // first (InstallOptions::max_file_bytes / max_total_bytes existed but
    // were never actually checked).
    std::vector<std::uintmax_t> declared_sizes;
    status = declared_zip_sizes(archive, declared_sizes);
    if (!status.ok()) {
        return status;
    }
    std::uintmax_t expanded_bytes = 0;
    std::uintmax_t declared_total = 0;
    for (const auto declared : declared_sizes) {
        if (declared > options.max_file_bytes) {
            return Status::error(
                ErrorCode::limit_exceeded,
                "voice pack contains a file that is too large"
            );
        }
        expanded_bytes += declared;
        if (expanded_bytes > options.max_total_bytes) {
            return Status::error(
                ErrorCode::limit_exceeded,
                "voice pack expands beyond the size limit"
            );
        }
        declared_total += declared;
    }
    progress(InstallStage::inspecting, 5);
    if (auto cancel_status = abort_if_cancelled(); !cancel_status.ok()) {
        return cancel_status;
    }

    std::filesystem::create_directories(voices_root, error);
    if (error) {
        return Status::error(ErrorCode::io_error, "failed to create voice pack root");
    }

    const auto staging_root =
        voices_root / ".staging" / ("pack-" + random_suffix());
    std::filesystem::create_directories(staging_root, error);
    if (error) {
        return Status::error(ErrorCode::io_error, "failed to create staging directory");
    }
    StagingGuard staging_guard(staging_root);

    const auto extract_log =
        staging_root.parent_path() / ("extract-" + random_suffix() + ".log");
    StagingGuard extract_log_guard(extract_log);
    progress(InstallStage::extracting, 8);
    const auto extraction_tick = [&] {
        if (!options.hooks.progress || declared_total == 0) {
            return;
        }
        // Extraction dominates the wall time of a large pack. The central
        // directory already declared the uncompressed total, so the staging
        // directory's current size gives a cheap, monotonic-ish estimate.
        const auto extracted = directory_size_bounded(staging_root);
        const auto bounded =
            (std::min)(extracted, declared_total);
        const auto fraction =
            static_cast<double>(bounded) /
            static_cast<double>(declared_total);
        progress(
            InstallStage::extracting,
            8 + static_cast<int>(fraction * 57.0)
        );
    };
    status = run_tar(
        {L"-xf", archive.wstring(), L"-C", staging_root.wstring()},
        extract_log,
        options.hooks.cancelled,
        extraction_tick
    );
    if (!status.ok()) {
        return status;
    }
    progress(InstallStage::extracting, 65);
    if (auto cancel_status = abort_if_cancelled(); !cancel_status.ok()) {
        return cancel_status;
    }

    status = validate_extracted_tree(staging_root);
    if (!status.ok()) {
        return status;
    }
    status = remove_noise_entries(staging_root);
    if (!status.ok()) {
        return status;
    }
    if (auto cancel_status = abort_if_cancelled(); !cancel_status.ok()) {
        return cancel_status;
    }

    progress(InstallStage::validating, 70);
    std::filesystem::path pack_root = staging_root;
    if (layout.kind == ArchiveLayout::Kind::single_folder) {
        // A file manager compresses a folder as "FolderName/..."; the pack
        // root is that single folder, never the staging root above it.
        // Locate the directory on disk instead of rebuilding its name from
        // the tar listing: the listing may use a different text encoding for
        // non-ASCII folder names, while the extracted tree is authoritative.
        std::error_code layout_error;
        std::size_t top_level_count = 0;
        bool found_folder = false;
        std::filesystem::directory_iterator it(staging_root, layout_error);
        const std::filesystem::directory_iterator finish;
        while (!layout_error && it != finish) {
            ++top_level_count;
            std::error_code item_error;
            if (it->is_directory(item_error) && !item_error) {
                pack_root = it->path();
                found_folder = true;
            }
            it.increment(layout_error);
        }
        if (layout_error || top_level_count != 1 || !found_folder ||
            !std::filesystem::is_directory(pack_root, layout_error) ||
            layout_error) {
            return Status::error(
                ErrorCode::invalid_archive_layout,
                "the archive's single top-level folder could not be "
                "identified after extraction; expected " +
                    layout.folder + "/manifest.json"
            );
        }
    }
    {
        std::error_code manifest_error;
        const auto manifest_path = pack_root / "manifest.json";
        if (!std::filesystem::is_regular_file(manifest_path, manifest_error) ||
            manifest_error) {
            return Status::error(
                ErrorCode::invalid_archive_layout,
                layout.kind == ArchiveLayout::Kind::single_folder
                    ? ("manifest.json is missing directly inside the "
                       "top-level folder '" +
                       layout.folder + "'")
                    : "manifest.json is missing from the archive root"
            );
        }
    }

    Manifest manifest;
    status = parse_manifest(pack_root / "manifest.json", manifest);
    if (!status.ok()) {
        return status;
    }
    if (auto cancel_status = abort_if_cancelled(); !cancel_status.ok()) {
        return cancel_status;
    }
    status = validate_pack_root(pack_root, manifest);
    if (!status.ok()) {
        return status;
    }
    if (auto cancel_status = abort_if_cancelled(); !cancel_status.ok()) {
        return cancel_status;
    }
    progress(InstallStage::committing, 92);

    const auto final_path = voices_root / utf8_path(manifest.id);
    std::filesystem::path backup_path;

    if (std::filesystem::exists(final_path, error)) {
        if (!options.overwrite) {
            return Status::error(
                ErrorCode::already_exists,
                "voice pack is already installed; use overwrite to replace it"
            );
        }

        // Spec: same id may be upgraded, but a pack whose schema_version
        // differs from the installed one must not silently replace it.
        // Incompatible upgrades go through a migration path instead.
        Manifest installed;
        status = parse_manifest(final_path / "manifest.json", installed);
        if (!status.ok()) {
            return Status::error(
                ErrorCode::invalid_manifest,
                "installed voice pack has no readable manifest; refusing to overwrite"
            );
        }
        if (installed.id != manifest.id) {
            return Status::error(
                ErrorCode::invalid_manifest,
                "installed directory holds a different voice pack id"
            );
        }
        if (installed.schema_version != manifest.schema_version) {
            return Status::error(
                ErrorCode::unsupported_schema,
                "schema_version differs from the installed pack; migrate instead of overwriting"
            );
        }

        // Last point at which a cancel can still leave the installed copy
        // untouched. Once the backup rename below runs, the install is
        // committed to finishing (a late cancel then ends in success).
        if (auto cancel_status = abort_if_cancelled(); !cancel_status.ok()) {
            return cancel_status;
        }

        backup_path =
            voices_root / ".backup" /
            (manifest.id + "-" + random_suffix());
        std::filesystem::create_directories(backup_path.parent_path(), error);
        if (error) {
            return Status::error(ErrorCode::io_error, "failed to create backup directory");
        }
        std::filesystem::rename(final_path, backup_path, error);
        if (error) {
            return Status::error(ErrorCode::install_failed, "failed to back up existing pack");
        }
    }

    status = move_directory(pack_root, final_path);
    if (!status.ok()) {
        if (!backup_path.empty()) {
            std::error_code ignored;
            std::filesystem::remove_all(final_path, ignored);
            std::filesystem::rename(backup_path, final_path, ignored);
        }
        return status;
    }

    if (layout.kind == ArchiveLayout::Kind::flat) {
        // In the flat layout pack_root IS staging_root, which now lives at
        // final_path and must not be cleaned up. A nested install moved only
        // the inner folder; the outer staging directory is still removed.
        staging_guard.release();
    }
    if (!backup_path.empty()) {
        std::filesystem::remove_all(backup_path, error);
    }

    progress(InstallStage::done, 100);
    result.manifest = std::move(manifest);
    result.installed_path = final_path;
    return Status::success();
}

Status validate_voice_pack(
    const std::filesystem::path& archive,
    const InstallOptions& options,
    Manifest& manifest
) {
    const auto validation_root =
        std::filesystem::temp_directory_path() /
        ("panda-validate-" + random_suffix());
    StagingGuard cleanup(validation_root);

    InstallResult result;
    const auto status = install_voice_pack(
        archive,
        validation_root,
        options,
        result
    );
    if (!status.ok()) {
        return status;
    }
    manifest = std::move(result.manifest);
    return Status::success();
}

Status scan_voice_packs(
    const std::filesystem::path& voices_root,
    std::vector<Manifest>& manifests
) {
    manifests.clear();
    std::error_code error;
    if (!std::filesystem::is_directory(voices_root, error)) {
        // A root the probe cannot stat is "unknown", not "the library is
        // empty": the drive may be unplugged or the permissions revoked, and
        // reporting empty would wipe the caller's current rows (the desktop
        // keeps them and its watcher re-creates the directory). Note that on
        // this platform the probe reports even a merely ABSENT root through
        // the error code -- verified against MSVC's std::filesystem, where
        // missing, invalid-name and through-a-file paths all set it -- so
        // only a root that exists but is not a directory scans as empty.
        if (error) {
            return Status::error(
                ErrorCode::io_error,
                "failed to read the voice library root"
            );
        }
        return Status::success();
    }

    // The throwing directory_iterator API surfaces I/O failures as uncaught
    // filesystem_error, and the error_code check that used to sit inside the
    // loop was dead code (the range-for increments through the throwing
    // overload, so `error` only ever got set by the constructor -- which on
    // failure simply yielded zero iterations and a false "success"). Iterate
    // explicitly and route every failure into the returned status.
    std::filesystem::directory_iterator it(voices_root, error);
    if (error) {
        return Status::error(ErrorCode::io_error, "failed while scanning voice packs");
    }
    const std::filesystem::directory_iterator finish;
    while (it != finish) {
        std::error_code item_error;
        if (it->is_directory(item_error) && !item_error) {
            const auto manifest_path = it->path() / "manifest.json";
            if (std::filesystem::is_regular_file(manifest_path, item_error) &&
                !item_error) {
                Manifest manifest;
                const auto status = parse_manifest(manifest_path, manifest);
                if (status.ok() &&
                    validate_pack_root(it->path(), manifest).ok()) {
                    manifests.push_back(std::move(manifest));
                }
            }
        }
        it.increment(error);
        if (error) {
            return Status::error(ErrorCode::io_error, "failed while scanning voice packs");
        }
    }

    std::sort(
        manifests.begin(),
        manifests.end(),
        [](const Manifest& left, const Manifest& right) {
            return left.name < right.name;
        }
    );
    return Status::success();
}

Status remove_voice_pack(
    const std::filesystem::path& voices_root,
    const std::string& id
) {
    const auto id_status = validate_manifest_id(id);
    if (!id_status.ok()) {
        return id_status;
    }

    std::error_code error;
    const auto target = voices_root / utf8_path(id);
    if (!std::filesystem::exists(target, error)) {
        return Status::error(ErrorCode::not_found, "voice pack is not installed");
    }
    if (!std::filesystem::is_directory(target, error)) {
        return Status::error(
            ErrorCode::invalid_argument,
            "voice pack path is not a directory"
        );
    }

    Manifest installed;
    const auto manifest_status = parse_manifest(
        target / "manifest.json",
        installed
    );
    if (!manifest_status.ok()) {
        return Status::error(
            ErrorCode::invalid_manifest,
            "refusing to remove a directory without a readable manifest.json"
        );
    }
    if (installed.id != id) {
        return Status::error(
            ErrorCode::invalid_manifest,
            "directory holds a different voice pack id; refusing to remove"
        );
    }

    // Defensive containment check: the resolved target must sit directly
    // under the resolved voice root.
    const auto root = std::filesystem::weakly_canonical(voices_root, error);
    if (error) {
        return Status::error(
            ErrorCode::io_error,
            "failed to resolve the voice pack root"
        );
    }
    const auto resolved = std::filesystem::weakly_canonical(target, error);
    if (error) {
        return Status::error(
            ErrorCode::io_error,
            "failed to resolve the voice pack path"
        );
    }
    if (resolved.parent_path() != root) {
        return Status::error(
            ErrorCode::unsafe_path,
            "voice pack path escapes the voice root"
        );
    }

    std::filesystem::remove_all(target, error);
    if (error) {
        return Status::error(ErrorCode::io_error, "failed to remove the voice pack");
    }
    return Status::success();
}

}  // namespace panda::modelstore
