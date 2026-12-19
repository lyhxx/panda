#include "pack_list_model.hpp"

#include "panda/modelstore/installer.hpp"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QMetaObject>
#include <QModelIndex>
#include <QTextStream>

#include <algorithm>
#include <atomic>
#include <utility>

namespace {

QString from_utf8(const std::string& value) {
    return QString::fromUtf8(value.data(), static_cast<int>(value.size()));
}

// The library is the one model that moves without this process asking it to,
// so its rescans are worth keeping in the shared event log: "the pack is gone
// from disk but still on screen" is otherwise unexplainable from outside.
void log_event(const QString& line) {
    QFile log(QDir::tempPath() + QStringLiteral("/panda_events.log"));
    if (!log.open(QIODevice::Append | QIODevice::Text)) {
        return;
    }
    QTextStream stream(&log);
    stream << line << '\n';
}

QString describe_error(const panda::Status& status) {
    switch (status.code) {
        case panda::ErrorCode::already_exists:
            return QObject::tr("这个音色包已经安装过了。");
        case panda::ErrorCode::unsupported_schema:
            return QObject::tr(
                "音色包的 schema_version 与已安装版本不一致，不能直接覆盖；"
                "请先删除旧包，或使用迁移工具。"
            );
        case panda::ErrorCode::unsupported_engine:
            return QObject::tr("不支持这个音色包使用的引擎。");
        case panda::ErrorCode::checksum_mismatch:
            return QObject::tr("音色包校验失败，文件可能已损坏或被修改。");
        case panda::ErrorCode::unsafe_path:
            return QObject::tr("音色包内部包含不安全的路径，已拒绝安装。");
        case panda::ErrorCode::invalid_manifest:
            return QObject::tr("音色包的 manifest.json 无效。");
        case panda::ErrorCode::invalid_archive:
            return QObject::tr("无法解压这个文件，请确认它是有效的音色包 ZIP。");
        case panda::ErrorCode::invalid_archive_layout: {
            const auto detail = from_utf8(status.message);
            if (detail.contains(QStringLiteral("more than one folder deep"))) {
                return QObject::tr(
                    "无法识别音色包目录结构：ZIP 里的文件夹层数过多，"
                    "manifest.json 位于多层文件夹之中。请进入包含 "
                    "manifest.json 的音色文件夹，全选里面的内容后再压缩"
                    "为 ZIP；也可以直接右键压缩单个音色文件夹。"
                );
            }
            if (detail.contains(QStringLiteral("top-level items"))) {
                return QObject::tr(
                    "无法识别音色包目录结构：ZIP 根目录下有多个文件或文件夹，"
                    "无法确定哪一个是音色包。请进入包含 manifest.json 的"
                    "音色文件夹，全选里面的内容后再压缩为 ZIP；也可以直接"
                    "右键压缩单个音色文件夹。"
                );
            }
            return QObject::tr(
                "无法识别音色包目录结构：ZIP 里有多层文件夹，或者包含多个"
                "同级文件/文件夹。请进入包含 manifest.json 的音色文件夹，"
                "全选里面的内容后再压缩为 ZIP；也可以直接右键压缩单个音色"
                "文件夹。"
            );
        }
        case panda::ErrorCode::cancelled:
            return QObject::tr("已取消安装。");
        case panda::ErrorCode::not_found:
            return QObject::tr("音色包不存在。");
        case panda::ErrorCode::io_error: {
            const auto detail = from_utf8(status.message);
            if (detail.contains(QStringLiteral("does not exist"))) {
                return QObject::tr("找不到音色包文件，请确认文件仍然存在。");
            }
            return QObject::tr("读写出错：%1").arg(detail);
        }
        default:
            return from_utf8(status.message);
    }
}

QString describe_stage(panda::modelstore::InstallStage stage) {
    switch (stage) {
        case panda::modelstore::InstallStage::preparing:
            return QObject::tr("准备安装…");
        case panda::modelstore::InstallStage::inspecting:
            return QObject::tr("正在检查压缩包…");
        case panda::modelstore::InstallStage::extracting:
            return QObject::tr("正在解压…");
        case panda::modelstore::InstallStage::validating:
            return QObject::tr("正在校验音色包…");
        case panda::modelstore::InstallStage::committing:
            return QObject::tr("正在写入音色库…");
        case panda::modelstore::InstallStage::done:
            return QObject::tr("安装完成");
    }
    return {};
}

}  // namespace

