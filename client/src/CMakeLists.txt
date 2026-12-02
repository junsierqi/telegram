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

add_executable(pcm_audio_test media/pcm_audio_test.cpp)
target_link_libraries(pcm_audio_test PRIVATE client_core)

add_executable(conference_link_test calls/conference_link_test.cpp)
target_link_libraries(conference_link_test PRIVATE client_core)

add_executable(chat_store_core_test chat/chat_store_test.cpp)
target_link_libraries(chat_store_core_test PRIVATE client_core)

add_executable(account_inactivity_test privacy/account_inactivity_test.cpp)
target_link_libraries(account_inactivity_test PRIVATE client_core)

add_executable(export_options_test exports/export_options_test.cpp)
target_link_libraries(export_options_test PRIVATE client_core)

find_package(Qt6 QUIET COMPONENTS Core)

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

if(TELEGRAM_LIKE_BUILD_DESKTOP AND NOT _client_mobile_platform)
    find_package(Qt6 QUIET COMPONENTS Widgets)
endif()
if(TELEGRAM_LIKE_BUILD_MOBILE)
    find_package(Qt6 QUIET COMPONENTS Qml Quick QuickControls2)
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/SharedQtFrontend.cmake")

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
if(TELEGRAM_LIKE_BUILD_MOBILE AND TARGET Qt6::Qml AND TARGET Qt6::Quick AND TARGET Qt6::QuickControls2)
    include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/MobileApplication.cmake")
else()
    message(STATUS "Mobile application disabled or Qt6 Quick unavailable")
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
