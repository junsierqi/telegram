# Device-local authenticated cache routing; no Qt/platform code in client_core.
target_sources(app_desktop PRIVATE
    app_desktop/accounts/account_cache.h
    app_desktop/accounts/account_cache.cpp)

if(WIN32)
    add_executable(desktop_account_cache_test
        app_desktop/accounts/account_cache_test.cpp
        app_desktop/accounts/account_cache.cpp
        app_desktop/accounts/account_registry.cpp
        app_desktop/desktop_local_passcode.cpp)
    target_link_libraries(desktop_account_cache_test PRIVATE
        chat_client_storage Qt6::Core bcrypt crypt32 user32)
    target_compile_features(desktop_account_cache_test PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(desktop_account_cache_test PRIVATE /utf-8)
    endif()
endif()