PackListModel::PackListModel(QObject* parent)
    : QAbstractListModel(parent) {
    // One dedicated worker is enough: the model allows a single install at a
    // time and the pool lets the destructor wait for that worker deterministically.
    install_pool_.setMaxThreadCount(1);
    install_pool_.setExpiryTimeout(-1);
    refresh_timer_.setSingleShot(true);
    refresh_timer_.setInterval(150);
    // Nothing in a file manager goes through this model, so the only signal it
    // ever gets is "the directory changed". One batch of pasting or deleting
    // fires that several times; collapse the burst into a single rescan.
    connect(&refresh_timer_, &QTimer::timeout, this, &PackListModel::refresh);
    connect(
        &watcher_,
        &QFileSystemWatcher::directoryChanged,
        this,
        [this] {
            log_event(QStringLiteral("[panda.packs] dir-change %1")
                          .arg(voicesRoot_));
            refresh_timer_.start();
        }
    );
}

PackListModel::~PackListModel() {
    // The worker only reaches back into this object through queued method
    // invocations, which Qt drops once the object is gone. Requesting cancel
    // first and waiting here guarantees no worker is still touching the
    // installer's staging directory or capturing members while we destruct.
    if (install_cancel_) {
        install_cancel_->store(true, std::memory_order_relaxed);
    }
    install_pool_.waitForDone();
}

int PackListModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(entries_.size());
}

QVariant PackListModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 ||
        index.row() >= static_cast<int>(entries_.size())) {
        return {};
    }

    const auto& entry = entries_[static_cast<std::size_t>(index.row())];
    switch (role) {
        case PackIdRole:
            return from_utf8(entry.manifest.id);
        case DisplayNameRole:
            return from_utf8(entry.manifest.name);
        case PackVersionRole:
            return from_utf8(entry.manifest.version);
        case EngineRole:
            return from_utf8(entry.manifest.engine);
        case KindRole:
            return from_utf8(entry.manifest.kind);
        case FolderPathRole:
            return QString::fromStdWString(entry.path.wstring());
        case IconPathRole: {
            if (entry.manifest.icon.empty()) {
                return {};
            }
            const auto icon = entry.path / std::filesystem::path(entry.manifest.icon);
            std::error_code error;
            if (!std::filesystem::is_regular_file(icon, error)) {
                return {};
            }
            return QString::fromStdWString(icon.wstring());
        }
        case ReferencePathRole: {
            const auto preferred =
                entry.path / "reference" / "reference.wav";
            std::error_code error;
            if (std::filesystem::is_regular_file(preferred, error)) {
                return QString::fromStdWString(preferred.wstring());
            }
            const auto directory = entry.path / "reference";
            if (std::filesystem::is_directory(directory, error)) {
                // error_code iteration: a throwing ++ inside model data()
                // would escape into the Qt event loop.
                std::filesystem::directory_iterator it(directory, error);
                const std::filesystem::directory_iterator finish;
                while (!error && it != finish) {
                    std::error_code item_error;
                    if (it->is_regular_file(item_error) && !item_error &&
                        it->path().extension() == ".wav") {
                        return QString::fromStdWString(it->path().wstring());
                    }
                    it.increment(error);
                }
            }
            return {};
        }
        default:
            return {};
    }
}

QHash<int, QByteArray> PackListModel::roleNames() const {
    return {
        {PackIdRole, "packId"},
        {DisplayNameRole, "displayName"},
        {PackVersionRole, "packVersion"},
        {EngineRole, "engine"},
        {KindRole, "kind"},
        {FolderPathRole, "folderPath"},
        {IconPathRole, "iconPath"},
        {ReferencePathRole, "referencePath"},
    };
}

int PackListModel::count() const {
    return static_cast<int>(entries_.size());
}

QString PackListModel::voicesRoot() const {
    return voicesRoot_;
}

void PackListModel::setVoicesRoot(const QString& value) {
    if (voicesRoot_ == value) {
        return;
    }
    voicesRoot_ = value;
    watch_voices_root();
    emit voicesRootChanged();
}

QString PackListModel::lastError() const {
    return lastError_;
}

int PackListModel::lastErrorCode() const {
    return lastErrorCode_;
}

bool PackListModel::lastErrorIsAlreadyInstalled() const {
    return lastErrorCode_ == static_cast<int>(panda::ErrorCode::already_exists);
}

QString PackListModel::lastMessage() const {
    return lastMessage_;
}

bool PackListModel::installBusy() const {
    return install_busy_;
}

bool PackListModel::installCancelling() const {
    return install_cancelling_;
}

QString PackListModel::installStage() const {
    return install_stage_;
}

int PackListModel::installProgress() const {
    return install_progress_;
}

