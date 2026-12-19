import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// General settings modal: audio controls now live in the always-visible right
// console on the main window, so this dialog is a compact flat sheet with only
// performance, diagnostics and about. Same surface / border / blue pill family
// as the main window.
Popup {
    id: dialog

    modal: true
    focus: true
    visible: AppState.settingsOpen
    anchors.centerIn: Overlay.overlay
    width: Math.min(parent ? parent.width - 72 : 720, 720)
    height: Math.min(parent ? parent.height - 64 : 560, 560)
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onClosed: AppState.settingsOpen = false

    Overlay.modal: Rectangle { color: Theme.scrim }

    background: GlassSheet {
        radius: Theme.radiusWindow
    }

    contentItem: ColumnLayout {
        spacing: 0

        // Header -----------------------------------------------------------
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 84

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 26
                anchors.rightMargin: 16
                spacing: 12

                Rectangle {
                    Layout.alignment: Qt.AlignVCenter
                    width: 44
                    height: 44
                    radius: 16
                    color: Theme.accentSoft
                    border.width: 1
                    border.color: Theme.flatBorder

                    Image {
                        anchors.centerIn: parent
                        source: "qrc:/assets/logo.png"
                        sourceSize.width: 52
                        sourceSize.height: 52
                        width: 34
                        height: 34
                        smooth: true
                        mipmap: true
                    }
                }

                ColumnLayout {
                    Layout.alignment: Qt.AlignVCenter
                    spacing: 2

                    Text {
                        text: qsTr("常规设置")
                        color: Theme.textPrimary
                        font.pixelSize: 22
                        font.weight: Font.DemiBold
                        font.family: Theme.fontFamily
                    }

                    Text {
                        text: qsTr("性能、诊断与关于")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSmall
                        font.family: Theme.fontFamily
                    }
                }

                Item { Layout.fillWidth: true }

                AppIconButton {
                    Layout.alignment: Qt.AlignVCenter
                    iconName: "x"
                    iconSize: 16
                    size: 36
                    radius: 18
                    tooltip: qsTr("关闭")
                    onClicked: AppState.settingsOpen = false
                }
            }

            Rectangle {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: 26
                anchors.rightMargin: 26
                height: 1
                color: Theme.flatBorder
            }
        }

        // ---- General -----------------------------------------------------
        AppScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.topMargin: Theme.space4
            contentWidth: availableWidth

            ColumnLayout {
                width: parent.width - Theme.space6 * 2
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: Theme.space4

                AppCard {
                    Layout.fillWidth: true

                    SectionTitle {
                        icon: "gear"
                        title: qsTr("性能与延迟")
                        subtitle: qsTr("一般不用改；出现卡顿时再调。")
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space3
                        Text {
                            Layout.fillWidth: true
                            text: qsTr("预滚块数")
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontBody
                            font.family: Theme.fontFamily
                        }
                        AppSpinBox {
                            id: prefillSpin
                            Layout.preferredWidth: 132
                            from: 0
                            to: 8
                            value: realtimeController.prefillChunks
                            onValueModified: realtimeController.prefillChunks = value
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space3
                        Text {
                            Layout.fillWidth: true
                            text: qsTr("缓冲上限")
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontBody
                            font.family: Theme.fontFamily
                        }
                        AppSpinBox {
                            id: backlogSpin
                            Layout.preferredWidth: 132
                            from: 2
                            to: 32
                            value: realtimeController.maxBacklogChunks
                            onValueModified: realtimeController.maxBacklogChunks = value
                        }
                    }
                }

                AppCard {
                    Layout.fillWidth: true

                    SectionTitle {
                        icon: "info"
                        title: qsTr("诊断")
                        subtitle: qsTr("下溢和丢帧只在真的发生时出现；日志用于排查无声问题。")
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space4

                        AppButton {
                            iconName: "file"
                            text: qsTr("打开日志文件")
                            onClicked: realtimeController.openLogFile()
                        }

                        Text {
                            Layout.fillWidth: true
                            text: realtimeController.logFilePath
                            color: Theme.textTertiary
                            font.pixelSize: Theme.fontCaption
                            font.family: "Cascadia Mono, Consolas, monospace"
                            elide: Text.ElideMiddle
                        }
                    }
                }

                AppCard {
                    Layout.fillWidth: true

                    SectionTitle { icon: "info"; title: qsTr("关于") }

                    Text {
                        Layout.fillWidth: true
                        text: productName + "（" + productNameEn + "） " + Qt.application.version
                              + qsTr(" · 开源免费、本地优先的实时变声器")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontBody
                        font.family: Theme.fontFamily
                        wrapMode: Text.WordWrap
                    }
                }

                Item { Layout.preferredHeight: Theme.space3 }
            }
        }
    }
}
