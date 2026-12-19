find_package(Qt6 6.8 REQUIRED COMPONENTS Quick QuickControls2 QuickDialogs2 Multimedia)

qt_standard_project_setup(REQUIRES 6.8)

qt_add_executable(panda_desktop
    src/main.cpp
    src/device_list.cpp
    src/device_list.hpp
    src/pack_list_model.cpp
    src/pack_list_model.hpp
    src/worker_protocol.cpp
    src/worker_protocol.hpp
    src/realtime_controller.cpp
    src/realtime_controller.hpp
    src/session_store.cpp
    src/session_store.hpp
    src/theme_manager.cpp
    src/theme_manager.hpp
    src/windows_volume.cpp
    src/windows_volume.hpp
)

set(theme_qml qml/Theme.qml)
set(app_state_qml qml/AppState.qml)
set_source_files_properties(${theme_qml} ${app_state_qml}
    PROPERTIES QT_QML_SINGLETON_TYPE TRUE
)

qt_add_qml_module(panda_desktop
    URI Panda
    VERSION 2.0
    QML_FILES
        qml/Main.qml
        qml/GlassBackground.qml
        qml/GlassBlob.qml
        ${theme_qml}
        ${app_state_qml}
        qml/components/Icon.qml
        qml/components/AppButton.qml
        qml/components/AppIconButton.qml
        qml/components/AppTextField.qml
        qml/components/AppComboBox.qml
        qml/components/AppSpinBox.qml
        qml/components/AppSwitch.qml
        qml/components/AppSlider.qml
        qml/components/VolumeSlider.qml
        qml/components/TickMeter.qml
        qml/components/PowerToggle.qml
        qml/components/GlassRoundButton.qml
        qml/components/GlassSheet.qml
        qml/components/AppScrollBar.qml
        qml/components/AppScrollView.qml
        qml/components/Tooltip.qml
        qml/components/AppCard.qml
        qml/components/SectionTitle.qml
        qml/components/SettingRow.qml
        qml/components/LevelMeter.qml
        qml/components/AppConfirmDialog.qml
        qml/components/SegmentedControl.qml
        qml/components/StatusPill.qml
        qml/components/VoiceCard.qml
        qml/components/AudioSettingsPanel.qml
        qml/AppSettingsDialog.qml
        qml/pages/VoiceLibraryPage.qml
)

qt_add_resources(panda_desktop "panda_app_assets"
    PREFIX "/"
    FILES
        assets/logo.png
        assets/logo.svg
)

target_link_libraries(panda_desktop
    PRIVATE
        panda_core
        Qt6::Core
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::QuickDialogs2
        Qt6::Multimedia
)

if(WIN32)
    target_link_libraries(panda_desktop PRIVATE ole32 propsys dwmapi)
endif()

set_target_properties(panda_desktop PROPERTIES
    WIN32_EXECUTABLE TRUE
    MACOSX_BUNDLE TRUE
)

option(PANDA_BUILD_DESKTOP_TESTS "Build Qt model tests for the desktop app" ON)

