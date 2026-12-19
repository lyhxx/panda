#include "panda/crypto/sha256.hpp"
#include "panda/modelstore/installer.hpp"
#include "panda/modelstore/manifest.hpp"
#include "realtime_stats_test.hpp"
#include "version_test.hpp"

#include <nlohmann/json.hpp>

#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

namespace {

using nlohmann::json;
namespace fs = std::filesystem;
using panda::ErrorCode;

struct Fixture {
    fs::path root;
    fs::path pack;
    fs::path archive;
};

// Each run gets its own scratch directory. Fixtures are intentionally left in
// place: deleting them measured ~31 s per call on the development host, where
// an endpoint-protection filter blocks removal of freshly written archives.
// A unique path means no pre-run cleanup is needed either.
fs::path scratch_root(const std::string& name) {
    const auto nonce = std::chrono::high_resolution_clock::now()
                           .time_since_epoch()
                           .count();
    // Use the per-user temp directory so the suite does not depend on a
    // developer-specific drive letter. Unique names keep fixtures isolated
    // across parallel/repeated runs (they are intentionally not removed).
    return fs::temp_directory_path() / "panda-modelstore-tests" /
           ("panda-modelstore-" + name + "-" + std::to_string(nonce));
}

void write_text(const fs::path& path, const std::string& value) {
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output << value;
}

std::uint32_t crc32(const std::string& value) {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const auto ch : value) {
        crc ^= static_cast<unsigned char>(ch);
        for (int bit = 0; bit < 8; ++bit) {
            const auto mask = static_cast<std::uint32_t>(
                -static_cast<std::int32_t>(crc & 1U)
            );
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

void append_u16(std::string& target, std::uint16_t value) {
    target.push_back(static_cast<char>(value & 0xFFU));
    target.push_back(static_cast<char>((value >> 8U) & 0xFFU));
}

void append_u32(std::string& target, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        target.push_back(static_cast<char>((value >> shift) & 0xFFU));
    }
}

void write_stored_zip(
    const fs::path& archive,
    const std::string& entry_name,
    const std::string& contents
) {
    const auto checksum = crc32(contents);

    std::string local;
    append_u32(local, 0x04034B50U);
    append_u16(local, 20);
    append_u16(local, 0);
    append_u16(local, 0);
    append_u16(local, 0);
    append_u16(local, 0);
    append_u32(local, checksum);
    append_u32(local, static_cast<std::uint32_t>(contents.size()));
    append_u32(local, static_cast<std::uint32_t>(contents.size()));
    append_u16(local, static_cast<std::uint16_t>(entry_name.size()));
    append_u16(local, 0);
    local += entry_name;
    local += contents;

    const auto central_offset = static_cast<std::uint32_t>(local.size());
    std::string central;
    append_u32(central, 0x02014B50U);
    append_u16(central, 20);
    append_u16(central, 20);
    append_u16(central, 0);
    append_u16(central, 0);
    append_u16(central, 0);
    append_u16(central, 0);
    append_u32(central, checksum);
    append_u32(central, static_cast<std::uint32_t>(contents.size()));
    append_u32(central, static_cast<std::uint32_t>(contents.size()));
    append_u16(central, static_cast<std::uint16_t>(entry_name.size()));
    append_u16(central, 0);
    append_u16(central, 0);
    append_u16(central, 0);
    append_u16(central, 0);
    append_u32(central, 0);
    append_u32(central, 0);
    central += entry_name;

    std::string end;
    append_u32(end, 0x06054B50U);
    append_u16(end, 0);
    append_u16(end, 0);
    append_u16(end, 1);
    append_u16(end, 1);
    append_u32(end, static_cast<std::uint32_t>(central.size()));
    append_u32(end, central_offset);
    append_u16(end, 0);

    fs::create_directories(archive.parent_path());
    std::ofstream output(archive, std::ios::binary);
    output << local << central << end;
}

json file_entry(const fs::path& root, const std::string& relative) {
    std::string digest;
    const auto path = root / relative;
    const auto status = panda::crypto::sha256_file(path, digest);
    assert(status.ok());
    return json{
        {"path", relative},
        {"size", fs::file_size(path)},
        {"sha256", digest},
    };
}

bool create_zip(const fs::path& root, const fs::path& archive) {
    std::ostringstream command;
    command << "tar.exe -a -c -f " << std::quoted(archive.string())
            << " -C " << std::quoted(root.string()) << " .";
    return std::system(command.str().c_str()) == 0;
}

// Archives explicit entries from base_dir. Used to reproduce what a file
// manager writes when the user right-clicks a voice folder and chooses
// "compress": one top-level folder wrapping the pack payload.
bool create_zip_from(
    const fs::path& base_dir,
    const std::vector<std::string>& entries,
    const fs::path& archive
) {
    std::ostringstream command;
    command << "tar.exe -a -c -f " << std::quoted(archive.string())
            << " -C " << std::quoted(base_dir.string());
    for (const auto& entry : entries) {
        command << ' ' << std::quoted(entry);
    }
    return std::system(command.str().c_str()) == 0;
}

Fixture make_fixture(
    const std::string& name,
    bool corrupt_asset,
    int schema_version = 1
) {
    std::cerr << "fixture: " << name << " start\n";
    const auto root = scratch_root(name);
    const auto pack = root / "pack";
    const auto archive = root / "pack.zip";
    fs::create_directories(pack / "assets");
    fs::create_directories(pack / "reference");

    write_text(pack / "mvc2_test_rt.yaml", "engine: meanvc2\n");
    write_text(pack / "assets" / "spk_emb.npy", "speaker-embedding");
    write_text(pack / "assets" / "register.json", "{\"id\":\"test-voice\"}\n");
    write_text(pack / "reference" / "reference.wav", "RIFF-test");
    write_text(pack / "LICENSES.json", "{}\n");

    const std::vector<std::string> paths{
        "LICENSES.json",
        "assets/register.json",
        "assets/spk_emb.npy",
        "mvc2_test_rt.yaml",
        "reference/reference.wav",
    };

    json manifest{
        {"schema_version", schema_version},
        {"format", "panda.voice-pack"},
        {"id", "test-voice"},
        {"name", "Test Voice"},
        {"version", "1.0.0"},
        {"engine", "meanvc2"},
        {"kind", "zero-shot"},
        {"entry", "mvc2_test_rt.yaml"},
        {"assets_dir", "assets"},
        {"created_at", "2026-10-02T00:00:00Z"},
        {"files", json::array()},
    };

    for (const auto& path : paths) {
        manifest["files"].push_back(file_entry(pack, path));
    }
    write_text(pack / "manifest.json", manifest.dump(2));

    if (corrupt_asset) {
        write_text(pack / "assets" / "spk_emb.npy", "corrupted-after-hash");
    }

    assert(create_zip(pack, archive));
    std::cerr << "fixture: " << name << " archive created\n";
    return Fixture{root, pack, archive};
}

void test_path_validation() {
    std::cerr << "test: path validation\n";
    assert(panda::modelstore::validate_manifest_path(
               "assets/spk_emb.npy"
           ).ok());
    assert(panda::modelstore::validate_manifest_path(
               "../escape.txt"
           ).code == ErrorCode::unsafe_path);
    assert(panda::modelstore::validate_manifest_path(
               "C:/escape.txt"
           ).code == ErrorCode::unsafe_path);
    assert(panda::modelstore::validate_manifest_path(
               "assets\\spk_emb.npy"
           ).code == ErrorCode::unsafe_path);
    assert(panda::modelstore::validate_manifest_path(
               "assets/CON.txt"
           ).code == ErrorCode::unsafe_path);
    // Numeric codes are what QML's PackError mirrors; appending new values
    // must never move the existing ones.
    static_assert(static_cast<int>(ErrorCode::not_found) == 12);
    static_assert(static_cast<int>(ErrorCode::cancelled) == 13);
    static_assert(static_cast<int>(ErrorCode::invalid_archive_layout) == 14);
}

void test_install_scan_and_overwrite() {
    std::cerr << "test: install scan overwrite\n";
    const auto step = [](const char* name, const auto& body) {
        const auto started = std::chrono::steady_clock::now();
        body();
        const auto elapsed = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - started
        ).count();
        std::cerr << "  step: " << name << " = " << std::fixed
                  << std::setprecision(3) << elapsed << " s\n";
    };

    Fixture fixture;
    step("make-fixture", [&] { fixture = make_fixture("valid", false); });
    const auto voices = fixture.root / "voices";

    panda::modelstore::InstallOptions options;
    panda::modelstore::InstallResult result;
    panda::Status status;
    step("install", [&] {
        status = panda::modelstore::install_voice_pack(
            fixture.archive,
            voices,
            options,
            result
        );
    });
    std::cerr << "install status: " << static_cast<int>(status.code) << "\n";
    assert(status.ok());
    assert(result.manifest.id == "test-voice");
    assert(fs::is_regular_file(result.installed_path / "manifest.json"));

    step("install-again", [&] {
        status = panda::modelstore::install_voice_pack(
            fixture.archive,
            voices,
            options,
            result
        );
    });
    assert(status.code == ErrorCode::already_exists);

    options.overwrite = true;
    step("overwrite", [&] {
        status = panda::modelstore::install_voice_pack(
            fixture.archive,
            voices,
            options,
            result
        );
    });
    assert(status.ok());

    std::vector<panda::modelstore::Manifest> manifests;
    step("scan", [&] {
        status = panda::modelstore::scan_voice_packs(voices, manifests);
    });
    assert(status.ok());
    assert(manifests.size() == 1);
    assert(manifests.front().name == "Test Voice");

    // Fixtures are left in place; see scratch_root().
}

void test_checksum_failure_is_atomic() {
    std::cerr << "test: checksum atomic\n";
    const auto valid = make_fixture("atomic-valid", false);
    const auto voices = valid.root / "voices";
    panda::modelstore::InstallOptions options;
    panda::modelstore::InstallResult result;
    auto status = panda::modelstore::install_voice_pack(
        valid.archive,
        voices,
        options,
        result
    );
    assert(status.ok());

    const auto original_manifest =
        fs::file_size(result.installed_path / "manifest.json");

    const auto corrupt = make_fixture("atomic-corrupt", true);
    options.overwrite = true;
    status = panda::modelstore::install_voice_pack(
        corrupt.archive,
        voices,
        options,
        result
    );
    assert(status.code == ErrorCode::checksum_mismatch);
    assert(fs::file_size(voices / "test-voice" / "manifest.json") ==
           original_manifest);
}

void test_validation_api() {
    const auto valid = make_fixture("validate-valid", false);
    panda::modelstore::InstallOptions options;
    panda::modelstore::Manifest manifest;
    auto status = panda::modelstore::validate_voice_pack(
        valid.archive,
        options,
        manifest
    );
    assert(status.ok());
    assert(manifest.id == "test-voice");

    const auto corrupt = make_fixture("validate-corrupt", true);
    status = panda::modelstore::validate_voice_pack(
        corrupt.archive,
        options,
        manifest
    );
    assert(status.code == ErrorCode::checksum_mismatch);
}

void test_nested_single_folder_install() {
    std::cerr << "test: nested single folder install\n";
    const auto fixture = make_fixture("nested-valid", false);
    const auto root = fixture.root;

    // Demo Voice/<pack payload>, plus the metadata macOS and Windows add.
    const auto parent = root / "nested-parent";
    const auto folder = parent / "Demo Voice";
    fs::create_directories(parent);
    fs::copy(fixture.pack, folder, fs::copy_options::recursive);
    write_text(folder / ".DS_Store", "junk");
    write_text(folder / "Thumbs.db", "junk");
    write_text(
        folder / "__MACOSX" / "Demo Voice" / "._manifest.json",
        "junk"
    );
    write_text(parent / ".DS_Store", "junk");
    write_text(parent / "__MACOSX" / "._Demo Voice", "junk");
    const auto nested_archive = root / "nested.zip";
    assert(create_zip_from(parent, {"Demo Voice"}, nested_archive));

    panda::modelstore::InstallOptions options;
    panda::modelstore::Manifest manifest;
    auto status = panda::modelstore::validate_voice_pack(
        nested_archive,
        options,
        manifest
    );
    assert(status.ok());
    assert(manifest.id == "test-voice");
    assert(manifest.name == "Test Voice");

    const auto voices = root / "voices";
    panda::modelstore::InstallResult result;
    status = panda::modelstore::install_voice_pack(
        nested_archive,
        voices,
        options,
        result
    );
    assert(status.ok());
    assert(result.installed_path == voices / "test-voice");
    assert(fs::is_regular_file(voices / "test-voice" / "manifest.json"));
    assert(!fs::exists(voices / "test-voice" / "Demo Voice"));
    assert(!fs::exists(voices / "test-voice" / ".DS_Store"));
    assert(!fs::exists(voices / "test-voice" / "Thumbs.db"));
    assert(!fs::exists(voices / "test-voice" / "__MACOSX"));

    // Staging must not keep a copy of the pack around.
    std::error_code ignored;
    const auto staging = voices / ".staging";
    if (fs::is_directory(staging, ignored)) {
        assert(fs::is_empty(staging, ignored));
    }

    // Duplicate install stays refused; overwrite with the flat archive works
    // and keeps the same identity in the library.
    options = panda::modelstore::InstallOptions{};
    status = panda::modelstore::install_voice_pack(
        nested_archive,
        voices,
        options,
        result
    );
    assert(status.code == ErrorCode::already_exists);
    options.overwrite = true;
    status = panda::modelstore::install_voice_pack(
        fixture.archive,
        voices,
        options,
        result
    );
    assert(status.ok());
    std::vector<panda::modelstore::Manifest> manifests;
    status = panda::modelstore::scan_voice_packs(voices, manifests);
    assert(status.ok());
    assert(manifests.size() == 1);
    assert(manifests.front().id == "test-voice");

    // Flat archives that also carry OS metadata stay accepted.
    const auto flat_noisy = root / "flat-noisy";
    fs::copy(fixture.pack, flat_noisy, fs::copy_options::recursive);
    write_text(flat_noisy / ".DS_Store", "junk");
    write_text(flat_noisy / "Thumbs.db", "junk");
    write_text(flat_noisy / "__MACOSX" / "._manifest.json", "junk");
    const auto flat_noisy_archive = root / "flat-noisy.zip";
    assert(create_zip(flat_noisy, flat_noisy_archive));
    panda::modelstore::Manifest flat_manifest;
    status = panda::modelstore::validate_voice_pack(
        flat_noisy_archive,
        panda::modelstore::InstallOptions{},
        flat_manifest
    );
    assert(status.ok());
    assert(flat_manifest.id == "test-voice");
}

void test_unsupported_archive_layouts_are_rejected() {
    std::cerr << "test: unsupported archive layouts\n";
    const auto fixture = make_fixture("layout-base", false);
    const auto root = fixture.root;
    panda::modelstore::InstallOptions options;
    panda::modelstore::InstallResult result;

    // outer/inner/manifest.json: two levels must not be auto-descended.
    const auto deep_parent = root / "deep-parent";
    fs::create_directories(deep_parent / "outer");
    fs::copy(
        fixture.pack,
        deep_parent / "outer" / "inner",
        fs::copy_options::recursive
    );
    const auto deep = root / "deep.zip";
    assert(create_zip_from(deep_parent, {"outer"}, deep));
    const auto voices_deep = root / "voices-deep";
    auto status = panda::modelstore::install_voice_pack(
        deep,
        voices_deep,
        options,
        result
    );
    assert(status.code == ErrorCode::invalid_archive_layout);
    assert(status.message.find("manifest.json") != std::string::npos);
    assert(!fs::exists(voices_deep));

    // Two sibling top-level folders are ambiguous.
    const auto siblings_parent = root / "siblings-parent";
    fs::create_directories(siblings_parent);
    fs::copy(
        fixture.pack,
        siblings_parent / "one",
        fs::copy_options::recursive
    );
    fs::copy(
        fixture.pack,
        siblings_parent / "two",
        fs::copy_options::recursive
    );
    const auto siblings = root / "siblings.zip";
    assert(create_zip_from(siblings_parent, {"one", "two"}, siblings));
    const auto voices_siblings = root / "voices-siblings";
    status = panda::modelstore::install_voice_pack(
        siblings,
        voices_siblings,
        options,
        result
    );
    assert(status.code == ErrorCode::invalid_archive_layout);
    assert(!fs::exists(voices_siblings));

    // A pack folder plus a stray root-level file is a mixed root.
    const auto mixed_parent = root / "mixed-parent";
    fs::create_directories(mixed_parent);
    fs::copy(
        fixture.pack,
        mixed_parent / "one",
        fs::copy_options::recursive
    );
    write_text(mixed_parent / "notes.txt", "hello\n");
    const auto mixed = root / "mixed.zip";
    assert(create_zip_from(mixed_parent, {"one", "notes.txt"}, mixed));
    const auto voices_mixed = root / "voices-mixed";
    status = panda::modelstore::install_voice_pack(
        mixed,
        voices_mixed,
        options,
        result
    );
    assert(status.code == ErrorCode::invalid_archive_layout);
    assert(!fs::exists(voices_mixed));

    // Nothing but metadata is not a pack.
    const auto noise_parent = root / "noise-parent";
    fs::create_directories(noise_parent / "__MACOSX");
    write_text(noise_parent / "__MACOSX" / "._manifest.json", "junk");
    write_text(noise_parent / ".DS_Store", "junk");
    const auto noise = root / "noise.zip";
    assert(create_zip_from(noise_parent, {"__MACOSX", ".DS_Store"}, noise));
    const auto voices_noise = root / "voices-noise";
    status = panda::modelstore::install_voice_pack(
        noise,
        voices_noise,
        options,
        result
    );
    assert(status.code == ErrorCode::invalid_archive_layout);
    assert(!fs::exists(voices_noise));
}

void test_nested_path_traversal_is_rejected() {
    std::cerr << "test: nested path traversal\n";
    const auto root = scratch_root("nested-traversal");
    fs::create_directories(root);
    const auto archive = root / "evil.zip";
    write_stored_zip(archive, "Demo/../../escape.txt", "escape");

    panda::modelstore::InstallOptions options;
    panda::modelstore::InstallResult result;
    const auto status = panda::modelstore::install_voice_pack(
        archive,
        root / "voices",
        options,
        result
    );
    assert(status.code == ErrorCode::unsafe_path);
    assert(!fs::exists(root / "escape.txt"));
}

void test_progress_hooks() {
    std::cerr << "test: progress hooks\n";
    const auto fixture = make_fixture("progress", false);
    panda::modelstore::InstallOptions options;
    std::vector<panda::modelstore::InstallProgress> seen;
    options.hooks.progress = [&seen](const panda::modelstore::InstallProgress& item) {
        seen.push_back(item);
    };
    panda::modelstore::InstallResult result;
    const auto status = panda::modelstore::install_voice_pack(
        fixture.archive,
        fixture.root / "voices",
        options,
        result
    );
    assert(status.ok());
    assert(!seen.empty());
    assert(seen.front().stage == panda::modelstore::InstallStage::preparing);
    assert(seen.front().percent == 0);
    assert(seen.back().stage == panda::modelstore::InstallStage::done);
    assert(seen.back().percent == 100);
    bool saw_extracting = false;
    bool saw_validating = false;
    bool saw_committing = false;
    int previous = 0;
    for (const auto& item : seen) {
        assert(item.percent >= previous);
        previous = item.percent;
        saw_extracting = saw_extracting ||
                         item.stage == panda::modelstore::InstallStage::extracting;
        saw_validating = saw_validating ||
                         item.stage == panda::modelstore::InstallStage::validating;
        saw_committing = saw_committing ||
                         item.stage == panda::modelstore::InstallStage::committing;
    }
    assert(saw_extracting);
    assert(saw_validating);
    assert(saw_committing);
}

void test_cancel_preserves_installed_pack_and_cleans_staging() {
    std::cerr << "test: cooperative cancel\n";
    const auto fixture = make_fixture("cancel-base", false);
    const auto root = fixture.root;
    const auto voices = root / "voices";
    panda::modelstore::InstallOptions options;
    panda::modelstore::InstallResult result;
    auto status = panda::modelstore::install_voice_pack(
        fixture.archive,
        voices,
        options,
        result
    );
    assert(status.ok());

    // Build a valid replacement pack with the same id but different content,
    // so an unwanted overwrite would be visible in the installed copy.
    const auto incoming_pack = root / "incoming-pack";
    fs::copy(fixture.pack, incoming_pack, fs::copy_options::recursive);
    write_text(
        incoming_pack / "assets" / "register.json",
        "{\"incoming\":true}\n"
    );
    {
        std::ifstream input(incoming_pack / "manifest.json", std::ios::binary);
        json document;
        input >> document;
        std::string digest;
        assert(panda::crypto::sha256_file(
                   incoming_pack / "assets" / "register.json",
                   digest
               ).ok());
        for (auto& entry : document["files"]) {
            if (entry["path"] == "assets/register.json") {
                entry["size"] = fs::file_size(
                    incoming_pack / "assets" / "register.json"
                );
                entry["sha256"] = digest;
            }
        }
        write_text(incoming_pack / "manifest.json", document.dump(2));
    }
    const auto incoming_archive = root / "incoming.zip";
    assert(create_zip(incoming_pack, incoming_archive));

    // Cancelling before anything starts installs nothing and creates nothing.
    options = panda::modelstore::InstallOptions{};
    options.hooks.cancelled = [] { return true; };
    const auto untouched = root / "voices-never-created";
    status = panda::modelstore::install_voice_pack(
        fixture.archive,
        untouched,
        options,
        result
    );
    assert(status.code == ErrorCode::cancelled);
    assert(!fs::exists(untouched));

    // Cancel once validation is reached: the old pack must survive intact and
    // the staging directory must be emptied.
    bool cancel_requested = false;
    options = panda::modelstore::InstallOptions{};
    options.overwrite = true;
    options.hooks.progress = [&cancel_requested](
                                 const panda::modelstore::InstallProgress& item
                             ) {
        if (item.stage == panda::modelstore::InstallStage::validating) {
            cancel_requested = true;
        }
    };
    options.hooks.cancelled = [&cancel_requested] { return cancel_requested; };
    status = panda::modelstore::install_voice_pack(
        incoming_archive,
        voices,
        options,
        result
    );
    assert(status.code == ErrorCode::cancelled);
    assert(cancel_requested);
    assert(fs::is_regular_file(voices / "test-voice" / "assets" / "register.json"));
    {
        std::ifstream input(
            voices / "test-voice" / "assets" / "register.json",
            std::ios::binary
        );
        const std::string contents(
            (std::istreambuf_iterator<char>(input)),
            std::istreambuf_iterator<char>()
        );
        assert(contents == "{\"id\":\"test-voice\"}\n");
    }
    std::error_code ignored;
    const auto staging = voices / ".staging";
    if (fs::is_directory(staging, ignored)) {
        assert(fs::is_empty(staging, ignored));
    }
    const auto backup = voices / ".backup";
    if (fs::is_directory(backup, ignored)) {
        assert(fs::is_empty(backup, ignored));
    }

    // Cancelling as soon as extraction begins also aborts cleanly.
    cancel_requested = false;
    options = panda::modelstore::InstallOptions{};
    options.overwrite = true;
    options.hooks.progress = [&cancel_requested](
                                 const panda::modelstore::InstallProgress& item
                             ) {
        if (item.stage == panda::modelstore::InstallStage::extracting) {
            cancel_requested = true;
        }
    };
    options.hooks.cancelled = [&cancel_requested] { return cancel_requested; };
    status = panda::modelstore::install_voice_pack(
        incoming_archive,
        voices,
        options,
        result
    );
    assert(status.code == ErrorCode::cancelled);
    {
        std::ifstream input(
            voices / "test-voice" / "assets" / "register.json",
            std::ios::binary
        );
        const std::string contents(
            (std::istreambuf_iterator<char>(input)),
            std::istreambuf_iterator<char>()
        );
        assert(contents == "{\"id\":\"test-voice\"}\n");
    }
    if (fs::is_directory(staging, ignored)) {
        assert(fs::is_empty(staging, ignored));
    }
    // After the cancelled overwrites the library still lists the old pack.
    std::vector<panda::modelstore::Manifest> manifests;
    status = panda::modelstore::scan_voice_packs(voices, manifests);
    assert(status.ok());
    assert(manifests.size() == 1);
}

void test_archive_path_traversal_is_rejected() {
    const auto root = scratch_root("traversal");
    fs::create_directories(root);
    const auto archive = root / "evil.zip";
    write_stored_zip(archive, "../escape.txt", "escape");

    panda::modelstore::InstallOptions options;
    panda::modelstore::InstallResult result;
    const auto status = panda::modelstore::install_voice_pack(
        archive,
        root / "voices",
        options,
        result
    );
    assert(status.code == ErrorCode::unsafe_path);
    assert(!fs::exists(root / "escape.txt"));
}

void test_schema_mismatch_blocks_overwrite() {
    std::cerr << "test: schema mismatch blocks overwrite\n";
    const auto installed = make_fixture("schema-v1", false, 1);
    const auto incoming = make_fixture("schema-v2", false, 2);
    const auto voices = installed.root / "voices";

    panda::modelstore::InstallOptions options;
    panda::modelstore::InstallResult result;
    auto status = panda::modelstore::install_voice_pack(
        installed.archive,
        voices,
        options,
        result
    );
    assert(status.ok());

    options.overwrite = true;
    status = panda::modelstore::install_voice_pack(
        incoming.archive,
        voices,
        options,
        result
    );
    assert(status.code == ErrorCode::unsupported_schema);

    // The original pack must survive a refused overwrite untouched.
    panda::modelstore::Manifest survivor;
    const auto survivor_status = panda::modelstore::parse_manifest(
        voices / "test-voice" / "manifest.json",
        survivor
    );
    assert(survivor_status.ok());
    assert(survivor.schema_version == 1);
}

void test_remove_voice_pack() {
    std::cerr << "test: remove voice pack\n";
    const auto fixture = make_fixture("remove", false);
    const auto voices = fixture.root / "voices";

    panda::modelstore::InstallOptions options;
    panda::modelstore::InstallResult result;
    auto status = panda::modelstore::install_voice_pack(
        fixture.archive,
        voices,
        options,
        result
    );
    assert(status.ok());
    assert(fs::is_directory(voices / "test-voice"));

    status = panda::modelstore::remove_voice_pack(voices, "test-voice");
    assert(status.ok());
    assert(!fs::exists(voices / "test-voice"));
    // Removing a pack must not take the shared store with it.
    assert(fs::is_directory(voices));
}

void test_remove_rejects_unknown_and_unsafe_ids() {
    std::cerr << "test: remove rejects unknown and unsafe ids\n";
    const auto root = scratch_root("remove-safety");
    const auto voices = root / "voices";
    fs::create_directories(voices);

    assert(panda::modelstore::remove_voice_pack(voices, "missing-pack").code ==
           ErrorCode::not_found);
    assert(panda::modelstore::remove_voice_pack(voices, "../escape").code ==
           ErrorCode::invalid_manifest);
    assert(panda::modelstore::remove_voice_pack(voices, "Test-Voice").code ==
           ErrorCode::invalid_manifest);
    assert(panda::modelstore::remove_voice_pack(voices, "a/b").code ==
           ErrorCode::invalid_manifest);
}

void test_remove_refuses_a_mismatched_directory() {
    std::cerr << "test: remove refuses a mismatched directory\n";
    const auto root = scratch_root("remove-mismatch");
    const auto voices = root / "voices";

    // The directory name says "other-pack" but the manifest claims another id;
    // a mismatch must be refused rather than removed.
    json manifest{
        {"schema_version", 1},
        {"format", "panda.voice-pack"},
        {"id", "test-voice"},
        {"name", "Test Voice"},
        {"version", "1.0.0"},
        {"engine", "meanvc2"},
        {"kind", "zero-shot"},
        {"entry", "mvc2_test_rt.yaml"},
        {"assets_dir", "assets"},
        {"created_at", "2026-10-02T00:00:00Z"},
        {"files", json::array()},
    };
    write_text(voices / "other-pack" / "manifest.json", manifest.dump(2));

    const auto status =
        panda::modelstore::remove_voice_pack(voices, "other-pack");
    assert(status.code == ErrorCode::invalid_manifest);
    assert(fs::exists(voices / "other-pack"));
}

void test_expansion_limits_are_enforced() {
    std::cerr << "test: expansion limits\n";
    const auto fixture = make_fixture("limits", false);
    const auto voices = fixture.root / "voices";
    panda::modelstore::InstallOptions options;
    panda::modelstore::InstallResult result;

    // A declared file larger than the per-file cap is refused before the
    // voice root is even created -- nothing is extracted, nothing is staged.
    options.max_file_bytes = 4;
    auto status = panda::modelstore::install_voice_pack(
        fixture.archive,
        voices,
        options,
        result
    );
    assert(status.code == ErrorCode::limit_exceeded);
    assert(!fs::exists(voices));

    // And so is the sum of the declared sizes over the total cap.
    options.max_file_bytes = 1024ULL * 1024ULL;
    options.max_total_bytes = 8;
    status = panda::modelstore::install_voice_pack(
        fixture.archive,
        voices,
        options,
        result
    );
    assert(status.code == ErrorCode::limit_exceeded);
    assert(!fs::exists(voices));

    // The default limits still accept the real pack.
    options = panda::modelstore::InstallOptions{};
    status = panda::modelstore::install_voice_pack(
        fixture.archive,
        voices,
        options,
        result
    );
    assert(status.ok());
}

}  // namespace

