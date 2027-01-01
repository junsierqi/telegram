# Opt-in native runtime delivery. Standalone client_core never includes this file.
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "Linux desktop packaging requires a native Linux build")
endif()
if(NOT TARGET app_desktop)
    message(FATAL_ERROR "Linux desktop packaging requires app_desktop")
endif()
if(NOT Qt6Core_VERSION VERSION_EQUAL "6.11.3")
    message(FATAL_ERROR "Linux desktop packaging requires Qt 6.11.3")
endif()

include(GNUInstallDirs)
foreach(directory IN ITEMS CMAKE_INSTALL_BINDIR CMAKE_INSTALL_LIBDIR CMAKE_INSTALL_DATADIR)
    if(IS_ABSOLUTE "${${directory}}" OR "${${directory}}" MATCHES "(^|/)[.][.](/|$)")
        message(FATAL_ERROR "Linux runtime directories must stay relative to the install prefix")
    endif()
endforeach()
file(RELATIVE_PATH desktop_runtime_lib_relative
    "${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}"
    "${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}")
set_target_properties(app_desktop PROPERTIES
    INSTALL_RPATH "$ORIGIN/${desktop_runtime_lib_relative}"
    INSTALL_RPATH_USE_LINK_PATH FALSE)
install(TARGETS app_desktop
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    COMPONENT DesktopRuntime)
qt_generate_deploy_app_script(TARGET app_desktop OUTPUT_SCRIPT desktop_runtime_deploy_script)
install(SCRIPT "${desktop_runtime_deploy_script}" COMPONENT DesktopRuntime)

# This opt-in prefix is built independently; standalone Core has no codec dependency.
set(TELEGRAM_LIKE_LINUX_MEDIA_PREFIX "" CACHE PATH "Verified private Linux media runtime")
if(TELEGRAM_LIKE_LINUX_MEDIA_PREFIX)
    find_package(Python3 3.12 REQUIRED COMPONENTS Interpreter)
    set(desktop_media_verifier "${PROJECT_SOURCE_DIR}/scripts/build_linux_media_runtime.py")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${desktop_media_verifier}"
        --prefix "${TELEGRAM_LIKE_LINUX_MEDIA_PREFIX}" --verify-only
        RESULT_VARIABLE desktop_media_verification)
    if(NOT desktop_media_verification EQUAL 0)
        message(FATAL_ERROR "Linux media runtime verification failed")
    endif()
    # Recheck immediately before copying so a changed prefix cannot enter the package.
    install(CODE "
        execute_process(COMMAND \"${Python3_EXECUTABLE}\" \"${desktop_media_verifier}\"
            --prefix \"${TELEGRAM_LIKE_LINUX_MEDIA_PREFIX}\" --verify-only
            RESULT_VARIABLE desktop_media_verification)
        if(NOT desktop_media_verification EQUAL 0)
            message(FATAL_ERROR \"Linux media runtime changed before installation\")
        endif()
        " COMPONENT DesktopRuntime)
    install(DIRECTORY "${TELEGRAM_LIKE_LINUX_MEDIA_PREFIX}/lib/"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT DesktopRuntime
        FILES_MATCHING PATTERN "*.so*")
    install(DIRECTORY "${TELEGRAM_LIKE_LINUX_MEDIA_PREFIX}/share/licenses/telegram-linux-media/"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/telegram-linux-media"
        COMPONENT DesktopRuntime)
    install(FILES "${TELEGRAM_LIKE_LINUX_MEDIA_PREFIX}/linux-media-runtime.json"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/telegram-like" COMPONENT DesktopRuntime)
endif()

install(FILES "${PROJECT_SOURCE_DIR}/deploy/linux/telegram-like.desktop"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications" COMPONENT DesktopRuntime)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/app_desktop/assets/application/logo_256_no_margin.png"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps"
    RENAME telegram-like.png COMPONENT DesktopRuntime)
foreach(notice IN ITEMS
        third_party/qrcodegen/LICENSE-MIT.txt
        third_party/tlottie/LICENSE
        third_party/speexdsp/COPYING
        third_party/ffmpeg/LICENSE.md
        third_party/ffmpeg/COPYING.LGPLv2.1
        client/src/app_desktop/assets/application/LICENSE
        client/src/app_desktop/assets/native/LICENSE-APACHE-2.0.txt
        client/src/app_desktop/assets/native/LICENSE-GPL-3.0.txt
        client/src/app_desktop/assets/localization/fonts/OFL.txt)
    get_filename_component(notice_directory "${notice}" DIRECTORY)
    install(FILES "${PROJECT_SOURCE_DIR}/${notice}"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/telegram-like/${notice_directory}"
        COMPONENT DesktopRuntime)
endforeach()

set(CPACK_GENERATOR TGZ)
set(CPACK_PACKAGE_NAME telegram_like_linux_desktop)
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_FILE_NAME "telegram_like_linux_desktop_${PROJECT_VERSION}_${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_PACKAGING_INSTALL_PREFIX "/")
set(CPACK_INSTALL_CMAKE_PROJECTS "${CMAKE_BINARY_DIR};${CMAKE_PROJECT_NAME};DesktopRuntime;/")
set(CPACK_VERBATIM_VARIABLES TRUE)
include(CPack)
