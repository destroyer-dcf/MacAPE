#include "mcpserver.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLocalServer>
#include <QLocalSocket>
#include <QStringList>
#include <QTimer>

#include "emulator.h"
#include "mainwindow.h"
#include "mcpsocket.h"
#include "mcputil.h"
#include "core/version.h"

McpServer::McpServer(MainWindow* window, QObject* parent)
    : QObject(parent)
    , window_(window)
{
}

McpServer::~McpServer()
{
    stop();
}

QString McpServer::socketPath() const
{
    return macapeMcpSocketPath();
}

bool McpServer::isRunning() const
{
    return server_ && server_->isListening();
}

bool McpServer::start(QString* error)
{
    if (isRunning())
        return true;
    const QString path = socketPath();
    // Do not take over a socket another running MacAPE is using.
    {
        QLocalSocket probe;
        probe.connectToServer(path);
        if (probe.waitForConnected(150)) {
            probe.disconnectFromServer();
            if (error)
                *error = QStringLiteral("Another MacAPE instance is already listening on %1").arg(path);
            return false;
        }
    }
    QLocalServer::removeServer(path);
    server_ = new QLocalServer(this);
    server_->setSocketOptions(QLocalServer::UserAccessOption);
    connect(server_, &QLocalServer::newConnection, this, &McpServer::onNewConnection);
    if (!server_->listen(path)) {
        if (error)
            *error = server_->errorString();
        delete server_;
        server_ = nullptr;
        return false;
    }
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return true;
}

