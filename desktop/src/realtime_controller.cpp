#include "realtime_controller.hpp"

#include "device_list.hpp"
#include "worker_protocol.hpp"
#include "windows_volume.hpp"

#include <QDesktopServices>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QAudioOutput>
#include <QMediaPlayer>
#include <QProcessEnvironment>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>

namespace {

QString device_name_for(const QVariantList& devices, int id) {
    for (const auto& value : devices) {
        const auto map = value.toMap();
        if (map.value(QStringLiteral("id")).toInt() == id) {
            return map.value(QStringLiteral("deviceName")).toString();
        }
    }
    return {};
}

QString host_program() {
    const auto configured = qEnvironmentVariable("PANDA_HOST").trimmed();
    if (!configured.isEmpty()) {
        return configured;
    }
#ifdef Q_OS_WIN
    return QCoreApplication::applicationDirPath()
        + QStringLiteral("/panda_host.exe");
#else
    return QStringLiteral("panda_host");
#endif
}

// The native host is normally linked against LibTorch DLLs next to the exe.
// Strip Qt's bin from PATH so no DLL from the UI toolkit shadows a runtime
// dependency if the host is launched from a developer shell.
QProcessEnvironment host_process_environment() {
    auto environment = QProcessEnvironment::systemEnvironment();
    const auto path = environment.value(QStringLiteral("PATH"));
    QStringList kept;
    for (const auto& entry : path.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        auto lower = entry.toLower();
        while (lower.endsWith(QLatin1Char('\\')) ||
               lower.endsWith(QLatin1Char('/'))) {
            lower.chop(1);
        }
        if (lower.contains(QStringLiteral("qt")) &&
            lower.endsWith(QStringLiteral("bin"))) {
            continue;
        }
        kept.append(entry);
    }
    environment.insert(QStringLiteral("PATH"), kept.join(QLatin1Char(';')));
    return environment;
}

}  // namespace

