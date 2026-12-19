// Headless tests for the desktop voice-pack model. The QML layer cannot be
// exercised here, so these cover the model wiring: error propagation, error
// codes QML reacts to, and state reset.

#include "pack_list_model.hpp"

#include "panda/crypto/sha256.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>
#include <filesystem>

namespace {

bool write_bytes(const QString& path, const QByteArray& contents) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    return file.write(contents) == contents.size();
}

QString tar_executable() {
    const auto system_root =
        qEnvironmentVariable("SystemRoot", QStringLiteral("C:\\Windows"));
    return QDir(system_root).filePath(QStringLiteral("System32/tar.exe"));
}

bool zip_flat(const QString& pack_dir, const QString& archive_path) {
    QFile::remove(archive_path);
    return QProcess::execute(
               tar_executable(),
               {QStringLiteral("-a"),
                QStringLiteral("-c"),
                QStringLiteral("-f"),
                archive_path,
                QStringLiteral("-C"),
                pack_dir,
                QStringLiteral(".")}
           ) == 0;
}

bool zip_entries(
    const QString& base_dir,
    const QStringList& entries,
    const QString& archive_path
) {
    QFile::remove(archive_path);
    QStringList arguments{
        QStringLiteral("-a"),
        QStringLiteral("-c"),
        QStringLiteral("-f"),
        archive_path,
        QStringLiteral("-C"),
        base_dir,
    };
    arguments += entries;
    return QProcess::execute(tar_executable(), arguments) == 0;
}

// Lays down a minimal pack that passes validate_pack_root: every listed file
// must exist, match its size and SHA-256, and the listing must match the
// directory contents exactly.
bool create_valid_pack(
    const QString& voicesRoot,
    const QString& id,
    const QString& name = QStringLiteral("Demo Voice")
) {
    const QDir root(voicesRoot);
    const auto packDir = id;
    if (!QDir().mkpath(root.filePath(packDir + QStringLiteral("/assets")))) {
        return false;
    }

    const auto entryPath = root.filePath(packDir + QStringLiteral("/mvc2_rt.yaml"));
    const auto assetPath = root.filePath(
        packDir + QStringLiteral("/assets/spk_emb.npy")
    );
    const auto registerPath = root.filePath(
        packDir + QStringLiteral("/assets/register.json")
    );
    if (!write_bytes(entryPath, QByteArrayLiteral("engine: meanvc2\n"))) {
        return false;
    }
    if (!write_bytes(assetPath, QByteArrayLiteral("speaker-embedding"))) {
        return false;
    }
    // A zero-shot pack must also carry the registration file.
    if (!write_bytes(
            registerPath,
            QByteArrayLiteral("{\"id\": \"demo-voice\"}\n")
        )) {
        return false;
    }

    std::string entryDigest;
    std::string assetDigest;
    std::string registerDigest;
    if (!panda::crypto::sha256_file(
            std::filesystem::path(entryPath.toStdWString()),
            entryDigest
        ).ok()) {
        return false;
    }
    if (!panda::crypto::sha256_file(
            std::filesystem::path(assetPath.toStdWString()),
            assetDigest
        ).ok()) {
        return false;
    }
    if (!panda::crypto::sha256_file(
            std::filesystem::path(registerPath.toStdWString()),
            registerDigest
        ).ok()) {
        return false;
    }

    QByteArray manifest;
    manifest += "{\n";
    manifest += "  \"schema_version\": 1,\n";
    manifest += "  \"format\": \"panda.voice-pack\",\n";
    manifest += "  \"id\": \"" + id.toUtf8() + "\",\n";
    manifest += "  \"name\": \"" + name.toUtf8() + "\",\n";
    manifest += "  \"version\": \"1.0.0\",\n";
    manifest += "  \"engine\": \"meanvc2\",\n";
    manifest += "  \"kind\": \"zero-shot\",\n";
    manifest += "  \"entry\": \"mvc2_rt.yaml\",\n";
    manifest += "  \"assets_dir\": \"assets\",\n";
    manifest += "  \"created_at\": \"2026-10-02T00:00:00Z\",\n";
    manifest += "  \"files\": [\n";
    manifest += "    {\"path\": \"mvc2_rt.yaml\", \"size\": ";
    manifest += QByteArray::number(QFileInfo(entryPath).size());
    manifest += ", \"sha256\": \"" + QByteArray::fromStdString(entryDigest);
    manifest += "\"},\n";
    manifest += "    {\"path\": \"assets/spk_emb.npy\", \"size\": ";
    manifest += QByteArray::number(QFileInfo(assetPath).size());
    manifest += ", \"sha256\": \"" + QByteArray::fromStdString(assetDigest);
    manifest += "\"},\n";
    manifest += "    {\"path\": \"assets/register.json\", \"size\": ";
    manifest += QByteArray::number(QFileInfo(registerPath).size());
    manifest += ", \"sha256\": \"" + QByteArray::fromStdString(registerDigest);
    manifest += "\"}\n";
    manifest += "  ]\n}\n";

    return write_bytes(
        root.filePath(packDir + QStringLiteral("/manifest.json")),
        manifest
    );
}

