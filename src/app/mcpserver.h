#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QQueue>
#include <QString>

class QLocalServer;
class QLocalSocket;
class MainWindow;

// Local MCP server: one JSON-RPC 2.0 object per line over a Unix socket
// belonging to the user. It lives in the window's GUI thread; requests that
// wait for the machine spin a local event loop, so the interface stays up.
class McpServer : public QObject {
    Q_OBJECT

public:
    explicit McpServer(MainWindow* window, QObject* parent = nullptr);
    ~McpServer() override;

    bool start(QString* error = nullptr);
    void stop();
    bool isRunning() const;
    QString socketPath() const;

private slots:
    void onNewConnection();
    void onReadyRead();
    void onDisconnected();

private:
    struct Request {
        QPointer<QLocalSocket> socket;
        QJsonObject object;
    };

    MainWindow* window_;
    QLocalServer* server_ = nullptr;
    QHash<QLocalSocket*, QByteArray> buffers_;
    QQueue<Request> queue_;
    bool busy_ = false;
    QString sessionFile_;  // where the running session recording will go
    QHash<int, quint64> tapGenerations_;  // last tap per CPC key; older timers do nothing
    QHash<QString, QString> recordingPaths_;  // active recordings by kind

    void enqueue(QLocalSocket* socket, const QJsonObject& object);
    void processQueue();
    void dispatch(QPointer<QLocalSocket> socket, const QJsonObject& object);
    void send(QLocalSocket* socket, const QJsonObject& object);
    void sendResult(QLocalSocket* socket, const QJsonValue& id, const QJsonObject& result);
    void sendError(QLocalSocket* socket, const QJsonValue& id, int code, const QString& message);

    QJsonArray toolsList() const;
    QJsonObject handleToolCall(const QString& name, const QJsonObject& args, bool& found);
    QJsonObject runCoreTool(const QString& name, const QJsonObject& args, bool& found);
    QJsonObject runMediaTool(const QString& name, const QJsonObject& args, bool& found);
    QJsonObject runDebugTool(const QString& name, const QJsonObject& args, bool& found);
    QJsonObject runAssemblerTool(const QString& name, const QJsonObject& args, bool& found);
    QJsonObject runHwTool(const QString& name, const QJsonObject& args, bool& found);
    QJsonObject runExtraTool(const QString& name, const QJsonObject& args, bool& found);
};
