if(WIN32 AND TARGET Qt6::Multimedia)
    find_package(Qt6 QUIET COMPONENTS Network)
    if(TARGET Qt6::Network)
        add_library(chat_desktop_call_audio STATIC
            app_desktop/native_call_audio.cpp
            app_desktop/native_call_audio.h
            app_desktop/native_conference_media.cpp
            app_desktop/native_conference_media.h
        )
        target_include_directories(chat_desktop_call_audio PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
        target_compile_features(chat_desktop_call_audio PRIVATE cxx_std_20)
        target_link_libraries(chat_desktop_call_audio PRIVATE Qt6::Network Qt6::Multimedia bcrypt)
        set_property(SOURCE app_desktop/main.cpp APPEND PROPERTY COMPILE_DEFINITIONS TELEGRAM_NATIVE_CALL_AUDIO)
        target_link_libraries(app_desktop PRIVATE chat_desktop_call_audio)
        add_library(chat_desktop_conference STATIC
            app_desktop/calls/conference_window.cpp
            app_desktop/calls/conference_window.h
            app_desktop/calls/conference_link_box.cpp
            app_desktop/calls/conference_link_box.h
        )
        target_link_libraries(chat_desktop_conference PUBLIC client_core Qt6::Widgets PRIVATE chat_desktop_call_audio)
        target_link_libraries(app_desktop PRIVATE chat_desktop_conference)
        add_executable(conference_media_test app_desktop/tests/conference_media_test.cpp)
        target_link_libraries(conference_media_test PRIVATE client_core chat_desktop_call_audio Qt6::Network Qt6::Multimedia)
        target_link_libraries(conference_media_test PRIVATE chat_desktop_conference)
    endif()
endif()