// Builds an archive around a valid fixture pack. nested=false produces the
// flat layout panda_pack writes; nested=true puts the payload inside one
// top-level folder named "Demo Voice", exactly like right-clicking that
// folder and choosing "compress".
QString make_fixture_zip(
    const QTemporaryDir& temp,
    bool nested,
    bool with_noise = false
) {
    const QDir dir(temp.path());
    const QString fixture_root = dir.filePath(QStringLiteral("fixture"));
    if (!create_valid_pack(
            fixture_root,
            QStringLiteral("demo-voice"),
            QStringLiteral("Demo Voice")
        )) {
        return {};
    }
    const QString pack_dir =
        QDir(fixture_root).filePath(QStringLiteral("demo-voice"));
    if (!nested) {
        const QString archive = dir.filePath(QStringLiteral("flat.zip"));
        return zip_flat(pack_dir, archive) ? archive : QString();
    }

    const QString parent = dir.filePath(QStringLiteral("nested-parent"));
    if (!QDir().mkpath(parent)) {
        return {};
    }
    const QString folder = QDir(parent).filePath(QStringLiteral("Demo Voice"));
    std::error_code error;
    std::filesystem::copy(
        std::filesystem::path(pack_dir.toStdWString()),
        std::filesystem::path(folder.toStdWString()),
        std::filesystem::copy_options::recursive,
        error
    );
    if (error) {
        return {};
    }
    if (with_noise) {
        if (!write_bytes(
                QDir(folder).filePath(QStringLiteral(".DS_Store")),
                QByteArrayLiteral("junk")
            ) ||
            !write_bytes(
                QDir(folder).filePath(QStringLiteral("Thumbs.db")),
                QByteArrayLiteral("junk")
            ) ||
            !write_bytes(
                QDir(parent).filePath(QStringLiteral(".DS_Store")),
                QByteArrayLiteral("junk")
            )) {
            return {};
        }
        const QString macos =
            QDir(folder).filePath(QStringLiteral("__MACOSX"));
        if (!QDir().mkpath(macos) ||
            !write_bytes(
                QDir(macos).filePath(QStringLiteral("._manifest.json")),
                QByteArrayLiteral("junk")
            )) {
            return {};
        }
    }
    const QString archive = dir.filePath(QStringLiteral("nested.zip"));
    return zip_entries(parent, {QStringLiteral("Demo Voice")}, archive)
               ? archive
               : QString();
}

// Two sibling folders at the archive root: the installer must refuse this
// layout rather than guessing which folder is the pack.
QString make_sibling_zip(const QTemporaryDir& temp) {
    const QDir dir(temp.path());
    const QString fixture_root =
        dir.filePath(QStringLiteral("sibling-fixture"));
    if (!create_valid_pack(
            fixture_root,
            QStringLiteral("demo-voice"),
            QStringLiteral("Demo Voice")
        )) {
        return {};
    }
    const QString pack_dir =
        QDir(fixture_root).filePath(QStringLiteral("demo-voice"));
    const QString parent = dir.filePath(QStringLiteral("sibling-parent"));
    if (!QDir().mkpath(parent)) {
        return {};
    }
    std::error_code error;
    for (const auto* name : {"one", "two"}) {
        std::filesystem::copy(
            std::filesystem::path(pack_dir.toStdWString()),
            std::filesystem::path(
                QDir(parent).filePath(QLatin1String(name)).toStdWString()
            ),
            std::filesystem::copy_options::recursive,
            error
        );
        if (error) {
            return {};
        }
    }
    const QString archive = dir.filePath(QStringLiteral("siblings.zip"));
    return zip_entries(
               parent,
               {QStringLiteral("one"), QStringLiteral("two")},
               archive
           )
               ? archive
               : QString();
}

}  // namespace

