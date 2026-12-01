target_sources(app_desktop PRIVATE
    app_desktop/desktop_local_passcode.h
    app_desktop/desktop_local_passcode.cpp
)

if(WIN32)
    target_link_libraries(app_desktop PRIVATE bcrypt crypt32 user32)
    add_executable(desktop_local_passcode_test
        app_desktop/desktop_local_passcode.cpp
        app_desktop/desktop_local_passcode_test.cpp
    )
    target_link_libraries(desktop_local_passcode_test PRIVATE Qt6::Core bcrypt crypt32 user32)
    if(MSVC)
        target_compile_options(desktop_local_passcode_test PRIVATE /utf-8)
    endif()
endif()
