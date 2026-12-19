#include "panda/version.hpp"
#include "panda/product.hpp"
#include "pack_list_model.hpp"
#include "realtime_controller.hpp"
#include "session_store.hpp"
#include "theme_manager.hpp"

#include <QGuiApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QStandardPaths>
#include <QQuickWindow>
#ifdef Q_OS_WIN
#include <windows.h>
#include <dwmapi.h>
#endif

namespace {

void set_environment_if_empty(const char* name, const QString& value) {
    if (qEnvironmentVariableIsEmpty(name) && !value.isEmpty()) {
        qputenv(name, value.toUtf8());
    }
}

void configure_bundled_environment() {
    const QDir application_dir(QCoreApplication::applicationDirPath());
    const auto portable_marker = application_dir.filePath(
        QStringLiteral("portable")
    );

    // Native runtime: panda_host.exe and the LibTorch/audio runtime DLLs ship
    // beside the UI executable (Windows resolves DLLs from the exe directory).
    // In a source-tree developer run PANDA_HOST and PANDA_MEANVC2_ROOT are
    // supplied by scripts/run_dev_desktop.ps1 instead.
    const auto bundled_host = application_dir.filePath(
        QStringLiteral("panda_host.exe")
    );
    if (QFileInfo::exists(bundled_host)) {
        set_environment_if_empty("PANDA_HOST", bundled_host);
    }

    const auto bundled_models = application_dir.filePath(
        QStringLiteral("models")
    );
    if (QFileInfo::exists(QDir(bundled_models).filePath(
            QStringLiteral("preprocess/ckpts/fastu2pp_160ms.pt")
        ))) {
        set_environment_if_empty("PANDA_MEANVC2_ROOT", bundled_models);
    }

    if (QFileInfo::exists(portable_marker)) {
        set_environment_if_empty(
            "PANDA_VOICES_ROOT",
            application_dir.filePath(QStringLiteral("voices"))
        );
    }

    const auto voices_path_file = application_dir.filePath(
        QStringLiteral("voices-path.txt")
    );
    if (qEnvironmentVariableIsEmpty("PANDA_VOICES_ROOT") &&
        QFileInfo::exists(voices_path_file)) {
        QFile file(voices_path_file);
        if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            auto configured_path = QString::fromUtf8(
                file.readAll()
            ).trimmed();
            // Windows PowerShell 5.1 writes UTF-8 with a BOM, and fromUtf8
            // keeps it as U+FEFF: a "path" starting with that character is
            // not absolute anymore, so mkpath would create a garbage folder
            // relative to the working directory and the library looks empty.
            if (configured_path.startsWith(QChar::ByteOrderMark)) {
                configured_path.remove(0, 1);
            }
            if (!configured_path.isEmpty()) {
                qputenv("PANDA_VOICES_ROOT", configured_path.toUtf8());
            }
        }
    }

}

}  // namespace

int main(int argc, char* argv[]) {
    QString application_version = QString::fromUtf8(panda::version_string());
    QCoreApplication::setApplicationName(
        QString::fromUtf8(panda::kProductId.data(), int(panda::kProductId.size()))
    );
    QCoreApplication::setOrganizationName(
        QString::fromUtf8(panda::kProductId.data(), int(panda::kProductId.size()))
    );
    QCoreApplication::setApplicationVersion(application_version);

    QGuiApplication application(argc, argv);
    application.setWindowIcon(QIcon(QStringLiteral(":/assets/logo.png")));
    // The Basic style is pure QML, so every control can be fully re-themed
    // without an OS-native look leaking through (native scrollbars, popups,
    // editable fields, and so on).
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    configure_bundled_environment();

    const auto configured_root = qEnvironmentVariable("PANDA_VOICES_ROOT");
    const auto voices_root = configured_root.isEmpty()
        ? QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
              .filePath("voices")
        : configured_root;
    QDir().mkpath(voices_root);

    PackListModel pack_list_model;
    pack_list_model.setVoicesRoot(voices_root);
    pack_list_model.refresh();
    RealtimeController realtime_controller;
    panda::desktop::SessionStore session_store;
    ThemeManager theme_manager;

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(
        "packListModel",
        &pack_list_model
    );
    engine.rootContext()->setContextProperty(
        "realtimeController",
        &realtime_controller
    );
    engine.rootContext()->setContextProperty("sessionStore", &session_store);
    engine.rootContext()->setContextProperty("themeManager", &theme_manager);
    engine.rootContext()->setContextProperty(
        "productName",
        QString::fromUtf8(
            panda::kProductName.data(),
            int(panda::kProductName.size())
        )
    );
    engine.rootContext()->setContextProperty(
        "productNameEn",
        QString::fromUtf8(
            panda::kProductNameEn.data(),
            int(panda::kProductNameEn.size())
        )
    );
    engine.loadFromModule("Panda", "Main");

    if (engine.rootObjects().isEmpty()) {
        return EXIT_FAILURE;
    }

#ifdef Q_OS_WIN
    // Windows 11 native rounded corners. Keep the window opaque (see Main.qml
    // color) and avoid per-pixel-alpha QML layer masks: DWM handles the outer
    // contour with proper antialiasing and a native shadow, including while the
    // window is moved or resized. On older Windows this attribute is ignored.
    if (auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst())) {
        const HWND hwnd = reinterpret_cast<HWND>(window->winId());
        constexpr DWORD kDwmwaWindowCornerPreference = 33;
        constexpr int kDwmwcpRound = 2;
        const int corner_preference = kDwmwcpRound;
        DwmSetWindowAttribute(
            hwnd,
            kDwmwaWindowCornerPreference,
            &corner_preference,
            sizeof(corner_preference)
        );
    }
#endif

    return application.exec();
}