class PackListModelTest : public QObject {
    Q_OBJECT

private slots:
    void empty_root_scans_to_zero();
    void missing_archive_is_reported();
    void removing_an_unknown_pack_reports_not_found();
    void removing_an_unsafe_id_is_rejected();
    void clearing_messages_resets_state();
    void report_batch_summarises_a_multi_selection();
    void refresh_lists_an_installed_pack();
    void refresh_failure_keeps_previous_rows();
    void removing_an_installed_pack_succeeds();
    void filters_by_id_and_name();
    void refresh_keeps_the_active_filter();
    void contains_folder_uses_the_unfiltered_set();
    void watches_the_voices_root_for_external_changes();
    void nested_zip_installs_synchronously();
    void async_install_reports_progress_and_refreshes();
    void async_install_failure_is_readable_and_sticky();
    void async_install_busy_protection();
    void cancel_install_aborts_and_cleans_up();
    void destructor_cancels_and_waits();
    void meta_object_exposes_async_interface();
};

void PackListModelTest::empty_root_scans_to_zero() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    PackListModel model;
    model.setVoicesRoot(temp.path());
    model.refresh();

    QCOMPARE(model.count(), 0);
    QVERIFY(model.lastError().isEmpty());
    QVERIFY(model.lastMessage().isEmpty());
}

void PackListModelTest::missing_archive_is_reported() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    PackListModel model;
    model.setVoicesRoot(temp.path());

    const auto missing = QDir(temp.path()).filePath(
        QStringLiteral("nope.zip")
    );
    QVERIFY(!model.installPack(missing, false));
    QVERIFY(!model.lastError().isEmpty());
    QCOMPARE(model.count(), 0);
}

void PackListModelTest::removing_an_unknown_pack_reports_not_found() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    PackListModel model;
    model.setVoicesRoot(temp.path());

    QVERIFY(!model.removePack(QStringLiteral("missing-pack")));
    QCOMPARE(
        model.lastErrorCode(),
        static_cast<int>(PackListModel::PackNotFound)
    );
}

void PackListModelTest::removing_an_unsafe_id_is_rejected() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    PackListModel model;
    model.setVoicesRoot(temp.path());

    // Traversal attempts must never reach the filesystem.
    QVERIFY(!model.removePack(QStringLiteral("../escape")));
    QCOMPARE(
        model.lastErrorCode(),
        static_cast<int>(PackListModel::InvalidManifest)
    );
    QVERIFY(!model.removePack(QStringLiteral("a/b")));
}

void PackListModelTest::clearing_messages_resets_state() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    PackListModel model;
    model.setVoicesRoot(temp.path());
    QVERIFY(!model.removePack(QStringLiteral("missing-pack")));
    QVERIFY(!model.lastError().isEmpty());

    model.clearMessages();

    QVERIFY(model.lastError().isEmpty());
    QCOMPARE(
        model.lastErrorCode(),
        static_cast<int>(PackListModel::NoError)
    );
}

void PackListModelTest::report_batch_summarises_a_multi_selection() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    PackListModel model;
    model.setVoicesRoot(temp.path());

    // Everything landed.
    model.reportBatch(3, 0, 0, 0, {});
    QVERIFY(model.lastMessage().contains(QStringLiteral("3")));
    QVERIFY(model.lastError().isEmpty());

    // An overwrite the user declined is counted next to the successes.
    model.reportBatch(2, 0, 1, 0, {});
    QVERIFY(model.lastMessage().contains(QStringLiteral("1")));
    QVERIFY(model.lastError().isEmpty());

    // A failure takes the banner over and keeps the first failure's code, so
    // the reason behind the red line is still the real one.
    model.reportBatch(
        2,
        1,
        0,
        static_cast<int>(panda::ErrorCode::checksum_mismatch),
        QStringLiteral("bad zip")
    );
    QVERIFY(model.lastMessage().isEmpty());
    QVERIFY(model.lastError().contains(QStringLiteral("bad zip")));
    QCOMPARE(
        model.lastErrorCode(),
        static_cast<int>(panda::ErrorCode::checksum_mismatch)
    );
}