QString PackListModel::installResult() const {
    return install_result_;
}

void PackListModel::set_error(panda::ErrorCode code, const QString& message) {
    lastErrorCode_ = static_cast<int>(code);
    lastError_ = message;
    action_error_ = false;
    emit lastErrorChanged();
}

void PackListModel::set_action_error(
    panda::ErrorCode code,
    const QString& message
) {
    lastErrorCode_ = static_cast<int>(code);
    lastError_ = message;
    action_error_ = true;
    emit lastErrorChanged();
}

void PackListModel::set_message(const QString& value) {
    if (lastMessage_ == value) {
        return;
    }
    lastMessage_ = value;
    emit lastMessageChanged();
}

void PackListModel::clearMessages() {
    set_message(QString());
    set_error(panda::ErrorCode::none, QString());
}

bool PackListModel::containsFolder(const QString& folderPath) const {
    if (folderPath.isEmpty()) {
        return false;
    }
    return std::any_of(
        all_entries_.begin(),
        all_entries_.end(),
        [&folderPath](const Entry& entry) {
            return QString::fromStdWString(entry.path.wstring()) == folderPath;
        }
    );
}

void PackListModel::watch_voices_root() {
    if (voicesRoot_.isEmpty()) {
        return;
    }
    const QString root = QDir::cleanPath(voicesRoot_);
    if (!QDir(root).exists()) {
        QDir().mkpath(root);
    }
    if (!watcher_.directories().contains(root)) {
        watcher_.addPath(root);
    }
}

QString PackListModel::firstFolder() const {
    if (all_entries_.empty()) {
        return {};
    }
    return QString::fromStdWString(all_entries_.front().path.wstring());
}

void PackListModel::reportBatch(
    int installed,
    int failed,
    int skipped,
    int failureCode,
    const QString& failureText
) {
    if (failed > 0) {
        set_message(QString());
        set_action_error(
            static_cast<panda::ErrorCode>(failureCode),
            tr("安装完成：%1 个成功，%2 个未覆盖，%3 个失败（%4）")
                .arg(installed)
                .arg(skipped)
                .arg(failed)
                .arg(failureText)
        );
        return;
    }
    set_error(panda::ErrorCode::none, QString());
    if (skipped > 0) {
        set_message(
            tr("已安装 %1 个，%2 个未覆盖").arg(installed).arg(skipped)
        );
        return;
    }
    set_message(tr("已安装 %1 个音色包").arg(installed));
}

void PackListModel::refresh() {
    std::vector<panda::modelstore::Manifest> manifests;
    const auto status = panda::modelstore::scan_voice_packs(
        std::filesystem::path(voicesRoot_.toStdWString()),
        manifests
    );

    if (status.ok()) {
        all_entries_.clear();
        all_entries_.reserve(manifests.size());
        for (auto& manifest : manifests) {
            const auto id = from_utf8(manifest.id).toStdWString();
            all_entries_.push_back(Entry{
                std::move(manifest),
                std::filesystem::path(voicesRoot_.toStdWString()) / id,
            });
        }
        apply_filter();
        // Report outside the model reset so views see errors after the new rows.
        // An action failure raised by this model is not a scan failure; keep
        // it readable across the rescans our own staging writes trigger.
        if (!action_error_) {
            set_error(panda::ErrorCode::none, QString());
        }
    } else {
        // A failed scan means "unknown", not "the library is empty". Wiping
        // the rows here would re-home the selection off the very pack the user
        // is playing -- and the close-time save would persist that loss.
        set_error(status.code, describe_error(status));
    }

    // The watcher drops its path as soon as the directory is deleted, so every
    // rescan re-asserts it -- and a root that vanished is created again,
    // otherwise whatever gets pasted in afterwards would never be noticed.
    watch_voices_root();
    log_event(
        QStringLiteral("[panda.packs] rescan count=%1 root=%2 watched=%3")
            .arg(static_cast<qulonglong>(all_entries_.size()))
            .arg(voicesRoot_)
            .arg(watcher_.directories().join(QStringLiteral(";")))
    );
    emit packsChanged();
}

QString PackListModel::filter() const {
    return filter_;
}

void PackListModel::setFilter(const QString& value) {
    if (filter_ == value) {
        return;
    }
    filter_ = value;
    apply_filter();
    emit filterChanged();
}

QString PackListModel::displayNameForFolder(const QString& folderPath) const {
    if (folderPath.isEmpty()) {
        return {};
    }
    const QString needle = QString(folderPath).replace(u'\\', u'/');
    for (const auto& entry : all_entries_) {
        const QString candidate =
            QString::fromStdWString(entry.path.wstring()).replace(u'\\', u'/');
        if (QString::compare(candidate, needle, Qt::CaseInsensitive) == 0) {
            return from_utf8(entry.manifest.name);
        }
    }
    return {};
}

