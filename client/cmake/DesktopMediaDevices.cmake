add_library(chat_desktop_media_devices STATIC
    app_desktop/platform/media_devices.cpp
    app_desktop/platform/media_devices.h
)
set_target_properties(chat_desktop_media_devices PROPERTIES AUTOMOC ON)
target_include_directories(chat_desktop_media_devices PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(chat_desktop_media_devices PUBLIC cxx_std_20)
target_link_libraries(chat_desktop_media_devices PUBLIC Qt6::Core)
if(TARGET Qt6::Multimedia)
    target_compile_definitions(chat_desktop_media_devices PRIVATE DESKTOP_HAVE_AUDIO_CAPTURE=1)
    target_link_libraries(chat_desktop_media_devices PRIVATE Qt6::Multimedia)
endif()
target_link_libraries(app_desktop PRIVATE chat_desktop_media_devices)

add_executable(media_devices_test app_desktop/tests/media_devices_test.cpp)
target_link_libraries(media_devices_test PRIVATE chat_desktop_media_devices)
