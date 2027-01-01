/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ws_server.h"

#if VIOSPICE_HAS_QT_WEBSOCKETS

#include <QJsonArray>
#include <QFileInfo>
#include <QDir>
#include <QSaveFile>
#include <QRandomGenerator>
#include <QUrlQuery>
#include <QApplication>
#include <QDebug>
#include <QTimer>

WsServer* WsServer::s_instance = nullptr;

WsServer* WsServer::instance() { return s_instance; }
void WsServer::setInstance(WsServer* s) { s_instance = s; }

WsServer::WsServer(quint16 port, QObject* parent)
    : QObject(parent)
    , m_server(new QWebSocketServer("VioSpice State Bridge", QWebSocketServer::NonSecureMode, this))
    , m_port(port)
{
    connect(m_server, &QWebSocketServer::newConnection, this, &WsServer::onNewConnection);
}

WsServer::~WsServer()
{
    stop();
}

void WsServer::initAuthToken()
{
    const QByteArray envToken = qgetenv("VIOSPICE_WS_TOKEN").trimmed();
    if (!envToken.isEmpty()) {
        m_authToken = QString::fromUtf8(envToken);
        return;
    }
    QByteArray raw(32, Qt::Uninitialized);
    for (int i = 0; i < raw.size(); i += 4) {
        const quint32 r = QRandomGenerator::system()->generate();
        raw[i] = static_cast<char>((r >> 24) & 0xFF);
        raw[i + 1] = static_cast<char>((r >> 16) & 0xFF);
        raw[i + 2] = static_cast<char>((r >> 8) & 0xFF);
        raw[i + 3] = static_cast<char>(r & 0xFF);
    }
    m_authToken = QString::fromLatin1(raw.toHex());
}

bool WsServer::verifyAuthToken(QWebSocket* socket) const
{
    if (!socket || m_authToken.isEmpty()) return false;
    QByteArray provided;
    const QUrlQuery query(socket->requestUrl());
    if (query.hasQueryItem(QStringLiteral("token"))) {
        provided = query.queryItemValue(QStringLiteral("token")).toUtf8();
    } else {
        const QByteArray authHeader = socket->request().rawHeader("Authorization").trimmed();
        if (authHeader.startsWith("Bearer ") || authHeader.startsWith("bearer ")) {
            provided = authHeader.mid(7).trimmed();
        }
    }
    const QByteArray expected = m_authToken.toUtf8();
    if (provided.size() != expected.size()) return false;
    unsigned char diff = 0;
    for (int i = 0; i < expected.size(); ++i) {
        diff |= static_cast<unsigned char>(provided[i] ^ expected[i]);
    }
    return diff == 0;
}

bool WsServer::isPathWithinAllowedRoots(const QString& requestedPath, QString* canonicalOut) const
{
    if (requestedPath.isEmpty() || requestedPath.contains(QChar('\0'))) return false;
    QFileInfo reqInfo(requestedPath);
    QString canonicalTarget = reqInfo.canonicalFilePath();
    if (canonicalTarget.isEmpty()) {
        const QString parentCanon = QFileInfo(reqInfo.absolutePath()).canonicalFilePath();
        if (parentCanon.isEmpty()) return false;
        canonicalTarget = QDir::cleanPath(QDir(parentCanon).filePath(reqInfo.fileName()));
    }

    QStringList allowedRoots;
    const QString cwdCanon = QFileInfo(QDir::currentPath()).canonicalFilePath();
    if (!cwdCanon.isEmpty()) allowedRoots.append(cwdCanon);

    if (!m_state.currentFile.isEmpty()) {
        const QString curDir = QFileInfo(m_state.currentFile).absolutePath();
        const QString curCanon = QFileInfo(curDir).canonicalFilePath();
        if (!curCanon.isEmpty() && !allowedRoots.contains(curCanon)) {
            allowedRoots.append(curCanon);
        }
    }

    for (const auto& ed : m_state.openEditors) {
        if (ed.filePath.isEmpty()) continue;
        const QString edDir = QFileInfo(ed.filePath).absolutePath();
        const QString edCanon = QFileInfo(edDir).canonicalFilePath();
        if (!edCanon.isEmpty() && !allowedRoots.contains(edCanon)) {
            allowedRoots.append(edCanon);
        }
    }

    for (const QString& root : allowedRoots) {
        const QString cleanRoot = QDir::cleanPath(root);
        if (canonicalTarget == cleanRoot || canonicalTarget.startsWith(cleanRoot + QLatin1Char('/'))) {
            if (canonicalOut) *canonicalOut = canonicalTarget;
            return true;
        }
    }
    return false;
}

