if(WIN32 AND TARGET Qt6::Multimedia)
    find_package(Qt6 QUIET COMPONENTS Network)
    if(TARGET Qt6::Network)
        add_library(chat_desktop_call_audio STATIC
            app_desktop/native_call_audio.cpp
            app_desktop/native_call_audio.h
        )
        target_include_directories(chat_desktop_call_audio PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
        target_compile_features(chat_desktop_call_audio PRIVATE cxx_std_20)
        target_link_libraries(chat_desktop_call_audio PRIVATE Qt6::Network Qt6::Multimedia bcrypt)
        set_property(SOURCE app_desktop/main.cpp APPEND PROPERTY COMPILE_DEFINITIONS TELEGRAM_NATIVE_CALL_AUDIO)
        target_link_libraries(app_desktop PRIVATE chat_desktop_call_audio)
    endif()
endif()
