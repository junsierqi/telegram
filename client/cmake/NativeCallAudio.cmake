if((WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        AND TARGET Qt6::Multimedia)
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
        target_link_libraries(chat_desktop_call_audio PRIVATE client_audio_processing Qt6::Network Qt6::Multimedia)
        if(WIN32)
            target_link_libraries(chat_desktop_call_audio PRIVATE bcrypt)
        else()
            find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
            target_link_libraries(chat_desktop_call_audio PRIVATE OpenSSL::Crypto)
        endif()
        set_property(SOURCE app_desktop/main.cpp APPEND PROPERTY COMPILE_DEFINITIONS TELEGRAM_NATIVE_CALL_AUDIO)
        target_link_libraries(app_desktop PRIVATE chat_desktop_call_audio)
        add_library(chat_desktop_conference STATIC
            app_desktop/calls/conversation_calls_controller.cpp
            app_desktop/calls/conversation_calls_controller.h
            app_desktop/calls/conversation_calls_section.cpp
            app_desktop/calls/conversation_calls_section.h
            app_desktop/calls/conference_window.cpp
            app_desktop/calls/conference_window.h
            app_desktop/calls/conference_link_box.cpp
            app_desktop/calls/conference_link_box.h
            app_desktop/calls/conference_join_box.cpp
            app_desktop/calls/conference_join_box.h
            app_desktop/calls/conference_invitation_controller.cpp
            app_desktop/calls/conference_invitation_controller.h
            app_desktop/calls/conference_invitation_summary.cpp
            app_desktop/calls/conference_invitation_summary.h
        )
        target_link_libraries(chat_desktop_conference PUBLIC client_core Qt6::Widgets
            PRIVATE chat_desktop_call_audio chat_desktop_conference_settings)
        target_link_libraries(app_desktop PRIVATE chat_desktop_conference)
        target_sources(app_desktop PRIVATE
            app_desktop/tests/call_membership_smoke.cpp
            app_desktop/tests/call_membership_smoke.h
            app_desktop/tests/call_replacement_smoke.cpp
            app_desktop/tests/call_replacement_smoke.h
            app_desktop/tests/conference_invitation_smoke.cpp
            app_desktop/tests/conference_invitation_smoke.h
        )
        add_executable(conference_media_test app_desktop/tests/conference_media_test.cpp)
        target_link_libraries(conference_media_test PRIVATE client_core chat_desktop_call_audio Qt6::Network Qt6::Multimedia)
        target_link_libraries(conference_media_test PRIVATE chat_desktop_conference)
        foreach(target IN ITEMS app_desktop conference_media_test)
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/licenses"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/speexdsp/NOTICES.txt"
                    "$<TARGET_FILE_DIR:${target}>/licenses/SpeexDSP.txt")
            qt_add_resources(${target} conference_settings_icons PREFIX "/conference"
                BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/conference"
                FILES
                    app_desktop/assets/application/conference/calls_settings.png
                    app_desktop/assets/application/conference/calls_settings@2x.png
                    app_desktop/assets/application/conference/calls_settings@3x.png
                    app_desktop/assets/application/conference/manifest.json)
        endforeach()
        qt_add_resources(conference_media_test conference_preview_test_assets PREFIX "/controls"
            BASE "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/controls"
            FILES
                app_desktop/assets/application/controls/group_call_logo.png
                app_desktop/assets/application/controls/group_call_logo@2x.png
                app_desktop/assets/application/controls/group_call_logo@3x.png
        )
    endif()
endif()