int main() {
    const auto report = [](const char* name, const auto& body) {
        const auto started = std::chrono::steady_clock::now();
        body();
        const auto elapsed = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - started
        ).count();
        std::cout << "timing: " << name << " = " << std::fixed
                  << std::setprecision(3) << elapsed << " s" << std::endl;
    };

    report("realtime-stats", run_realtime_stats_tests);
#ifdef _WIN32
    report("version", run_version_tests);
    report("path-validation", test_path_validation);
    report("install-scan-overwrite", test_install_scan_and_overwrite);
    report("checksum-atomic", test_checksum_failure_is_atomic);
    report("validation-api", test_validation_api);
    report("nested-install", test_nested_single_folder_install);
    report("layout-rejections", test_unsupported_archive_layouts_are_rejected);
    report("nested-traversal", test_nested_path_traversal_is_rejected);
    report("progress-hooks", test_progress_hooks);
    report("cancel-install", test_cancel_preserves_installed_pack_and_cleans_staging);
    report("archive-traversal", test_archive_path_traversal_is_rejected);
    report("schema-mismatch", test_schema_mismatch_blocks_overwrite);
    report("remove-pack", test_remove_voice_pack);
    report("remove-safety", test_remove_rejects_unknown_and_unsafe_ids);
    report("remove-mismatch", test_remove_refuses_a_mismatched_directory);
    report("expansion-limits", test_expansion_limits_are_enforced);
#endif
    // CTest matches this marker. Without it a run that dies early could still
    // be reported as a pass, because that failure mode exits with status 0.
    std::cout << "PANDA_CORE_TESTS_COMPLETE" << std::endl;
    return 0;
}
