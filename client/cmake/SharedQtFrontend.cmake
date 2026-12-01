# Shared libraries for the Qt Widgets and Qt Quick clients.
# Application targets are declared in DesktopApplication.cmake and MobileApplication.cmake.
# Include from client/src so relative paths resolve in the original build directory.
include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/SharedQtCore.cmake")

# Image/animation policy is reusable by both frontends. Native engine setup
# keeps its existing cross-compilation boundary; device SDK work is separate.
if(TARGET Qt6::Gui AND (TARGET Qt6::Widgets OR TARGET Qt6::Quick))
    include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/AnimationEngine.cmake")
endif()

# Account-scoped GUI-neutral playback; frontends own their view callbacks.
# Follow the existing native engine availability/cross-compilation boundary.
if(TARGET chat_client_animation)
    add_library(chat_client_sticker_playback STATIC animation/sticker_playback.h animation/sticker_playback.cpp)
    target_include_directories(chat_client_sticker_playback PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_features(chat_client_sticker_playback PUBLIC cxx_std_20)
    target_link_libraries(chat_client_sticker_playback PUBLIC client_core chat_client_animation Qt6::Gui)
    add_executable(sticker_playback_lifetime_test animation/sticker_playback_lifetime_test.cpp)
    target_link_libraries(sticker_playback_lifetime_test PRIVATE chat_client_sticker_playback)
endif()
