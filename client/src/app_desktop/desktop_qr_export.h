#pragma once

#include <QObject>
#include <QImage>
#include <QThreadPool>
#include <atomic>
#include <functional>
#include <memory>

namespace telegram_like::client::app_desktop {

// Immutable QR composition may use Qt GUI font resources. Own its workers until
// they finish, before QApplication starts tearing those resources down.
class NativeQrExportQueue final : public QObject {
public:
    explicit NativeQrExportQueue(QObject* parent=nullptr);
    ~NativeQrExportQueue() override;
    bool submit(std::function<QImage()> compose,std::function<void(QImage)> completed);
    void stop();
    [[nodiscard]] bool accepting()const;
    [[nodiscard]] int activeCount()const;
private:
    struct State {std::atomic<bool> stopping=false;};
    std::shared_ptr<State> state_;
    QThreadPool pool_;
};

} // namespace telegram_like::client::app_desktop