RealtimeController::RealtimeController(QObject* parent)
    : QObject(parent) {
    const auto host_environment = host_process_environment();
    const auto host = host_program();
    process_.setProcessChannelMode(QProcess::MergedChannels);
    process_.setProgram(host);
    process_.setProcessEnvironment(host_environment);
    device_process_.setProcessChannelMode(QProcess::SeparateChannels);
    device_process_.setProgram(host);
    device_process_.setProcessEnvironment(host_environment);
    restart_timer_.setSingleShot(true);
    stability_timer_.setSingleShot(true);
    stability_timer_.setInterval(10000);
    // Fallbacks for the stop path: the worker is first asked to drain what it
    // still holds, and only terminated if it does not exit on its own. Both
    // timers are restarted by every stop, so a stale fallback can never act on
    // a process that has already been replaced.
    stop_terminate_timer_.setSingleShot(true);
    connect(
        &stop_terminate_timer_,
        &QTimer::timeout,
        this,
        [this] {
            if (running()) {
                process_.terminate();
            }
        }
    );
    stop_kill_timer_.setSingleShot(true);
    connect(
        &stop_kill_timer_,
        &QTimer::timeout,
        this,
        [this] {
            if (running()) {
                process_.kill();
            }
        }
    );

    connect(
        &process_,
        &QProcess::readyReadStandardOutput,
        this,
        [this] { append_log(QString::fromUtf8(process_.readAllStandardOutput())); }
    );
    connect(
        &process_,
        &QProcess::started,
        this,
        [this] {
            stability_timer_.start();
            ready_ = false;
            startup_progress_ = 0;
            emit readyChanged();
            emit startupProgressChanged();
            set_status(QStringLiteral("正在加载模型…"));
            // A reconnect reuses the last arguments, which may predate live
            // gain/denoise/device changes. Push the current values as soon as
            // the process is up so the worker starts from them.
            push_live_controls();
            emit runningChanged();
        }
    );
    connect(
        &process_,
        qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
        this,
        [this](int code, QProcess::ExitStatus status) {
            // A trailing line without a newline (for example a final error)
            // would otherwise stay stuck in the partial-line buffer.
            flush_log_buffer();
            if (pending_restart_) {
                pending_restart_ = false;
                if (ready_) {
                    ready_ = false;
                    emit readyChanged();
                }
                startRealtime(
                    last_voice_pack_,
                    last_model_,
                    last_device_,
                    pending_input_device_,
                    pending_output_device_
                );
                emit runningChanged();
                return;
            }
            if (ready_) {
                ready_ = false;
                emit readyChanged();
            }
            const auto clean_exit =
                status == QProcess::NormalExit && code == 0;
            if (stop_requested_ || clean_exit) {
                set_status(
                    clean_exit
                        ? QStringLiteral("实时变声已停止")
                        : QStringLiteral("实时变声已停止")
                );
            }
            else if (!last_worker_error_.isEmpty()) {
                // The worker reported why it had to stop (for example the
                // audio device could not be reopened after a live switch).
                // Retrying the same configuration would only loop, so show
                // the reason instead; running()/ready() are already false.
                set_status(
                    QStringLiteral("实时变声已停止：%1").arg(last_worker_error_)
                );
            }
            else if (panda::desktop::should_restart_realtime(
                         stop_requested_,
                         code,
                         status != QProcess::NormalExit,
                         reconnect_attempts_
                     )) {
                schedule_reconnect();
            }
            else {
                set_status(
                    QStringLiteral(
                        "实时变声多次异常退出，已停止自动重连（退出码 %1）"
                    ).arg(code)
                );
            }
            emit runningChanged();
        }
    );
    connect(
        &process_,
        &QProcess::errorOccurred,
        this,
        [this](QProcess::ProcessError) {
            if (!stop_requested_ && process_.state() == QProcess::NotRunning) {
                schedule_reconnect();
            }
            else {
                set_status(
                    QStringLiteral("实时变声启动失败：%1").arg(
                        process_.errorString()
                    )
                );
            }
            emit runningChanged();
        }
    );

    connect(
        &restart_timer_,
        &QTimer::timeout,
        this,
        [this] {
            if (stop_requested_ || process_.state() != QProcess::NotRunning) {
                return;
            }
            process_.setArguments(last_realtime_arguments_);
            process_.start();
        }
    );
    connect(
        &stability_timer_,
        &QTimer::timeout,
        this,
        [this] {
            // Only forgive the attempts once the worker actually became ready.
            // A worker that merely runs (still loading) and then crashes every
            // cycle must not reset the counter, or reconnect loops forever.
            if (running() && ready_ && reconnect_attempts_ != 0) {
                reconnect_attempts_ = 0;
                emit reconnectChanged();
            }
        }
    );
    connect(
        &device_process_,
        qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
        this,
        [this](int code, QProcess::ExitStatus status) {
            if (status != QProcess::NormalExit || code != 0) {
                const auto detail = QString::fromUtf8(
                    device_process_.readAllStandardError()
                ).trimmed();
                set_device_error(
                    detail.isEmpty()
                        ? QStringLiteral("设备枚举失败，退出码 %1").arg(code)
                        : QStringLiteral("设备枚举失败：%1").arg(detail)
                );
                return;
            }
            parse_devices(device_process_.readAllStandardOutput());
        }
    );
    connect(
        &device_process_,
        &QProcess::errorOccurred,
        this,
        [this](QProcess::ProcessError) {
            set_device_error(
                QStringLiteral("设备枚举启动失败：%1").arg(
                    device_process_.errorString()
                )
            );
        }
    );

    level_process_.setProgram(host);
    level_process_.setProcessChannelMode(QProcess::SeparateChannels);
    level_process_.setProcessEnvironment(host_environment);
    connect(
        &level_process_,
        &QProcess::readyReadStandardOutput,
        this,
        [this] { consume_level_buffer(level_process_.readAllStandardOutput()); }
    );
    connect(
        &level_process_,
        &QProcess::finished,
        this,
        [this](int, QProcess::ExitStatus) {
            level_input_device_ = -1;
            if (mic_monitoring_) {
                mic_monitoring_ = false;
                emit micMonitoringChanged();
            }
        }
    );
    connect(
        &level_process_,
        &QProcess::errorOccurred,
        this,
        [this](QProcess::ProcessError) {
            if (mic_monitoring_) {
                mic_monitoring_ = false;
                emit micMonitoringChanged();
            }
        }
    );
}

RealtimeController::~RealtimeController() {
    // Never leave the preview player running when the window goes away.
    if (preview_player_ != nullptr) {
        preview_ignore_stopped_ = true;
        preview_player_->stop();
        preview_player_->setSource(QUrl());
    }
}

bool RealtimeController::running() const {
    return process_.state() != QProcess::NotRunning;
}

bool RealtimeController::ready() const {
    return ready_;
}

int RealtimeController::startupProgress() const {
    return startup_progress_;
}

QString RealtimeController::status() const {
    return status_;
}

QString RealtimeController::logText() const {
    return log_text_;
}

QString RealtimeController::logFilePath() const {
    return QDir::tempPath() + QStringLiteral("/panda_events.log");
}

void RealtimeController::openLogFile() {
    const QString path = logFilePath();
    // A fresh install has written nothing yet; the folder still shows where
    // the file will appear, and holds the metrics jsonl alongside it.
    const QUrl target = QFile::exists(path)
        ? QUrl::fromLocalFile(path)
        : QUrl::fromLocalFile(QDir::tempPath());
    QDesktopServices::openUrl(target);
}

QVariantList RealtimeController::inputDevices() const {
    return input_devices_;
}

QVariantList RealtimeController::outputDevices() const {
    return output_devices_;
}

int RealtimeController::defaultInputDevice() const {
    return default_input_device_;
}

int RealtimeController::defaultOutputDevice() const {
    return default_output_device_;
}

QString RealtimeController::deviceError() const {
    return device_error_;
}

bool RealtimeController::hasStats() const {
    return has_stats_;
}

double RealtimeController::processingMs() const {
    return stats_.processing_ms;
}