void WsServer::start()
{
    initAuthToken();
    if (!m_server->listen(QHostAddress::LocalHost, m_port)) {
        qWarning() << "[WsServer] Failed to listen on 127.0.0.1:" << m_port << ":" << m_server->errorString();
        return;
    }
    qDebug() << "[WsServer] Listening on 127.0.0.1:" << m_port;
}

void WsServer::stop()
{
    m_server->close();
    QList<WsClient*> clientsToClose;
    {
        QMutexLocker lock(&m_mutex);
        clientsToClose = m_clients;
        m_clients.clear();
        m_subscribers.clear();
    }
    for (auto* c : clientsToClose) {
        if (c->socket) {
            c->socket->disconnect(this);
            c->socket->close();
        }
        delete c;
    }
}

bool WsServer::isRunning() const
{
    return m_server->isListening();
}

void WsServer::setState(const AppState& state)
{
    QMutexLocker lock(&m_mutex);
    m_state = state;
}

QList<ClientInfo> WsServer::connectedClients() const
{
    QMutexLocker lock(const_cast<QMutex*>(&m_mutex));
    QList<ClientInfo> list;
    for (auto* c : m_clients) {
        if (c && c->socket) {
            list.append({c->name.isEmpty() ? "Unknown Agent" : c->name, c->socket->peerAddress().toString()});
        }
    }
    return list;
}

// ── Connection handling ────────────────────────────────────────────

void WsServer::onNewConnection()
{
    QWebSocket* socket = m_server->nextPendingConnection();
    if (!socket) return;

    if (!verifyAuthToken(socket)) {
        qWarning() << "[WsServer] Rejecting unauthorized WebSocket connection from" << socket->peerAddress().toString();
        socket->close(QWebSocketProtocol::CloseCodePolicyViolated, QStringLiteral("Unauthorized"));
        socket->deleteLater();
        return;
    }

    auto* client = new WsClient();
    client->socket = socket;

    connect(socket, &QWebSocket::textMessageReceived, this, &WsServer::onTextMessageReceived);
    connect(socket, &QWebSocket::disconnected, this, &WsServer::onSocketDisconnected);

    int total = 0;
    {
        QMutexLocker lock(&m_mutex);
        m_clients.append(client);
        total = m_clients.size();
    }

    qDebug() << "[WsServer] WebSocket client connected. Total:" << total;
    emit clientConnected();
}

void WsServer::onTextMessageReceived(const QString& message)
{
    QPointer<QWebSocket> socket = qobject_cast<QWebSocket*>(sender());
    if (!socket) return;

    // Parse JSON-RPC
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(message.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError) {
        QJsonObject errObj = makeError(-1, -32700, "Parse error: " + err.errorString());
        if (socket && socket->state() == QAbstractSocket::ConnectedState) {
            socket->sendTextMessage(QJsonDocument(errObj).toJson(QJsonDocument::Compact));
        }
        return;
    }

    QJsonObject request = doc.object();
    QJsonObject response = handleRequest(request, socket.data());
    if (!response.isEmpty() && socket && socket->state() == QAbstractSocket::ConnectedState) {
        socket->sendTextMessage(QJsonDocument(response).toJson(QJsonDocument::Compact));
    }
}

