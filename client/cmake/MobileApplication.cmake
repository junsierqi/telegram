# Included from client/src: retain its source/binary context for stable paths.
# Mobile Quick/QML UI and Android/iOS or host-preview packaging.
qt_add_executable(app_mobile
    app_mobile/main.cpp
    app_mobile/mobile_chat_bridge.cpp
    app_mobile/mobile_chat_bridge.h
)
# Host-only lifecycle probe exercises the real bridge without opening a GUI.
if(NOT ANDROID AND NOT TELEGRAM_LIKE_TARGET_IS_IOS)
    add_executable(mobile_request_lifecycle_test
        app_mobile/mobile_request_lifecycle_test.cpp
        app_mobile/mobile_chat_bridge.cpp app_mobile/mobile_chat_bridge.h
        async/qt_request_context.h)
    set_target_properties(mobile_request_lifecycle_test PROPERTIES AUTOMOC ON)
    target_link_libraries(mobile_request_lifecycle_test PRIVATE
        client_core chat_client_presentation Qt6::Core Qt6::Qml)
    target_include_directories(mobile_request_lifecycle_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
endif()

# AUTOMOC is required for the Q_OBJECT / QML_ELEMENT / Q_INVOKABLE
# plumbing in mobile_chat_bridge.h; CMake's qt6_extract_metatypes
# explicitly errors if it's off.
set_target_properties(app_mobile PROPERTIES
    AUTOMOC ON
    AUTORCC ON
)
# qt_policy was added in Qt 6.5. Older Qt (e.g. Ubuntu 24.04 ships 6.4.2)
# falls back to the default ':/qt/qml/' resource prefix without it.
if(COMMAND qt_policy)
    qt_policy(SET QTP0001 NEW)
endif()
qt_add_qml_module(app_mobile
    URI TelegramLikeMobile
    VERSION 1.0
    QML_FILES
        app_mobile/qml/Main.qml
        app_mobile/qml/LoginPage.qml
        app_mobile/qml/ChatListPage.qml
        app_mobile/qml/ChatPage.qml
        # M120-M122: settings hub + 7 sub-pages
        app_mobile/qml/SettingsPage.qml
        app_mobile/qml/ProfilePage.qml
        app_mobile/qml/ContactsPage.qml
        app_mobile/qml/DevicesPage.qml
        app_mobile/qml/RemoteControlPage.qml
        app_mobile/qml/SearchPage.qml
        app_mobile/qml/AttachmentsPage.qml
        app_mobile/qml/CallPage.qml
        # M136: shared theme tokens (light + dark) for QML pages.
        app_mobile/qml/Theme.qml
)
target_link_libraries(app_mobile
    PRIVATE
        client_core
        chat_client_presentation
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
)
if(TARGET chat_client_animation)
    target_link_libraries(app_mobile PRIVATE chat_client_animation chat_client_sticker_playback)
endif()
target_include_directories(app_mobile PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/app_mobile  # so the qmltyperegistrations.cpp autogen finds <mobile_chat_bridge.h>
)

if(ANDROID)
    set_target_properties(app_mobile PROPERTIES
        QT_ANDROID_PACKAGE_SOURCE_DIR
            "${PROJECT_SOURCE_DIR}/deploy/android"
        QT_ANDROID_MIN_SDK_VERSION 26
        QT_ANDROID_TARGET_SDK_VERSION 33
        QT_ANDROID_VERSION_NAME "0.1.0-dev"
        QT_ANDROID_VERSION_CODE 1
    )
endif()

# macOS .app for app_mobile (Qt Quick runs as a desktop preview on macOS).
if(APPLE AND NOT TELEGRAM_LIKE_TARGET_IS_IOS)
    set_target_properties(app_mobile PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "Telegram-like Mobile"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.example.telegramlike.mobile"
        MACOSX_BUNDLE_BUNDLE_VERSION "0.1.0-dev"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "0.1.0"
        MACOSX_BUNDLE_COPYRIGHT "Telegram-like Project"
        MACOSX_BUNDLE_INFO_PLIST "${PROJECT_SOURCE_DIR}/deploy/macos/Info.plist.in"
    )
endif()

# iOS .app bundle. Generated via -G Xcode on macOS using qt-cmake
# from the Qt-for-iOS install (see deploy/ios/README.md). Block is
# gated on the local boolean so non-Apple / macOS-only builds never
# see it regardless of which toolchain wrapper drove configure.
if(TELEGRAM_LIKE_TARGET_IS_IOS)
    set_target_properties(app_mobile PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "Telegram-like"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.example.telegramlike.mobile"
        MACOSX_BUNDLE_BUNDLE_VERSION "0.1.0-dev"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "0.1.0"
        MACOSX_BUNDLE_INFO_PLIST "${PROJECT_SOURCE_DIR}/deploy/ios/Info.plist.in"
        XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.example.telegramlike.mobile"
    )
endif()

if(WIN32 AND NOT TELEGRAM_LIKE_SKIP_WINDEPLOYQT AND TELEGRAM_LIKE_WINDEPLOYQT)
    add_custom_command(TARGET app_mobile POST_BUILD
        COMMAND "${TELEGRAM_LIKE_WINDEPLOYQT}"
                --no-translations
                --no-system-d3d-compiler
                --no-opengl-sw
                --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/app_mobile/qml"
                "$<TARGET_FILE:app_mobile>"
        COMMENT "Deploying Qt Quick runtime next to app_mobile.exe"
        VERBATIM
    )
endif()

# M113 / M118: macOS bundle for app_mobile too — runs as a desktop
# preview. Same non-fatal sh wrapper as app_desktop. Note the
# -qmldir= form is a SINGLE arg (no space, no extra quotes around
# the value) so qmlimportscanner doesn't receive a literal
# `"path"` with embedded quotes.
if(APPLE AND NOT TELEGRAM_LIKE_TARGET_IS_IOS AND NOT TELEGRAM_LIKE_SKIP_MACDEPLOYQT
        AND TELEGRAM_LIKE_MACDEPLOYQT)
    add_custom_command(TARGET app_mobile POST_BUILD
        COMMAND sh -c
            "'${TELEGRAM_LIKE_MACDEPLOYQT}' '$<TARGET_BUNDLE_DIR:app_mobile>' '-qmldir=${CMAKE_CURRENT_SOURCE_DIR}/app_mobile/qml' || echo '[telegram-like] WARN: macdeployqt failed for app_mobile.app -- bundle will need Qt on PATH'"
        COMMENT "Embedding Qt Quick runtime into app_mobile.app via macdeployqt"
    )
endif()