double RealtimeController::chunkMs() const {
    return stats_.chunk_ms;
}

double RealtimeController::bufferMs() const {
    return stats_.buffer_ms;
}

double RealtimeController::latencyMs() const {
    return stats_.total_latency_ms();
}

double RealtimeController::inputLatencyMs() const {
    return stats_.input_latency_ms;
}

double RealtimeController::outputLatencyMs() const {
    return stats_.output_latency_ms;
}

double RealtimeController::deviceBlockMs() const {
    return stats_.device_block_ms;
}

double RealtimeController::realtimeFactor() const {
    return stats_.realtime_factor();
}

double RealtimeController::inputRms() const {
    return stats_.input_rms;
}

double RealtimeController::inputPeak() const {
    return stats_.input_peak;
}

double RealtimeController::outputRms() const {
    return stats_.output_rms;
}

double RealtimeController::outputPeak() const {
    return stats_.output_peak;
}

bool RealtimeController::inputClipped() const {
    return stats_.input_clipped;
}

bool RealtimeController::outputClipped() const {
    return stats_.output_clipped;
}

bool RealtimeController::overrun() const {
    return stats_.overrun;
}

qulonglong RealtimeController::starvedReads() const {
    return stats_.starved_reads;
}

qulonglong RealtimeController::underrunFrames() const {
    return stats_.underrun_frames;
}

qulonglong RealtimeController::droppedFrames() const {
    return stats_.dropped_frames;
}

qulonglong RealtimeController::trimmedFrames() const {
    return stats_.trimmed_frames;
}

int RealtimeController::prefillChunks() const {
    return prefill_chunks_;
}

void RealtimeController::setPrefillChunks(int value) {
    const auto settings = panda::desktop::clamp_latency(
        value,
        max_backlog_chunks_
    );
    if (settings.prefill_chunks == prefill_chunks_ &&
        settings.max_backlog_chunks == max_backlog_chunks_) {
        return;
    }
    prefill_chunks_ = settings.prefill_chunks;
    max_backlog_chunks_ = settings.max_backlog_chunks;
    emit settingsChanged();
    push_live_controls();
}

int RealtimeController::maxBacklogChunks() const {
    return max_backlog_chunks_;
}

void RealtimeController::setMaxBacklogChunks(int value) {
    const auto settings = panda::desktop::clamp_latency(
        prefill_chunks_,
        value
    );
    if (settings.prefill_chunks == prefill_chunks_ &&
        settings.max_backlog_chunks == max_backlog_chunks_) {
        return;
    }
    prefill_chunks_ = settings.prefill_chunks;
    max_backlog_chunks_ = settings.max_backlog_chunks;
    emit settingsChanged();
    push_live_controls();
}

int RealtimeController::monitorDevice() const {
    return monitor_device_;
}

void RealtimeController::setMonitorDevice(int value) {
    if (monitor_device_ == value) {
        return;
    }
    monitor_device_ = value;
    last_options_.monitor_device = value;
    last_options_.monitor_device_name =
        device_name_for(output_devices_, value);
    // The reconnect arguments were captured when the session started. Without
    // this a crash-reconnect would reopen with the old monitor setting (the
    // live push only reaches the running worker).
    last_realtime_arguments_ =
        panda::desktop::build_realtime_arguments(last_options_);
    emit settingsChanged();
    push_live_controls();
}

bool RealtimeController::noiseGateEnabled() const {
    return noise_gate_enabled_;
}

void RealtimeController::setNoiseGateEnabled(bool value) {
    if (noise_gate_enabled_ == value) {
        return;
    }
    noise_gate_enabled_ = value;
    emit settingsChanged();
    push_live_controls();
}

double RealtimeController::noiseGateDb() const {
    return noise_gate_db_;
}

void RealtimeController::setNoiseGateDb(double value) {
    const auto clamped = panda::desktop::clamp_gate_db(value);
    if (qFuzzyCompare(noise_gate_db_, clamped)) {
        return;
    }
    noise_gate_db_ = clamped;
    emit settingsChanged();
    push_live_controls();
}

double RealtimeController::inputGainDb() const {
    return input_gain_db_;
}

void RealtimeController::setInputGainDb(double value) {
    const auto clamped = panda::desktop::clamp_input_gain_db(value);
    if (qFuzzyCompare(input_gain_db_, clamped)) {
        return;
    }
    input_gain_db_ = clamped;
    emit settingsChanged();
    push_live_controls();
}

double RealtimeController::outputGainDb() const {
    return output_gain_db_;
}

void RealtimeController::setOutputGainDb(double value) {
    const auto clamped = panda::desktop::clamp_output_gain_db(value);
    if (qFuzzyCompare(output_gain_db_, clamped)) {
        return;
    }
    output_gain_db_ = clamped;
    emit settingsChanged();
    push_live_controls();
}

double RealtimeController::monitorGainDb() const {
    return monitor_gain_db_;
}