void WsServer::onSocketDisconnected()
{
    QPointer<QWebSocket> socket = qobject_cast<QWebSocket*>(sender());
    if (!socket) return;

    int total = 0;
    bool removed = false;
    {
        QMutexLocker lock(&m_mutex);
        for (int i = m_clients.size() - 1; i >= 0; --i) {
            if (m_clients[i]->socket == socket) {
                m_subscribers.removeAll(m_clients[i]);
                delete m_clients[i];
                m_clients.removeAt(i);
                removed = true;
            }
        }
        total = m_clients.size();
    }
    if (removed) {
        qDebug() << "[WsServer] Client disconnected. Total:" << total;
        emit clientDisconnected();
    }
    if (socket) socket->deleteLater();
}

// ── JSON-RPC dispatch ──────────────────────────────────────────────

QJsonObject WsServer::handleRequest(const QJsonObject& request, QWebSocket* senderSocket)
{
    QString jsonrpc = request["jsonrpc"].toString();
    if (jsonrpc != "2.0") {
        int id = request["id"].isDouble() ? request["id"].toInt() : -1;
        return makeError(id, -32600, "Invalid Request: jsonrpc must be 2.0");
    }

    QString method = request["method"].toString();
    if (method.isEmpty()) {
        int id = request["id"].isDouble() ? request["id"].toInt() : -1;
        return makeError(id, -32600, "Invalid Request: method is required");
    }

    QJsonValue idVal = request["id"];
    bool hasId = !idVal.isNull();

    QJsonObject params;
    if (request.contains("params") && request["params"].isObject()) {
        params = request["params"].toObject();
    }

    QJsonObject result = handleMethod(method, params, senderSocket);

    if (hasId && !result.isEmpty()) {
        int id = idVal.isDouble() ? idVal.toInt() : 0;
        return makeResponse(id, result);
    }

    return {};
}

QJsonObject WsServer::handleMethod(const QString& method, const QJsonObject& params, QWebSocket* senderSocket)
{
    if (method == "state.get") {
        QMutexLocker lock(&m_mutex);
        return stateGet();
    } else if (method == "client.identify") {
        QString name = params["name"].toString();
        bool identified = false;
        {
            QMutexLocker lock(&m_mutex);
            for (auto* c : m_clients) {
                if (c->socket == senderSocket) {
                    c->name = name;
                    identified = true;
                    break;
                }
            }
        }
        if (identified) {
            qDebug() << "[WsServer] Client identified as:" << name;
            emit clientConnected(); // Re-emit outside lock so UI can update with name
        }
        return {{"status", "identified"}, {"name", name}};
    } else if (method == "events.subscribe") {
        QMutexLocker lock(&m_mutex);
        WsClient* client = nullptr;
        for (auto* c : m_clients) { if (c->socket == senderSocket) { client = c; break; } }
        eventsSubscribe(client);
        return {{"status", "subscribed"}};
    } else if (method == "events.unsubscribe") {
        QMutexLocker lock(&m_mutex);
        WsClient* client = nullptr;
        for (auto* c : m_clients) { if (c->socket == senderSocket) { client = c; break; } }
        eventsUnsubscribe(client);
        return {{"status", "unsubscribed"}};
    } else if (method == "command.execute") {
        return commandExecute(params);
    }

    return makeError(0, -32601, "Method not found: " + method);
}

// ── Method implementations ─────────────────────────────────────────

