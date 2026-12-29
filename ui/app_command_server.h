/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef UI_COMMAND_SERVER_H
#define UI_COMMAND_SERVER_H

#include <QObject>
#if VIOSPICE_HAS_QT_WEBSOCKETS
#include <QWebSocketServer>
#include <QWebSocket>
#endif
#include <QTcpServer>
#include <QTcpSocket>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QVariantMap>
#include <QAction>
#include <QHash>
#include <functional>
#include <mutex>

/**
 * @brief WebSocket server that allows Python scripts to interact with the GUI.
 */
class UICommandServer : public QObject {
    Q_OBJECT
public:
    static UICommandServer& instance();

    /** Start listening on the given port (default 18790). */
    bool start(int port = 18790);

    /** Stop the server and disconnect all clients. */
    void stop();

    /** Returns true if the server is running. */
    bool isRunning() const;

    /** Get the port the server is listening on. */
    int port() const { return m_port; }

    /** Get the per-session authentication token required for incoming commands. */
    QString authToken() const { return m_authToken; }

    /** Path to the 0600 token file written while the server is running. */
    static QString tokenFilePath();

    /** Register a handler for custom commands. */
    using CommandHandler = std::function<QVariantMap(const QVariantMap&)>;
    void registerCommand(const QString& cmd, CommandHandler handler);

    /** Broadcast a message to all connected Python clients. */
    void broadcastToClients(const QVariantMap& message);

Q_SIGNALS:
    /** Emitted when a Python client sends a command. */
    void commandReceived(const QString& command, const QVariantMap& params);

    /** Emitted when a registered menu item is clicked. */
    void menuItemTriggered(const QString& menuItemId);

private Q_SLOTS:
    void onNewConnection();
    void onTextMessageReceived(const QString& message);
    void onDisconnected();

private:
    explicit UICommandServer(QObject* parent = nullptr);
    ~UICommandServer();

    QVariantMap handleCommand(const QVariantMap& request);
#if VIOSPICE_HAS_QT_WEBSOCKETS
    void sendResponse(QWebSocket* client, const QVariantMap& response);
    QWebSocketServer* m_server = nullptr;
    QList<QWebSocket*> m_clients;
#endif
    // Fallback TCP Server (always available)
    QTcpServer* m_tcpServer = nullptr;
    QList<QTcpSocket*> m_tcpClients;
    QHash<QTcpSocket*, QByteArray> m_tcpBuffers;

    int m_port = 18790;
    QString m_authToken;
    std::mutex m_mutex;

    void initAuthToken();
    void removeAuthTokenFile();
    bool validateAuthToken(const QVariantMap& request) const;
    static bool isSafeScreenshotPath(const QString& path);

    // Registered command handlers
    QMap<QString, CommandHandler> m_commandHandlers;

    // Registered menu items: id -> {menu, label, pythonCode}
    struct MenuItem {
        QString menu;
        QString label;
        QString pythonCode;
        QAction* action = nullptr;
    };
    QMap<QString, MenuItem> m_menuItems;

    // Callback for when a menu item is triggered
    void onMenuItemTriggered(const QString& id);

    // UI integration hooks (to be connected by the GUI)
    std::function<void(const QString& title, const QString& text)> m_showMessageFn;
    std::function<QAction*(const QString& menu, const QString& label, std::function<void()>)> m_addMenuItemFn;
    std::function<void(const QString& menu, const QString& label)> m_removeMenuItemFn;
    std::function<QVariantMap()> m_getSchematicContextFn;
    std::function<QVariantMap(const QString& code)> m_runPythonCodeFn;
    std::function<bool(const QString& path)> m_openSchematicFn;
    std::function<bool(const QString& path)> m_openProjectFn;
    std::function<void(const QString& path)> m_loadSimResultsFn;

public:
    // Set UI integration hooks (called by the GUI on startup)
    void setShowMessageFn(std::function<void(const QString&, const QString&)> fn) { m_showMessageFn = std::move(fn); }
    void setAddMenuItemFn(std::function<QAction*(const QString&, const QString&, std::function<void()>)> fn) { m_addMenuItemFn = std::move(fn); }
    void setRemoveMenuItemFn(std::function<void(const QString&, const QString&)> fn) { m_removeMenuItemFn = std::move(fn); }
    void setGetSchematicContextFn(std::function<QVariantMap()> fn) { m_getSchematicContextFn = std::move(fn); }
    void setRunPythonCodeFn(std::function<QVariantMap(const QString&)> fn) { m_runPythonCodeFn = std::move(fn); }
    void setOpenSchematicFn(std::function<bool(const QString&)> fn) { m_openSchematicFn = std::move(fn); }
    void setOpenProjectFn(std::function<bool(const QString&)> fn) { m_openProjectFn = std::move(fn); }
    void setLoadSimResultsFn(std::function<void(const QString&)> fn) { m_loadSimResultsFn = std::move(fn); }
};

#endif // UI_COMMAND_SERVER_H