void RealtimeController::setMonitorGainDb(double value) {
    const auto clamped = panda::desktop::clamp_monitor_gain_db(value);
    if (qFuzzyCompare(monitor_gain_db_, clamped)) {
        return;
    }
    monitor_gain_db_ = clamped;
    emit settingsChanged();
    push_live_controls();
}

bool RealtimeController::denoise() const {
    return denoise_;
}

void RealtimeController::setDenoise(bool value) {
    if (denoise_ == value) {
        return;
    }
    denoise_ = value;
    emit settingsChanged();
    push_live_controls();
}

QString RealtimeController::denoiseLevel() const {
    return denoise_level_;
}

void RealtimeController::setDenoiseLevel(const QString& value) {
    const auto clamped = panda::desktop::clamp_denoise_level(value);
    if (denoise_level_ == clamped) {
        return;
    }
    denoise_level_ = clamped;
    emit settingsChanged();
    push_live_controls();
}

int RealtimeController::reconnectAttempts() const {
    return reconnect_attempts_;
}

bool RealtimeController::previewing() const {
    return previewing_;
}

bool RealtimeController::previewPaused() const {
    return preview_paused_;
}

QString RealtimeController::previewName() const {
    return preview_name_;
}

QString RealtimeController::previewPath() const {
    return preview_path_;
}

bool RealtimeController::micTesting() const {
    return mic_testing_;
}

bool RealtimeController::micMonitoring() const {
    return mic_monitoring_;
}

void RealtimeController::refreshDevices() {
    if (device_process_.state() != QProcess::NotRunning) {
        return;
    }

    set_device_error(QString());
    device_process_.setArguments(
        QStringList{
            QStringLiteral("--devices-json"),
        }
    );
    device_process_.start();
}

void RealtimeController::startRealtime(
    const QString& voicePack,
    const QString& model,
    const QString& device,
    int inputDevice,
    int outputDevice
) {
    if (running()) {
        set_status(QStringLiteral("实时变声已经在运行"));
        return;
    }

    const auto meanvc2_root = qEnvironmentVariable("PANDA_MEANVC2_ROOT");
    if (meanvc2_root.isEmpty()) {
        set_status(QStringLiteral("未配置 PANDA_MEANVC2_ROOT"));
        return;
    }
    if (voicePack.isEmpty()) {
        set_status(QStringLiteral("请先选择音色包"));
        return;
    }
    if (!QFileInfo::exists(voicePack + QStringLiteral("/manifest.json"))) {
        set_status(QStringLiteral("音色包缺少 manifest.json"));
        return;
    }
    if (inputDevice < 0) {
        set_status(QStringLiteral("请先在设置里选择麦克风"));
        return;
    }
    if (outputDevice < 0 && monitor_device_ < 0) {
        set_status(QStringLiteral("已选择「不输出」，且没有开启监听，变声无处输出"));
        return;
    }

    last_voice_pack_ = voicePack;
    last_model_ = model;
    last_device_ = device;
    last_input_device_ = inputDevice;
    last_output_device_ = outputDevice;

    // The level monitor and the conversion session both open the microphone;
    // hand the device over cleanly.
    stopMicMonitor();

    log_text_.clear();
    metric_line_buffer_.clear();
    has_stats_ = false;
    emit logTextChanged();
    emit statsChanged();

    panda::desktop::RealtimeOptions options;
    options.meanvc2_root = meanvc2_root;
    options.voice_pack = voicePack;
    options.model = model;
    options.device = device;
    options.input_device = inputDevice;
    options.output_device = outputDevice;
    options.output_disabled = outputDevice < 0;
    options.input_device_name = device_name_for(input_devices_, inputDevice);
    options.output_device_name = device_name_for(output_devices_, outputDevice);
    options.monitor_device_name =
        device_name_for(output_devices_, monitor_device_);
    options.prefill_chunks = prefill_chunks_;
    options.max_backlog_chunks = max_backlog_chunks_;
    options.monitor_device = monitor_device_;
    options.noise_gate_enabled = noise_gate_enabled_;
    options.noise_gate_db = noise_gate_db_;
    options.input_gain_db = input_gain_db_;
    options.output_gain_db = output_gain_db_;
    options.monitor_gain_db = monitor_gain_db_;
    options.denoise = denoise_;
    options.denoise_level = denoise_level_;

    set_status(QStringLiteral("正在启动实时变声"));
    last_worker_error_.clear();
    last_options_ = options;
    last_realtime_arguments_ =
        panda::desktop::build_realtime_arguments(options);
    stop_requested_ = false;
    restart_timer_.stop();
    stability_timer_.stop();
    // Whatever the previous stop left armed must not fire into this process.
    stop_terminate_timer_.stop();
    stop_kill_timer_.stop();
    reconnect_attempts_ = 0;
    emit reconnectChanged();
    process_.setArguments(last_realtime_arguments_);
    process_.start();
}