void PackListModelTest::refresh_lists_an_installed_pack() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QVERIFY(create_valid_pack(temp.path(), QStringLiteral("demo-voice")));

    PackListModel model;
    model.setVoicesRoot(temp.path());
    model.refresh();

    QCOMPARE(model.count(), 1);
    QCOMPARE(
        model.index(0, 0).data(PackListModel::PackIdRole).toString(),
        QStringLiteral("demo-voice")
    );
    QCOMPARE(
        model.index(0, 0).data(PackListModel::DisplayNameRole).toString(),
        QStringLiteral("Demo Voice")
    );
    QVERIFY(model.lastError().isEmpty());
}

void PackListModelTest::refresh_failure_keeps_previous_rows() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QVERIFY(create_valid_pack(temp.path(), QStringLiteral("demo-voice")));

    PackListModel model;
    model.setVoicesRoot(temp.path());
    model.refresh();
    QCOMPARE(model.count(), 1);

    // A root the probe cannot stat means "unknown", not "the library is
    // empty": the rows must survive, or the selection is re-homed off the
    // very pack the user is playing and the close-time save persists that
    // loss. The failure has to survive watch_voices_root()'s re-create pass
    // (an absent root alone would be rebuilt before the scan), so the root
    // is unreachable THROUGH a regular file: mkpath cannot build it and the
    // probe reports an error code -- verified against MSVC's std::filesystem,
    // where such paths set it rather than counting as "not found".
    const auto blocker = QDir(temp.path()).filePath(
        QStringLiteral("blocker")
    );
    QVERIFY(write_bytes(blocker, QByteArrayLiteral("not a directory")));
    model.setVoicesRoot(QDir(blocker).filePath(QStringLiteral("voices")));
    model.refresh();

    QCOMPARE(model.count(), 1);
    QVERIFY(!model.lastError().isEmpty());
    QVERIFY(model.lastErrorCode() != static_cast<int>(PackListModel::NoError));
}

void PackListModelTest::removing_an_installed_pack_succeeds() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QVERIFY(create_valid_pack(temp.path(), QStringLiteral("demo-voice")));

    PackListModel model;
    model.setVoicesRoot(temp.path());
    model.refresh();
    QCOMPARE(model.count(), 1);

    QVERIFY(model.removePack(QStringLiteral("demo-voice")));

    QCOMPARE(model.count(), 0);
    QVERIFY(!QDir(temp.path()).exists(QStringLiteral("demo-voice")));
    QVERIFY(!model.lastMessage().isEmpty());
    QVERIFY(model.lastError().isEmpty());
}

void PackListModelTest::filters_by_id_and_name() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QVERIFY(create_valid_pack(temp.path(), QStringLiteral("manbo"), QStringLiteral("曼波")));
    QVERIFY(create_valid_pack(temp.path(), QStringLiteral("nai-long"), QStringLiteral("奶龙")));

    PackListModel model;
    model.setVoicesRoot(temp.path());
    model.refresh();
    QCOMPARE(model.count(), 2);

    model.setFilter(QStringLiteral("manbo"));
    QCOMPARE(model.count(), 1);
    QCOMPARE(
        model.index(0, 0).data(PackListModel::PackIdRole).toString(),
        QStringLiteral("manbo")
    );

    // Name matching is case-insensitive and works for non-ASCII names.
    model.setFilter(QStringLiteral("奶龙"));
    QCOMPARE(model.count(), 1);
    QCOMPARE(
        model.index(0, 0).data(PackListModel::PackIdRole).toString(),
        QStringLiteral("nai-long")
    );

    model.setFilter(QStringLiteral("MANBO"));
    QCOMPARE(model.count(), 1);

    // Whitespace-only filters clear the search.
    model.setFilter(QStringLiteral("   "));
    QCOMPARE(model.count(), 2);

    model.setFilter(QStringLiteral("nothing-matches"));
    QCOMPARE(model.count(), 0);
}

void PackListModelTest::refresh_keeps_the_active_filter() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QVERIFY(create_valid_pack(temp.path(), QStringLiteral("manbo")));
    QVERIFY(create_valid_pack(temp.path(), QStringLiteral("nai-long")));

    PackListModel model;
    model.setVoicesRoot(temp.path());
    model.setFilter(QStringLiteral("manbo"));
    model.refresh();

    QCOMPARE(model.count(), 1);
    QCOMPARE(model.filter(), QStringLiteral("manbo"));

    // Clearing the filter reveals the pack that was hidden.
    model.setFilter(QString());
    QCOMPARE(model.count(), 2);
}