void PackListModel::apply_filter() {
    const auto needle = filter_.trimmed();

    beginResetModel();
    entries_.clear();
    entries_.reserve(all_entries_.size());
    for (const auto& entry : all_entries_) {
        const auto id = from_utf8(entry.manifest.id);
        if (needle.isEmpty()) {
            entries_.push_back(entry);
            continue;
        }

        const auto name = from_utf8(entry.manifest.name);
        if (id.contains(needle, Qt::CaseInsensitive) ||
            name.contains(needle, Qt::CaseInsensitive)) {
            entries_.push_back(entry);
        }
    }

    const auto compare_name = [](const Entry& left, const Entry& right) {
        const auto left_name = from_utf8(left.manifest.name);
        const auto right_name = from_utf8(right.manifest.name);
        const auto by_name = QString::compare(
            left_name,
            right_name,
            Qt::CaseInsensitive
        );
        if (by_name != 0) {
            return by_name < 0;
        }
        return QString::compare(
            from_utf8(left.manifest.id),
            from_utf8(right.manifest.id),
            Qt::CaseInsensitive
        ) < 0;
    };
    std::sort(entries_.begin(), entries_.end(), compare_name);
    endResetModel();

    emit countChanged();
}

void PackListModel::set_install_progress(const QString& stage, int progress) {
    if (progress > 100) {
        progress = 100;
    }
    if (progress < 0) {
        progress = -1;
    }
    if (install_stage_ != stage) {
        install_stage_ = stage;
        emit installStageChanged();
    }
    if (install_progress_ != progress) {
        install_progress_ = progress;
        emit installProgressChanged();
    }
}

void PackListModel::apply_install_progress(
    quint64 generation,
    int stage,
    int percent
) {
    if (generation != install_generation_ || !install_busy_) {
        // A late progress event from an install that was already superseded or
        // finished must never revive the busy state or overwrite its result.
        return;
    }
    const auto stage_value =
        static_cast<panda::modelstore::InstallStage>(stage);
    set_install_progress(
        install_cancelling_ ? tr("正在取消…") : describe_stage(stage_value),
        percent
    );
}

void PackListModel::finish_install(const InstallOutcome& outcome) {
    install_busy_ = false;
    install_cancelling_ = false;
    install_cancel_.reset();

    if (outcome.ok) {
        refresh();
        // A success retires the banner left by whatever failed before it, so
        // at most one of the two is ever shown and each knows its own age.
        set_error(panda::ErrorCode::none, QString());
        set_message(tr("已安装：%1").arg(outcome.packName));
        install_result_ = QStringLiteral("success");
    } else if (outcome.cancelled) {
        set_error(panda::ErrorCode::none, QString());
        set_message(tr("已取消安装。"));
        install_result_ = QStringLiteral("cancelled");
    } else {
        set_message(QString());
        const auto code = static_cast<panda::ErrorCode>(outcome.errorCode);
        set_action_error(
            code,
            describe_error(panda::Status{code, outcome.errorMessage.toStdString()})
        );
        install_result_ = QStringLiteral("failed");
    }

    set_install_progress(QString(), -1);
    emit installStateChanged();
    emit installFinished(outcome.ok, outcome.cancelled);
}

bool PackListModel::installPack(const QString& archivePath, bool overwrite) {
    if (install_busy_) {
        set_message(QString());
        set_action_error(
            panda::ErrorCode::invalid_argument,
            tr("已有音色包正在安装，请等待完成或先取消。")
        );
        return false;
    }
    if (voicesRoot_.isEmpty()) {
        set_message(QString());
        set_action_error(panda::ErrorCode::invalid_argument, tr("音色库目录未设置。"));
        return false;
    }

    install_cancel_.reset();
    const quint64 generation = ++install_generation_;
    install_busy_ = true;
    install_cancelling_ = false;
    install_result_.clear();
    set_message(QString());
    set_error(panda::ErrorCode::none, QString());
    set_install_progress(tr("准备安装…"), 0);
    emit installStateChanged();

    panda::modelstore::InstallOptions options;
    options.overwrite = overwrite;
    options.hooks.progress = [this, generation](
                                 const panda::modelstore::InstallProgress& progress
                             ) {
        apply_install_progress(
            generation,
            static_cast<int>(progress.stage),
            progress.percent
        );
    };
    panda::modelstore::InstallResult result;
    const auto status = panda::modelstore::install_voice_pack(
        std::filesystem::path(archivePath.toStdWString()),
        std::filesystem::path(voicesRoot_.toStdWString()),
        options,
        result
    );

    InstallOutcome outcome;
    if (status.ok()) {
        outcome.ok = true;
        outcome.packName = from_utf8(result.manifest.name);
    } else if (status.code == panda::ErrorCode::cancelled) {
        outcome.cancelled = true;
    } else {
        outcome.errorCode = static_cast<int>(status.code);
        outcome.errorMessage = from_utf8(status.message);
    }
    const bool success = outcome.ok;
    finish_install(outcome);
    return success;
}

