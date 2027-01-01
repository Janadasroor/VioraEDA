/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "extension_events.h"
#include <QDebug>
#include <QDateTime>

namespace IDE {

ExtensionEventBus& eventBus() {
    static ExtensionEventBus instance;
    return instance;
}

ExtensionEventBus::ExtensionEventBus(QObject* parent)
    : QObject(parent) {
}

void ExtensionEventBus::subscribe(const QString& extensionId, const QString& eventName,
                                  std::function<void(const ExtensionEvent&)> callback) {
    EventSubscription sub;
    sub.extensionId = extensionId;
    sub.eventName = eventName;
    sub.callback = callback;

    m_subscriptions[eventName].append(sub);
    qDebug() << "[EventBus]" << extensionId << "subscribed to" << eventName;
}

void ExtensionEventBus::unsubscribe(const QString& extensionId, const QString& eventName) {
    auto& subs = m_subscriptions[eventName];
    for (int i = subs.size() - 1; i >= 0; --i) {
        if (subs[i].extensionId == extensionId) {
            subs.removeAt(i);
        }
    }
}

void ExtensionEventBus::unsubscribeAll(const QString& extensionId) {
    for (auto it = m_subscriptions.begin(); it != m_subscriptions.end(); ++it) {
        auto& subs = it.value();
        for (int i = subs.size() - 1; i >= 0; --i) {
            if (subs[i].extensionId == extensionId) {
                subs.removeAt(i);
            }
        }
    }
}

void ExtensionEventBus::emitEvent(const QString& senderId, const QString& eventName,
                                  const QVariant& data) {
    ExtensionEvent event;
    event.name = eventName;
    event.senderId = senderId;
    event.data = data;
    event.timestamp = QDateTime::currentMSecsSinceEpoch();

    qDebug() << "[EventBus]" << senderId << "emitted" << eventName;

    // Snapshot subscriber lists before invoking callbacks to prevent re-entrant iterator invalidation
    QList<EventSubscription> directSubs;
    auto it = m_subscriptions.constFind(eventName);
    if (it != m_subscriptions.constEnd()) {
        directSubs = it.value();
    }
    for (const auto& sub : directSubs) {
        if (sub.extensionId != senderId && sub.callback) {
            sub.callback(event);
        }
    }

    QList<EventSubscription> wildcardSubs;
    auto wildcard = m_subscriptions.constFind("*");
    if (wildcard != m_subscriptions.constEnd()) {
        wildcardSubs = wildcard.value();
    }
    for (const auto& sub : wildcardSubs) {
        if (sub.extensionId != senderId && sub.callback) {
            sub.callback(event);
        }
    }

    Q_EMIT eventEmitted(senderId, eventName, data);
}

QStringList ExtensionEventBus::subscribedEvents(const QString& extensionId) const {
    QStringList events;
    for (auto it = m_subscriptions.constBegin(); it != m_subscriptions.constEnd(); ++it) {
        for (const auto& sub : it.value()) {
            if (sub.extensionId == extensionId) {
                events.append(it.key());
                break;
            }
        }
    }
    return events;
}

int ExtensionEventBus::subscriptionCount() const {
    int count = 0;
    for (auto it = m_subscriptions.constBegin(); it != m_subscriptions.constEnd(); ++it) {
        count += it.value().size();
    }
    return count;
}

void ExtensionEventBus::clearAll() {
    m_subscriptions.clear();
}

} // namespace IDE
