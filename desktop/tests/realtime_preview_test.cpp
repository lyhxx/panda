// Headless tests for the reference-audio preview state machine and for the
// controller state that feeds a crash reconnect.
//
// The preview tests use a real QMediaPlayer/QAudioOutput with generated silent
// WAV files: no microphone or speaker is opened by the test itself, and the
// files are silent so the machine stays quiet.

#include "realtime_controller.hpp"
#include "worker_protocol.hpp"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantMap>

#include <cstdint>

namespace {

void append_u16(QByteArray& out, std::uint16_t value) {
    out.append(static_cast<char>(value & 0xFF));
    out.append(static_cast<char>((value >> 8) & 0xFF));
}

void append_u32(QByteArray& out, std::uint32_t value) {
    append_u16(out, static_cast<std::uint16_t>(value & 0xFFFF));
    append_u16(out, static_cast<std::uint16_t>((value >> 16) & 0xFFFF));
}

// 16 kHz mono PCM16 silent WAV of the requested duration.
bool write_silent_wav(const QString& path, int milliseconds) {
    const int sample_rate = 16000;
    const int samples = sample_rate * milliseconds / 1000;
    const std::uint32_t data_bytes = static_cast<std::uint32_t>(samples * 2);
    QByteArray bytes;
    bytes.append("RIFF", 4);
    append_u32(bytes, 36 + data_bytes);
    bytes.append("WAVEfmt ", 8);
    append_u32(bytes, 16);
    append_u16(bytes, 1);   // PCM
    append_u16(bytes, 1);   // mono
    append_u32(bytes, static_cast<std::uint32_t>(sample_rate));
    append_u32(bytes, static_cast<std::uint32_t>(sample_rate * 2));
    append_u16(bytes, 2);   // block align
    append_u16(bytes, 16);  // bits per sample
    bytes.append("data", 4);
    append_u32(bytes, data_bytes);
    bytes.append(QByteArray(static_cast<int>(data_bytes), '\0'));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    return file.write(bytes) == bytes.size();
}

QVariantMap device_entry(int id, const QString& name) {
    QVariantMap map;
    map.insert(QStringLiteral("id"), id);
    map.insert(QStringLiteral("deviceName"), name);
    return map;
}

}  // namespace

class RealtimePreviewTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void preview_plays_then_pauses_and_resumes();
    void toggle_switches_to_a_different_file_without_completing();
    void natural_finish_clears_state_and_reports_completion();
    void missing_file_reports_error_and_clears_state();
    void stop_preview_clears_state_without_completion_status();
    void invalid_media_reports_a_readable_error();
    void monitor_change_updates_the_reconnect_arguments();
    void worker_error_line_is_remembered_for_the_exit_status();

private:
    QTemporaryDir dir_;
    QString long_wav_;   // 1.2 s silent
    QString short_wav_;  // 0.25 s silent
    QString other_wav_;  // 0.8 s silent
};

void RealtimePreviewTest::initTestCase() {
    QVERIFY2(dir_.isValid(), "temporary directory for preview fixtures");
    long_wav_ = dir_.filePath(QStringLiteral("long.wav"));
    short_wav_ = dir_.filePath(QStringLiteral("short.wav"));
    other_wav_ = dir_.filePath(QStringLiteral("other.wav"));
    QVERIFY(write_silent_wav(long_wav_, 1200));
    QVERIFY(write_silent_wav(short_wav_, 250));
    QVERIFY(write_silent_wav(other_wav_, 800));
}

void RealtimePreviewTest::preview_plays_then_pauses_and_resumes() {
    RealtimeController controller;
    QCOMPARE(controller.previewing(), false);
    QCOMPARE(controller.previewPaused(), false);
    QVERIFY(controller.previewPath().isEmpty());
    QVERIFY(controller.previewName().isEmpty());

    controller.togglePreview(long_wav_, QStringLiteral("长参考"));
    QTRY_VERIFY_WITH_TIMEOUT(controller.previewing(), 5000);
    QCOMPARE(controller.previewPaused(), false);
    QCOMPARE(controller.previewPath(), long_wav_);
    QCOMPARE(controller.previewName(), QStringLiteral("长参考"));
    QCOMPARE(controller.status(), QStringLiteral("正在试听音色"));

    // Same path while playing: pause. previewing must become false and the
    // paused flag true, with the item still loaded and no completion status.
    controller.togglePreview(long_wav_, QStringLiteral("长参考"));
    QTRY_VERIFY_WITH_TIMEOUT(controller.previewPaused(), 3000);
    QCOMPARE(controller.previewing(), false);
    QCOMPARE(controller.previewPath(), long_wav_);
    QCOMPARE(controller.previewName(), QStringLiteral("长参考"));
    QVERIFY(!controller.status().contains(QStringLiteral("完成")));
    // Staying paused for a while must not report completion either.
    QTest::qWait(350);
    QVERIFY(controller.previewPaused());
    QVERIFY(!controller.previewing());
    QVERIFY(!controller.status().contains(QStringLiteral("完成")));

    // Same path while paused: resume from the paused position.
    controller.togglePreview(long_wav_, QStringLiteral("长参考"));
    QTRY_VERIFY_WITH_TIMEOUT(controller.previewing(), 3000);
    QCOMPARE(controller.previewPaused(), false);
    QCOMPARE(controller.previewPath(), long_wav_);
    QCOMPARE(controller.status(), QStringLiteral("正在试听音色"));

    controller.stopPreview();
    QCOMPARE(controller.previewing(), false);
    QCOMPARE(controller.previewPaused(), false);
    QVERIFY(controller.previewPath().isEmpty());
    QVERIFY(controller.previewName().isEmpty());
}