void PackListModelTest::contains_folder_uses_the_unfiltered_set() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QVERIFY(create_valid_pack(temp.path(), QStringLiteral("manbo"), QStringLiteral("Manbo")));
    QVERIFY(
        create_valid_pack(
            temp.path(),
            QStringLiteral("nai-long"),
            QStringLiteral("Nai Long")
        )
    );

    PackListModel model;
    model.setVoicesRoot(temp.path());
    model.refresh();
    QCOMPARE(model.count(), 2);

    // Take the path the same way QML does, so the comparison is exact.
    const auto manbo = model.index(0, 0)
                           .data(PackListModel::FolderPathRole)
                           .toString();
    QVERIFY(!manbo.isEmpty());
    QVERIFY(model.containsFolder(manbo));
    QVERIFY(!model.containsFolder(manbo + QStringLiteral("-missing")));
    QVERIFY(!model.containsFolder(QString()));

    // Hiding a pack with the search box must not make it look deleted.
    model.setFilter(QStringLiteral("Nai Long"));
    QCOMPARE(model.count(), 1);
    QVERIFY(model.containsFolder(manbo));

    // firstFolder() is where a vanished selection lands, so it has to ignore
    // the search box as well.
    QCOMPARE(model.firstFolder(), manbo);
}

void PackListModelTest::watches_the_voices_root_for_external_changes() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QVERIFY(create_valid_pack(temp.path(), QStringLiteral("manbo")));

    PackListModel model;
    model.setVoicesRoot(temp.path());
    model.refresh();
    QCOMPARE(model.count(), 1);
    QVERIFY(!model.firstFolder().isEmpty());

    // A folder deleted in the file manager never touches this model -- only
    // the directory watch can tell it the row is gone.
    QVERIFY(QDir(temp.filePath(QStringLiteral("manbo"))).removeRecursively());
    QTRY_COMPARE_WITH_TIMEOUT(model.count(), 0, 3000);
    QCOMPARE(model.firstFolder(), QString());

    // A folder pasted in afterwards has to appear the same way, without the
    // root ever being re-set or rescanned by hand.
    QVERIFY(create_valid_pack(temp.path(), QStringLiteral("nai-long")));
    QTRY_COMPARE_WITH_TIMEOUT(model.count(), 1, 3000);
    QVERIFY(model.containsFolder(model.firstFolder()));
}

void PackListModelTest::nested_zip_installs_synchronously() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto zip = make_fixture_zip(temp, true, true);
    QVERIFY2(!zip.isEmpty(), "failed to build nested fixture zip");
    const auto voices = QDir(temp.path()).filePath(QStringLiteral("voices"));

    PackListModel model;
    model.setVoicesRoot(voices);
    QSignalSpy finished(&model, &PackListModel::installFinished);

    QVERIFY(model.installPack(zip, false));
    QCOMPARE(model.count(), 1);
    QCOMPARE(
        model.index(0, 0).data(PackListModel::PackIdRole).toString(),
        QStringLiteral("demo-voice")
    );
    QCOMPARE(
        model.index(0, 0).data(PackListModel::DisplayNameRole).toString(),
        QStringLiteral("Demo Voice")
    );
    QVERIFY(model.lastMessage().contains(QStringLiteral("Demo Voice")));
    QVERIFY(model.lastError().isEmpty());
    QCOMPARE(model.installResult(), QStringLiteral("success"));
    QVERIFY(!model.installBusy());
    QVERIFY(model.installStage().isEmpty());
    QCOMPARE(model.installProgress(), -1);
    QCOMPARE(finished.count(), 1);
    QVERIFY(finished.at(0).at(0).toBool());
    QVERIFY(!finished.at(0).at(1).toBool());

    // The installed folder is named by manifest id, never by the outer ZIP
    // folder, and the OS metadata that surrounded it is not installed.
    QVERIFY(QFileInfo::exists(
        QDir(voices).filePath(QStringLiteral("demo-voice/manifest.json"))
    ));
    QVERIFY(!QDir(voices).exists(QStringLiteral("Demo Voice")));
    QVERIFY(!QFileInfo::exists(
        QDir(voices).filePath(QStringLiteral("demo-voice/.DS_Store"))
    ));
    QVERIFY(!QDir(voices).exists(QStringLiteral("demo-voice/__MACOSX")));

    // Existing duplicate/overwrite behaviour is unchanged.
    QVERIFY(!model.installPack(zip, false));
    QCOMPARE(
        model.lastErrorCode(),
        static_cast<int>(PackListModel::AlreadyInstalled)
    );
    QVERIFY(model.lastMessage().isEmpty());
    QVERIFY(model.installPack(zip, true));
    QCOMPARE(model.count(), 1);
}

