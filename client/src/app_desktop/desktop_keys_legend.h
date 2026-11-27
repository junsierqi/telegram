#pragma once
#include "app_desktop/desktop_widgets.h"
#include <memory>

class QScrollArea;
class QToolButton;

namespace telegram_like::client::app_desktop {
QJsonObject nativeKeysLegendCatalog();
QString nativeSettingsHelpText(const char* key);
QIcon nativeSettingsHelpIcon(const QString& key,const QColor& color);
void installNativeKeysLegendHotkey(QWidget* window,std::function<void()> toggle);

// Read-only source legend. The editable shortcut preferences remain separate.
class NativeKeysLegendContent final : public QWidget {
public:
    explicit NativeKeysLegendContent(std::shared_ptr<NativeShortcutBindings> bindings,QWidget* parent=nullptr);
    ~NativeKeysLegendContent() override;
    void refresh();
    int layoutForWidth(int width);
    QJsonArray layoutSnapshot() const;
    int columnCount() const;
    int rowCount() const;
protected:
    void resizeEvent(QResizeEvent*) override;
    void paintEvent(QPaintEvent*) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class NativeKeysLegendDialog final : public NativeResponsiveDialog {
public:
    explicit NativeKeysLegendDialog(std::shared_ptr<NativeShortcutBindings> bindings,
        QWidget* parent=nullptr,QScrollArea* scroll=nullptr,QToolButton* close=nullptr);
    QSize nativeSizeForParent(QSize parentSize) override;
    NativeKeysLegendContent* content() const { return content_; }
protected:
    void resizeEvent(QResizeEvent*) override;
    void paintEvent(QPaintEvent*) override;
private:
    QScrollArea* scroll_;
    NativeKeysLegendContent* content_;
    QToolButton* close_;
};
} // namespace telegram_like::client::app_desktop
