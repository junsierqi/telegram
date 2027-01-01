add_subdirectory("../core" "${CMAKE_CURRENT_BINARY_DIR}/core")

# Portable pinned encoder; each frontend chooses its own rendering/UI.
add_subdirectory("${PROJECT_SOURCE_DIR}/third_party/qrcodegen" "${CMAKE_CURRENT_BINARY_DIR}/qrcodegen")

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

# Frontend ownership is independent: a missing Quick stack must not disable
# desktop, and a mobile toolchain must not configure the Widgets application.
set(TELEGRAM_LIKE_TARGET_IS_IOS FALSE)
if(CMAKE_SYSTEM_NAME STREQUAL "iOS" OR IOS)
    set(TELEGRAM_LIKE_TARGET_IS_IOS TRUE)
endif()
set(_client_mobile_platform FALSE)
if(ANDROID OR CMAKE_SYSTEM_NAME STREQUAL "Android" OR TELEGRAM_LIKE_TARGET_IS_IOS)
    set(_client_mobile_platform TRUE)
endif()
set(_client_desktop_default ON)
if(_client_mobile_platform)
    set(_client_desktop_default OFF)
endif()
option(TELEGRAM_LIKE_BUILD_DESKTOP "Build the desktop Widgets application" ${_client_desktop_default})
option(TELEGRAM_LIKE_BUILD_MOBILE "Build the mobile Quick application or host preview" ON)
option(TELEGRAM_LIKE_PACKAGE_LINUX_DESKTOP "Package the native Linux desktop runtime" OFF)

# Desktop-only HTML facade and its portable tests do not belong to mobile builds.
# Keep them available without Qt for the default desktop/core CI path.
if(TELEGRAM_LIKE_BUILD_DESKTOP AND NOT _client_mobile_platform)
    include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/DesktopPresentation.cmake")
endif()

find_package(Qt6 QUIET COMPONENTS Core)
if(TELEGRAM_LIKE_BUILD_DESKTOP AND NOT _client_mobile_platform)
    find_package(Qt6 QUIET COMPONENTS Widgets)
endif()
if(TELEGRAM_LIKE_BUILD_MOBILE)
    find_package(Qt6 QUIET COMPONENTS Qml Quick QuickControls2)
endif()
include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/SharedQtFrontend.cmake")

# Tool discovery belongs to the selected host Qt installation, not to either
# application. In particular mobile-only builds still deploy their Qt runtime.
if(WIN32 AND NOT TELEGRAM_LIKE_SKIP_WINDEPLOYQT)
    find_program(TELEGRAM_LIKE_WINDEPLOYQT windeployqt
        HINTS "${Qt6_DIR}/../../../bin" "${Qt6_DIR}/../../bin")
endif()
if(APPLE AND NOT _client_mobile_platform AND NOT TELEGRAM_LIKE_SKIP_MACDEPLOYQT)
    find_program(TELEGRAM_LIKE_MACDEPLOYQT macdeployqt
        HINTS "${Qt6_DIR}/../../../bin" "${Qt6_DIR}/../../bin")
endif()

if(TELEGRAM_LIKE_BUILD_DESKTOP AND NOT _client_mobile_platform AND TARGET Qt6::Widgets)
    include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/DesktopApplication.cmake")
else()
    message(STATUS "Desktop application disabled or Qt6 Widgets unavailable for this platform")
endif()
if(TELEGRAM_LIKE_PACKAGE_LINUX_DESKTOP)
    include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/LinuxDesktopDeployment.cmake")
endif()
if(TELEGRAM_LIKE_BUILD_MOBILE AND TARGET Qt6::Qml AND TARGET Qt6::Quick AND TARGET Qt6::QuickControls2)
    include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/MobileApplication.cmake")
else()
    message(STATUS "Mobile application disabled or Qt6 Qml/Quick/QuickControls2 unavailable")
endif()

add_executable(phone_sign_in_test transport/phone_sign_in_test.cpp)
target_link_libraries(phone_sign_in_test PRIVATE client_core)

add_executable(saved_message_groups_test transport/saved_message_groups_test.cpp)
target_link_libraries(saved_message_groups_test PRIVATE client_core)

add_executable(core_service_chain_test chat/core_service_chain_test.cpp)
target_link_libraries(core_service_chain_test PRIVATE client_core)

add_executable(pcm_audio_test media/pcm_audio_test.cpp)
target_link_libraries(pcm_audio_test PRIVATE client_core)

add_executable(conference_link_test calls/conference_link_test.cpp)
target_link_libraries(conference_link_test PRIVATE client_core)

add_executable(chat_store_core_test chat/chat_store_test.cpp)
target_link_libraries(chat_store_core_test PRIVATE client_core)

target_sources(client_core PRIVATE exports/export_options.h)
target_sources(client_core PRIVATE privacy/account_inactivity.h)
add_executable(account_inactivity_test privacy/account_inactivity_test.cpp)
target_link_libraries(account_inactivity_test PRIVATE client_core)
add_executable(export_options_test exports/export_options_test.cpp)
target_link_libraries(export_options_test PRIVATE client_core)

add_executable(message_send_options_test chat/message_send_options_test.cpp)
target_link_libraries(message_send_options_test PRIVATE client_core)

add_executable(document_media_test media/document_media_test.cpp)
target_link_libraries(document_media_test PRIVATE client_core)
add_executable(sticker_document_test media/sticker_document_test.cpp)
target_link_libraries(sticker_document_test PRIVATE client_core)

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
