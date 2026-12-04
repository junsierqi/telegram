#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class QWidget;
class QListWidget;
class QListWidgetItem;

namespace telegram_like::client::app_desktop {
class ContactSelectionController final : public QObject {
public:
    explicit ContactSelectionController(QListWidget* list);

    [[nodiscard]] bool selecting() const noexcept { return selecting_; }
    [[nodiscard]] bool busy() const noexcept { return busy_; }
    [[nodiscard]] bool blocks_navigation() const noexcept { return selecting_ || busy_ || block_open_; }
    [[nodiscard]] int selected_count() const;
    [[nodiscard]] std::optional<std::vector<std::string>> selected_ids() const;
    void begin(QListWidgetItem* item);
    void clear();
    void restore_selection(const std::vector<std::string>& ids);
    void set_busy(bool busy);

    std::function<void()> changed;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    [[nodiscard]] bool eligible(const QListWidgetItem* item) const;
    void enter_mode();
    void leave_mode(bool preserve_gesture);
    void refresh_selection();
    void publish();
    void release_gesture();

    QPointer<QListWidget> list_;
    // The private model may reset after the viewport dies during list teardown.
    QPointer<QWidget> viewport_;
    bool selecting_ = false;
    bool busy_ = false;
    bool updating_ = false;
    bool block_open_ = false;
    bool selection_gesture_ = false;
    std::size_t input_generation_ = 0;
    QElapsedTimer last_selection_release_;
};
} // namespace telegram_like::client::app_desktop
