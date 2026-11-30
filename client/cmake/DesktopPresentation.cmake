# Included from client/src: retain its source/binary context for stable paths.
# Desktop-only text/HTML presentation; intentionally independent of Qt Widgets.
# Legacy desktop HTML/text facade stays separate from portable client state.
# Shared Qt frontend summaries are built in chat_client_presentation below.
add_library(chat_desktop_presentation STATIC
    app_desktop/desktop_chat_store.cpp
    app_desktop/desktop_chat_store.h
)
target_link_libraries(chat_desktop_presentation PUBLIC chat_client_core)
target_compile_features(chat_desktop_presentation PUBLIC cxx_std_20)

add_executable(app_desktop_store_test
    app_desktop/store_test.cpp
)

target_link_libraries(app_desktop_store_test
    PRIVATE
        chat_desktop_presentation
)