void RealtimeController::ensure_preview_player() {
    if (preview_player_ != nullptr) {
        return;
    }
    // QSoundEffect (Qt 6.8) has no pause/resume, so the reference preview uses
    // QMediaPlayer + QAudioOutput: play/pause/stop and end-of-media/error
    // reporting are all native there. The player is created lazily so a
    // controller that never previews does not touch the multimedia backend.
    preview_audio_ = new QAudioOutput(this);
    preview_audio_->setVolume(1.0f);
    preview_player_ = new QMediaPlayer(this);
    preview_player_->setAudioOutput(preview_audio_);
    connect(
        preview_player_,
        &QMediaPlayer::playbackStateChanged,
        this,
        [this](QMediaPlayer::PlaybackState state) {
            if (state == QMediaPlayer::PlayingState) {
                const bool changed = !previewing_ || preview_paused_;
                previewing_ = true;
                preview_paused_ = false;
                if (changed) {
                    emit previewChanged();
                }
                set_status(QStringLiteral("正在试听音色"));
            }
            else if (state == QMediaPlayer::PausedState) {
                const bool changed = previewing_ || !preview_paused_;
                previewing_ = false;
                preview_paused_ = true;
                if (changed) {
                    emit previewChanged();
                }
                // Pausing is not the end of the reference: never report
                // "试听完成" here.
                set_status(QStringLiteral("已暂停试听"));
            }
            else if (!preview_ignore_stopped_ && !preview_path_.isEmpty()) {
                // Stopped by the backend itself (for example the endpoint went
                // away) counts as the end of this preview.
                finish_preview();
            }
        }
    );
    connect(
        preview_player_,
        &QMediaPlayer::mediaStatusChanged,
        this,
        [this](QMediaPlayer::MediaStatus status) {
            if (status == QMediaPlayer::EndOfMedia) {
                finish_preview();
            }
            else if (status == QMediaPlayer::InvalidMedia) {
                fail_preview(
                    QStringLiteral("试听失败：无法播放参考音频（文件损坏或格式不支持）")
                );
            }
        }
    );
    connect(
        preview_player_,
        &QMediaPlayer::errorOccurred,
        this,
        [this](QMediaPlayer::Error error, const QString& errorString) {
            if (error == QMediaPlayer::NoError) {
                return;
            }
            fail_preview(
                QStringLiteral("试听失败：%1").arg(
                    errorString.isEmpty()
                        ? QStringLiteral("无法播放参考音频")
                        : errorString
                )
            );
        }
    );
}

void RealtimeController::finish_preview() {
    const bool active = previewing_ || preview_paused_ || !preview_path_.isEmpty() ||
                        !preview_name_.isEmpty();
    const bool had_name = !preview_name_.isEmpty();
    previewing_ = false;
    preview_paused_ = false;
    preview_path_.clear();
    preview_name_.clear();
    if (active) {
        emit previewChanged();
    }
    if (had_name) {
        emit previewNameChanged();
    }
    set_status(QStringLiteral("试听完成"));
}

void RealtimeController::fail_preview(const QString& message) {
    const bool active = previewing_ || preview_paused_ || !preview_path_.isEmpty() ||
                        !preview_name_.isEmpty();
    const bool had_name = !preview_name_.isEmpty();
    preview_ignore_stopped_ = true;
    if (preview_player_ != nullptr) {
        preview_player_->stop();
    }
    preview_ignore_stopped_ = false;
    previewing_ = false;
    preview_paused_ = false;
    preview_path_.clear();
    preview_name_.clear();
    if (active) {
        emit previewChanged();
    }
    if (had_name) {
        emit previewNameChanged();
    }
    set_status(message);
}

void RealtimeController::start_preview_item(
    const QString& path,
    const QString& displayName
) {
    ensure_preview_player();
    const bool changed = previewing_ || preview_paused_ || preview_path_ != path ||
                         preview_name_ != displayName;
    const bool name_changed = preview_name_ != displayName;
    previewing_ = false;
    preview_paused_ = false;
    preview_path_ = path;
    preview_name_ = displayName;
    set_status(QStringLiteral("正在试听音色"));
    // Stop + setSource so the new reference starts from the beginning and the
    // previous one is released; the stopped transition here is ours, not a
    // natural end of the media.
    preview_ignore_stopped_ = true;
    preview_player_->stop();
    preview_player_->setSource(QUrl::fromLocalFile(path));
    preview_player_->play();
    preview_ignore_stopped_ = false;
    if (name_changed) {
        emit previewNameChanged();
    }
    if (changed) {
        emit previewChanged();
    }
}

void RealtimeController::previewFile(
    const QString& path,
    const QString& displayName
) {
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        stopPreview();
        set_status(QStringLiteral("参考音频不存在"));
        return;
    }
    // Compatibility entry point: always start the requested file from 0.
    start_preview_item(path, displayName);
}

void RealtimeController::togglePreview(
    const QString& path,
    const QString& displayName
) {
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        stopPreview();
        set_status(QStringLiteral("参考音频不存在"));
        return;
    }
    ensure_preview_player();
    if (preview_path_ == path) {
        if (previewing_) {
            preview_player_->pause();
            return;
        }
        if (preview_paused_) {
            if (preview_name_ != displayName) {
                preview_name_ = displayName;
                emit previewNameChanged();
            }
            preview_player_->play();
            return;
        }
    }
    // Different file, or the same one is no longer loaded: switch silently
    // (no "试听完成" for the interrupted item) and start the new one.
    start_preview_item(path, displayName);
}

