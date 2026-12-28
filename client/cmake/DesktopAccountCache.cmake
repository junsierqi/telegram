# Device-local authenticated cache routing; no Qt/platform code in client_core.
add_library(chat_desktop_account_storage STATIC
    app_desktop/accounts/account_cache.h
    app_desktop/accounts/account_cache.cpp
    app_desktop/accounts/account_registry.cpp
    app_desktop/desktop_local_passcode.cpp)
target_include_directories(chat_desktop_account_storage PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(chat_desktop_account_storage PUBLIC cxx_std_20)
target_link_libraries(chat_desktop_account_storage PUBLIC chat_client_storage Qt6::Core)
if(WIN32)
    target_link_libraries(chat_desktop_account_storage PRIVATE bcrypt crypt32 user32)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    target_sources(chat_desktop_account_storage PRIVATE
        app_desktop/desktop_cache_protection.h
        app_desktop/desktop_cache_protection.cpp)
    find_package(OpenSSL 3 REQUIRED)
    target_link_libraries(chat_desktop_account_storage PRIVATE OpenSSL::Crypto)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(DESKTOP_SECRET REQUIRED IMPORTED_TARGET libsecret-1)
        target_link_libraries(chat_desktop_account_storage PRIVATE PkgConfig::DESKTOP_SECRET)
    else()
        find_library(DESKTOP_SECURITY_FRAMEWORK Security REQUIRED)
        find_library(DESKTOP_CORE_FOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
        target_link_libraries(chat_desktop_account_storage PRIVATE
            "${DESKTOP_SECURITY_FRAMEWORK}" "${DESKTOP_CORE_FOUNDATION_FRAMEWORK}")
    endif()
endif()
if(MSVC)
    target_compile_options(chat_desktop_account_storage PRIVATE /utf-8)
endif()
target_link_libraries(app_desktop PRIVATE chat_desktop_account_storage)

if(WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    add_executable(desktop_account_cache_test
        app_desktop/accounts/account_cache_test.cpp)
    target_link_libraries(desktop_account_cache_test PRIVATE
        chat_desktop_account_storage)
    target_compile_features(desktop_account_cache_test PRIVATE cxx_std_20)
    add_executable(desktop_cache_protection_test
        app_desktop/desktop_cache_protection_test.cpp)
    target_link_libraries(desktop_cache_protection_test PRIVATE chat_desktop_account_storage)
    target_compile_features(desktop_cache_protection_test PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(desktop_account_cache_test PRIVATE /utf-8)
        target_compile_options(desktop_cache_protection_test PRIVATE /utf-8)
    endif()
endif()