void McpServer::stop()
{
    if (!server_)
        return;
    const QString path = socketPath();
    server_->close();
    server_->deleteLater();
    server_ = nullptr;
    QLocalServer::removeServer(path);
    const QList<QLocalSocket*> sockets = buffers_.keys();
    buffers_.clear();
    queue_.clear();
    for (QLocalSocket* socket : sockets) {
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
}

void McpServer::onNewConnection()
{
    while (QLocalSocket* socket = server_->nextPendingConnection()) {
        buffers_.insert(socket, QByteArray());
        connect(socket, &QLocalSocket::readyRead, this, &McpServer::onReadyRead);
        connect(socket, &QLocalSocket::disconnected, this, &McpServer::onDisconnected);
    }
}

void McpServer::onReadyRead()
{
    auto* socket = qobject_cast<QLocalSocket*>(sender());
    if (!socket)
        return;
    QByteArray& buffer = buffers_[socket];
    buffer += socket->readAll();
    for (;;) {
        const qsizetype newline = buffer.indexOf('\n');
        if (newline < 0)
            break;
        const QByteArray line = buffer.left(newline).trimmed();
        buffer.remove(0, newline + 1);
        if (line.isEmpty())
            continue;
        QJsonParseError parse;
        const QJsonDocument document = QJsonDocument::fromJson(line, &parse);
        if (parse.error != QJsonParseError::NoError) {
            sendError(socket, QJsonValue(), -32700, QStringLiteral("Parse error"));
            continue;
        }
        if (!document.isObject()) {
            sendError(socket, QJsonValue(), -32600, QStringLiteral("Invalid Request"));
            continue;
        }
        enqueue(socket, document.object());
    }
    processQueue();
}

void McpServer::onDisconnected()
{
    auto* socket = qobject_cast<QLocalSocket*>(sender());
    if (!socket)
        return;
    buffers_.remove(socket);
    socket->deleteLater();
}

void McpServer::enqueue(QLocalSocket* socket, const QJsonObject& object)
{
    Request request;
    request.socket = socket;
    request.object = object;
    queue_.enqueue(request);
}

void McpServer::processQueue()
{
    if (busy_ || queue_.isEmpty())
        return;
    busy_ = true;
    const Request request = queue_.dequeue();
    if (request.socket)
        dispatch(request.socket, request.object);
    busy_ = false;
    if (!queue_.isEmpty())
        QTimer::singleShot(0, this, &McpServer::processQueue);
}

void McpServer::send(QLocalSocket* socket, const QJsonObject& object)
{
    if (!socket || socket->state() != QLocalSocket::ConnectedState)
        return;
    socket->write(QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n');
    socket->flush();
}

void McpServer::sendResult(QLocalSocket* socket, const QJsonValue& id, const QJsonObject& result)
{
    QJsonObject response;
    response.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    response.insert(QStringLiteral("id"), id);
    response.insert(QStringLiteral("result"), result);
    send(socket, response);
}

void McpServer::sendError(QLocalSocket* socket, const QJsonValue& id, int code, const QString& message)
{
    QJsonObject error;
    error.insert(QStringLiteral("code"), code);
    error.insert(QStringLiteral("message"), message);
    QJsonObject response;
    response.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    response.insert(QStringLiteral("id"), id.isUndefined() ? QJsonValue() : id);
    response.insert(QStringLiteral("error"), error);
    send(socket, response);
}

void McpServer::dispatch(QPointer<QLocalSocket> socket, const QJsonObject& object)
{
    const bool hasId = object.contains(QStringLiteral("id"));
    const QJsonValue id = object.value(QStringLiteral("id"));
    const QJsonValue methodValue = object.value(QStringLiteral("method"));
    if (!methodValue.isString()) {
        if (hasId)
            sendError(socket, id, -32600, QStringLiteral("Invalid Request"));
        return;
    }
    const QString method = methodValue.toString();
    if (method.startsWith(QLatin1String("notifications/")))
        return;
    if (method == QLatin1String("initialize")) {
        const QJsonObject params = object.value(QStringLiteral("params")).toObject();
        QString protocol = params.value(QStringLiteral("protocolVersion")).toString();
        static const QStringList supported = {
            QStringLiteral("2025-06-18"), QStringLiteral("2025-03-26"), QStringLiteral("2024-11-05")};
        if (!supported.contains(protocol))
            protocol = QStringLiteral("2025-06-18");
        QJsonObject tools;
        tools.insert(QStringLiteral("listChanged"), false);
        QJsonObject capabilities;
        capabilities.insert(QStringLiteral("tools"), tools);
        QJsonObject info;
        info.insert(QStringLiteral("name"), QStringLiteral("macape"));
        info.insert(QStringLiteral("version"), QString::fromLatin1(tuxape::versionString()));
        QJsonObject result;
        result.insert(QStringLiteral("protocolVersion"), protocol);
        result.insert(QStringLiteral("capabilities"), capabilities);
        result.insert(QStringLiteral("serverInfo"), info);
        result.insert(QStringLiteral("instructions"),
                      QStringLiteral("MacAPE emulates the Amstrad CPC. Tools control the machine, screen, "
                                     "discs, tape, snapshots, sessions, debugger and assembler."));
        if (hasId)
            sendResult(socket, id, result);
        return;
    }
    if (method == QLatin1String("ping")) {
        if (hasId)
            sendResult(socket, id, QJsonObject());
        return;
    }
    if (method == QLatin1String("tools/list")) {
        QJsonObject result;
        result.insert(QStringLiteral("tools"), toolsList());
        if (hasId)
            sendResult(socket, id, result);
        return;
    }
    if (method == QLatin1String("tools/call")) {
        const QJsonValue paramsValue = object.value(QStringLiteral("params"));
        if (!paramsValue.isObject()) {
            if (hasId)
                sendError(socket, id, -32602, QStringLiteral("Invalid params"));
            return;
        }
        const QJsonObject params = paramsValue.toObject();
        const QJsonValue nameValue = params.value(QStringLiteral("name"));
        if (!nameValue.isString()) {
            if (hasId)
                sendError(socket, id, -32602, QStringLiteral("Missing tool name"));
            return;
        }
        const QJsonValue arguments = params.value(QStringLiteral("arguments"));
        if (!arguments.isUndefined() && !arguments.isNull() && !arguments.isObject()) {
            if (hasId)
                sendError(socket, id, -32602, QStringLiteral("Tool arguments must be an object"));
            return;
        }
        const QString toolName = nameValue.toString();
        QJsonObject schema;
        for (const QJsonValue& value : toolsList()) {
            const QJsonObject tool = value.toObject();
            if (tool.value(QStringLiteral("name")).toString() == toolName) {
                schema = tool.value(QStringLiteral("inputSchema")).toObject();
                break;
            }
        }
        if (schema.isEmpty()) {
            if (hasId)
                sendError(socket, id, -32602, QStringLiteral("Unknown tool: %1").arg(toolName));
            return;
        }
        const QJsonObject callArguments = arguments.toObject();
        QString argumentError;
        if (!mcputil::validateSchema(schema, callArguments, QString(), argumentError)) {
            if (hasId)
                sendError(socket, id, -32602, QStringLiteral("Invalid arguments: %1").arg(argumentError));
            return;
        }
        bool found = false;
        const QJsonObject result = handleToolCall(toolName, callArguments, found);
        if (!found) {
            if (hasId)
                sendError(socket, id, -32602, QStringLiteral("Unknown tool: %1").arg(toolName));
            return;
        }
        if (hasId)
            sendResult(socket, id, result);
        return;
    }
    if (hasId)
        sendError(socket, id, -32601, QStringLiteral("Method not found: %1").arg(method));
}