void PackListModelTest::async_install_reports_progress_and_refreshes() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto zip = make_fixture_zip(temp, true, true);
    QVERIFY2(!zip.isEmpty(), "failed to build nested fixture zip");
    const auto voices = QDir(temp.path()).filePath(QStringLiteral("voices"));

    PackListModel model;
    model.setVoicesRoot(voices);
    QSignalSpy finished(&model, &PackListModel::installFinished);
    QSignalSpy state_changed(&model, &PackListModel::installStateChanged);
    QStringList stages;
    QList<int> progresses;
    QObject::connect(&model, &PackListModel::installStageChanged, &model, [&] {
        stages << model.installStage();
    });
    QObject::connect(
        &model,
        &PackListModel::installProgressChanged,
        &model,
        [&] { progresses << model.installProgress(); }
    );

    QVERIFY(model.installPackAsync(zip, false));
    QVERIFY(model.installBusy());
    QVERIFY(!model.installCancelling());
    QVERIFY(!model.installStage().isEmpty());
    QVERIFY(model.installProgress() >= 0);
    QVERIFY(model.installResult().isEmpty());
    QCOMPARE(model.count(), 0);
    QVERIFY(state_changed.count() >= 1);

    QTRY_VERIFY_WITH_TIMEOUT(!model.installBusy(), 30000);
    QCOMPARE(finished.count(), 1);
    QVERIFY(finished.at(0).at(0).toBool());
    QVERIFY(!finished.at(0).at(1).toBool());
    QCOMPARE(model.installResult(), QStringLiteral("success"));
    QCOMPARE(model.count(), 1);
    QCOMPARE(
        model.index(0, 0).data(PackListModel::PackIdRole).toString(),
        QStringLiteral("demo-voice")
    );
    QVERIFY(model.lastMessage().contains(QStringLiteral("Demo Voice")));
    QVERIFY(model.lastError().isEmpty());
    QCOMPARE(model.lastErrorCode(), static_cast<int>(PackListModel::NoError));
    QVERIFY(model.installStage().isEmpty());
    QCOMPARE(model.installProgress(), -1);
    QVERIFY(!model.installCancelling());

    // Stage and progress updates are queued in order before the finish event.
    QVERIFY(stages.contains(QStringLiteral("准备安装…")));
    QVERIFY(stages.contains(QStringLiteral("正在解压…")));
    QVERIFY(stages.contains(QStringLiteral("正在校验音色包…")));
    QVERIFY(stages.contains(QStringLiteral("正在写入音色库…")));
    QVERIFY(!progresses.isEmpty());
    QCOMPARE(progresses.first(), 0);
    QCOMPARE(progresses.last(), -1);
    QVERIFY(progresses.contains(100));
    bool saw_intermediate = false;
    for (const int value : progresses) {
        if (value > 0 && value < 100) {
            saw_intermediate = true;
        }
    }
    QVERIFY(saw_intermediate);

    QVERIFY(QFileInfo::exists(
        QDir(voices).filePath(QStringLiteral("demo-voice/manifest.json"))
    ));
    QVERIFY(!QDir(voices).exists(QStringLiteral("Demo Voice")));
    QVERIFY(!QFileInfo::exists(
        QDir(voices).filePath(QStringLiteral("demo-voice/.DS_Store"))
    ));

    // Overwrite through the async path also succeeds and keeps one row.
    QVERIFY(model.installPackAsync(zip, true));
    QTRY_VERIFY_WITH_TIMEOUT(!model.installBusy(), 30000);
    QCOMPARE(model.count(), 1);
    QCOMPARE(model.installResult(), QStringLiteral("success"));
    QCOMPARE(finished.count(), 2);
}

