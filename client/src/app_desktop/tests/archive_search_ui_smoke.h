#pragma once

#include <QString>

#include <functional>

class QLineEdit;
class QListWidget;
class QWidget;

namespace telegram_like::client::app_desktop {
class ArchiveSearchController;
class NativeArchiveHeader;
struct ArchiveSearchUiSmokeActions {
    QWidget* main_window = nullptr;
    QWidget* archive_window = nullptr;
    NativeArchiveHeader* main_header = nullptr;
    NativeArchiveHeader* archive_header = nullptr;
    ArchiveSearchController* controller = nullptr;
    QLineEdit* input = nullptr;
    QListWidget* list = nullptr;
    int message_role = 0;
    QString evidence;
    std::function<void()> show_main_archive;
    std::function<void()> open_archive_row_menu;
    std::function<bool()> primary_unchanged;
    std::function<bool()> cold_loaded;
    std::function<bool()> cold_visible;
    std::function<void(bool)> set_dark;
};
void verify_archive_search_ui(const ArchiveSearchUiSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
