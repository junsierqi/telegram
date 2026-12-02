target_sources(app_desktop PRIVATE
    app_desktop/calls/call_membership_controller.cpp
    app_desktop/calls/call_membership_controller.h
)

include("${CMAKE_CURRENT_LIST_DIR}/NativeCallAudio.cmake")