if(PANDA_BUILD_DESKTOP_TESTS AND BUILD_TESTING)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)

    qt_add_executable(panda_pack_model_tests
        tests/pack_list_model_test.cpp
        src/pack_list_model.cpp
        src/pack_list_model.hpp
    )

    target_include_directories(panda_pack_model_tests PRIVATE src)

    target_link_libraries(panda_pack_model_tests
        PRIVATE
            panda_core
            Qt6::Core
            Qt6::Test
    )

    qt_add_executable(panda_device_list_tests
        tests/device_list_test.cpp
        src/device_list.cpp
        src/device_list.hpp
    )

    target_include_directories(panda_device_list_tests PRIVATE src)

    target_link_libraries(panda_device_list_tests
        PRIVATE
            Qt6::Core
            Qt6::Test
    )

    qt_add_executable(panda_worker_protocol_tests
        tests/worker_protocol_test.cpp
        src/worker_protocol.cpp
        src/worker_protocol.hpp
    )

    target_include_directories(panda_worker_protocol_tests PRIVATE src)

    target_link_libraries(panda_worker_protocol_tests
        PRIVATE
            panda_core
            Qt6::Core
            Qt6::Test
    )

    qt_add_executable(panda_session_store_tests
        tests/session_store_test.cpp
        src/session_store.cpp
        src/session_store.hpp
        src/worker_protocol.cpp
        src/worker_protocol.hpp
    )

    target_include_directories(panda_session_store_tests PRIVATE src)

    target_link_libraries(panda_session_store_tests
        PRIVATE
            panda_core
            Qt6::Core
            Qt6::Test
    )

    # Reference-audio preview state machine (QMediaPlayer pause/resume/switch/
    # finish/error) and the controller state that feeds a crash reconnect.
    qt_add_executable(panda_realtime_preview_tests
        tests/realtime_preview_test.cpp
        src/realtime_controller.cpp
        src/realtime_controller.hpp
        src/device_list.cpp
        src/device_list.hpp
        src/worker_protocol.cpp
        src/worker_protocol.hpp
        src/windows_volume.cpp
        src/windows_volume.hpp
    )

    target_include_directories(panda_realtime_preview_tests PRIVATE src)

    target_link_libraries(panda_realtime_preview_tests
        PRIVATE
            panda_core
            Qt6::Core
            Qt6::Multimedia
            Qt6::Test
    )

    foreach(target
        panda_pack_model_tests
        panda_device_list_tests
        panda_worker_protocol_tests
        panda_session_store_tests
        panda_realtime_preview_tests
    )
        # A test binary must stay a console application, otherwise Qt Test has
        # no stream to report into and the run looks silent even when it fails.
        set_target_properties(${target} PROPERTIES
            WIN32_EXECUTABLE FALSE
            MACOSX_BUNDLE FALSE
        )

        add_test(NAME ${target} COMMAND ${target})
        set_tests_properties(${target} PROPERTIES TIMEOUT 120)
        # The test executable needs the Qt runtime on PATH when CTest runs it.
        set_property(
            TEST ${target}
            PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
        )
    endforeach()
endif()

# Native direct-launch bootstrapper. It is intentionally independent of Qt,
# LibTorch and ONNX Runtime and is deployed as panda_desktop.exe beside the
# real Qt application (panda_desktop_app.exe); see launcher/panda_launcher.cpp.
# It uses the static MSVC runtime (/MT) so it starts on a clean Windows
# machine before runtime\crt is reachable through PATH or the DLL search path.
add_executable(panda_launcher launcher/panda_launcher.cpp)
set_target_properties(panda_launcher PROPERTIES
    WIN32_EXECUTABLE TRUE
    MACOSX_BUNDLE FALSE
    OUTPUT_NAME "panda_launcher"
    AUTOMOC FALSE
    AUTOUIC FALSE
    AUTORCC FALSE
)
target_compile_features(panda_launcher PRIVATE cxx_std_17)
target_compile_definitions(panda_launcher PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
)
if(MSVC)
    target_compile_options(panda_launcher PRIVATE /utf-8 /W4 /permissive- /EHsc)
    # Embed the launcher's asInvoker/longPathAware manifest. Note that
    # CreateProcessW still rejects current directories past MAX_PATH even when
    # Windows long paths are enabled; the launcher handles that separately.
    target_link_options(panda_launcher PRIVATE
        "/MANIFEST:EMBED"
        "/MANIFESTINPUT:${CMAKE_CURRENT_SOURCE_DIR}/launcher/panda_launcher.manifest")
    set_property(TARGET panda_launcher PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
    target_compile_options(panda_launcher PRIVATE -Wall -Wextra -Wpedantic)
endif()
# Only system libraries: no Qt6::*, no LibTorch, no ONNX Runtime, no VC++ DLLs.
target_link_libraries(panda_launcher PRIVATE user32)
