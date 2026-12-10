#pragma once

#include "accounts/account_session.h"

#include <QHash>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <vector>

namespace telegram_like::client::app_desktop {

enum class AccountResourceKind { Call, Capture, Playback, Viewer };

struct AccountWindowResource {
    AccountWindowResource(std::shared_ptr<accounts::AccountSession> account_session, QObject* presenter_object);
    const std::shared_ptr<accounts::AccountSession> account;
    const QPointer<QObject> presenter;
    QPointer<QObject> operation_owner;
    QPointer<QObject> panel;
};

// Primary presenters only. An archive belongs to its primary, while accepted
// account data and transports remain under the application domain's runtime.
class AccountWindowRegistry final : public QObject {
public:
    explicit AccountWindowRegistry(QObject* parent = nullptr);
    bool bind(const QString& account_key, QObject* window);
    void unbind(QObject* window);
    QObject* find(const QString& account_key) const;
    QString account_key(QObject* window) const;
    std::vector<QPointer<QObject>> windows() const;
    void note_active(QObject* window);
    QObject* last_active() const;
    std::shared_ptr<AccountWindowResource> reserve_resource(AccountResourceKind kind, QObject* presenter,
        const std::shared_ptr<accounts::AccountSession>& account);
    std::shared_ptr<AccountWindowResource> resource(AccountResourceKind kind) const;
    std::shared_ptr<AccountWindowResource> handoff_resource(AccountResourceKind kind, QObject* presenter,
        const std::shared_ptr<accounts::AccountSession>& account,
        const std::shared_ptr<AccountWindowResource>& stopped);
    bool resource_pinned(const QString& account_key) const;

private:
    QHash<QString, QPointer<QObject>> windows_;
    QHash<QObject*, QString> accounts_;
    QHash<QObject*, QMetaObject::Connection> destruction_connections_;
    QPointer<QObject> last_active_;
    // Panels and captured operations hold leases. The weak index needs no
    // cross-thread mutation when the final worker releases its reservation.
    QHash<int, std::weak_ptr<AccountWindowResource>> resources_;
};

} // namespace telegram_like::client::app_desktop