void RealtimePreviewTest::toggle_switches_to_a_different_file_without_completing() {
    RealtimeController controller;
    controller.togglePreview(long_wav_, QStringLiteral("甲"));
    QTRY_VERIFY_WITH_TIMEOUT(controller.previewing(), 5000);
    QCOMPARE(controller.previewName(), QStringLiteral("甲"));

    // Different path while the first is playing: silently switch.
    controller.togglePreview(other_wav_, QStringLiteral("乙"));
    QTRY_VERIFY_WITH_TIMEOUT(
        controller.previewing() && controller.previewPath() == other_wav_, 5000);
    QCOMPARE(controller.previewName(), QStringLiteral("乙"));
    QCOMPARE(controller.previewPaused(), false);
    QVERIFY(!controller.status().contains(QStringLiteral("完成")));

    // Pause the second one, then switch to a third item from the paused state.
    controller.togglePreview(other_wav_, QStringLiteral("乙"));
    QTRY_VERIFY_WITH_TIMEOUT(controller.previewPaused(), 3000);
    controller.togglePreview(short_wav_, QStringLiteral("丙"));
    QTRY_VERIFY_WITH_TIMEOUT(
        controller.previewing() && controller.previewPath() == short_wav_, 5000);
    QCOMPARE(controller.previewPaused(), false);
    QCOMPARE(controller.previewName(), QStringLiteral("丙"));
    QVERIFY(!controller.status().contains(QStringLiteral("完成")));
    controller.stopPreview();
}

void RealtimePreviewTest::natural_finish_clears_state_and_reports_completion() {
    RealtimeController controller;
    controller.togglePreview(short_wav_, QStringLiteral("短参考"));
    QTRY_VERIFY_WITH_TIMEOUT(controller.previewing(), 5000);
    QCOMPARE(controller.previewName(), QStringLiteral("短参考"));

    QTRY_VERIFY_WITH_TIMEOUT(
        controller.status() == QStringLiteral("试听完成"), 8000);
    QCOMPARE(controller.previewing(), false);
    QCOMPARE(controller.previewPaused(), false);
    QVERIFY(controller.previewPath().isEmpty());
    QVERIFY(controller.previewName().isEmpty());

    // A finished item is no longer loaded: toggling it again starts from zero.
    controller.togglePreview(short_wav_, QStringLiteral("短参考"));
    QTRY_VERIFY_WITH_TIMEOUT(controller.previewing(), 5000);
    QCOMPARE(controller.previewPaused(), false);
    controller.stopPreview();
}

void RealtimePreviewTest::missing_file_reports_error_and_clears_state() {
    RealtimeController controller;
    controller.togglePreview(long_wav_, QStringLiteral("甲"));
    QTRY_VERIFY_WITH_TIMEOUT(controller.previewing(), 5000);

    const QString missing = dir_.filePath(QStringLiteral("does-not-exist.wav"));
    controller.togglePreview(missing, QStringLiteral("不存在"));
    QCOMPARE(controller.status(), QStringLiteral("参考音频不存在"));
    QCOMPARE(controller.previewing(), false);
    QCOMPARE(controller.previewPaused(), false);
    QVERIFY(controller.previewPath().isEmpty());
    QVERIFY(controller.previewName().isEmpty());

    // The same applies to the compatibility entry point.
    controller.previewFile(missing, QStringLiteral("不存在"));
    QCOMPARE(controller.status(), QStringLiteral("参考音频不存在"));
    QVERIFY(controller.previewPath().isEmpty());
}