QJsonObject WsServer::stateGet()
{
    QJsonObject state;
    state["protocolVersion"] = 1;
    state["timestamp"] = QDateTime::currentMSecsSinceEpoch() / 1000;
    state["activeWindow"] = m_state.activeWindow;
    state["currentFile"] = m_state.currentFile;
    state["fileType"] = m_state.fileType;
    state["cursorPosition"] = QJsonObject{{"x", m_state.cursorX}, {"y", m_state.cursorY}};

    QJsonArray tabs;
    for (const QString& t : m_state.openTabs) tabs.append(t);
    state["openTabs"] = tabs;

    QJsonArray comps;
    for (const QString& c : m_state.selectedComponents) comps.append(c);
    state["selectedComponents"] = comps;

    state["simulationRunning"] = m_state.simulationRunning;
    state["lastSimulation"] = QJsonObject{
        {"file", m_state.simLastFile},
        {"analysis", m_state.simLastAnalysis},
        {"status", m_state.simLastStatus},
        {"timestamp", m_state.simLastTimestamp}
    };
    state["unsavedChanges"] = m_state.unsavedChanges;

    // Collect all open editor windows from top-level widgets
    QJsonArray editors;
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget* w : widgets) {
        if (!w || !w->isVisible()) continue;
        EditorWindow ew;
        QString objName = w->objectName();

        if (objName == "SchematicEditor") {
            ew.type = "schematic";
            ew.filePath = w->property("currentFilePath").toString();
            ew.unsaved = w->property("unsavedChanges").toBool();
        } else if (objName == "PCBEditor") {
            ew.type = "pcb";
            ew.filePath = w->property("currentFilePath").toString();
            ew.unsaved = w->property("unsavedChanges").toBool();
        } else if (objName == "SymbolEditor") {
            ew.type = "symbol";
            ew.filePath = w->property("currentFilePath").toString();
            ew.unsaved = w->property("unsavedChanges").toBool();
        } else if (objName == "ProjectManager") {
            ew.type = "project";
        } else if (objName == "NetlistEditor") {
            ew.type = "netlist";
        }

        if (ew.type != "none") {
            QFileInfo fi(ew.filePath);
            ew.fileName = fi.fileName();
            ew.windowTitle = w->windowTitle();

            QJsonObject obj;
            obj["type"] = ew.type;
            obj["filePath"] = ew.filePath;
            obj["fileName"] = ew.fileName;
            obj["unsaved"] = ew.unsaved;
            obj["windowTitle"] = ew.windowTitle;
            editors.append(obj);
        }
    }
    state["openEditors"] = editors;

    // Also include a flat list of all active file paths for quick AI access
    QJsonArray activeFiles;
    for (const QJsonValue& ed : editors) {
        QJsonObject obj = ed.toObject();
        if (obj.contains("filePath") && !obj["filePath"].toString().isEmpty()) {
            activeFiles.append(obj["filePath"].toString());
        }
    }
    state["activeFiles"] = activeFiles;

    return state;
}

void WsServer::eventsSubscribe(WsClient* client)
{
    if (!client || m_subscribers.contains(client)) return;
    m_subscribers.append(client);
    qDebug() << "[WsServer] Client subscribed to events. Total:" << m_subscribers.size();
}

void WsServer::eventsUnsubscribe(WsClient* client)
{
    if (!client) return;
    m_subscribers.removeAll(client);
    qDebug() << "[WsServer] Client unsubscribed from events. Total:" << m_subscribers.size();
}

