add_subdirectory("../core" "${CMAKE_CURRENT_BINARY_DIR}/core")

add_executable(telegram_like_client
    main.cpp
)

target_link_libraries(telegram_like_client
    PRIVATE
        client_core
)

add_executable(app_chat
    app_chat/main.cpp
)

target_link_libraries(app_chat
    PRIVATE
        client_core
)

include("${PROJECT_SOURCE_DIR}/client/cmake/DesktopPresentation.cmake")

add_executable(core_service_chain_test chat/core_service_chain_test.cpp)
target_link_libraries(core_service_chain_test PRIVATE client_core)

add_executable(chat_store_core_test chat/chat_store_test.cpp)
target_link_libraries(chat_store_core_test PRIVATE client_core)

add_executable(export_options_test exports/export_options_test.cpp)
target_link_libraries(export_options_test PRIVATE client_core)

find_package(Qt6 QUIET COMPONENTS Core)
include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/SharedQtCore.cmake")

find_package(Qt6 QUIET COMPONENTS Widgets Quick QuickControls2 Qml)
if(Qt6_FOUND)
    # Apple platform detection. Qt's iOS toolchain (qt-cmake from a Qt-for-iOS
    # install) sets the IOS variable directly, but a hand-rolled toolchain
    # may only set CMAKE_SYSTEM_NAME=iOS. Accept either so we don't depend
    # on a specific toolchain wrapper. The local TELEGRAM_LIKE_TARGET_IS_IOS
    # boolean is what every Apple guard below switches on.
    set(TELEGRAM_LIKE_TARGET_IS_IOS FALSE)
    if(APPLE)
        if(CMAKE_SYSTEM_NAME STREQUAL "iOS" OR IOS)
            set(TELEGRAM_LIKE_TARGET_IS_IOS TRUE)
        endif()
    endif()
    # M134: app_desktop is the Qt Widgets desktop app — meaningless on
    # Android (the touch UI is app_mobile in Qt Quick). Skip it on Android
    # cross-builds so qt_add_executable doesn't generate an APK target for
    # it that would trigger gradle resource compilation alongside
    # app_mobile and double the failure surface.
    if(NOT ANDROID)
    # qt_add_executable is the modern Qt 6 API that knows how to package the
    # binary differently per platform (plain .exe on Windows, .so wrapped in
    # an APK on Android). Falls back to add_executable on older Qt builds.
    if(COMMAND qt_add_executable)
        qt_add_executable(app_desktop
            app_desktop/main.cpp
                # M138: BubbleListView replaces the QTextBrowser-based message
            # area so layout (float/max-width/border-radius/gradient) works
            # via QPainter instead of Qt's limited rich-text engine.
            app_desktop/bubble_list_view.cpp
            app_desktop/bubble_list_view.h
            # M140: animated typing indicator (3-dot pulse) for the chat header.
            app_desktop/typing_indicator.cpp
            app_desktop/typing_indicator.h
        )
    else()
        add_executable(app_desktop
            app_desktop/main.cpp
            app_desktop/bubble_list_view.cpp
            app_desktop/bubble_list_view.h
            app_desktop/typing_indicator.cpp
            app_desktop/typing_indicator.h
        )
    endif()
    if(WIN32)
        add_executable(app_desktop_preview WIN32 "${PROJECT_SOURCE_DIR}/scripts/desktop_preview_launcher.cpp")
    endif()
    if(WIN32)
        set(TELEGRAM_DESKTOP_APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/icon256.ico")
        configure_file(app_desktop/assets/application/windows_icon.rc.in
            "${CMAKE_CURRENT_BINARY_DIR}/desktop_application_icon.rc" @ONLY)
        target_sources(app_desktop PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/desktop_application_icon.rc")
        target_sources(app_desktop_preview PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/desktop_application_icon.rc")
    endif()
    file(GLOB_RECURSE TELEGRAM_SECURITY_ASSETS CONFIGURE_DEPENDS
        app_desktop/assets/application/security/*.png
        app_desktop/assets/application/security/*.json
        app_desktop/assets/application/security/*.tgs)
    qt_add_resources(app_desktop desktop_application_assets PREFIX "/application"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application"
        FILES app_desktop/assets/application/logo_256.png
              app_desktop/assets/application/logo_256_no_margin.png
              app_desktop/assets/application/tray_monochrome.svg
              ${TELEGRAM_SECURITY_ASSETS})
    find_package(Qt6 REQUIRED COMPONENTS Svg)
    target_link_libraries(app_desktop PRIVATE chat_client_exports)

    target_sources(app_desktop PRIVATE
        app_desktop/exports/native_export_panel.cpp app_desktop/exports/native_export_panel.h
        app_desktop/prepared_files.cpp app_desktop/prepared_files.h
        app_desktop/prepared_archive.cpp app_desktop/prepared_archive.h
        app_desktop/desktop_chat_export.cpp app_desktop/desktop_chat_export.h
        app_desktop/desktop_animation_policy.cpp app_desktop/desktop_animation_policy.h
        app_desktop/native_typing.cpp app_desktop/native_typing.h
        app_desktop/native_media_layout.cpp app_desktop/native_media_layout.h
        app_desktop/desktop_assets.cpp app_desktop/desktop_assets.h
        app_desktop/desktop_peer_qr.cpp app_desktop/desktop_peer_qr.h
        app_desktop/desktop_profile_header.cpp app_desktop/desktop_profile_header.h
        app_desktop/desktop_stories_viewer.cpp app_desktop/desktop_stories_viewer.h
        app_desktop/desktop_story_media.cpp app_desktop/desktop_story_media.h
        app_desktop/desktop_story_loading.cpp app_desktop/desktop_story_loading.h
        app_desktop/desktop_media_playback.cpp app_desktop/desktop_media_playback.h
        app_desktop/desktop_media_timestamps.cpp app_desktop/desktop_media_timestamps.h
        app_desktop/desktop_auto_download.cpp app_desktop/desktop_auto_download.h
        app_desktop/desktop_premium.cpp app_desktop/desktop_premium.h
        app_desktop/desktop_stars.cpp app_desktop/desktop_stars.h
        app_desktop/desktop_keys_legend.cpp app_desktop/desktop_keys_legend.h
        app_desktop/desktop_business.cpp app_desktop/desktop_business.h
        app_desktop/desktop_media_pip.cpp app_desktop/desktop_media_pip.h
        app_desktop/desktop_story_media_controls.cpp app_desktop/desktop_story_media_controls.h
        app_desktop/desktop_short_info.cpp app_desktop/desktop_short_info.h
        app_desktop/desktop_qr_export.cpp app_desktop/desktop_qr_export.h
        app_desktop/native_panel_animation.cpp app_desktop/native_panel_animation.h
        app_desktop/desktop_widgets.cpp app_desktop/desktop_widgets.h
        app_desktop/desktop_rich_text.h
        app_desktop/desktop_rich_message.cpp app_desktop/desktop_rich_message.h
        app_desktop/desktop_message_bubble.h
        app_desktop/desktop_template_history.cpp app_desktop/desktop_template_history.h
        app_desktop/desktop_rich_markdown.cpp app_desktop/desktop_rich_html.cpp
        app_desktop/preview_backend.cpp app_desktop/preview_backend.h)
    target_link_libraries(app_desktop PRIVATE Qt6::Svg)
    find_package(Qt6 REQUIRED COMPONENTS ZlibPrivate)
    target_link_libraries(app_desktop PRIVATE Qt6::ZlibPrivate)
    add_executable(app_desktop_animation_policy_test
        app_desktop/desktop_animation_policy.cpp app_desktop/desktop_animation_policy.h
        app_desktop/desktop_animation_policy_test.cpp)
    set_target_properties(app_desktop_animation_policy_test PROPERTIES AUTOMOC ON)
    target_link_libraries(app_desktop_animation_policy_test PRIVATE Qt6::Core)
    target_compile_features(app_desktop_animation_policy_test PRIVATE cxx_std_20)
    add_executable(app_desktop_native_typing_test
        app_desktop/native_typing.cpp app_desktop/native_typing.h
        app_desktop/native_typing_test.cpp app_desktop/native_typing_reference_cases.h
        app_desktop/typing_indicator.cpp app_desktop/typing_indicator.h
        app_desktop/desktop_animation_policy.cpp app_desktop/desktop_animation_policy.h)
    set_target_properties(app_desktop_native_typing_test PROPERTIES AUTOMOC ON)
    target_include_directories(app_desktop_native_typing_test PRIVATE "${PROJECT_SOURCE_DIR}/client/src")
    target_link_libraries(app_desktop_native_typing_test PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)
    target_compile_features(app_desktop_native_typing_test PRIVATE cxx_std_20)
    add_executable(app_desktop_rich_text_test
        app_desktop/desktop_rich_text.h app_desktop/desktop_rich_text_test.cpp
        app_desktop/desktop_rich_markdown.cpp app_desktop/desktop_rich_html.cpp)
    target_include_directories(app_desktop_rich_text_test PRIVATE "${PROJECT_SOURCE_DIR}/client/src")
    target_link_libraries(app_desktop_rich_text_test PRIVATE Qt6::Core Qt6::Gui)
    target_compile_features(app_desktop_rich_text_test PRIVATE cxx_std_20)
    add_executable(app_desktop_prepared_archive_test
        app_desktop/prepared_archive.cpp app_desktop/prepared_files.cpp
        app_desktop/prepared_archive_test.cpp)
    target_link_libraries(app_desktop_prepared_archive_test PRIVATE Qt6::Core Qt6::ZlibPrivate)
    target_compile_features(app_desktop_prepared_archive_test PRIVATE cxx_std_20)
    add_executable(app_desktop_prepared_files_test
        app_desktop/prepared_files.cpp app_desktop/prepared_files_test.cpp)
    target_link_libraries(app_desktop_prepared_files_test PRIVATE Qt6::Core)
    target_compile_features(app_desktop_prepared_files_test PRIVATE cxx_std_20)
    add_executable(app_desktop_native_media_layout_test
        app_desktop/native_media_layout.cpp app_desktop/native_media_layout_test.cpp)
    target_link_libraries(app_desktop_native_media_layout_test PRIVATE Qt6::Core)
    target_compile_features(app_desktop_native_media_layout_test PRIVATE cxx_std_20)
    target_compile_definitions(app_desktop_native_media_layout_test PRIVATE
        NATIVE_MEDIA_LAYOUT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/native_media_layout_cases.json")
    find_package(Qt6 QUIET COMPONENTS Multimedia)
    if(TARGET Qt6::Multimedia)
        target_link_libraries(app_desktop PRIVATE Qt6::Multimedia)
        target_compile_definitions(app_desktop PRIVATE DESKTOP_HAVE_AUDIO_CAPTURE=1)
    endif()
    include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/NativeCallAudio.cmake")
    file(GLOB_RECURSE TELEGRAM_NATIVE_ASSETS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/native/*")
    qt_add_resources(app_desktop desktop_native_assets PREFIX "/native"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/native"
        FILES ${TELEGRAM_NATIVE_ASSETS})
    # This744 source catalog is independent of the pinned legacy native bundle.
    qt_add_resources(app_desktop desktop_premium_assets PREFIX "/premium"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/premium"
        FILES "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/premium/catalog.json")
    file(GLOB_RECURSE TELEGRAM_WALLET_ASSETS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/wallet/*")
    qt_add_resources(app_desktop desktop_wallet_assets PREFIX "/wallet"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/wallet"
        FILES ${TELEGRAM_WALLET_ASSETS})
    file(GLOB_RECURSE TELEGRAM_PROFILE_ASSETS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/profile/*")
    qt_add_resources(app_desktop desktop_profile_assets PREFIX "/profile"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/profile"
        FILES ${TELEGRAM_PROFILE_ASSETS})
    file(GLOB_RECURSE TELEGRAM_SHORTCUT_ASSETS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/shortcuts/*")
    qt_add_resources(app_desktop desktop_shortcut_assets PREFIX "/shortcuts"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/shortcuts"
        FILES ${TELEGRAM_SHORTCUT_ASSETS})
    qt_add_resources(app_desktop desktop_keys_legend_assets PREFIX "/keys_legend"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/keys_legend"
        FILES "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/keys_legend/catalog.json")
    file(GLOB TELEGRAM_BUSINESS_ASSETS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/business/*")
    qt_add_resources(app_desktop desktop_business_assets PREFIX "/business"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/business"
        FILES ${TELEGRAM_BUSINESS_ASSETS})
    file(GLOB_RECURSE TELEGRAM_CONTROL_ASSETS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/controls/*")
    qt_add_resources(app_desktop desktop_control_assets PREFIX "/controls"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/controls"
        FILES ${TELEGRAM_CONTROL_ASSETS})
    file(GLOB TELEGRAM_PEER_QR_ASSETS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/peer_qr/*.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/peer_qr/*.tgs")
    qt_add_resources(app_desktop desktop_peer_qr_assets PREFIX "/peer_qr"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/peer_qr"
        FILES ${TELEGRAM_PEER_QR_ASSETS})
    file(GLOB TELEGRAM_STORY_TOAST_ASSETS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/story_toasts/*.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/story_toasts/*.tgs")
    qt_add_resources(app_desktop desktop_story_toast_assets PREFIX "/story_toasts"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/story_toasts"
        FILES ${TELEGRAM_STORY_TOAST_ASSETS})
    # M138: BubbleListView / BubbleMessageModel / BubbleDelegate are
    # Q_OBJECT types — AUTOMOC must be on so the build generates the
    # moc_*.cpp glue. qt_add_executable does not flip this on by itself
    # in every Qt 6 version; explicit set_target_properties is portable.
    set_target_properties(app_desktop PROPERTIES
        AUTOMOC ON
    )

    add_subdirectory("${PROJECT_SOURCE_DIR}/third_party/qrcodegen" "${CMAKE_CURRENT_BINARY_DIR}/qrcodegen")
    qt_add_resources(app_desktop desktop_qrcode_legal PREFIX "/native/qrcodegen"
        BASE "${PROJECT_SOURCE_DIR}/third_party/qrcodegen"
        FILES "${PROJECT_SOURCE_DIR}/third_party/qrcodegen/LICENSE-MIT.txt"
              "${PROJECT_SOURCE_DIR}/third_party/qrcodegen/provenance.json")
    target_link_libraries(app_desktop
        PRIVATE
            chat_desktop_presentation
        client_qrcode
            Qt6::Widgets
    )

    include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/DesktopLocalPasscode.cmake")

    file(GLOB TELEGRAM_INTRO_MASKS CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/intro/*.png")
    qt_add_resources(app_desktop desktop_intro_assets
        PREFIX "/intro"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/intro"
        FILES ${TELEGRAM_INTRO_MASKS}
            "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/intro/LICENSE"
            "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/intro/NOTICE.md"
    )

    # Android-specific packaging: point at deploy/android/ so the
    # AndroidManifest.xml lives where Qt for Android expects.
    if(ANDROID)
        set_target_properties(app_desktop PROPERTIES
            QT_ANDROID_PACKAGE_SOURCE_DIR
                "${PROJECT_SOURCE_DIR}/deploy/android"
            QT_ANDROID_MIN_SDK_VERSION 26
            QT_ANDROID_TARGET_SDK_VERSION 33
            QT_ANDROID_VERSION_NAME "0.1.0-dev"
            QT_ANDROID_VERSION_CODE 1
        )
    endif()

    # macOS .app bundle properties — only fires on real macOS, not iOS.
    # Strictly additive: existing target sources / link libraries / Android
    # / Windows blocks above stay untouched. `APPLE AND NOT IOS` is the
    # canonical CMake test for "macOS host build".
    if(APPLE AND NOT TELEGRAM_LIKE_TARGET_IS_IOS)
        set_target_properties(app_desktop PROPERTIES
            MACOSX_BUNDLE TRUE
            MACOSX_BUNDLE_BUNDLE_NAME "Telegram-like"
            MACOSX_BUNDLE_GUI_IDENTIFIER "com.example.telegramlike.desktop"
            MACOSX_BUNDLE_BUNDLE_VERSION "0.1.0-dev"
            MACOSX_BUNDLE_SHORT_VERSION_STRING "0.1.0"
            MACOSX_BUNDLE_COPYRIGHT "Telegram-like Project"
            MACOSX_BUNDLE_INFO_PLIST "${PROJECT_SOURCE_DIR}/deploy/macos/Info.plist.in"
        )
    endif()

    if(MSVC)
        # Qt signal/lambda-heavy desktop UI exceeds the standard COFF section
        # limit in Debug (C1128); retain diagnostics and use big object files.
        target_compile_options(app_desktop PRIVATE /W4 /permissive- /utf-8 /bigobj)
    else()
        target_compile_options(app_desktop PRIVATE -Wall -Wextra -Wpedantic)
    endif()

    # Deploy Qt runtime DLLs + platform plugins next to app_desktop.exe so
    # double-click launch works without Qt being on PATH. Disabled with
    # -DTELEGRAM_LIKE_SKIP_WINDEPLOYQT=ON for environments that ship via
    # scripts/package_windows_desktop.ps1 instead.
    if(WIN32 AND NOT TELEGRAM_LIKE_SKIP_WINDEPLOYQT)
        find_program(TELEGRAM_LIKE_WINDEPLOYQT windeployqt
            HINTS "${Qt6_DIR}/../../../bin"
                  "${Qt6_DIR}/../../bin"
        )
        if(TELEGRAM_LIKE_WINDEPLOYQT)
            # windeployqt auto-detects debug vs release from the binary's CRT
            # markers, so we don't pass --debug/--release here — passing the
            # wrong flag set would copy mismatched Qt DLLs.
            add_custom_command(TARGET app_desktop POST_BUILD
                COMMAND "${TELEGRAM_LIKE_WINDEPLOYQT}"
                        --no-translations
                        --no-system-d3d-compiler
                        --no-opengl-sw
                        "$<TARGET_FILE:app_desktop>"
                COMMENT "Deploying Qt runtime next to app_desktop.exe via windeployqt"
                VERBATIM
            )
        else()
            message(STATUS "windeployqt not found; double-click launch will require Qt bin on PATH")
        endif()
    endif()

    # M113 / M118: macOS analogue of windeployqt — embed the Qt frameworks +
    # platform plugins inside app_desktop.app so distribution to non-dev
    # Macs doesn't require Homebrew Qt staying at the same path. Wrapped in
    # `sh -c "... || true"` so missing optional Qt deps on the host (QtPdf,
    # QtSvg, QtVirtualKeyboard, libwebp, libsharpyuv, libbrotlicommon when
    # Homebrew installs only `qt` without `qt6-svg` / `webp` / etc.) don't
    # fail the build — the bundle is still produced and runnable when Qt is
    # on the runtime path. Skip the step entirely with
    # -DTELEGRAM_LIKE_SKIP_MACDEPLOYQT=ON for CI runs that prefer the
    # explicit "Qt stays on PATH" contract.
    if(APPLE AND NOT TELEGRAM_LIKE_TARGET_IS_IOS AND NOT TELEGRAM_LIKE_SKIP_MACDEPLOYQT)
        find_program(TELEGRAM_LIKE_MACDEPLOYQT macdeployqt
            HINTS "${Qt6_DIR}/../../../bin"
                  "${Qt6_DIR}/../../bin"
        )
        if(TELEGRAM_LIKE_MACDEPLOYQT)
            add_custom_command(TARGET app_desktop POST_BUILD
                COMMAND sh -c
                    "'${TELEGRAM_LIKE_MACDEPLOYQT}' '$<TARGET_BUNDLE_DIR:app_desktop>' || echo '[telegram-like] WARN: macdeployqt failed for app_desktop.app -- bundle will need Qt on PATH'"
                COMMENT "Embedding Qt frameworks into app_desktop.app via macdeployqt"
            )
        else()
            message(STATUS "macdeployqt not found; app_desktop.app will require Qt on the runtime path")
        endif()
    endif()
    endif()  # NOT ANDROID — close M134 desktop-skip-on-Android gate

    # ---- app_mobile (Qt Quick / QML, phone-shaped UI) ----
    if(TARGET Qt6::Quick AND TARGET Qt6::QuickControls2)
        qt_add_executable(app_mobile
            app_mobile/main.cpp
            app_mobile/mobile_chat_bridge.cpp
            app_mobile/mobile_chat_bridge.h
        )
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
    else()
        message(STATUS "Qt6 Quick / QuickControls2 not found; app_mobile target disabled")
    endif()
else()
    message(STATUS "Qt6 Widgets not found; app_desktop target disabled")
endif()

add_executable(json_parser_test
    transport/json_parser_test.cpp
)

target_link_libraries(json_parser_test
    PRIVATE
        client_core
)

add_executable(remote_session_smoke
    remote_control/remote_session_smoke.cpp
)

target_link_libraries(remote_session_smoke
    PRIVATE
        client_core
)

add_executable(gif_catalog_test media/gif_catalog_test.cpp)
target_link_libraries(gif_catalog_test PRIVATE client_core)

add_executable(sticker_catalog_test media/sticker_catalog_test.cpp)
target_link_libraries(sticker_catalog_test PRIVATE client_core)

add_executable(document_media_test media/document_media_test.cpp)
target_link_libraries(document_media_test PRIVATE client_core)
add_executable(sticker_document_test media/sticker_document_test.cpp)
target_link_libraries(sticker_document_test PRIVATE client_core)

add_executable(message_send_options_test chat/message_send_options_test.cpp)
target_link_libraries(message_send_options_test PRIVATE client_core)