void RealtimeController::stopPreview() {
    const bool had_name = !preview_name_.isEmpty();
    const bool active = previewing_ || preview_paused_ || !preview_path_.isEmpty() ||
                        had_name;
    preview_ignore_stopped_ = true;
    if (preview_player_ != nullptr) {
        preview_player_->stop();
        preview_player_->setSource(QUrl());
    }
    preview_ignore_stopped_ = false;
    previewing_ = false;
    preview_paused_ = false;
    preview_path_.clear();
    preview_name_.clear();
    if (active) {
        emit previewChanged();
    }
    if (had_name) {
        emit previewNameChanged();
    }
    // Deliberately no status change: stopPreview is also used when switching
    // or deleting a pack and must not overwrite the app status with "试听完成".
}

void RealtimeController::stop() {
    // A device switch may have armed a restart; the finished handler checks
    // pending_restart_ before stop_requested_, so without this an explicit
    // stop would be overridden and the worker started again.
    pending_restart_ = false;
    stop_impl(true);
}

void RealtimeController::stopNow() {
    pending_restart_ = false;
    stop_impl(false);
}

void RealtimeController::stop_impl(bool drain) {
    if (!running()) {
        return;
    }
    stop_requested_ = true;
    restart_timer_.stop();
    stability_timer_.stop();
    set_status(QStringLiteral("正在停止实时变声"));
    if (drain) {
        // The worker still holds captured audio in its input queue (up to
        // ~1.3 s), the model lags its last input by ~260 ms, and the buffer
        // holds what has been converted but not yet played. Terminating first
        // threw all of that away, which is how the end of a sentence went
        // missing when the listener pressed stop.
        const QJsonObject payload{
            {QStringLiteral("flush"), true},
        };
        process_.write(
            QJsonDocument(payload).toJson(QJsonDocument::Compact) +
            QByteArrayLiteral("\n")
        );
        // The host bounds its own flush (input queue + model tail + playback)
        // at about 5.4 s and then exits by itself; these are only the backstops
        // for a wedged worker. They used to be 3 s / 5 s, which could terminate
        // a slow-but-healthy drain before the last converted words were played.
        stop_terminate_timer_.start(6500);
        stop_kill_timer_.start(9000);
        return;
    }
    process_.terminate();
    stop_kill_timer_.start(1500);
}

void RealtimeController::restartRealtime(int inputDevice, int outputDevice) {
    if (last_voice_pack_.isEmpty()) {
        return;
    }
    if (running()) {
        pending_restart_ = true;
        pending_input_device_ = inputDevice;
        pending_output_device_ = outputDevice;
        // A device switch restarts immediately: the user is waiting on the new
        // route, so draining the old one would only add up to 1.5 s.
        stop_impl(false);
        return;
    }
    startRealtime(
        last_voice_pack_,
        last_model_,
        last_device_,
        inputDevice,
        outputDevice
    );
}

void RealtimeController::loadVoicePack(const QString& voicePack) {
    if (voicePack.isEmpty()) {
        return;
    }
    last_voice_pack_ = voicePack;
    if (!running()) {
        // Nothing is loaded yet; the next start receives it as an argument.
        return;
    }
    const QJsonObject payload{
        {QStringLiteral("voice_pack"), voicePack},
    };
    process_.write(
        QJsonDocument(payload).toJson(QJsonDocument::Compact) +
        QByteArrayLiteral("\n")
    );
}

void RealtimeController::push_live_controls() {
    if (!running()) {
        return;
    }
    const QJsonObject payload{
        {QStringLiteral("output_gain_db"), output_gain_db_},
        {QStringLiteral("input_gain_db"), input_gain_db_},
        {QStringLiteral("monitor_gain_db"), monitor_gain_db_},
        {QStringLiteral("gate_enabled"), noise_gate_enabled_},
        {QStringLiteral("gate_db"), noise_gate_db_},
        {QStringLiteral("output_muted"), last_output_device_ < 0},
        {QStringLiteral("input_device"), last_input_device_},
        {QStringLiteral("output_device"), last_output_device_},
        {QStringLiteral("monitor_device"), monitor_device_},
        {QStringLiteral("input_device_name"), last_options_.input_device_name},
        {QStringLiteral("output_device_name"), last_options_.output_device_name},
        {QStringLiteral("monitor_device_name"), last_options_.monitor_device_name},
        {QStringLiteral("denoise"), denoise_},
        {QStringLiteral("denoise_level"), denoise_level_},
        {QStringLiteral("prefill_chunks"), prefill_chunks_},
        {QStringLiteral("max_backlog_chunks"), max_backlog_chunks_},
        {QStringLiteral("voice_pack"), last_voice_pack_},
    };
    const auto line =
        QJsonDocument(payload).toJson(QJsonDocument::Compact) + QByteArrayLiteral("\n");
    process_.write(line);
}

