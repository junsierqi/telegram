#pragma once

#include "async/qt_request_context.h"
#include "backend/chat_backend.h"
#include <QDialog>
#include <QPointer>
#include <QString>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

class QButtonGroup;
class QLabel;
class QPushButton;

namespace telegram_like::client::app_desktop {

struct FavoriteReactionAccount {
    std::shared_ptr<backend::ChatBackend> provider;
    std::string actor;
    std::string session;
    std::string scope;
    std::uint64_t generation = 0;
    std::function<bool()> current;
    std::function<void(const std::string&)> confirmed;
};

struct FavoriteReactionEditor {
    QDialog* dialog = nullptr;
    QButtonGroup* choices = nullptr;
    QPushButton* save = nullptr;
    QPushButton* retry = nullptr;
    QLabel* status = nullptr;
    std::shared_ptr<QString> draft;
    std::function<void(const QString&)> select;
    std::function<bool()> active;
};

class FavoriteReactionController final : public QObject {
public:
    explicit FavoriteReactionController(QObject* parent = nullptr);
    ~FavoriteReactionController() override;

    void set_account(FavoriteReactionAccount account);
    void reset();
    void ensure_loaded();
    void refresh();
    void bind(FavoriteReactionEditor editor);
    void handle_push(const std::string& envelope);
    [[nodiscard]] unsigned pending() const;
    [[nodiscard]] const backend::FavoriteReactionSettings* settings() const;

private:
    struct View {
        QPointer<QDialog> dialog;
        QPointer<QButtonGroup> choices;
        QPointer<QPushButton> save;
        QPointer<QPushButton> retry;
        QPointer<QLabel> status;
        std::shared_ptr<QString> draft;
        std::function<void(const QString&)> select;
        std::function<bool()> active;
        std::uint64_t epoch = 0;
        bool dirty = false;
    };

    bool current(std::uint64_t epoch) const;
    void apply(const backend::FavoriteReactionSettings& settings);
    void publish();
    void submit(const std::shared_ptr<View>& view);

    FavoriteReactionAccount account_;
    async::QtRequestContext requests_;
    backend::FavoriteReactionSettings settings_;
    std::vector<std::shared_ptr<View>> views_;
    QString error_;
    std::uint64_t epoch_ = 0;
    bool attempted_ = false;
    bool refreshing_ = false;
    bool saving_ = false;
};

} // namespace telegram_like::client::app_desktop
