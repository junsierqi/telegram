include("${CMAKE_CURRENT_LIST_DIR}/DesktopMediaDevices.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/DesktopConferenceSettings.cmake")

add_library(chat_desktop_call_control STATIC
    app_desktop/calls/call_authorization_controller.cpp
    app_desktop/calls/call_authorization_controller.h
    app_desktop/calls/call_membership_controller.cpp
    app_desktop/calls/call_membership_controller.h
    app_desktop/calls/incoming_call_controller.cpp
    app_desktop/calls/incoming_call_controller.h
)
set_target_properties(chat_desktop_call_control PROPERTIES AUTOMOC ON)

target_include_directories(chat_desktop_call_control PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(chat_desktop_call_control PUBLIC cxx_std_20)
target_link_libraries(chat_desktop_call_control PUBLIC client_core Qt6::Core)
target_link_libraries(app_desktop PRIVATE chat_desktop_call_control)
target_sources(app_desktop PRIVATE
    app_desktop/calls/call_panel_window.cpp
    app_desktop/calls/call_panel_window.h
)

include("${CMAKE_CURRENT_LIST_DIR}/NativeCallAudio.cmake")

add_executable(call_control_test app_desktop/tests/call_control_test.cpp)
target_link_libraries(call_control_test PRIVATE chat_desktop_call_control)

add_executable(call_authorization_test app_desktop/tests/call_authorization_test.cpp)
target_link_libraries(call_authorization_test PRIVATE chat_desktop_call_control)