void PackListModelTest::async_install_failure_is_readable_and_sticky() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto zip = make_sibling_zip(temp);
    QVERIFY2(!zip.isEmpty(), "failed to build sibling fixture zip");
    const auto voices = QDir(temp.path()).filePath(QStringLiteral("voices"));

    PackListModel model;
    model.setVoicesRoot(voices);
    QSignalSpy finished(&model, &PackListModel::installFinished);

    QVERIFY(model.installPackAsync(zip, false));
    QTRY_VERIFY_WITH_TIMEOUT(!model.installBusy(), 30000);
    QCOMPARE(finished.count(), 1);
    QVERIFY(!finished.at(0).at(0).toBool());
    QVERIFY(!finished.at(0).at(1).toBool());
    QCOMPARE(model.installResult(), QStringLiteral("failed"));
    QVERIFY(model.lastMessage().isEmpty());
    QVERIFY2(
        model.lastError().contains(QStringLiteral("目录结构")),
        qPrintable(model.lastError())
    );
    QVERIFY(model.lastError().contains(QStringLiteral("manifest.json")));
    QCOMPARE(
        model.lastErrorCode(),
        static_cast<int>(panda::ErrorCode::invalid_archive_layout)
    );
    QVERIFY(model.installStage().isEmpty());
    QCOMPARE(model.installProgress(), -1);
    QCOMPARE(model.count(), 0);
    QVERIFY(!QDir(voices).exists(QStringLiteral("demo-voice")));

    // Creating and removing our staging directories makes the watcher fire.
    // That rescan must not silently erase the failure banner.
    QTest::qWait(600);
    QVERIFY(model.lastError().contains(QStringLiteral("目录结构")));
    QCOMPARE(model.installResult(), QStringLiteral("failed"));

    // A synchronous failure carries the same readable message.
    QVERIFY(!model.installPack(zip, false));
    QVERIFY(model.lastError().contains(QStringLiteral("目录结构")));
    QVERIFY(model.lastMessage().isEmpty());
    QCOMPARE(model.installResult(), QStringLiteral("failed"));

    // A missing file produces a plain-language message instead of the raw
    // English installer detail.
    const auto missing =
        QDir(temp.path()).filePath(QStringLiteral("missing.zip"));
    QVERIFY(model.installPackAsync(missing, false));
    QTRY_VERIFY_WITH_TIMEOUT(!model.installBusy(), 30000);
    QCOMPARE(model.installResult(), QStringLiteral("failed"));
    QVERIFY2(
        model.lastError().contains(QStringLiteral("找不到音色包文件")),
        qPrintable(model.lastError())
    );
}

void PackListModelTest::async_install_busy_protection() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto zip = make_fixture_zip(temp, true);
    QVERIFY(!zip.isEmpty());
    const auto voices = QDir(temp.path()).filePath(QStringLiteral("voices"));

    PackListModel model;
    model.setVoicesRoot(voices);
    QSignalSpy finished(&model, &PackListModel::installFinished);

    QVERIFY(model.installPackAsync(zip, false));
    QVERIFY(model.installBusy());

    // A second start is refused without touching the running install.
    QVERIFY(!model.installPackAsync(zip, false));
    QVERIFY(model.installBusy());
    QVERIFY(model.lastError().contains(QStringLiteral("正在安装")));
    // Blocking install and remove are refused while the worker is active.
    QVERIFY(!model.installPack(zip, false));
    QVERIFY(model.installBusy());
    QVERIFY(!model.removePack(QStringLiteral("demo-voice")));
    QVERIFY(model.installBusy());
    QVERIFY(model.installResult().isEmpty());

    QTRY_VERIFY_WITH_TIMEOUT(!model.installBusy(), 30000);
    QCOMPARE(finished.count(), 1);
    QVERIFY(finished.at(0).at(0).toBool());
    QCOMPARE(model.installResult(), QStringLiteral("success"));
    QCOMPARE(model.count(), 1);
    QVERIFY(model.lastError().isEmpty());
    QCOMPARE(model.lastErrorCode(), static_cast<int>(PackListModel::NoError));
    QVERIFY(!model.installCancelling());
}

