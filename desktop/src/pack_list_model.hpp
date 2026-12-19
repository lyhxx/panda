#pragma once

#include "panda/modelstore/manifest.hpp"
#include "panda/status.hpp"

#include <QAbstractListModel>
#include <QFileSystemWatcher>
#include <QHash>
#include <QThreadPool>
#include <QString>
#include <QTimer>
#include <QVariant>

#include <atomic>
#include <filesystem>
#include <memory>
#include <vector>

class PackListModel final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(QString voicesRoot READ voicesRoot WRITE setVoicesRoot NOTIFY voicesRootChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(int lastErrorCode READ lastErrorCode NOTIFY lastErrorChanged)
    Q_PROPERTY(bool lastErrorIsAlreadyInstalled READ lastErrorIsAlreadyInstalled NOTIFY lastErrorChanged)
    Q_PROPERTY(QString lastMessage READ lastMessage NOTIFY lastMessageChanged)
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged)
    Q_PROPERTY(bool installBusy READ installBusy NOTIFY installStateChanged)
    Q_PROPERTY(bool installCancelling READ installCancelling NOTIFY installStateChanged)
    Q_PROPERTY(QString installStage READ installStage NOTIFY installStageChanged)
    Q_PROPERTY(int installProgress READ installProgress NOTIFY installProgressChanged)
    Q_PROPERTY(QString installResult READ installResult NOTIFY installStateChanged)

public:
    enum Role {
        PackIdRole = Qt::UserRole + 1,
        DisplayNameRole,
        PackVersionRole,
        EngineRole,
        KindRole,
        FolderPathRole,
        IconPathRole,
        ReferencePathRole,
    };
    Q_ENUM(Role)

    // Mirrors the core error codes so QML can react to specific failures
    // without hard-coding numbers. Values track panda::ErrorCode.
    enum PackError {
        NoError = static_cast<int>(panda::ErrorCode::none),
        AlreadyInstalled = static_cast<int>(panda::ErrorCode::already_exists),
        UnsupportedSchema = static_cast<int>(panda::ErrorCode::unsupported_schema),
        UnsupportedEngine = static_cast<int>(panda::ErrorCode::unsupported_engine),
        ChecksumMismatch = static_cast<int>(panda::ErrorCode::checksum_mismatch),
        UnsafePath = static_cast<int>(panda::ErrorCode::unsafe_path),
        InvalidManifest = static_cast<int>(panda::ErrorCode::invalid_manifest),
        PackNotFound = static_cast<int>(panda::ErrorCode::not_found),
    };
    Q_ENUM(PackError)

    explicit PackListModel(QObject* parent = nullptr);
    ~PackListModel() override;

    [[nodiscard]] int rowCount(
        const QModelIndex& parent = QModelIndex()
    ) const override;
    [[nodiscard]] QVariant data(
        const QModelIndex& index,
        int role = Qt::DisplayRole
    ) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] int count() const;
    [[nodiscard]] QString voicesRoot() const;
    void setVoicesRoot(const QString& value);
    [[nodiscard]] QString lastError() const;
    [[nodiscard]] int lastErrorCode() const;
    [[nodiscard]] bool lastErrorIsAlreadyInstalled() const;
    [[nodiscard]] QString lastMessage() const;
    [[nodiscard]] QString filter() const;
    void setFilter(const QString& value);
    [[nodiscard]] bool installBusy() const;
    [[nodiscard]] bool installCancelling() const;
    [[nodiscard]] QString installStage() const;
    [[nodiscard]] int installProgress() const;
    [[nodiscard]] QString installResult() const;
    // Resolves a pack folder back to its human-readable name so the UI can
    // show the Chinese name instead of the pinyin folder id.
    [[nodiscard]] Q_INVOKABLE QString displayNameForFolder(const QString& folderPath) const;

    Q_INVOKABLE void refresh();
    // Synchronous and blocking; kept for compatibility with existing callers.
    // New UI code should use installPackAsync().
    Q_INVOKABLE bool installPack(const QString& archivePath, bool overwrite);
    // Runs the install on a worker thread and returns whether it started.
    // Progress arrives through installStage/installProgress; completion is
    // reported by installFinished() after the model and messages are updated.
    Q_INVOKABLE bool installPackAsync(const QString& archivePath, bool overwrite);
    // Cooperative cancel request. Returns false when no install is running.
    // Extraction is interrupted by terminating tar.exe and staging is removed;
    // once the final commit rename has started the install finishes normally.
    Q_INVOKABLE bool cancelInstall();
    Q_INVOKABLE bool removePack(const QString& packId);
    Q_INVOKABLE void clearMessages();
    // Checks the unfiltered set, so hiding a pack with the search box does not
    // make a restored selection look stale.
    [[nodiscard]] Q_INVOKABLE bool containsFolder(const QString& folderPath) const;
    // First pack of the unfiltered set, empty when the library is empty. Used
    // to re-home a selection whose folder vanished from disk, so it must
    // ignore the search filter.
    [[nodiscard]] Q_INVOKABLE QString firstFolder() const;
    // Summarise a multi-selection install. One installPack call only reports on
    // its own archive, so after a batch the last result would hide everything
    // else; failure keeps the code of the first failure so the banner still
    // carries the real reason.
    Q_INVOKABLE void reportBatch(
        int installed,
        int failed,
        int skipped,
        int failureCode,
        const QString& failureText
    );

signals:
    void countChanged();
    void voicesRootChanged();
    void lastErrorChanged();
    void lastMessageChanged();
    void filterChanged();
    // installBusy, installCancelling or installResult changed.
    void installStateChanged();
    // installStage changed (localised stage label; empty while idle).
    void installStageChanged();
    // installProgress changed (-1 while idle, otherwise 0..100 estimate).
    void installProgressChanged();
    // Emitted on the main thread after an install has finished and the model
    // refresh plus lastMessage/lastError updates are complete.
    void installFinished(bool success, bool cancelled);
    // The library changed outside of this process: someone added, removed or
    // replaced a pack folder in the file manager. Emitted after every rescan
    // so QML can re-check a selection that may have just disappeared.
    void packsChanged();

private:
    struct Entry {
        panda::modelstore::Manifest manifest;
        std::filesystem::path path;
    };

    struct InstallOutcome {
        bool ok{false};
        bool cancelled{false};
        int errorCode{0};
        QString errorMessage;
        QString packName;
    };

    void set_error(panda::ErrorCode code, const QString& message);
    // Errors caused by an install/remove action stay visible across the
    // watcher-triggered rescans our own staging writes provoke, until the
    // user dismisses them or another action replaces them.
    void set_action_error(panda::ErrorCode code, const QString& message);
    void set_message(const QString& value);
    void set_install_progress(const QString& stage, int progress);
    void apply_install_progress(quint64 generation, int stage, int percent);
    void finish_install(const InstallOutcome& outcome);
    void apply_filter();
    void watch_voices_root();

    std::vector<Entry> all_entries_;
    std::vector<Entry> entries_;
    QString voicesRoot_;
    QString lastError_;
    int lastErrorCode_{0};
    QString lastMessage_;
    QString filter_;
    QFileSystemWatcher watcher_;
    QTimer refresh_timer_;
    QThreadPool install_pool_;
    std::shared_ptr<std::atomic<bool>> install_cancel_;
    quint64 install_generation_{0};
    bool install_busy_{false};
    bool install_cancelling_{false};
    QString install_stage_;
    int install_progress_{-1};
    QString install_result_;
    bool action_error_{false};
};
