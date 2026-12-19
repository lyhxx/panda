import QtQuick
import QtQuick.Layouts

// Compact audio controls for the always-visible right console. They used to
// live behind a tab in the modal Settings dialog; now input/output device
// choice, system volume, live levels, denoise and noise gate sit directly on
// the right of the main window. Settings keeps only performance, diagnostics
// and about. All controls remain the same flat white cards / blue accent and
// keep the original bindings to RealtimeController and AppState.
ColumnLayout {
    id: pane

    readonly property bool deviceIsVirtual: AppState.selectedOutputDevice >= 0
        && AppState.deviceIsVirtual(
            realtimeController.outputDevices,
            AppState.selectedOutputDevice
        )
    readonly property bool hasVirtualOutput: AppState.anyVirtualDevice(
        AppState.filteredDevices(realtimeController.outputDevices)
    )
    readonly property string monitorTargetName: {
        const outputs = AppState.filteredDevices(realtimeController.outputDevices)
        const id = AppState.firstDeviceId(outputs,
                                           realtimeController.defaultOutputDevice,
                                           realtimeController.outputDevices)
        const name = AppState.deviceNameOf(realtimeController.outputDevices, id)
        const cut = name.indexOf(" (")
        return cut > 0 ? name.substring(0, cut) : name
    }

    property real systemMicVolume: 80
    property real systemOutputVolume: 50

    spacing: 10

    function setMonitoring(on) {
        if (!on) {
            AppState.selectedMonitorDevice = -1
            return
        }
        AppState.selectedMonitorDevice = AppState.firstDeviceId(
            AppState.filteredDevices(realtimeController.outputDevices),
            realtimeController.defaultOutputDevice,
            realtimeController.outputDevices
        )
    }

    // Mirror the Windows mixer for the chosen endpoints, just like the old
    // Audio tab did when it opened.
    function refreshSystemVolumes() {
        if (AppState.selectedInputDevice >= 0) {
            const mic = realtimeController.deviceVolume(AppState.selectedInputDevice, false)
            if (mic >= 0) {
                systemMicVolume = mic * 100
            }
        }
        if (AppState.selectedOutputDevice >= 0) {
            const out = realtimeController.deviceVolume(AppState.selectedOutputDevice, true)
            if (out >= 0) {
                systemOutputVolume = out * 100
            }
        }
    }

    Component.onCompleted: refreshSystemVolumes()

    Connections {
        target: AppState
        function onSelectedInputDeviceChanged() { pane.refreshSystemVolumes() }
        function onSelectedOutputDeviceChanged() { pane.refreshSystemVolumes() }
    }

    Connections {
        target: realtimeController
        function onDevicesChanged() { pane.refreshSystemVolumes() }
    }

    // ---- Input ---------------------------------------------------------
    Text {
        Layout.fillWidth: true
        visible: realtimeController.deviceError.length > 0
        text: realtimeController.deviceError
        color: Theme.danger
        font.pixelSize: Theme.fontSmall
        font.family: Theme.fontFamily
        wrapMode: Text.WordWrap
    }

    AppCard {
        Layout.fillWidth: true
        padding: 12
        contentSpacing: 7

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Rectangle {
                width: 30
                height: 30
                radius: 15
                color: Theme.accentSoft

                Icon {
                    anchors.centerIn: parent
                    name: "mic"
                    color: Theme.accent
                    implicitWidth: 15
                    implicitHeight: 15
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 0

                Text {
                    text: qsTr("输入")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontBody
                    font.weight: Font.DemiBold
                    font.family: Theme.fontFamily
                }

                Text {
                    Layout.fillWidth: true
                    text: qsTr("选择麦克风；不确定就保持默认")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontCaption
                    font.family: Theme.fontFamily
                    elide: Text.ElideRight
                }
            }

            AppIconButton {
                iconName: "refresh"
                iconSize: 16
                size: 30
                radius: 15
                tooltip: qsTr("刷新设备")
                onClicked: realtimeController.refreshDevices()
            }
        }



        AppComboBox {
            Layout.fillWidth: true
            accessibleName: qsTr("输入设备")
            model: realtimeController.inputDevices.length > 0
                   ? AppState.filteredDevices(realtimeController.inputDevices)
                   : [{
                         "id": -1,
                         "label": realtimeController.deviceError.length > 0
                                  ? qsTr("检测失败，点右侧刷新重试")
                                  : qsTr("正在检测设备…")
                     }]
            textRole: "label"
            valueRole: "id"
            enabled: realtimeController.inputDevices.length > 0
            desiredValue: AppState.selectedInputDevice
            onActivated: {
                AppState.selectedInputDevice = currentValue
                AppState.pendingInputDeviceKey = AppState.deviceKey(
                    realtimeController.inputDevices, currentValue)
            }
        }

        TickMeter {
            Layout.fillWidth: true
            stretch: true
            value: Math.min(realtimeController.inputPeak, 1)
            clipped: realtimeController.inputClipped
        }

        RowLayout {
            Layout.fillWidth: true
            Text {
                text: qsTr("麦克风音量")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSmall
                font.family: Theme.fontFamily
            }
            Item { Layout.fillWidth: true }
            Text {
                text: Math.round(pane.systemMicVolume) + "%"
                color: Theme.textTertiary
                font.pixelSize: Theme.fontSmall
                font.family: Theme.fontFamily
            }
        }

        VolumeSlider {
            Layout.fillWidth: true
            accessibleName: qsTr("麦克风音量")
            systemVolume: true
            gainDb: pane.systemMicVolume
            onGainMoved: {
                pane.systemMicVolume = db
                realtimeController.setDeviceVolume(
                    AppState.selectedInputDevice, false, db / 100
                )
            }
        }
    }

    // ---- Output --------------------------------------------------------
    AppCard {
        Layout.fillWidth: true
        padding: 12
        contentSpacing: 7

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Rectangle {
                width: 30
                height: 30
                radius: 15
                color: Theme.accentSoft

                Icon {
                    anchors.centerIn: parent
                    name: "volume"
                    color: Theme.accent
                    implicitWidth: 15
                    implicitHeight: 15
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 0

                Text {
                    text: qsTr("输出")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontBody
                    font.weight: Font.DemiBold
                    font.family: Theme.fontFamily
                }

                Text {
                    Layout.fillWidth: true
                    text: qsTr("给其它软件的声音；扬声器仅本机可听")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontCaption
                    font.family: Theme.fontFamily
                    elide: Text.ElideRight
                }
            }

            AppIconButton {
                iconName: "refresh"
                iconSize: 16
                size: 30
                radius: 15
                tooltip: qsTr("刷新设备")
                onClicked: realtimeController.refreshDevices()
            }
        }

        AppComboBox {
            Layout.fillWidth: true
            accessibleName: qsTr("输出设备")
            model: [{
                "id": -1,
                "label": realtimeController.outputDevices.length > 0
                         ? qsTr("不输出")
                         : (realtimeController.deviceError.length > 0
                            ? qsTr("检测失败，点右侧刷新重试")
                            : qsTr("正在检测设备…"))
            }].concat(
                AppState.filteredDevices(realtimeController.outputDevices)
            )
            textRole: "label"
            valueRole: "id"
            enabled: realtimeController.outputDevices.length > 0
            desiredValue: AppState.selectedOutputDevice
            onActivated: {
                AppState.selectedOutputDevice = currentValue
                AppState.pendingOutputDeviceKey = AppState.deviceKey(
                    realtimeController.outputDevices, currentValue)
            }
        }

        TickMeter {
            Layout.fillWidth: true
            stretch: true
            value: Math.min(realtimeController.outputPeak, 1)
            clipped: realtimeController.outputClipped
        }

        // No virtual endpoint found: a single compact row, with the tricky
        // install steps in its hover tooltip, instead of squeezing the volume
        // controls below the fold with a tall warning box.
        RowLayout {
            Layout.fillWidth: true
            visible: !pane.hasVirtualOutput
            spacing: 8

            Text {
                Layout.fillWidth: true
                text: qsTr("未检测到虚拟声卡")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSmall
                font.family: Theme.fontFamily
                elide: Text.ElideRight
            }

            AppButton {
                id: vbButton
                iconName: "download"
                text: qsTr("下载 VB-CABLE")
                minHeight: 28
                radius: height / 2
                leftPadding: 10
                rightPadding: 10
                topPadding: 4
                bottomPadding: 4
                tooltip: qsTr("安装 VB-CABLE：解压 → 右键以管理员身份运行 → 重启 → 回来点刷新")
                onClicked: Qt.openUrlExternally("https://www.vb-cable.com/")
            }
        }

        Text {
            Layout.fillWidth: true
            visible: pane.deviceIsVirtual
            text: qsTr("对方软件的麦克风请选 CABLE Output；点「开启变声」后生效。")
            color: Theme.textTertiary
            font.pixelSize: Theme.fontCaption
            font.family: Theme.fontFamily
            wrapMode: Text.WordWrap
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space3
            visible: pane.deviceIsVirtual

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1

                Text {
                    text: qsTr("监听")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSmall
                    font.family: Theme.fontFamily
                }

                Text {
                    Layout.fillWidth: true
                    text: pane.monitorTargetName.length > 0
                          ? qsTr("系统默认输出 · %1").arg(pane.monitorTargetName)
                          : qsTr("用系统默认输出听自己的变声")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontCaption
                    font.family: Theme.fontFamily
                    wrapMode: Text.WordWrap
                }
            }

            AppSwitch {
                Layout.alignment: Qt.AlignVCenter
                accessibleName: qsTr("监听变声")
                checked: AppState.selectedMonitorDevice >= 0
                onToggled: pane.setMonitoring(checked)
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Text {
                text: qsTr("输出音量")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSmall
                font.family: Theme.fontFamily
            }
            Item { Layout.fillWidth: true }
            Text {
                text: Math.round(pane.systemOutputVolume) + "%"
                color: Theme.textTertiary
                font.pixelSize: Theme.fontSmall
                font.family: Theme.fontFamily
            }
        }

        VolumeSlider {
            Layout.fillWidth: true
            accessibleName: qsTr("输出音量")
            systemVolume: true
            gainDb: pane.systemOutputVolume
            onGainMoved: {
                pane.systemOutputVolume = db
                realtimeController.setDeviceVolume(
                    AppState.selectedOutputDevice, true, db / 100
                )
            }
        }
    }

    // A hairline plus extra breathing room separates the device block from
    // sound processing, so the initial view ends cleanly after 输出音量 instead
    // of slicing the next card's heading at the bottom edge. The persistent
    // slim scrollbar signals there is more below.
    Rectangle {
        Layout.fillWidth: true
        Layout.topMargin: 4
        Layout.bottomMargin: 4
        implicitHeight: 1
        color: Theme.flatBorder
    }

    // ---- Sound processing ----------------------------------------------
    AppCard {
        Layout.fillWidth: true
        padding: 12
        contentSpacing: 8

        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Rectangle {
                width: 30
                height: 30
                radius: 15
                color: Theme.accentSoft

                Icon {
                    anchors.centerIn: parent
                    name: "waveform"
                    color: Theme.accent
                    implicitWidth: 15
                    implicitHeight: 15
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 0

                Text {
                    text: qsTr("声音处理")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontBody
                    font.weight: Font.DemiBold
                    font.family: Theme.fontFamily
                }

                Text {
                    text: qsTr("默认关闭，需要时再开启")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontCaption
                    font.family: Theme.fontFamily
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2

                Text {
                    text: qsTr("降噪")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSmall
                    font.family: Theme.fontFamily
                }

                Text {
                    Layout.fillWidth: true
                    text: qsTr("抑制键盘、风扇噪声；增加约 20 ms 延迟。")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontCaption
                    font.family: Theme.fontFamily
                    wrapMode: Text.WordWrap
                }
            }

            AppSwitch {
                Layout.alignment: Qt.AlignVCenter
                accessibleName: qsTr("降噪")
                checked: realtimeController.denoise
                onToggled: realtimeController.denoise = checked
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: realtimeController.denoise
            spacing: 8

            Text {
                text: qsTr("降噪强度")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSmall
                font.family: Theme.fontFamily
            }

            Item { Layout.fillWidth: true }

            AppComboBox {
                Layout.preferredWidth: 116
                accessibleName: qsTr("降噪强度")
                model: [
                    { "label": qsTr("强"), "value": "strong" },
                    { "label": qsTr("标准"), "value": "balanced" },
                    { "label": qsTr("轻"), "value": "gentle" }
                ]
                textRole: "label"
                valueRole: "value"
                desiredValue: realtimeController.denoiseLevel
                onActivated: realtimeController.denoiseLevel = currentValue
            }
        }

        Rectangle {
            Layout.fillWidth: true
            height: 1
            color: Theme.flatBorder
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2

                Text {
                    text: qsTr("静音门")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSmall
                    font.family: Theme.fontFamily
                }

                Text {
                    Layout.fillWidth: true
                    text: qsTr("不说话时挡掉低于阈值的背景声。")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontCaption
                    font.family: Theme.fontFamily
                    wrapMode: Text.WordWrap
                }
            }

            AppSwitch {
                Layout.alignment: Qt.AlignVCenter
                accessibleName: qsTr("静音门")
                checked: realtimeController.noiseGateEnabled
                onToggled: realtimeController.noiseGateEnabled = checked
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            visible: realtimeController.noiseGateEnabled
            spacing: 2

            Text {
                text: qsTr("静音门阈值")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSmall
                font.family: Theme.fontFamily
            }

            VolumeSlider {
                Layout.fillWidth: true
                accessibleName: qsTr("静音门阈值")
                percentage: false
                minDb: -90
                maxDb: -10
                gainDb: realtimeController.noiseGateDb
                onGainMoved: realtimeController.noiseGateDb = db
            }
        }
    }
}
