import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Application shell: a frameless liquid-glass window with a top navigation bar,
// a stacked page area and a floating control bar.
ApplicationWindow {
    id: root

    width: 1180
    height: 780
    minimumWidth: 960
    minimumHeight: 640
    visible: true
    title: productName
    // Opaque surface: Windows 11 DWM rounds the native top-level HWND. We no
    // longer use per-pixel-alpha rounded QML masks (those layered textures left
    // stale/black shards and fringes at the corners while dragging).
    color: Theme.window
    // Qt.FramelessWindowHint alone leaves the style without WS_MINIMIZEBOX,
    // so Windows refuses to minimize the window from the taskbar (the
    // title-bar button still worked because it calls showMinimized() itself).
    // The hint only sets the style bit -- it does not draw a system frame.
    flags: Qt.Window | Qt.FramelessWindowHint | Qt.WindowMinimizeButtonHint

    property int lastMonitorDevice: -1
    // Set only while onDevicesChanged re-homes the selection from a fresh
    // payload. The assignments there fire the AppState change handlers, and
    // the monitor key write-back must not run for a rescan-driven value --
    // see onSelectedMonitorDeviceChanged.
    property bool resolvingDevices: false

    // The worker reports progress at real stage boundaries, so its number
    // arrives in steps (20 -> 30 -> 59 -> 80). Ease the displayed value
    // toward it so the text counts up continuously instead of jumping. A new
    // load resets the real value to zero, and snapping there beats animating
    // a restart backwards through every percentage it just showed.
    property real shownProgress: 0
    property bool easingProgress: false
    Behavior on shownProgress {
        enabled: root.easingProgress
        NumberAnimation {
            duration: 700
            easing.type: Easing.OutCubic
        }
    }
    Connections {
        target: realtimeController
        function onStartupProgressChanged() {
            var v = realtimeController.startupProgress
            root.easingProgress = v > root.shownProgress
            root.shownProgress = v
        }
    }

    readonly property string selectedPackName: AppState.selectedPack.length > 0
        ? (packListModel.displayNameForFolder(AppState.selectedPack)
           || AppState.selectedPack.replace(/\\/g, "/").split("/").pop())
        : qsTr("未选择音色")

    // Short device labels for the flat live console. Full names stay in the
    // Settings device pickers; here "麦克风阵列"/"耳机" is enough at a glance.
    function shortDeviceName(name) {
        const cut = name.indexOf(" (")
        return cut > 0 ? name.substring(0, cut) : name
    }

    readonly property string inputDeviceLabel: {
        const raw = AppState.deviceNameOf(realtimeController.inputDevices,
                                          AppState.selectedInputDevice)
        if (raw.length > 0) {
            return root.shortDeviceName(raw)
        }
        return realtimeController.inputDevices.length > 0
                ? qsTr("未选择输入") : qsTr("正在检测设备…")
    }

    readonly property string outputDeviceLabel: {
        const raw = AppState.deviceNameOf(realtimeController.outputDevices,
                                          AppState.selectedOutputDevice)
        if (raw.length > 0) {
            return root.shortDeviceName(raw)
        }
        return realtimeController.outputDevices.length > 0
                ? qsTr("不输出") : qsTr("正在检测设备…")
    }

    readonly property bool monitorOn: AppState.selectedMonitorDevice >= 0
    readonly property bool outputIsVirtual: AppState.selectedOutputDevice >= 0
        && AppState.deviceIsVirtual(realtimeController.outputDevices,
                                    AppState.selectedOutputDevice)

    // ---- Compact runtime status (pinned above the primary action) --------
    readonly property bool realtimeBusy: realtimeController.running
        && !realtimeController.ready
    readonly property bool realtimeReconnecting: realtimeController.reconnectAttempts > 0
        && (realtimeController.status.indexOf("重连") >= 0
            || realtimeController.status.indexOf("异常") >= 0)
    // The pinned status card is for actionable feedback only: startup progress,
    // reconnect, live stats, failures, or a stopped-realtime reason. Idle standby
    // and normal preview messages (正在试听音色/已暂停试听/试听完成) are hidden;
    // errors such as "试听失败：…" / "参考音频不存在" still surface because they
    // are returned by realtimeController.status and marked by runtimeStatusError.
    readonly property bool runtimeStatusVisible: realtimeController.running
        || root.realtimeBusy
        || root.realtimeReconnecting
        || realtimeController.reconnectAttempts > 0
        || root.runtimeStatusText.indexOf(qsTr("实时变声已停止")) >= 0
        || root.runtimeStatusError

    readonly property bool runtimeStatsVisible: realtimeController.running
        && realtimeController.ready && realtimeController.hasStats
    readonly property string runtimeStatusText: realtimeController.status.length > 0
        ? realtimeController.status
        : (root.realtimeBusy ? qsTr("正在启动实时变声")
           : (realtimeController.running ? qsTr("实时变声运行中") : qsTr("待机")))

    function statusIsError(text) {
        if (!text || text.length === 0) {
            return false
        }
        const markers = ["失败", "不存在", "缺少", "未配置", "请先", "无处输出",
                         "已停止自动重连", "无法", "错误", "无效", "未找到", "不可用"]
        for (let i = 0; i < markers.length; ++i) {
            if (text.indexOf(markers[i]) >= 0) {
                return true
            }
        }
        return false
    }

    readonly property bool runtimeStatusError: root.statusIsError(root.runtimeStatusText)
    readonly property bool runtimeStatusWarning: !root.runtimeStatusError
        && root.realtimeReconnecting
    readonly property color runtimeStatusTone: {
        if (root.runtimeStatusError) {
            return Theme.danger
        }
        if (root.runtimeStatusWarning) {
            return Theme.warning
        }
        if (root.realtimeBusy || realtimeController.running
                || root.runtimeStatusText.indexOf("正在") >= 0
                || root.runtimeStatusText.indexOf("试听") >= 0) {
            return Theme.accent
        }
        if (root.runtimeStatusText.indexOf("完成") >= 0) {
            return Theme.success
        }
        if (root.runtimeStatusText.indexOf("已停止") >= 0) {
            return Theme.textTertiary
        }
        return Theme.textSecondary
    }
    readonly property bool runtimeLatencyHigh: realtimeController.latencyMs >= 80
    readonly property string runtimeStabilityText: realtimeController.overrun
        ? qsTr("过载") : qsTr("稳定")

    function monitorDeviceName() {
        const id = AppState.selectedMonitorDevice
        if (id < 0) {
            return ""
        }
        const list = realtimeController.outputDevices
        for (let i = 0; i < list.length; ++i) {
            if (list[i].id === id) {
                return list[i].deviceName
            }
        }
        return ""
    }

    Binding {
        target: Theme
        property: "dark"
        value: themeManager.dark
    }

    function applySettings() {
        const saved = sessionStore.load()
        if (packListModel.containsFolder(saved.voicePack)) {
            AppState.selectedPack = saved.voicePack
        }
        AppState.selectedModel = saved.model
        AppState.selectedCompute = saved.compute
        AppState.selectedInputDevice = saved.inputDevice
        AppState.selectedOutputDevice = saved.outputDevice
        AppState.selectedMonitorDevice = saved.monitorDevice
        AppState.pendingInputDeviceKey = saved.inputDeviceKey
        AppState.pendingOutputDeviceKey = saved.outputDeviceKey
        AppState.pendingMonitorDeviceKey = saved.monitorDeviceKey
        realtimeController.monitorDevice = saved.monitorDevice
        realtimeController.prefillChunks = saved.prefillChunks
        realtimeController.maxBacklogChunks = saved.maxBacklogChunks
        realtimeController.noiseGateEnabled = saved.noiseGateEnabled
        realtimeController.noiseGateDb = saved.noiseGateDb
        realtimeController.inputGainDb = saved.inputGainDb
        realtimeController.outputGainDb = saved.outputGainDb
        realtimeController.monitorGainDb = saved.monitorGainDb
        realtimeController.denoise = saved.denoise
        realtimeController.denoiseLevel = saved.denoiseLevel
        // A fresh install (or a save pointing at a removed pack) still needs a
        // valid voice selected. A still-existing saved choice is kept; only a
        // missing/empty selection falls back to the first available pack.
        AppState.reconcilePackSelection(packListModel)
        if (AppState.selectedPack.length === 0 && packListModel.count > 0) {
            const firstPack = packListModel.firstFolder()
            if (firstPack.length > 0) {
                AppState.selectedPack = firstPack
            }
        }
    }

    // The pending key is the last CONFIRMED identity of a device, so it wins
    // over re-deriving a key from the live selection: with the device
    // unplugged the selection has already fallen back, and storing that
    // fallback would forget the real choice on the next launch. The id saved
    // beside the key is the one the key resolves to (-1 while the device is
    // absent) -- a live fallback id next to a missing device's key would let
    // the next launch re-adopt the fallback and overwrite the key right in
    // onDevicesChanged, undoing the retention guards.
    function persistedDevice(devices, selectedDevice, pendingKey) {
        if (pendingKey.length > 0) {
            return {
                id: AppState.resolveDeviceId(
                    AppState.filteredDevices(devices), pendingKey),
                key: pendingKey
            }
        }
        return {
            id: selectedDevice,
            key: AppState.deviceKey(devices, selectedDevice)
        }
    }

    function persistSettings() {
        const input = persistedDevice(
            realtimeController.inputDevices,
            AppState.selectedInputDevice,
            AppState.pendingInputDeviceKey
        )
        const output = persistedDevice(
            realtimeController.outputDevices,
            AppState.selectedOutputDevice,
            AppState.pendingOutputDeviceKey
        )
        const monitor = persistedDevice(
            realtimeController.outputDevices,
            AppState.selectedMonitorDevice,
            AppState.pendingMonitorDeviceKey
        )
        sessionStore.save({
            "voicePack": AppState.selectedPack,
            "model": AppState.selectedModel,
            "compute": AppState.selectedCompute,
            "inputDevice": input.id,
            "inputDeviceKey": input.key,
            "outputDevice": output.id,
            "outputDeviceKey": output.key,
            "monitorDevice": monitor.id,
            "monitorDeviceKey": monitor.key,
            "prefillChunks": realtimeController.prefillChunks,
            "maxBacklogChunks": realtimeController.maxBacklogChunks,
            "noiseGateEnabled": realtimeController.noiseGateEnabled,
            "noiseGateDb": realtimeController.noiseGateDb,
            "inputGainDb": realtimeController.inputGainDb,
            "outputGainDb": realtimeController.outputGainDb,
            "monitorGainDb": realtimeController.monitorGainDb,
            "denoise": realtimeController.denoise,
            "denoiseLevel": realtimeController.denoiseLevel
        })
    }

    function toggleRealtime() {
        if (realtimeController.running) {
            realtimeController.stop()
            return
        }
        // Do not leave the reference录音 audition playing behind a live session:
        // once conversion starts the card's preview button is disabled.
        realtimeController.stopPreview()
        realtimeController.startRealtime(
            AppState.selectedPack,
            AppState.selectedModel,
            AppState.selectedCompute,
            AppState.selectedInputDevice,
            AppState.selectedOutputDevice
        )
    }

    function toggleMonitor() {
        if (AppState.selectedMonitorDevice >= 0) {
            root.lastMonitorDevice = AppState.selectedMonitorDevice
            AppState.selectedMonitorDevice = -1
            return
        }
        const outputs = AppState.filteredDevices(realtimeController.outputDevices)
        const fallback = AppState.firstDeviceId(
            outputs, realtimeController.defaultOutputDevice,
            realtimeController.outputDevices
        )
        AppState.selectedMonitorDevice = root.lastMonitorDevice >= 0
            ? root.lastMonitorDevice
            : fallback
    }

    // Audio controls (and their input meter) now live on the right of the main
    // window, so feed the microphone while the window is actually on screen
    // and idle. Stop as soon as a conversion starts or the window is minimized.
    function syncMicMonitor() {
        const watching = root.visible
                         && root.visibility !== Window.Minimized
                         && !realtimeController.running
                         && AppState.selectedInputDevice >= 0
        if (watching) {
            realtimeController.startMicMonitor(AppState.selectedInputDevice)
        } else {
            realtimeController.stopMicMonitor()
        }
    }

    function pushLiveDevices() {
        if (realtimeController.running) {
            realtimeController.updateLiveDevices(
                AppState.selectedInputDevice,
                AppState.selectedOutputDevice
            )
        }
    }

    Component.onCompleted: {
        applySettings()
        realtimeController.refreshDevices()
        syncMicMonitor()
    }

    onVisibilityChanged: root.syncMicMonitor()

    onClosing: {
        persistSettings()
        realtimeController.stopMicMonitor()
        // Quitting: no drain. A worker that outlived the window would keep the
        // microphone open, and the next start would fail with "device busy".
        realtimeController.stopNow()
    }

    Connections {
        target: realtimeController

        function onDevicesChanged() {
            // Only WASAPI devices are selectable, so resolve against that list
            // and normalise anything that cannot be shown. An empty list means
            // the enumeration has not arrived (or found nothing) -- there is
            // nothing to resolve against, so the pending keys are kept for the
            // next payload and the current selection is left untouched;
            // consuming them here is what lost an explicit choice to whatever
            // the fallback device happened to be.
            //
            // A key that resolves to a live device is the stable identity of
            // that device, so it is written back after a confirmed match and
            // kept otherwise: only a confirmed identity updates it, never the
            // fallback, or a temporarily missing cable would be forgotten on
            // the very rescan that should recover it.
            root.resolvingDevices = true
            const inputs = AppState.filteredDevices(realtimeController.inputDevices)
            const outputs = AppState.filteredDevices(realtimeController.outputDevices)

            if (inputs.length > 0) {
                let inputId = AppState.resolveDeviceId(inputs, AppState.pendingInputDeviceKey)
                if (inputId < 0 && AppState.containsDevice(inputs, AppState.selectedInputDevice)) {
                    inputId = AppState.selectedInputDevice
                }
                AppState.selectedInputDevice = inputId >= 0
                    ? inputId
                    : AppState.firstDeviceId(inputs, realtimeController.defaultInputDevice,
                                             realtimeController.inputDevices)
                if (inputId >= 0) {
                    AppState.pendingInputDeviceKey = AppState.deviceKey(
                        realtimeController.inputDevices, inputId)
                }
            }

            if (outputs.length > 0) {
                const outputExplicitNone = AppState.pendingOutputDeviceKey === "none"
                let outputId = AppState.resolveDeviceId(outputs, AppState.pendingOutputDeviceKey)
                if (outputExplicitNone) {
                    outputId = -1
                } else if (outputId < 0 && AppState.containsDevice(outputs, AppState.selectedOutputDevice)) {
                    outputId = AppState.selectedOutputDevice
                }
                AppState.selectedOutputDevice = outputId >= 0
                    ? outputId
                    : (outputExplicitNone
                       ? -1
                       : AppState.firstDeviceId(outputs, realtimeController.defaultOutputDevice,
                                                realtimeController.outputDevices))
                if (outputId >= 0) {
                    AppState.pendingOutputDeviceKey = AppState.deviceKey(
                        realtimeController.outputDevices, outputId)
                }

                const monitorExplicitNone = AppState.pendingMonitorDeviceKey === "none"
                let monitorId = AppState.resolveDeviceId(outputs, AppState.pendingMonitorDeviceKey)
                if (monitorExplicitNone) {
                    monitorId = -1
                } else if (monitorId < 0 && AppState.containsDevice(outputs, AppState.selectedMonitorDevice)) {
                    monitorId = AppState.selectedMonitorDevice
                }
                AppState.selectedMonitorDevice = monitorId
                if (monitorId >= 0) {
                    AppState.pendingMonitorDeviceKey = AppState.deviceKey(
                        realtimeController.outputDevices, monitorId)
                    root.lastMonitorDevice = monitorId
                }
            }

            root.resolvingDevices = false
            root.syncMicMonitor()
        }

        function onRunningChanged() {
            root.syncMicMonitor()
        }
    }

    Connections {
        target: packListModel

        // The library is shared with the file manager: a folder deleted out
        // there removes a row here, possibly the one being played. Re-home the
        // selection the moment the rescan lands.
        function onPacksChanged() {
            AppState.reconcilePackSelection(packListModel)
        }
    }

    Connections {
        target: AppState

        function onSelectedPackChanged() {
            // The speaker embedding is baked in at startup, so switching the
            // voice needs a reload; do it automatically if we are running.
            if (realtimeController.running) {
                realtimeController.loadVoicePack(AppState.selectedPack)
            }
        }
        function onSelectedInputDeviceChanged() {
            root.syncMicMonitor()
            root.pushLiveDevices()
        }
        function onSelectedOutputDeviceChanged() {
            // Monitoring only applies to a virtual output; clear it when the
            // user picks a device they can already hear.
            if (AppState.selectedMonitorDevice >= 0
                    && !AppState.deviceIsVirtual(
                        realtimeController.outputDevices,
                        AppState.selectedOutputDevice
                    )) {
                AppState.selectedMonitorDevice = -1
            }
            root.pushLiveDevices()
        }
        // Monitoring has a single source of truth: the selected monitor device.
        // Selecting a device turns monitoring on; "不监听" turns it off.
        function onSelectedMonitorDeviceChanged() {
            realtimeController.monitorDevice = AppState.selectedMonitorDevice
            if (root.resolvingDevices) {
                // A rescan re-homes the selection: onDevicesChanged writes
                // the key itself when the device resolved, and a device that
                // is temporarily missing must not overwrite its identity
                // with "none" -- the key is exactly what recovers it on the
                // next payload.
                return
            }
            // The key follows the choice (including the explicit "none" a -1
            // resolves to), so a later rescan does not resurrect a monitor
            // device the user turned off.
            AppState.pendingMonitorDeviceKey = AppState.deviceKey(
                realtimeController.outputDevices,
                AppState.selectedMonitorDevice
            )
        }
    }

    // ---- Window frame ----------------------------------------------------
    // Flat UI pass: the approved blue/pink/green moving backdrop remains the
    // only atmosphere. Foreground is calm flat white cards with thin cool
    // borders and rounded corners -- no gradients, glass sheen or heavy shadow.
    Rectangle {
        id: windowFrame
        anchors.fill: parent
        radius: 0
        color: Theme.window
        clip: true

        // The approved moving backdrop fills the whole window. Native Windows
        // 11 DWM rounds the top-level window; no custom rounded QML layer mask
        // is stacked here anymore, so there is no stale blue/black corner
        // residue or jagged/aliased fringe when the window is dragged.
        GlassBackground {
            anchors.fill: parent
            ambientRunning: root.visible && root.visibility !== Window.Minimized
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // ---- Top bar -------------------------------------------------
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: 68

                MouseArea {
                    anchors.fill: parent
                    onPressed: root.startSystemMove()
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 24
                    anchors.rightMargin: 16
                    spacing: 10

                    Image {
                        source: "qrc:/assets/logo.png"
                        sourceSize.width: 64
                        sourceSize.height: 64
                        Layout.preferredWidth: 36
                        Layout.preferredHeight: 36
                        Layout.alignment: Qt.AlignVCenter
                        smooth: true
                        mipmap: true
                    }

                    Text {
                        text: productName
                        color: Theme.textPrimary
                        font.pixelSize: 19
                        font.weight: Font.DemiBold
                        font.family: Theme.fontFamily
                        Layout.alignment: Qt.AlignVCenter
                    }

                    Rectangle {
                        Layout.alignment: Qt.AlignVCenter
                        implicitHeight: 24
                        implicitWidth: versionLabel.implicitWidth + 16
                        radius: height / 2
                        color: Theme.flatButton
                        border.width: 1
                        border.color: Theme.flatBorder

                        Text {
                            id: versionLabel
                            anchors.centerIn: parent
                            text: "v" + Qt.application.version
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fontCaption
                            font.family: Theme.fontFamily
                        }
                    }

                    Item { Layout.fillWidth: true }

                    SegmentedControl {
                        Layout.alignment: Qt.AlignVCenter
                        options: [
                            { "value": "system", "icon": "monitor", "tooltip": qsTr("跟随系统") },
                            { "value": "light", "icon": "sun", "tooltip": qsTr("浅色") },
                            { "value": "dark", "icon": "moon", "tooltip": qsTr("深色") }
                        ]
                        currentValue: themeManager.mode
                        onActivated: themeManager.mode = value
                    }

                    AppIconButton {
                        iconName: "minus"
                        iconSize: 16
                        size: 34
                        radius: 17
                        tooltip: qsTr("最小化")
                        onClicked: root.showMinimized()
                    }

                    AppIconButton {
                        iconName: "x"
                        iconSize: 16
                        size: 34
                        radius: 17
                        danger: true
                        tooltip: qsTr("关闭")
                        onClicked: root.close()
                    }
                }
            }

            // ---- Main area: scalable voice library + flat live console -----
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.leftMargin: 24
                Layout.rightMargin: 24
                Layout.topMargin: 2
                Layout.bottomMargin: 22
                spacing: 18

                VoiceLibraryPage {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumWidth: 0
                }

                Rectangle {
                    id: controlPanel
                    Layout.fillHeight: true
                    Layout.preferredWidth: 368
                    Layout.minimumWidth: 344
                    Layout.maximumWidth: 384
                    radius: Theme.radiusWindow
                    color: Theme.panel
                    border.width: realtimeController.running ? 1.5 : 1
                    border.color: realtimeController.running ? Theme.accent : Theme.flatBorder

                    Behavior on border.color {
                        ColorAnimation { duration: Theme.durNormal; easing.type: Theme.easing }
                    }

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        anchors.topMargin: 14
                        anchors.bottomMargin: 12
                        spacing: 8

                        // ---- Audio settings header / live state ----------
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Text {
                                text: qsTr("音频设置")
                                color: Theme.textPrimary
                                font.pixelSize: 20
                                font.weight: Font.DemiBold
                                font.family: Theme.fontFamily
                            }

                            Item { Layout.fillWidth: true }

                            // Header pill only while realtime is starting/running;
                            // no idle "待机" chip is needed.
                            Rectangle {
                                visible: realtimeController.running
                                implicitHeight: 26
                                implicitWidth: stateRow.implicitWidth + 20
                                radius: height / 2
                                color: realtimeController.running ? Theme.accentSoft : Theme.flatButton
                                border.width: 1
                                border.color: realtimeController.running ? "transparent" : Theme.flatBorder

                                Row {
                                    id: stateRow
                                    anchors.centerIn: parent
                                    spacing: 6

                                    Rectangle {
                                        width: 7
                                        height: 7
                                        radius: 3.5
                                        anchors.verticalCenter: parent.verticalCenter
                                        color: realtimeController.running ? Theme.accent : Theme.textTertiary
                                    }

                                    Text {
                                        text: realtimeController.ready
                                              ? qsTr("正在变声") : qsTr("正在准备")
                                        color: realtimeController.running ? Theme.accent : Theme.textSecondary
                                        font.pixelSize: Theme.fontSmall
                                        font.family: Theme.fontFamily
                                    }
                                }
                            }
                        }

                        // Scrollable audio controls. The selected voice is already
                        // shown by the blue selection in the library on the left,
                        // so the right console starts directly with audio controls.
                        Item {
                            Layout.fillWidth: true
                            Layout.fillHeight: true

                            AppScrollView {
                                id: audioScroll
                                anchors.fill: parent
                                contentWidth: availableWidth
                                clip: true

                                ColumnLayout {
                                    width: Math.max(0, audioScroll.availableWidth - 12)
                                    spacing: Theme.space3

                                    AudioSettingsPanel {
                                        Layout.fillWidth: true
                                    }

                                    Item { Layout.preferredHeight: 2 }
                                }
                            }

                            // Slim standalone scroll indicator. The app's
                            // shared AppScrollBar only shows on hover (the
                            // Settings sheet relies on that); this pane has
                            // more controls below the fold, so show a quiet
                            // persistent thumb without touching the shared
                            // component. It is visual only; wheel/touchpad
                            // scrolling is handled by the ScrollView.
                            Rectangle {
                                readonly property real maxY: Math.max(1, audioScroll.contentHeight - audioScroll.height)
                                readonly property real thumbHeight: Math.max(
                                    26, audioScroll.height * audioScroll.height
                                        / Math.max(audioScroll.contentHeight, audioScroll.height, 1)
                                )
                                readonly property real track: Math.max(0, audioScroll.height - thumbHeight)
                                readonly property real progress: {
                                    const flick = audioScroll.contentItem
                                    const cy = flick && flick.contentY !== undefined ? flick.contentY : 0
                                    return Math.max(0, Math.min(1, cy / maxY))
                                }

                                visible: audioScroll.contentHeight > audioScroll.height + 2
                                x: parent.width - 5
                                y: Math.max(0, Math.min(track, progress * track))
                                width: 4
                                height: thumbHeight
                                radius: 2
                                color: Theme.textTertiary
                                opacity: 0.55
                                z: 20
                            }
                        }

                        // ---- Compact persistent runtime status ----------
                        // Pinned above the primary action so start-up errors,
                        // progress, reconnects and live latency stay readable
                        // without scrolling the audio controls away.
                        Rectangle {
                            id: runtimeStatus
                            visible: root.runtimeStatusVisible
                            Layout.fillWidth: true
                            Layout.preferredHeight: visible ? statusColumn.implicitHeight + 16 : 0
                            radius: Theme.radiusControl
                            color: Theme.inset
                            border.width: 1
                            border.color: root.runtimeStatusError
                                          ? Qt.rgba(Theme.danger.r, Theme.danger.g, Theme.danger.b, 0.45)
                                          : (root.runtimeStatusWarning
                                             ? Qt.rgba(Theme.warning.r, Theme.warning.g, Theme.warning.b, 0.40)
                                             : Theme.flatBorder)

                            Behavior on border.color {
                                ColorAnimation { duration: Theme.durFast }
                            }

                            ColumnLayout {
                                id: statusColumn
                                x: 10
                                y: 8
                                width: parent.width - 20
                                spacing: 6

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 7

                                    Rectangle {
                                        Layout.alignment: Qt.AlignTop
                                        Layout.topMargin: 4
                                        width: 7
                                        height: 7
                                        radius: 3.5
                                        color: root.runtimeStatusTone
                                        Behavior on color {
                                            ColorAnimation { duration: Theme.durFast }
                                        }
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        text: root.runtimeStatusText
                                        color: root.runtimeStatusTone
                                        font.pixelSize: Theme.fontSmall
                                        font.family: Theme.fontFamily
                                        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                                        maximumLineCount: 2
                                        elide: Text.ElideRight
                                        lineHeight: 1.1
                                    }

                                    Text {
                                        visible: root.realtimeBusy
                                        Layout.alignment: Qt.AlignTop
                                        text: Math.round(Math.max(0, Math.min(100, root.shownProgress))) + "%"
                                        color: Theme.accent
                                        font.pixelSize: Theme.fontSmall
                                        font.weight: Font.DemiBold
                                        font.family: Theme.fontFamily
                                    }
                                }

                                Rectangle {
                                    visible: root.realtimeBusy
                                    Layout.fillWidth: true
                                    implicitHeight: 3
                                    radius: 1.5
                                    color: Theme.dark ? "#33FFFFFF" : "#1A000000"

                                    Rectangle {
                                        width: parent.width * Math.max(0, Math.min(1, root.shownProgress / 100))
                                        height: parent.height
                                        radius: parent.radius
                                        color: Theme.accent
                                        Behavior on width {
                                            NumberAnimation { duration: 160; easing.type: Easing.OutCubic }
                                        }
                                    }
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 6
                                    visible: root.runtimeStatsVisible || root.realtimeReconnecting

                                    StatusPill {
                                        visible: root.runtimeStatsVisible
                                        text: qsTr("延迟 %1 ms").arg(Math.round(realtimeController.latencyMs))
                                        tone: root.runtimeLatencyHigh ? Theme.warning : Theme.accent
                                    }

                                    StatusPill {
                                        visible: root.runtimeStatsVisible
                                        text: root.runtimeStabilityText
                                        tone: realtimeController.overrun ? Theme.danger : Theme.success
                                    }

                                    StatusPill {
                                        visible: root.runtimeStatsVisible
                                        text: root.monitorOn ? qsTr("监听中") : qsTr("未监听")
                                        tone: root.monitorOn ? Theme.success : Theme.textTertiary
                                    }

                                    StatusPill {
                                        visible: root.realtimeReconnecting
                                        text: qsTr("重连中 %1/3").arg(realtimeController.reconnectAttempts)
                                        tone: Theme.warning
                                    }

                                    Item { Layout.fillWidth: true }
                                }
                            }
                        }

                        // ---- Primary action (always pinned, never scrolled) --
                        PowerToggle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 52
                            Layout.alignment: Qt.AlignHCenter
                            on: realtimeController.running
                            busy: realtimeController.running && !realtimeController.ready
                            icon: "mic"
                            onToggled: root.toggleRealtime()
                        }

                        AppButton {
                            Layout.fillWidth: true
                            minHeight: 36
                            radius: height / 2
                            iconName: "sliders"
                            text: qsTr("常规设置")
                            onClicked: {
                                AppState.settingsTab = "general"
                                AppState.settingsOpen = true
                            }
                        }
                    }
                }
            }
        }

    }

    // Settings is a root-level popup (not clipped inside windowFrame) and was
    // unintentionally dropped in the earlier Main rewrite; restored here so
    // both the console button/route card and any other opener work again.
    AppSettingsDialog { }

    // ---- Frameless resize handles ---------------------------------------
    MouseArea {
        z: 1000
        width: 6
        height: parent.height
        anchors.left: parent.left
        cursorShape: Qt.SizeHorCursor
        onPressed: root.startSystemResize(Qt.LeftEdge)
    }
    MouseArea {
        z: 1000
        width: 6
        height: parent.height
        anchors.right: parent.right
        cursorShape: Qt.SizeHorCursor
        onPressed: root.startSystemResize(Qt.RightEdge)
    }
    MouseArea {
        z: 1000
        height: 6
        width: parent.width
        anchors.top: parent.top
        cursorShape: Qt.SizeVerCursor
        onPressed: root.startSystemResize(Qt.TopEdge)
    }
    MouseArea {
        z: 1000
        height: 6
        width: parent.width
        anchors.bottom: parent.bottom
        cursorShape: Qt.SizeVerCursor
        onPressed: root.startSystemResize(Qt.BottomEdge)
    }
    MouseArea {
        z: 1001
        width: 14
        height: 14
        anchors.left: parent.left
        anchors.top: parent.top
        cursorShape: Qt.SizeFDiagCursor
        onPressed: root.startSystemResize(Qt.LeftEdge | Qt.TopEdge)
    }
    MouseArea {
        z: 1001
        width: 14
        height: 14
        anchors.right: parent.right
        anchors.top: parent.top
        cursorShape: Qt.SizeBDiagCursor
        onPressed: root.startSystemResize(Qt.RightEdge | Qt.TopEdge)
    }
    MouseArea {
        z: 1001
        width: 14
        height: 14
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        cursorShape: Qt.SizeBDiagCursor
        onPressed: root.startSystemResize(Qt.LeftEdge | Qt.BottomEdge)
    }
    MouseArea {
        z: 1001
        width: 14
        height: 14
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        cursorShape: Qt.SizeFDiagCursor
        onPressed: root.startSystemResize(Qt.RightEdge | Qt.BottomEdge)
    }
}