bool PackListModel::installPackAsync(const QString& archivePath, bool overwrite) {
    if (install_busy_) {
        // Refuse the second request without disturbing the running install.
        set_message(QString());
        set_action_error(
            panda::ErrorCode::invalid_argument,
            tr("已有音色包正在安装，请等待完成或先取消。")
        );
        return false;
    }
    if (voicesRoot_.isEmpty()) {
        set_message(QString());
        set_action_error(panda::ErrorCode::invalid_argument, tr("音色库目录未设置。"));
        return false;
    }

    install_cancel_ = std::make_shared<std::atomic<bool>>(false);
    const auto cancel = install_cancel_;
    const quint64 generation = ++install_generation_;
    install_busy_ = true;
    install_cancelling_ = false;
    install_result_.clear();
    set_message(QString());
    set_error(panda::ErrorCode::none, QString());
    set_install_progress(tr("准备安装…"), 0);
    emit installStateChanged();

    // Convert Qt strings and the root on the calling thread; the worker only
    // touches plain values plus its shared cancel flag and posts results back.
    const auto archive = std::filesystem::path(archivePath.toStdWString());
    const auto voices = std::filesystem::path(voicesRoot_.toStdWString());
    install_pool_.start([this, generation, cancel, archive, voices, overwrite] {
        panda::modelstore::InstallOptions options;
        options.overwrite = overwrite;
        options.hooks.cancelled = [cancel] {
            return cancel->load(std::memory_order_relaxed);
        };
        options.hooks.progress = [this, generation](
                                     const panda::modelstore::InstallProgress& progress
                                 ) {
            const int stage = static_cast<int>(progress.stage);
            const int percent = progress.percent;
            QMetaObject::invokeMethod(
                this,
                [this, generation, stage, percent] {
                    apply_install_progress(generation, stage, percent);
                },
                Qt::QueuedConnection
            );
        };

        panda::modelstore::InstallResult result;
        const auto status = panda::modelstore::install_voice_pack(
            archive,
            voices,
            options,
            result
        );
        InstallOutcome outcome;
        if (status.ok()) {
            outcome.ok = true;
            outcome.packName = from_utf8(result.manifest.name);
        } else if (status.code == panda::ErrorCode::cancelled) {
            outcome.cancelled = true;
        } else {
            outcome.errorCode = static_cast<int>(status.code);
            outcome.errorMessage = from_utf8(status.message);
        }
        QMetaObject::invokeMethod(
            this,
            [this, generation, outcome] {
                if (generation != install_generation_ || !install_busy_) {
                    return;
                }
                finish_install(outcome);
            },
            Qt::QueuedConnection
        );
    });
    return true;
}

bool PackListModel::cancelInstall() {
    if (!install_busy_ || !install_cancel_) {
        return false;
    }
    install_cancel_->store(true, std::memory_order_relaxed);
    if (!install_cancelling_) {
        install_cancelling_ = true;
        set_install_progress(tr("正在取消…"), install_progress_);
        emit installStateChanged();
    }
    return true;
}

bool PackListModel::removePack(const QString& packId) {
    if (install_busy_) {
        set_message(QString());
        set_action_error(
            panda::ErrorCode::invalid_argument,
            tr("正在安装音色包，请等待完成或先取消后再删除。")
        );
        return false;
    }
    if (voicesRoot_.isEmpty()) {
        set_message(QString());
        set_action_error(panda::ErrorCode::invalid_argument, tr("音色库目录未设置。"));
        return false;
    }

    const auto status = panda::modelstore::remove_voice_pack(
        std::filesystem::path(voicesRoot_.toStdWString()),
        packId.toUtf8().toStdString()
    );
    if (!status.ok()) {
        set_message(QString());
        set_action_error(status.code, describe_error(status));
        return false;
    }

    refresh();
    set_error(panda::ErrorCode::none, QString());
    set_message(tr("已删除：%1").arg(packId));
    return true;
}