void RealtimePreviewTest::stop_preview_clears_state_without_completion_status() {
    RealtimeController controller;
    controller.togglePreview(long_wav_, QStringLiteral("甲"));
    QTRY_VERIFY_WITH_TIMEOUT(controller.previewing(), 5000);
    const QString status_before = controller.status();
    controller.stopPreview();
    QCOMPARE(controller.status(), status_before);
    QCOMPARE(controller.previewing(), false);
    QCOMPARE(controller.previewPaused(), false);
    QVERIFY(controller.previewPath().isEmpty());
    QVERIFY(controller.previewName().isEmpty());
    // Idempotent and safe when nothing is loaded.
    controller.stopPreview();
    QCOMPARE(controller.previewing(), false);

    // Stop from the paused state too.
    controller.togglePreview(long_wav_, QStringLiteral("甲"));
    QTRY_VERIFY_WITH_TIMEOUT(controller.previewing(), 5000);
    controller.togglePreview(long_wav_, QStringLiteral("甲"));
    QTRY_VERIFY_WITH_TIMEOUT(controller.previewPaused(), 3000);
    controller.stopPreview();
    QCOMPARE(controller.previewPaused(), false);
    QVERIFY(controller.previewPath().isEmpty());
    QVERIFY(controller.previewName().isEmpty());
}

void RealtimePreviewTest::invalid_media_reports_a_readable_error() {
    const QString broken = dir_.filePath(QStringLiteral("broken.wav"));
    QFile file(broken);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("this is not a wav file");
    file.close();

    RealtimeController controller;
    controller.togglePreview(broken, QStringLiteral("坏文件"));
    QTRY_VERIFY_WITH_TIMEOUT(
        controller.status().startsWith(QStringLiteral("试听失败")), 8000);
    QVERIFY(!controller.status().contains(QStringLiteral("完成")));
    QCOMPARE(controller.previewing(), false);
    QCOMPARE(controller.previewPaused(), false);
    QVERIFY(controller.previewPath().isEmpty());
    QVERIFY(controller.previewName().isEmpty());
}

void RealtimePreviewTest::monitor_change_updates_the_reconnect_arguments() {
    RealtimeController controller;
    // Simulate the state a running session has: device list loaded and the
    // launch arguments captured at start time without monitoring.
    controller.output_devices_ = QVariantList{
        device_entry(0, QStringLiteral("扬声器")),
        device_entry(3, QStringLiteral("监听耳机")),
    };
    panda::desktop::RealtimeOptions options;
    options.meanvc2_root = QStringLiteral("D:/MeanVC2");
    options.voice_pack = QStringLiteral("D:/voices/a");
    options.input_device = 2;
    options.input_device_name = QStringLiteral("麦克风");
    options.output_device = 0;
    options.output_device_name = QStringLiteral("扬声器");
    options.monitor_device = -1;
    controller.last_options_ = options;
    controller.last_realtime_arguments_ =
        panda::desktop::build_realtime_arguments(options);
    QVERIFY(!controller.last_realtime_arguments_.contains(QStringLiteral("--monitor-device")));

    controller.setMonitorDevice(3);
    const auto& args = controller.last_realtime_arguments_;
    const int monitor_index = args.indexOf(QStringLiteral("--monitor-device"));
    QVERIFY2(monitor_index >= 0, "reconnect arguments must carry the new monitor device");
    QVERIFY(monitor_index + 1 < args.size());
    QCOMPARE(args.at(monitor_index + 1), QStringLiteral("3"));
    const int name_index = args.indexOf(QStringLiteral("--monitor-name-b64"));
    QVERIFY(name_index >= 0);
    QCOMPARE(
        QByteArray::fromBase64(args.at(name_index + 1).toLatin1()),
        QStringLiteral("监听耳机").toUtf8()
    );
    QCOMPARE(controller.last_options_.monitor_device, 3);

    // Turning monitoring off again must drop the flag from the reconnect args.
    controller.setMonitorDevice(-1);
    QVERIFY(!controller.last_realtime_arguments_.contains(QStringLiteral("--monitor-device")));
}

void RealtimePreviewTest::worker_error_line_is_remembered_for_the_exit_status() {
    RealtimeController controller;
    bool log_changed = false;
    controller.consume_log_line(
        QStringLiteral("error: 重新打开音频设备失败：选择了不输出且没有开启监听，变声没有输出设备"),
        log_changed
    );
    QCOMPARE(
        controller.last_worker_error_,
        QStringLiteral("重新打开音频设备失败：选择了不输出且没有开启监听，变声没有输出设备")
    );
    // Ordinary log lines and non-fatal [audio] warnings must not be treated as
    // a fatal reason.
    controller.consume_log_line(QStringLiteral("[audio] 降噪启用失败：x；继续以无降噪运行"), log_changed);
    controller.consume_log_line(QStringLiteral("[panda.ready]"), log_changed);
    QCOMPARE(
        controller.last_worker_error_,
        QStringLiteral("重新打开音频设备失败：选择了不输出且没有开启监听，变声没有输出设备")
    );
}

QTEST_GUILESS_MAIN(RealtimePreviewTest)
#include "realtime_preview_test.moc"
