// MCP stdio bridge for MacAPE: forwards JSON-RPC 2.0 lines to the running
// application over its local socket. The protocol and the tools live in
// MacAPE (src/app/mcpserver.cpp); this only carries lines.

#include <cstdio>

#include <QCoreApplication>
#include <QList>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLocalSocket>
#include <QTimer>

#ifdef Q_OS_UNIX
#include <poll.h>
#include <unistd.h>
#endif

#include "mcpsocket.h"

namespace {

QByteArray errorResponse(const QByteArray& request, int code, const QString& message)
{
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(request, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject())
        return {};
    const QJsonObject object = document.object();
    if (!object.contains(QStringLiteral("id")) || object.value(QStringLiteral("id")).isNull())
        return {};  // notification: no response
    QJsonObject error;
    error.insert(QStringLiteral("code"), code);
    error.insert(QStringLiteral("message"), message);
    QJsonObject response;
    response.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    response.insert(QStringLiteral("id"), object.value(QStringLiteral("id")));
    response.insert(QStringLiteral("error"), error);
    return QJsonDocument(response).toJson(QJsonDocument::Compact);
}

bool requestId(const QByteArray& line, QJsonValue& id)
{
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(line, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject())
        return false;
    const QJsonObject object = document.object();
    if (!object.contains(QStringLiteral("method")) || !object.contains(QStringLiteral("id"))
        || object.value(QStringLiteral("id")).isNull())
        return false;
    id = object.value(QStringLiteral("id"));
    return true;
}

bool isRequest(const QByteArray& line)
{
    QJsonValue id;
    return requestId(line, id);
}

bool responseId(const QByteArray& line, QJsonValue& id)
{
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(line, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject())
        return false;
    const QJsonObject object = document.object();
    if (!object.contains(QStringLiteral("id")) || object.contains(QStringLiteral("method")))
        return false;
    id = object.value(QStringLiteral("id"));
    return !id.isNull();
}

void writeStdout(const QByteArray& line)
{
    if (line.isEmpty())
        return;
    std::fwrite(line.constData(), 1, static_cast<size_t>(line.size()), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

}  // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("macape-mcp"));

    const QString socketPath = macapeMcpSocketPath();
    QLocalSocket socket;
    QByteArray stdinText;
    QByteArray pending;  // lines not yet written to MacAPE, '\n' separated
    QList<QByteArray> inFlight;  // requests sent and waiting for a response
    bool connecting = false;
    bool inputClosed = false;
    int awaiting = 0;

    const auto flushPending = [&] {
        while (!pending.isEmpty() && socket.state() == QLocalSocket::ConnectedState) {
            const qsizetype newline = pending.indexOf('\n');
            if (newline < 0)
                break;
            const QByteArray line = pending.left(newline);
            pending.remove(0, newline + 1);
            if (line.trimmed().isEmpty())
                continue;
            socket.write(line + '\n');
            if (isRequest(line))
                inFlight.append(line);
        }
        if (socket.state() == QLocalSocket::ConnectedState)
            socket.flush();
        if (inputClosed && pending.isEmpty() && awaiting == 0 && socket.bytesToWrite() == 0)
            QTimer::singleShot(0, &app, &QCoreApplication::quit);
    };

    const auto failAll = [&](const QString& message) {
        while (!pending.isEmpty()) {
            const qsizetype newline = pending.indexOf('\n');
            if (newline < 0)
                break;
            const QByteArray line = pending.left(newline);
            pending.remove(0, newline + 1);
            if (isRequest(line)) {
                if (awaiting > 0)
                    --awaiting;
                writeStdout(errorResponse(line, -32000, message));
            }
        }
        const QList<QByteArray> lost = inFlight;
        inFlight.clear();
        for (const QByteArray& line : lost) {
            if (awaiting > 0)
                --awaiting;
            writeStdout(errorResponse(line, -32000, message));
        }
        if (inputClosed && awaiting == 0)
            QTimer::singleShot(0, &app, &QCoreApplication::quit);
    };

    const auto connectToApp = [&] {
        if (socket.state() != QLocalSocket::UnconnectedState || connecting)
            return;
        connecting = true;
        socket.connectToServer(socketPath, QIODevice::ReadWrite);
    };

    QObject::connect(&socket, &QLocalSocket::connected, &app, [&] {
        connecting = false;
        flushPending();
    });
    QObject::connect(&socket, &QLocalSocket::readyRead, &app, [&] {
        static QByteArray incoming;
        incoming += socket.readAll();
        for (;;) {
            const qsizetype newline = incoming.indexOf('\n');
            if (newline < 0)
                break;
            const QByteArray line = incoming.left(newline).trimmed();
            incoming.remove(0, newline + 1);
            if (line.isEmpty())
                continue;
            QJsonValue answered;
            if (responseId(line, answered)) {
                for (qsizetype i = 0; i < inFlight.size(); ++i) {
                    QJsonValue sent;
                    if (requestId(inFlight[i], sent) && sent == answered) {
                        inFlight.removeAt(i);
                        break;
                    }
                }
                if (awaiting > 0)
                    --awaiting;
            }
            writeStdout(line);
        }
        flushPending();
    });
    QObject::connect(&socket, &QLocalSocket::disconnected, &app, [&] {
        connecting = false;
        if (!pending.isEmpty() || !inFlight.isEmpty())
            failAll(QStringLiteral("MacAPE closed the local MCP connection"));
    });
    QObject::connect(&socket, &QLocalSocket::errorOccurred, &app, [&](QLocalSocket::LocalSocketError) {
        if (socket.state() == QLocalSocket::ConnectedState)
            return;
        connecting = false;
        failAll(QStringLiteral("MacAPE is not running with MCP enabled (socket %1)").arg(socketPath));
    });

    const auto consume = [&](const QByteArray& chunk) {
        stdinText += chunk;
        for (;;) {
            const qsizetype newline = stdinText.indexOf('\n');
            if (newline < 0)
                break;
            const QByteArray line = stdinText.left(newline).trimmed();
            stdinText.remove(0, newline + 1);
            if (line.isEmpty())
                continue;
            if (isRequest(line))
                ++awaiting;
            pending += line + '\n';
        }
        if (!pending.isEmpty()) {
            connectToApp();
            flushPending();
        }
    };

#ifdef Q_OS_UNIX
    // A small poll loop rather than a QSocketNotifier: stdin may be a pipe
    // or a terminal, and ::read gives what is there without waiting once
    // poll has said it is ready.
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &app, [&] {
        if (inputClosed)
            return;
        pollfd ready{0, POLLIN, 0};
        if (::poll(&ready, 1, 0) <= 0 && !(ready.revents & (POLLHUP | POLLERR)))
            return;
        char buffer[65536];
        const ssize_t got = ::read(0, buffer, sizeof buffer);
        if (got > 0) {
            consume(QByteArray(buffer, static_cast<qsizetype>(got)));
        } else if (got == 0) {
            inputClosed = true;
            if (!stdinText.trimmed().isEmpty())
                consume("\n");
            if (pending.isEmpty() && awaiting == 0)
                app.quit();
            else
                flushPending();
        }
    });
    poll.start(10);
#else
    Q_UNUSED(consume);
#endif
    return app.exec();
}