void RealtimeController::updateLiveDevices(int inputDevice, int outputDevice) {
    last_input_device_ = inputDevice;
    last_output_device_ = outputDevice;
    // Keep the reconnect arguments in sync so an unexpected worker exit does
    // not silently fall back to the devices from the last manual start.
    last_options_.input_device = inputDevice;
    last_options_.output_device = outputDevice;
    last_options_.output_disabled = outputDevice < 0;
    last_options_.input_device_name = device_name_for(input_devices_, inputDevice);
    last_options_.output_device_name =
        device_name_for(output_devices_, outputDevice);
    last_realtime_arguments_ =
        panda::desktop::build_realtime_arguments(last_options_);
    push_live_controls();
}

double RealtimeController::deviceVolume(int deviceId, bool output) const {
    const auto name = device_name_for(
        output ? output_devices_ : input_devices_,
        deviceId
    );
    if (name.isEmpty()) {
        return -1.0;
    }
    return panda::desktop::endpoint_volume(name, output).value_or(-1.0);
}

void RealtimeController::setDeviceVolume(
    int deviceId,
    bool output,
    double scalar
) {
    const auto name = device_name_for(
        output ? output_devices_ : input_devices_,
        deviceId
    );
    if (name.isEmpty()) {
        return;
    }
    panda::desktop::set_endpoint_volume(name, output, scalar);
}

void RealtimeController::startMicMonitor(int inputDevice) {
    if (inputDevice < 0 || running()) {
        stopMicMonitor();
        return;
    }

    if (level_process_.state() != QProcess::NotRunning) {
        if (level_input_device_ == inputDevice) {
            return;
        }
        level_process_.kill();
        level_process_.waitForFinished(500);
    }

    level_input_device_ = inputDevice;
    level_process_.setArguments(QStringList{
        QStringLiteral("--mic-level"),
        QStringLiteral("--input-device"),
        QString::number(inputDevice),
    });
    level_process_.start();
}

void RealtimeController::stopMicMonitor() {
    if (level_process_.state() != QProcess::NotRunning) {
        level_process_.kill();
        level_process_.waitForFinished(500);
    }
    level_input_device_ = -1;

    if (mic_monitoring_) {
        mic_monitoring_ = false;
        emit micMonitoringChanged();
    }

    // Only clear the meter when no conversion session owns it.
    if (!running()) {
        stats_.input_rms = 0.0;
        stats_.input_peak = 0.0;
        stats_.input_clipped = false;
        emit statsChanged();
    }
}

void RealtimeController::consume_level_buffer(const QByteArray& value) {
    level_buffer_ += QString::fromUtf8(value);

    qsizetype start = 0;
    while (true) {
        const auto end = level_buffer_.indexOf(QLatin1Char('\n'), start);
        if (end < 0) {
            break;
        }
        parse_level_line(level_buffer_.mid(start, end - start));
        start = end + 1;
    }
    level_buffer_ = level_buffer_.mid(start);
    if (level_buffer_.size() > 4096) {
        level_buffer_ = level_buffer_.right(4096);
    }
}

void RealtimeController::parse_level_line(const QString& value) {
    static const QString prefix = QStringLiteral("[panda.level]");
    const auto line = value.trimmed();
    if (!line.startsWith(prefix)) {
        return;
    }

    const auto document = QJsonDocument::fromJson(
        line.mid(prefix.size()).trimmed().toUtf8()
    );
    if (!document.isObject()) {
        return;
    }

    const auto object = document.object();
    stats_.input_rms = object.value(QStringLiteral("rms")).toDouble();
    stats_.input_peak = object.value(QStringLiteral("peak")).toDouble();
    stats_.input_clipped =
        object.value(QStringLiteral("clipped")).toBool(false);
    emit statsChanged();

    if (!mic_monitoring_) {
        mic_monitoring_ = true;
        emit micMonitoringChanged();
    }
}

void RealtimeController::schedule_reconnect() {
    if (restart_timer_.isActive()) {
        return;
    }
    if (!panda::desktop::should_restart_realtime(
            stop_requested_,
            1,
            true,
            reconnect_attempts_
        )) {
        set_status(QStringLiteral("实时变声多次异常退出，已停止自动重连"));
        return;
    }

    reconnect_attempts_ += 1;
    emit reconnectChanged();
    const auto delay_ms = 1000 * reconnect_attempts_;
    set_status(
        QStringLiteral("实时变声异常退出，%1 秒后自动重连（第 %2/%3 次）")
            .arg(delay_ms / 1000)
            .arg(reconnect_attempts_)
            .arg(3)
    );
    restart_timer_.start(delay_ms);
}

