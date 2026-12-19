#pragma once

#include "panda/modelstore/manifest.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <vector>

namespace panda::modelstore {

// Granular steps an install passes through. Callers can turn these into a
// progress label; the numeric percentage in InstallProgress is a coarse
// best-effort estimate intended for a progress bar, not a byte-exact gauge.
enum class InstallStage {
    preparing,
    inspecting,
    extracting,
    validating,
    committing,
    done,
};

struct InstallProgress {
    InstallStage stage{InstallStage::preparing};
    int percent{0};
};

// Optional cooperative hooks. Both are invoked on the thread that called
// install_voice_pack(); when no hooks are set the installer behaves exactly
// as before (synchronous, not cancellable).
struct InstallHooks {
    std::function<void(const InstallProgress&)> progress;
    // Polled at every wait point (roughly every 100 ms while tar.exe runs).
    // Returning true aborts the install and yields ErrorCode::cancelled.
    // Once the final rename into the library has started the request is no
    // longer observed, so a late cancel can still end in success.
    std::function<bool()> cancelled;
};

struct InstallOptions {
    bool overwrite{false};
    std::uintmax_t max_archive_bytes{2ULL * 1024ULL * 1024ULL * 1024ULL};
    std::uintmax_t max_file_bytes{1ULL * 1024ULL * 1024ULL * 1024ULL};
    std::uintmax_t max_total_bytes{4ULL * 1024ULL * 1024ULL * 1024ULL};
    std::size_t max_file_count{256};
    InstallHooks hooks;
};

struct InstallResult {
    Manifest manifest;
    std::filesystem::path installed_path;
};

[[nodiscard]] Status list_archive_entries(
    const std::filesystem::path& archive,
    std::vector<std::string>& entries
);

[[nodiscard]] Status install_voice_pack(
    const std::filesystem::path& archive,
    const std::filesystem::path& voices_root,
    const InstallOptions& options,
    InstallResult& result
);

[[nodiscard]] Status validate_voice_pack(
    const std::filesystem::path& archive,
    const InstallOptions& options,
    Manifest& manifest
);

[[nodiscard]] Status scan_voice_packs(
    const std::filesystem::path& voices_root,
    std::vector<Manifest>& manifests
);

// Removes exactly one voice pack directory. Public models live outside the
// voices root and are never touched. The directory must hold a readable
// manifest whose id matches the requested one; anything else is refused.
[[nodiscard]] Status remove_voice_pack(
    const std::filesystem::path& voices_root,
    const std::string& id
);

}  // namespace panda::modelstore