QJsonObject WsServer::commandExecute(const QJsonObject& params)
{
    QString command = params["command"].toString();
    QJsonObject args = params["args"].toObject();

    if (command == "file.open") {
        QString path = args["path"].toString();
        if (path.isEmpty()) return makeError(0, -32602, "path is required");
        return {{"status", "queued"}, {"path", path}};
    } else if (command == "simulation.run") {
        QString analysis = args.value("analysis").toString("tran");
        QString file = args["file"].toString();
        return {{"status", "queued"}, {"analysis", analysis}, {"file", file}};
    } else if (command == "file.getContent") {
        QString type = args["type"].toString();
        QString filePath;

        if (args.contains("path") && !args["path"].toString().isEmpty()) {
            filePath = args["path"].toString();
        } else {
            const auto widgets = QApplication::topLevelWidgets();
            for (QWidget* w : widgets) {
                if (!w || !w->isVisible()) continue;
                QString objName = w->objectName();
                bool match = (type == "schematic" && objName == "SchematicEditor") ||
                             (type == "pcb" && objName == "PCBEditor") ||
                             (type == "symbol" && objName == "SymbolEditor") ||
                             (type.isEmpty() && (objName == "SchematicEditor" || objName == "PCBEditor" || objName == "SymbolEditor"));
                if (match) {
                    filePath = w->property("currentFilePath").toString();
                    break;
                }
            }
        }

        if (filePath.isEmpty()) {
            return makeError(0, -32602, "No active " + (type.isEmpty() ? "editor" : type) + " file found");
        }

        QString canonicalPath;
        bool allowed = false;
        {
            QMutexLocker lock(&m_mutex);
            allowed = isPathWithinAllowedRoots(filePath, &canonicalPath);
        }
        if (!allowed) {
            return makeError(0, -32602, "Access denied: path is outside allowed project roots");
        }

        QFile file(canonicalPath);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            return makeError(0, -32603, "Cannot read file: " + canonicalPath);
        }

        QString content = QString::fromUtf8(file.readAll());
        file.close();

        QFileInfo fi(canonicalPath);
        return {
            {"path", canonicalPath},
            {"fileName", fi.fileName()},
            {"size", content.size()},
            {"content", content}
        };
    } else if (command == "file.reload") {
        emit remoteFileUpdated("", "");
        return {{"status", "ok"}, {"message", "All editors reloaded from disk"}};
    } else if (command == "file.setContent") {
        QString filePath = args["path"].toString();
        QString content = args["content"].toString();

        if (filePath.isEmpty() || content.isEmpty()) {
            return makeError(0, -32602, "path and content are required");
        }

        QString canonicalPath;
        bool allowed = false;
        {
            QMutexLocker lock(&m_mutex);
            allowed = isPathWithinAllowedRoots(filePath, &canonicalPath);
        }
        if (!allowed) {
            return makeError(0, -32602, "Access denied: path is outside allowed project roots");
        }

        QSaveFile file(canonicalPath);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
            return makeError(0, -32603, "Cannot write file: " + canonicalPath);
        }

        const QByteArray payload = content.toUtf8();
        if (file.write(payload) != payload.size() || !file.commit()) {
            file.cancelWriting();
            return makeError(0, -32603, "Failed to commit file write: " + canonicalPath);
        }

        QFileInfo fi(canonicalPath);
        // Emit and broadcast outside m_mutex to avoid self-deadlock
        emit remoteFileUpdated(canonicalPath, content);
        broadcastEvent("file.updated", {
            {"path", canonicalPath},
            {"fileName", fi.fileName()},
            {"size", content.size()}
        });

        return {
            {"status", "ok"},
            {"path", canonicalPath},
            {"fileName", fi.fileName()},
            {"size", content.size()}
        };
    }

    return makeError(0, -32601, "Unknown command: " + command);
}

// ── Broadcast ──────────────────────────────────────────────────────

void WsServer::broadcastEvent(const QString& eventName, const QJsonObject& data)
{
    QJsonObject notification = makeNotification("events.push", {
        {"event", eventName},
        {"data", data}
    });
    const QString json = QJsonDocument(notification).toJson(QJsonDocument::Compact);

    QList<QPointer<QWebSocket>> sockets;
    {
        QMutexLocker lock(&m_mutex);
        for (auto* sub : m_subscribers) {
            if (sub && sub->socket) {
                sockets.append(sub->socket);
            }
        }
    }

    for (const auto& sock : sockets) {
        if (sock && sock->state() == QAbstractSocket::ConnectedState) {
            sock->sendTextMessage(json);
        }
    }
}

// ── Helpers ────────────────────────────────────────────────────────

QJsonObject WsServer::makeResponse(int id, const QJsonValue& result)
{
    return {{"jsonrpc", "2.0"}, {"id", id}, {"result", result}};
}

QJsonObject WsServer::makeError(int id, int code, const QString& message)
{
    return {
        {"jsonrpc", "2.0"},
        {"id", id},
        {"error", QJsonObject{{"code", code}, {"message", message}}}
    };
}

QJsonObject WsServer::makeNotification(const QString& method, const QJsonObject& params)
{
    return {{"jsonrpc", "2.0"}, {"method", method}, {"params", params}};
}

void WsServer::sendToClient(WsClient* client, const QJsonObject& obj)
{
    if (client && client->socket && client->socket->state() == QAbstractSocket::ConnectedState) {
        client->socket->sendTextMessage(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    }
}

#endif // VIOSPICE_HAS_QT_WEBSOCKETS