void RealtimeController::append_log(const QString& value) {
    // The pane used to be the only reader of this stream, and the file was
    // fed through a keyword filter that ran over whole chunks here. The panel
    // now offers the file itself, so consume_log_line() writes exactly the
    // lines the pane would have shown and this filter went with it.
    metric_line_buffer_ += value;

    bool log_changed = false;
    qsizetype line_start = 0;
    while (true) {
        const auto line_end = metric_line_buffer_.indexOf(
            QLatin1Char('\n'),
            line_start
        );
        if (line_end < 0) {
            break;
        }
        consume_log_line(
            metric_line_buffer_.mid(line_start, line_end - line_start),
            log_changed
        );
        line_start = line_end + 1;
    }
    metric_line_buffer_ = metric_line_buffer_.mid(line_start);
    if (metric_line_buffer_.size() > 4096) {
        metric_line_buffer_ = metric_line_buffer_.right(4096);
    }

    if (log_changed) {
        trim_log();
        emit logTextChanged();
    }
}

void RealtimeController::append_event_line(QString line) {
    // Lines arrive from the worker CRLF-terminated and the split above only
    // drops the LF. QIODevice::Text already turns the '\n' written here into
    // CRLF, so the surviving CR would make this \r\r\n and every reader would
    // render a blank line after each entry; drop it and let the mode add the
    // one terminator the rest of the file uses.
    if (line.endsWith(QLatin1Char('\r'))) {
        line.chop(1);
    }
    QFile log(logFilePath());
    if (log.open(QIODevice::Append | QIODevice::Text)) {
        log.write((line + QLatin1Char('\n')).toUtf8());
        log.close();
    }
}

void RealtimeController::consume_log_line(
    const QString& line,
    bool& log_changed
) {
    if (panda::desktop::is_metrics_line(line)) {
        // Metrics are surfaced as numbers and already land in their own
        // jsonl file; in the event log they would only bury the rest.
        parse_metric_line(line);
        return;
    }

    // Everything the pane used to display is what someone reading the file
    // after a silent-output report needs, so it is written out as it arrives
    // instead of being kept in memory behind a control nobody renders.
    append_event_line(line);

    // Fatal worker errors are printed as "error: ..." on stderr (merged into
    // this stream). Remember the last one so the exit handler can show the
    // reason in the status line instead of a bare exit code.
    const auto trimmed = line.trimmed();
    if (trimmed.startsWith(QStringLiteral("error:"))) {
        last_worker_error_ = trimmed.mid(6).trimmed();
    }

    static const QString progress_prefix =
        QStringLiteral("[panda.progress]");
    if (line.trimmed().startsWith(progress_prefix)) {
        const auto document = QJsonDocument::fromJson(
            line.trimmed().mid(progress_prefix.size()).trimmed().toUtf8()
        );
        if (document.isObject()) {
            startup_progress_ =
                document.object().value(QStringLiteral("percent")).toInt(0);
            emit startupProgressChanged();
        }
        return;
    }

    if (line.trimmed() == QStringLiteral("[panda.ready]")) {
        // The worker prints this once the model and audio stream are open.
        if (!ready_) {
            ready_ = true;
            emit readyChanged();
        }
        set_status(QStringLiteral("实时变声运行中"));
        return;
    }

    if (line.trimmed().startsWith(QStringLiteral("[panda.flush]"))) {
        // The stop drain report: how long the tail took and what was still
        // queued. Worth keeping in the event file when a listener reports a
        // cut-off word, but raw JSON the listener has no use for, so it stays
        // out of the log pane. Already appended above with every other line.
        return;
    }

    log_text_ += line;
    log_text_ += QLatin1Char('\n');
    log_changed = true;
}

void RealtimeController::flush_log_buffer() {
    if (metric_line_buffer_.isEmpty()) {
        return;
    }

    bool log_changed = false;
    consume_log_line(metric_line_buffer_, log_changed);
    metric_line_buffer_.clear();
    if (log_changed) {
        trim_log();
        emit logTextChanged();
    }
}

void RealtimeController::trim_log() {
    constexpr qsizetype max_log_size = 64 * 1024;
    if (log_text_.size() > max_log_size) {
        log_text_ = log_text_.right(max_log_size);
    }
}

void RealtimeController::parse_metric_line(const QString& value) {
    const auto parsed = panda::audio::parse_realtime_stats(
        value.trimmed().toStdString()
    );
    if (!parsed) {
        return;
    }

    stats_ = *parsed;
    has_stats_ = true;
    emit statsChanged();
}

void RealtimeController::parse_devices(const QByteArray& value) {
    const auto parsed = panda::desktop::parse_device_payload(value);
    if (!parsed.ok) {
        set_device_error(parsed.error);
        return;
    }

    input_devices_ = parsed.inputs;
    output_devices_ = parsed.outputs;
    default_input_device_ = parsed.default_input;
    default_output_device_ = parsed.default_output;
    set_device_error(QString());
    emit devicesChanged();
}

void RealtimeController::set_status(const QString& value) {
    if (status_ == value) {
        return;
    }
    status_ = value;
    emit statusChanged();
}

void RealtimeController::set_device_error(const QString& value) {
    if (device_error_ == value) {
        return;
    }
    device_error_ = value;
    emit deviceErrorChanged();
}