void PackListModelTest::cancel_install_aborts_and_cleans_up() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto zip = make_fixture_zip(temp, true);
    QVERIFY(!zip.isEmpty());
    const auto voices = QDir(temp.path()).filePath(QStringLiteral("voices"));

    PackListModel model;
    model.setVoicesRoot(voices);
    QVERIFY(!model.cancelInstall());
    QSignalSpy finished(&model, &PackListModel::installFinished);

    QVERIFY(model.installPackAsync(zip, false));
    QVERIFY(model.cancelInstall());
    QVERIFY(model.installCancelling());
    QCOMPARE(model.installStage(), QStringLiteral("正在取消…"));
    QVERIFY(model.installBusy());

    QTRY_VERIFY_WITH_TIMEOUT(!model.installBusy(), 30000);
    QCOMPARE(finished.count(), 1);
    QVERIFY(!finished.at(0).at(0).toBool());
    QVERIFY(finished.at(0).at(1).toBool());
    QCOMPARE(model.installResult(), QStringLiteral("cancelled"));
    QVERIFY(model.lastMessage().contains(QStringLiteral("取消")));
    QVERIFY(model.lastError().isEmpty());
    QCOMPARE(model.lastErrorCode(), static_cast<int>(PackListModel::NoError));
    QVERIFY(!model.installCancelling());
    QVERIFY(model.installStage().isEmpty());
    QCOMPARE(model.installProgress(), -1);
    QCOMPARE(model.count(), 0);
    QVERIFY(!QDir(voices).exists(QStringLiteral("demo-voice")));
    const QDir staging(QDir(voices).filePath(QStringLiteral(".staging")));
    if (staging.exists()) {
        QVERIFY(staging
                    .entryList(
                        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden |
                        QDir::System
                    )
                    .isEmpty());
    }
    QVERIFY(!model.cancelInstall());

    // After a cancel the model is immediately reusable.
    QVERIFY(model.installPackAsync(zip, false));
    QTRY_VERIFY_WITH_TIMEOUT(!model.installBusy(), 30000);
    QCOMPARE(model.installResult(), QStringLiteral("success"));
    QCOMPARE(model.count(), 1);
    QCOMPARE(finished.count(), 2);
}

void PackListModelTest::destructor_cancels_and_waits() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto zip = make_fixture_zip(temp, true);
    QVERIFY(!zip.isEmpty());
    const auto voices = QDir(temp.path()).filePath(QStringLiteral("voices"));
    {
        auto model = std::make_unique<PackListModel>();
        model->setVoicesRoot(voices);
        QVERIFY(model->installPackAsync(zip, false));
        QVERIFY(model->installBusy());
        // Destruction during an install must cancel and join the worker.
        model.reset();
    }
    const QDir staging(QDir(voices).filePath(QStringLiteral(".staging")));
    if (staging.exists()) {
        QVERIFY(staging
                    .entryList(
                        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden |
                        QDir::System
                    )
                    .isEmpty());
    }
    const QDir pack(QDir(voices).filePath(QStringLiteral("demo-voice")));
    if (pack.exists()) {
        // If the commit won the race the pack is complete, never half-written.
        QVERIFY(QFileInfo::exists(pack.filePath(QStringLiteral("manifest.json"))));
    }
    // No stale queued callback crashes after the model is gone.
    QTest::qWait(100);
}

void PackListModelTest::meta_object_exposes_async_interface() {
    // QML binds by these exact names; a rename here silently breaks the UI.
    PackListModel model;
    const auto* meta = model.metaObject();
    QVERIFY(meta->indexOfProperty("installBusy") >= 0);
    QVERIFY(meta->indexOfProperty("installCancelling") >= 0);
    QVERIFY(meta->indexOfProperty("installStage") >= 0);
    QVERIFY(meta->indexOfProperty("installProgress") >= 0);
    QVERIFY(meta->indexOfProperty("installResult") >= 0);
    QVERIFY(meta->indexOfMethod("installPackAsync(QString,bool)") >= 0);
    QVERIFY(meta->indexOfMethod("cancelInstall()") >= 0);
    QVERIFY(meta->indexOfSignal("installStateChanged()") >= 0);
    QVERIFY(meta->indexOfSignal("installStageChanged()") >= 0);
    QVERIFY(meta->indexOfSignal("installProgressChanged()") >= 0);
    QVERIFY(meta->indexOfSignal("installFinished(bool,bool)") >= 0);
}

QTEST_GUILESS_MAIN(PackListModelTest)

#include "pack_list_model_test.moc"
