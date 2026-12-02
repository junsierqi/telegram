add_library(chat_desktop_global_shortcuts STATIC
    app_desktop/platform/global_shortcut.cpp
    app_desktop/platform/global_shortcut.h
)
target_include_directories(chat_desktop_global_shortcuts PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(chat_desktop_global_shortcuts PUBLIC cxx_std_20)
target_link_libraries(chat_desktop_global_shortcuts PUBLIC Qt6::Core)
if(WIN32)
    target_link_libraries(chat_desktop_global_shortcuts PRIVATE user32)
endif()

add_executable(global_shortcut_test app_desktop/tests/global_shortcut_test.cpp)
target_link_libraries(global_shortcut_test PRIVATE chat_desktop_global_shortcuts)
