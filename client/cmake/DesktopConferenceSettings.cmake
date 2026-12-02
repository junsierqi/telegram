include("${CMAKE_CURRENT_LIST_DIR}/DesktopGlobalShortcuts.cmake")

add_library(chat_desktop_conference_settings STATIC
    app_desktop/calls/conference_device_picker.cpp
    app_desktop/calls/conference_device_picker.h
    app_desktop/calls/conference_settings_box.cpp
    app_desktop/calls/conference_settings_box.h
)
target_include_directories(chat_desktop_conference_settings PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(chat_desktop_conference_settings PUBLIC cxx_std_20)
target_link_libraries(chat_desktop_conference_settings PUBLIC chat_desktop_media_devices Qt6::Widgets)

add_executable(conference_device_picker_test app_desktop/tests/conference_device_picker_test.cpp)
target_link_libraries(conference_device_picker_test PRIVATE chat_desktop_conference_settings)

target_link_libraries(chat_desktop_conference_settings PRIVATE chat_desktop_global_shortcuts)
