import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

// Voice library: search, an asynchronous install dialog (pick -> confirm ->
// progress/cancel -> result) and a circular-avatar grid. The install worker
// lives in PackListModel, so progress survives while the page is repainted;
// this page only mirrors queue/retry state and drives the asynchronous
// installPackAsync / cancelInstall entry points (never the blocking one).
Item {
    id: page

    // ---- Install dialog state -------------------------------------------
    // The queue is kept while an async install runs. installBusy/stage/
    // progress/result live in packListModel.
    property var installQueue: []
    property int installCursor: 0
    property int batchInstalled: 0
    property int batchSkipped: 0
    // "" | "failed" | "cancelled" | "skipped" — local outcome override;
    // failures reported by the worker are also read from installResult.
    property string localOutcome: ""
    property bool installTracked: false
    property string dialogNotice: ""
    property string currentArchive: ""
    property string currentArchiveName: ""
    property bool retryOverwrite: false
    property bool advancing: false
    // Delete / overwrite confirmation state.
    property string pendingPackId: ""
    property string pendingPackName: ""
    property string overwriteResult: ""

    readonly property bool installHasSelection: installQueue.length > installCursor
    readonly property bool installDialogBusy: packListModel.installBusy || advancing
    readonly property int installProgressValue: Math.max(0, Math.min(100, packListModel.installProgress))
    readonly property string installView: {
        if (installDialogBusy)
            return "busy"
        if (localOutcome.length > 0)
            return localOutcome
        if (installTracked) {
            if (packListModel.installResult === "failed")
                return "failed"
            if (packListModel.installResult === "cancelled")
                return "cancelled"
        }
        return installHasSelection ? "ready" : "idle"
    }
    readonly property string installHeadline: {
        if (installDialogBusy) {
            if (currentArchiveName.length > 0)
                return currentArchiveName
            return qsTr("准备安装音色包…")
        }
        if (installHasSelection) {
            if (installQueue.length > 1)
                return qsTr("已选择 %1 个音色包").arg(installQueue.length)
            return currentArchiveName.length > 0
                   ? currentArchiveName : page.baseName(installQueue[0])
        }
        if (installView === "failed")
            return currentArchiveName.length > 0 ? currentArchiveName : qsTr("安装失败")
        if (installView === "cancelled")
            return qsTr("安装已取消")
        if (installView === "skipped")
            return qsTr("已跳过覆盖安装")
        return qsTr("选择音色包")
    }
    readonly property string installSubline: {
        if (installDialogBusy) {
            if (installQueue.length > 1)
                return qsTr("第 %1/%2 个 · %3").arg(installCursor + 1).arg(installQueue.length).arg(currentArchiveName)
            return currentArchive
        }
        if (installHasSelection) {
            if (installQueue.length > 1) {
                const names = []
                const limit = Math.min(3, installQueue.length)
                for (let i = 0; i < limit; ++i)
                    names.push(baseName(installQueue[i]))
                return names.join("、") + (installQueue.length > limit ? qsTr(" 等") : "")
            }
            return currentArchive
        }
        if (installView === "failed")
            return currentArchive
        return qsTr("支持一次选择一个或多个 .zip 音色包")
    }
    readonly property string installPrimaryText: {
        if (installView === "failed")
            return qsTr("重试")
        if (installView === "cancelled" || installView === "skipped")
            return qsTr("重新选择")
        if (installView === "ready")
            return qsTr("开始安装")
        return qsTr("选择 ZIP 文件")
    }
    readonly property string installPrimaryIcon: {
        if (installView === "failed")
            return "refresh"
        if (installView === "ready")
            return "download"
        return "file"
    }
    readonly property string installProgressStage: {
        if (packListModel.installStage.length > 0)
            return packListModel.installStage
        return advancing ? qsTr("准备下一个音色包…") : qsTr("准备安装…")
    }

    function baseName(path) {
        return String(path).replace(/\\/g, "/").split("/").pop()
    }

    function archivePath(fileUrl) {
        let value = String(fileUrl)
        if (value.indexOf("file:///") === 0) {
            value = value.substring(8)
            try {
                value = decodeURIComponent(value)
            } catch (error) {
                // Keep the raw path when the URL is not percent-encoded.
            }
        }
        return value
    }

    function clearSelectionOnly() {
        installQueue = []
        installCursor = 0
        currentArchive = ""
        currentArchiveName = ""
        retryOverwrite = false
        advancing = false
    }

    function resetInstallState() {
        clearSelectionOnly()
        batchInstalled = 0
        batchSkipped = 0
        localOutcome = ""
        installTracked = false
        dialogNotice = ""
    }

    function openInstallDialog() {
        if (installDialog.opened)
            return
        if (!packListModel.installBusy) {
            resetInstallState()
            packListModel.clearMessages()
        }
        installDialog.open()
    }

    function pickArchives() {
        if (installDialogBusy)
            return
        archivePicker.open()
    }

    function setSelectedArchives(fileUrls) {
        if (installDialogBusy)
            return
        const paths = []
        for (let i = 0; i < fileUrls.length; ++i) {
            const path = archivePath(fileUrls[i])
            if (path.length > 0)
                paths.push(path)
        }
        if (paths.length === 0)
            return
        installQueue = paths
        installCursor = 0
        batchInstalled = 0
        batchSkipped = 0
        retryOverwrite = false
        advancing = false
        localOutcome = ""
        installTracked = false
        dialogNotice = ""
        currentArchive = paths[0]
        currentArchiveName = baseName(paths[0])
        packListModel.clearMessages()
        Qt.callLater(function() {
            if (installDialog.opened && primaryInstallButton.visible)
                primaryInstallButton.forceActiveFocus()
        })
    }

    function startCurrentInstall(overwrite) {
        advancing = false
        if (packListModel.installBusy || !installHasSelection)
            return false
        const path = installQueue[installCursor]
        currentArchive = path
        currentArchiveName = baseName(path)
        retryOverwrite = overwrite
        localOutcome = ""
        dialogNotice = ""
        installTracked = true
        if (!packListModel.installPackAsync(path, overwrite)) {
            // Refused before starting (busy or voices root unavailable): the
            // backend has already provided the reason in lastError.
            localOutcome = "failed"
            return false
        }
        return true
    }

    function retryCurrentInstall() {
        if (installDialogBusy)
            return
        if (!installHasSelection) {
            pickArchives()
            return
        }
        startCurrentInstall(retryOverwrite)
    }

    function primaryInstallAction() {
        if (installDialogBusy)
            return
        if (installView === "failed") {
            retryCurrentInstall()
            return
        }
        if (installView === "cancelled" || installView === "skipped") {
            pickArchives()
            return
        }
        if (installView === "ready") {
            startCurrentInstall(false)
            return
        }
        pickArchives()
    }

    function cancelRunningInstall() {
        if (!packListModel.installBusy || packListModel.installCancelling || advancing)
            return
        packListModel.cancelInstall()
    }

    function handleInstallFinished(success, cancelled) {
        if (success && !cancelled) {
            batchInstalled += 1
            if (installCursor + 1 < installQueue.length) {
                installCursor += 1
                retryOverwrite = false
                currentArchive = installQueue[installCursor]
                currentArchiveName = baseName(currentArchive)
                advancing = true
                Qt.callLater(function() { page.startCurrentInstall(false) })
                return
            }
            if (installQueue.length > 1)
                packListModel.reportBatch(batchInstalled, 0, batchSkipped, 0, "")
            installDialog.close()
            return
        }
        if (cancelled || packListModel.installResult === "cancelled") {
            localOutcome = "cancelled"
            installTracked = false
            dialogNotice = qsTr("已取消安装，可重新选择音色包。")
            clearSelectionOnly()
            return
        }
        // Failed. If the pack already exists, offer overwrite once; otherwise
        // stay in the dialog with the sticky lastError and offer retry/close.
        if (packListModel.lastErrorIsAlreadyInstalled && !retryOverwrite) {
            overwriteResult = ""
            overwriteDialog.open()
        }
    }

    function handleOverwriteAnswer(cover) {
        if (cover) {
            if (packListModel.installBusy || advancing)
                return
            retryOverwrite = true
            startCurrentInstall(true)
            return
        }
        // Declined overwrite: count this archive as skipped.
        batchSkipped += 1
        if (installCursor + 1 < installQueue.length) {
            installCursor += 1
            retryOverwrite = false
            localOutcome = ""
            currentArchive = installQueue[installCursor]
            currentArchiveName = baseName(currentArchive)
            advancing = true
            Qt.callLater(function() { page.startCurrentInstall(false) })
            return
        }
        if (installQueue.length > 1) {
            packListModel.reportBatch(batchInstalled, 0, batchSkipped, 0, "")
            installDialog.close()
            return
        }
        // A single archive was skipped: the summary clears the sticky
        // already-installed error, then the dialog offers reselecting.
        packListModel.reportBatch(batchInstalled, 0, batchSkipped, 0, "")
        localOutcome = "skipped"
        installTracked = false
        dialogNotice = qsTr("已取消覆盖安装，可重新选择音色包。")
        clearSelectionOnly()
    }

    // ---- Library surface ------------------------------------------------
    Rectangle {
        id: librarySurface
        anchors.fill: parent
        radius: Theme.radiusWindow
        color: Theme.panel
        border.width: 1
        border.color: Theme.flatBorder

        ColumnLayout {
            anchors.fill: parent
            anchors.leftMargin: 24
            anchors.rightMargin: 24
            anchors.topMargin: 20
            anchors.bottomMargin: 14
            spacing: Theme.space3

            // ---- Header / toolbar -------------------------------------
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space2 + 2

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    spacing: 3

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 9

                        Text {
                            text: qsTr("音色库")
                            color: Theme.textPrimary
                            font.pixelSize: 24
                            font.weight: Font.DemiBold
                            font.family: Theme.fontFamily
                        }

                        Rectangle {
                            implicitHeight: 24
                            implicitWidth: countLabel.implicitWidth + 18
                            radius: height / 2
                            color: Theme.accentSoft

                            Text {
                                id: countLabel
                                anchors.centerIn: parent
                                text: qsTr("%1 个音色").arg(packListModel.count)
                                color: Theme.accent
                                font.pixelSize: Theme.fontSmall
                                font.family: Theme.fontFamily
                            }
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("选一个喜欢的声音，开启变声。")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSmall
                        font.family: Theme.fontFamily
                        elide: Text.ElideRight
                    }
                }

                AppTextField {
                    id: searchField
                    Layout.preferredWidth: Math.min(236, Math.max(150, page.width * 0.25))
                    Layout.minimumWidth: 146
                    Layout.maximumWidth: 236
                    Layout.alignment: Qt.AlignVCenter
                    radius: height / 2
                    placeholderText: qsTr("搜索名称或拼音")
                    leadingIcon: "search"
                    clearable: true
                    clearTooltip: qsTr("清空搜索")
                    accessibleName: qsTr("搜索音色")
                    text: packListModel.filter
                    onTextEdited: packListModel.filter = text
                    onClearRequested: {
                        packListModel.filter = ""
                        searchField.forceActiveFocus()
                    }
                }

                AppButton {
                    Layout.alignment: Qt.AlignVCenter
                    text: qsTr("安装音色包")
                    iconName: "plus"
                    variant: "primary"
                    minHeight: 40
                    radius: height / 2
                    busy: packListModel.installBusy
                    busyText: qsTr("正在安装…")
                    enabled: !packListModel.installBusy
                    onClicked: page.openInstallDialog()
                }
            }

            // ---- Banners -------------------------------------------------
            Rectangle {
                Layout.fillWidth: true
                visible: packListModel.lastError.length > 0
                implicitHeight: errorText.implicitHeight + 22
                radius: Theme.radiusControl
                color: Qt.rgba(Theme.danger.r, Theme.danger.g, Theme.danger.b, 0.10)
                border.width: 1
                border.color: Qt.rgba(Theme.danger.r, Theme.danger.g, Theme.danger.b, 0.30)

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 11
                    spacing: 8
                    Icon {
                        name: "alert"
                        color: Theme.danger
                        implicitWidth: 16
                        implicitHeight: 16
                        Layout.alignment: Qt.AlignTop
                    }
                    Text {
                        id: errorText
                        Layout.fillWidth: true
                        text: packListModel.lastError
                        color: Theme.danger
                        font.pixelSize: Theme.fontBody
                        font.family: Theme.fontFamily
                        wrapMode: Text.WordWrap
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: packListModel.lastMessage.length > 0
                implicitHeight: messageText.implicitHeight + 22
                radius: Theme.radiusControl
                color: Qt.rgba(Theme.success.r, Theme.success.g, Theme.success.b, 0.10)
                border.width: 1
                border.color: Qt.rgba(Theme.success.r, Theme.success.g, Theme.success.b, 0.30)

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 11
                    spacing: 8
                    Icon {
                        name: "check"
                        color: Theme.success
                        implicitWidth: 16
                        implicitHeight: 16
                        Layout.alignment: Qt.AlignTop
                    }
                    Text {
                        id: messageText
                        Layout.fillWidth: true
                        text: packListModel.lastMessage
                        color: Theme.success
                        font.pixelSize: Theme.fontBody
                        font.family: Theme.fontFamily
                        wrapMode: Text.WordWrap
                    }
                }
            }

            // ---- Responsive voice grid ---------------------------------
            GridView {
                id: voiceGrid
                property int columns: Math.max(2, Math.floor(width / 168))

                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.topMargin: 2
                clip: true
                cellWidth: Math.min(224, width / columns)
                // Compact avatar + name card (136px tile + 6px top/bottom margin).
                cellHeight: 148
                model: packListModel
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: AppScrollBar { }
                visible: packListModel.count > 0

                delegate: VoiceCard {
                    width: voiceGrid.cellWidth
                    height: voiceGrid.cellHeight
                    onDeleteRequested: function(packId, packName) {
                        // Deletion is also refused by the model while an
                        // install runs; never open the confirm dialog then.
                        if (packListModel.installBusy)
                            return
                        page.pendingPackId = packId
                        page.pendingPackName = packName
                        deleteDialog.open()
                    }
                }
            }

            // ---- Empty / no-search-match state --------------------------
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: packListModel.count === 0

                ColumnLayout {
                    anchors.centerIn: parent
                    width: Math.min(parent.width, 420)
                    spacing: Theme.space3

                    Rectangle {
                        Layout.alignment: Qt.AlignHCenter
                        width: 76
                        height: 76
                        radius: width / 2
                        color: Theme.accentSoft

                        Icon {
                            anchors.centerIn: parent
                            name: "waveform"
                            color: Theme.accent
                            implicitWidth: 30
                            implicitHeight: 30
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        text: packListModel.filter.length > 0
                              ? qsTr("没有找到匹配的音色")
                              : qsTr("还没有安装音色包")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontHeading
                        font.weight: Font.DemiBold
                        font.family: Theme.fontFamily
                        horizontalAlignment: Text.AlignHCenter
                    }

                    Text {
                        Layout.fillWidth: true
                        text: packListModel.filter.length > 0
                              ? qsTr("换一个关键词试试，或清空搜索查看全部音色。")
                              : qsTr("点击「安装音色包」导入 ZIP，或把音色包文件夹直接放进 voices 目录。")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontBody
                        font.family: Theme.fontFamily
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                    }

                    AppButton {
                        Layout.alignment: Qt.AlignHCenter
                        visible: packListModel.filter.length > 0
                        text: qsTr("清空搜索")
                        radius: height / 2
                        onClicked: packListModel.filter = ""
                    }

                    AppButton {
                        Layout.alignment: Qt.AlignHCenter
                        visible: packListModel.filter.length === 0
                        text: qsTr("安装音色包")
                        iconName: "plus"
                        variant: "primary"
                        radius: height / 2
                        busy: packListModel.installBusy
                        busyText: qsTr("正在安装…")
                        enabled: !packListModel.installBusy
                        onClicked: page.openInstallDialog()
                    }
                }
            }
        }
    }

    // Ctrl+F jumps to the library search from anywhere on the page.
    Shortcut {
        sequence: StandardKey.Find
        enabled: !AppState.settingsOpen && !installDialog.opened
        onActivated: {
            searchField.forceActiveFocus()
            searchField.selectAll()
        }
    }

    // Native file picker used by the install dialog (multi-select kept).
    FileDialog {
        id: archivePicker
        title: qsTr("选择音色包")
        fileMode: FileDialog.OpenFiles
        nameFilters: [
            qsTr("Panda 音色包 (*.zip)"),
            qsTr("所有文件 (*)")
        ]
        onAccepted: page.setSelectedArchives(selectedFiles)
    }

    // ---- Async install dialog -------------------------------------------
    Popup {
        id: installDialog

        modal: true
        focus: true
        width: Math.min(parent ? parent.width - 56 : 480, 500)
        padding: Theme.space5
        anchors.centerIn: Overlay.overlay
        // Never let Escape/outside click hide an in-flight install; the
        // progress stays visible and cancellable.
        closePolicy: page.installDialogBusy
                      ? Popup.NoAutoClose
                      : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)

        Overlay.modal: Rectangle { color: Theme.scrim }

        background: GlassSheet {
            radius: Theme.radiusWindow
        }

        onOpened: {
            Qt.callLater(function() {
                if (page.installDialogBusy)
                    return
                // Keep the familiar one-click path: opening the dialog in its
                // idle state goes straight to the native ZIP picker. If the
                // picker is dismissed, the dialog still offers reselecting.
                if (page.installView === "idle" && page.dialogNotice.length === 0) {
                    if (!archivePicker.opened)
                        archivePicker.open()
                    return
                }
                if (primaryInstallButton.visible)
                    primaryInstallButton.forceActiveFocus()
            })
        }
        onClosed: {
            // A busy dialog cannot be closed through the UI. Reset local
            // selection state once closed; the sticky failure banner and
            // success message stay in the page/model.
            if (!packListModel.installBusy)
                page.resetInstallState()
        }

        contentItem: ColumnLayout {
            spacing: Theme.space4

            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                Text {
                    Layout.fillWidth: true
                    text: qsTr("安装音色包")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontTitle
                    font.weight: Font.DemiBold
                    font.family: Theme.fontFamily
                }

                AppIconButton {
                    visible: !page.installDialogBusy
                    iconName: "x"
                    iconSize: 14
                    size: 30
                    radius: 15
                    tooltip: qsTr("关闭安装对话框")
                    accessibleName: qsTr("关闭安装对话框")
                    onClicked: installDialog.close()
                }
            }

            // Selected archive / current stage summary.
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: installStatusColumn.implicitHeight + 24
                radius: Theme.radiusControl
                color: Theme.inset
                border.width: 1
                border.color: page.installView === "failed"
                              ? Qt.rgba(Theme.danger.r, Theme.danger.g, Theme.danger.b, 0.35)
                              : Theme.flatBorder

                Behavior on border.color {
                    ColorAnimation { duration: Theme.durFast }
                }

                ColumnLayout {
                    id: installStatusColumn
                    x: 12
                    y: 12
                    width: parent.width - 24
                    spacing: 9

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10

                        Rectangle {
                            Layout.alignment: Qt.AlignTop
                            width: 34
                            height: 34
                            radius: 17
                            color: Theme.accentSoft

                            Icon {
                                anchors.centerIn: parent
                                name: page.installDialogBusy ? "download" : "file"
                                color: Theme.accent
                                implicitWidth: 17
                                implicitHeight: 17
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: 2

                            Text {
                                Layout.fillWidth: true
                                text: page.installHeadline
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontBody
                                font.weight: Font.DemiBold
                                font.family: Theme.fontFamily
                                elide: Text.ElideRight
                            }

                            Text {
                                Layout.fillWidth: true
                                visible: text.length > 0
                                text: page.installSubline
                                color: Theme.textSecondary
                                font.pixelSize: Theme.fontSmall
                                font.family: Theme.fontFamily
                                elide: Text.ElideMiddle
                            }
                        }
                    }

                    // Stage text + flat accent progress bar while busy.
                    ColumnLayout {
                        visible: page.installDialogBusy
                        Layout.fillWidth: true
                        spacing: 5

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Text {
                                Layout.fillWidth: true
                                text: page.installProgressStage
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontSmall
                                font.family: Theme.fontFamily
                                elide: Text.ElideRight
                            }

                            Text {
                                text: page.installProgressValue + "%"
                                color: Theme.accent
                                font.pixelSize: Theme.fontSmall
                                font.weight: Font.DemiBold
                                font.family: Theme.fontFamily
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 6
                            radius: 3
                            color: Theme.dark ? "#33FFFFFF" : "#1A000000"

                            Rectangle {
                                width: parent.width * page.installProgressValue / 100
                                height: parent.height
                                radius: parent.radius
                                color: Theme.accent
                                Behavior on width {
                                    NumberAnimation { duration: 150; easing.type: Easing.OutCubic }
                                }
                            }
                        }

                        Text {
                            visible: packListModel.installCancelling
                            Layout.fillWidth: true
                            text: qsTr("正在取消：当前步骤结束后停止，已安装的音色保持不变。")
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fontCaption
                            font.family: Theme.fontFamily
                            wrapMode: Text.WordWrap
                        }
                    }
                }
            }

            // Sticky failure details (stays in the dialog until retried,
            // reselected or closed).
            Rectangle {
                Layout.fillWidth: true
                visible: page.installView === "failed"
                implicitHeight: failureRow.implicitHeight + 20
                radius: Theme.radiusControl
                color: Qt.rgba(Theme.danger.r, Theme.danger.g, Theme.danger.b, 0.10)
                border.width: 1
                border.color: Qt.rgba(Theme.danger.r, Theme.danger.g, Theme.danger.b, 0.35)

                RowLayout {
                    id: failureRow
                    x: 12
                    y: 10
                    width: parent.width - 24
                    spacing: 8

                    Icon {
                        name: "alert"
                        color: Theme.danger
                        implicitWidth: 16
                        implicitHeight: 16
                        Layout.alignment: Qt.AlignTop
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        Text {
                            text: qsTr("安装失败")
                            color: Theme.danger
                            font.pixelSize: Theme.fontSmall
                            font.weight: Font.DemiBold
                            font.family: Theme.fontFamily
                        }

                        Text {
                            Layout.fillWidth: true
                            text: packListModel.lastError.length > 0
                                  ? packListModel.lastError
                                  : qsTr("安装未完成，请重试或重新选择音色包。")
                            color: Theme.danger
                            font.pixelSize: Theme.fontBody
                            font.family: Theme.fontFamily
                            wrapMode: Text.WordWrap
                        }
                    }
                }
            }

            // Cancelled / skipped notice: reselect or close.
            Rectangle {
                Layout.fillWidth: true
                visible: !page.installDialogBusy && page.dialogNotice.length > 0
                          && page.installView !== "failed"
                implicitHeight: noticeRow.implicitHeight + 20
                radius: Theme.radiusControl
                color: Theme.inset
                border.width: 1
                border.color: Theme.flatBorder

                RowLayout {
                    id: noticeRow
                    x: 12
                    y: 10
                    width: parent.width - 24
                    spacing: 8

                    Icon {
                        name: "info"
                        color: Theme.textSecondary
                        implicitWidth: 16
                        implicitHeight: 16
                        Layout.alignment: Qt.AlignTop
                    }

                    Text {
                        Layout.fillWidth: true
                        text: page.dialogNotice
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontBody
                        font.family: Theme.fontFamily
                        wrapMode: Text.WordWrap
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                visible: !page.installDialogBusy && page.installView !== "failed"
                          && page.dialogNotice.length === 0
                text: page.installHasSelection
                      ? qsTr("确认后将开始安装；安装过程中可随时取消。")
                      : qsTr("选择一个或多个音色包 ZIP；安装过程中可随时取消。")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSmall
                font.family: Theme.fontFamily
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                Item { Layout.fillWidth: true }

                AppButton {
                    visible: !page.installDialogBusy
                    text: qsTr("关闭")
                    variant: "secondary"
                    onClicked: installDialog.close()
                }

                AppButton {
                    visible: !page.installDialogBusy
                             && (page.installHasSelection || page.installView === "failed")
                    text: qsTr("重新选择")
                    variant: "ghost"
                    onClicked: page.pickArchives()
                }

                AppButton {
                    id: cancelInstallButton
                    visible: page.installDialogBusy
                    text: packListModel.installCancelling
                          ? qsTr("正在取消…")
                          : (page.advancing ? qsTr("准备下一个…") : qsTr("取消安装"))
                    variant: "secondary"
                    enabled: packListModel.installBusy && !packListModel.installCancelling
                             && !page.advancing
                    onClicked: page.cancelRunningInstall()
                }

                AppButton {
                    id: primaryInstallButton
                    visible: !page.installDialogBusy
                    text: page.installPrimaryText
                    iconName: page.installPrimaryIcon
                    variant: "primary"
                    onClicked: page.primaryInstallAction()
                }
            }
        }
    }

    // ---- Auto-dismissing banners -----------------------------------------
    // The green line is gone after a few seconds; failures stay longer, and
    // install failures (installResult === "failed") stay sticky until the
    // next install action or clearMessages() so the dialog/banner keep the
    // reason readable while the user retries or closes.
    Timer {
        id: messageTimer
        interval: 4000
        onTriggered: {
            if (packListModel.lastError.length === 0)
                packListModel.clearMessages()
        }
    }

    Timer {
        id: errorTimer
        interval: 8000
        onTriggered: {
            if (packListModel.lastError.length > 0
                    && !installDialog.opened
                    && packListModel.installResult !== "failed")
                packListModel.clearMessages()
        }
    }

    Connections {
        target: packListModel

        function onInstallFinished(success, cancelled) {
            page.handleInstallFinished(success, cancelled)
        }
        function onLastMessageChanged() {
            if (packListModel.lastMessage.length > 0)
                messageTimer.restart()
        }
        function onLastErrorChanged() {
            if (packListModel.lastError.length > 0)
                errorTimer.restart()
        }
    }

    Component.onCompleted: {
        // Timers die with the page; coming back to a banner that survived a
        // route change has to start its countdown again.
        if (packListModel.lastMessage.length > 0)
            messageTimer.restart()
        if (packListModel.lastError.length > 0)
            errorTimer.restart()
    }

    AppConfirmDialog {
        id: overwriteDialog
        title: qsTr("覆盖安装")
        message: qsTr("「%1」已经安装过同 ID 的音色包，是否覆盖？").arg(page.currentArchiveName)
        confirmText: qsTr("覆盖")
        onConfirmed: page.overwriteResult = "yes"
        onCanceled: page.overwriteResult = "no"
        onClosed: {
            const cover = page.overwriteResult === "yes"
            page.overwriteResult = ""
            page.handleOverwriteAnswer(cover)
        }
    }

    AppConfirmDialog {
        id: deleteDialog
        title: qsTr("删除音色包")
        message: qsTr("确定删除「%1」吗？此操作不可撤销。").arg(page.pendingPackName)
                 + (realtimeController.running
                    ? "\n" + qsTr("当前正在实时变声，建议先停止变声再删除，避免使用中的音色包被移除。")
                    : "")
                 + (packListModel.installBusy
                    ? "\n" + qsTr("正在安装音色包，请等待完成或先取消后再删除。")
                    : "")
        confirmText: qsTr("删除")
        destructive: true
        onConfirmed: {
            if (realtimeController.running || packListModel.installBusy)
                return
            if (packListModel.removePack(page.pendingPackId))
                AppState.reconcilePackSelection(packListModel)
        }
    }
}