#pragma once

#include <QListWidget>
#include <QString>

namespace telegram_like::client::app_desktop {
inline constexpr int contact_section_role = Qt::UserRole + 51;
inline constexpr int contact_section_height = 29;

[[nodiscard]] QString contact_name_sort_key(const QString& name);
[[nodiscard]] QString contact_section_label(const QString& name);
void refresh_contact_sections(QListWidget* list, const QString& query);
} // namespace telegram_like::client::app_desktop
