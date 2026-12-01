#pragma once
#include "downloads/download_history.h"
#include "downloads/download_tasks.h"
#include <QColor>
#include <QPoint>
#include <QWidget>
#include <functional>
#include <memory>
class QAbstractButton;
namespace telegram_like::client::app_desktop {
enum class DownloadHeaderAction { Close, Search, More, ClearSelection, Delete, Forward };
struct NativeDownloadRow {
    downloads::DownloadHistoryRow file;
    bool can_show_chat = false, can_forward = false;
};
class NativeDownloadsPane final : public QWidget {
public:
    using HeaderFactory = std::function<QAbstractButton*(DownloadHeaderAction, QWidget*)>;
    using ColorResolver = std::function<QColor(QString, QColor)>;
    NativeDownloadsPane(HeaderFactory, ColorResolver, QWidget* parent = nullptr);
    ~NativeDownloadsPane() override;
    void setRows(QVector<NativeDownloadRow>);
    void setTasks(QVector<downloads::DownloadTask>);
    QVector<downloads::DownloadTask> tasks() const;
    QVector<NativeDownloadRow> rows() const;
    std::optional<NativeDownloadRow> row(const QString&) const;
    QStringList selectedIds() const;
    void select(const QString&, bool selected = true);
    void clearSelection();
    QString query() const;
    void setError(const QString&);
    std::function<bool()> contextValid;
    std::function<void()> closeRequested;
    std::function<void(QString)> openRequested, showChatRequested;
    std::function<void(QString, QPoint)> contextRequested, taskContextRequested;
    std::function<void(QString)> taskCancelRequested;
    std::function<void(QPoint)> moreRequested;
    std::function<void(QStringList)> deleteRequested, forwardRequested;

protected:
    bool eventFilter(QObject*, QEvent*) override;
    bool event(QEvent*) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace telegram_like::client::app_desktop
