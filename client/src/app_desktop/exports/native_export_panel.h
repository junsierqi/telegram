#pragma once
#include "exports/export_options.h"
#include <QColor>
#include <QDialog>
#include <functional>
#include <memory>
class QAbstractButton;
namespace telegram_like::client::app_desktop {
class NativeExportPanel final:public QDialog {
public:
 using HeaderFactory=std::function<QAbstractButton*(QWidget*)>;
 using ButtonFactory=std::function<QAbstractButton*(QString,QWidget*)>;
 using ColorResolver=std::function<QColor(QString,QColor)>;
 NativeExportPanel(HeaderFactory,ButtonFactory,ColorResolver,QWidget* parent=nullptr);
 ~NativeExportPanel()override;
 bool setState(exports::ExportOptions,QString directory);
 exports::ExportOptions options()const;
 QString directory()const;
 void setError(QString);
 void setRunning(bool);
 std::function<bool()> valid;
 std::function<void()> changed;
 std::function<void(exports::ExportOptions,QString)> requestExport;
 std::function<void(QString,std::function<void(QString)>)> chooseDirectory;
protected:
 bool event(QEvent*)override;
 bool eventFilter(QObject*,QEvent*)override;
private:
 struct Impl;std::unique_ptr<Impl> impl_;
};
}
