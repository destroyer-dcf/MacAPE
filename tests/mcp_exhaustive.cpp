// Exhaustive MCP checks: protocol edge cases, every tool, validation errors,
// state transitions, protocol bridge and server shutdown.

#include <cmath>
#include <cstdio>
#include <utility>

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSet>
#include <QTemporaryDir>
#include <QTest>

#include "check.h"
#include "core/cpc.h"
#include "core/keyboard.h"
#include "core/screen_text.h"
#include "core/setup.h"
#include "emulator.h"
#include "mainwindow.h"
#include "settings.h"

namespace {

QString q(const char* text)
{
    return QString::fromUtf8(text);
}

QJsonObject obj(std::initializer_list<std::pair<QString, QJsonValue>> pairs)
{
    QJsonObject o;
    for (const auto& [key, value] : pairs)
        o.insert(key, value);
    return o;
}

class Rpc {
public:
    explicit Rpc(QString path)
        : path_(std::move(path))
    {
    }

    bool connectSocket(int timeout = 3000)
    {
        socket_.connectToServer(path_);
        return socket_.waitForConnected(timeout);
    }

    bool isOpen() const { return socket_.state() == QLocalSocket::ConnectedState; }

    void disconnectSocket()
    {
        socket_.disconnectFromServer();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }

    QJsonObject request(const QString& method, const QJsonObject& params = {}, int timeout = 15000)
    {
        return requestId(method, params, ++id_, timeout);
    }

    QJsonObject requestId(const QString& method, const QJsonObject& params, const QJsonValue& id,
                          int timeout = 15000)
    {
        QJsonObject object;
        object.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
        object.insert(QStringLiteral("id"), id);
        object.insert(QStringLiteral("method"), method);
        if (!params.isEmpty())
            object.insert(QStringLiteral("params"), params);
        sendObject(object);
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeout) {
            const QJsonObject response = readObject(qMax(1, timeout - static_cast<int>(timer.elapsed())));
            if (response.isEmpty())
                return {};
            if (response.value(QStringLiteral("id")) == id)
                return response;
        }
        return {};
    }

    void notify(const QString& method)
    {
        QJsonObject object;
        object.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
        object.insert(QStringLiteral("method"), method);
        sendObject(object);
    }

    QJsonObject call(const QString& tool, const QJsonObject& args = {}, int timeout = 15000)
    {
        called.insert(tool);
        QJsonObject params;
        params.insert(QStringLiteral("name"), tool);
        params.insert(QStringLiteral("arguments"), args);
        return request(QStringLiteral("tools/call"), params, timeout);
    }

    void sendRaw(const QByteArray& bytes)
    {
        socket_.write(bytes);
        socket_.flush();
    }

    void sendObject(const QJsonObject& object)
    {
        sendRaw(QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n');
    }

    QJsonObject readObject(int timeout = 3000)
    {
        QElapsedTimer timer;
        timer.start();
        for (;;) {
            incoming_ += socket_.readAll();
            for (;;) {
                const qsizetype newline = incoming_.indexOf('\n');
                if (newline < 0)
                    break;
                const QByteArray line = incoming_.left(newline).trimmed();
                incoming_.remove(0, newline + 1);
                if (line.isEmpty())
                    continue;
                const QJsonDocument document = QJsonDocument::fromJson(line);
                if (document.isObject())
                    return document.object();
            }
            if (timer.elapsed() >= timeout)
                return {};
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QTest::qWait(2);
        }
    }

    QSet<QString> called;

private:
    QString path_;
    QLocalSocket socket_;
    QByteArray incoming_;
    int id_ = 0;
};

QJsonObject dataOf(const QJsonObject& response)
{
    const QJsonObject result = response.value(QStringLiteral("result")).toObject();
    const QJsonArray content = result.value(QStringLiteral("content")).toArray();
    if (content.isEmpty())
        return {};
    const QString text = content[0].toObject().value(QStringLiteral("text")).toString();
    return QJsonDocument::fromJson(text.toUtf8()).object();
}

bool isErrorResult(const QJsonObject& response)
{
    return response.value(QStringLiteral("result")).toObject().value(QStringLiteral("isError")).toBool();
}

bool failed(const QJsonObject& response)
{
    return response.contains(QStringLiteral("error")) || isErrorResult(response);
}

QString errorText(const QJsonObject& response)
{
    if (response.contains(QStringLiteral("error")))
        return response.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
    return dataOf(response).value(QStringLiteral("error")).toString();
}

bool waitForText(Emulator& emulator, const QString& needle, int timeoutMs)
{
    return QTest::qWaitFor([&] {
        const std::string text = emulator.withMachine([](tuxape::Cpc& cpc) { return tuxape::readScreenText(cpc); });
        return QString::fromStdString(text).contains(needle, Qt::CaseInsensitive);
    }, timeoutMs);
}

struct ProcessRun {
    QByteArray output;
    int exitCode = -1;
    bool finished = false;
};

ProcessRun runProcess(const QString& program, const QByteArray& input, const QProcessEnvironment& env, int timeoutMs)
{
    QProcess process;
    process.setProcessEnvironment(env);
    process.start(program);
    ProcessRun run;
    if (!process.waitForStarted(3000))
        return run;
    process.write(input);
    process.closeWriteChannel();
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        run.output += process.readAllStandardOutput();
        if (process.state() == QProcess::NotRunning) {
            run.finished = true;
            break;
        }
        QTest::qWait(5);
    }
    if (!run.finished) {
        process.kill();
        process.waitForFinished(1000);
    }
    run.output += process.readAllStandardOutput();
    run.exitCode = process.exitCode();
    return run;
}

QByteArray makeCdt()
{
    std::vector<uint8_t> file = {'Z', 'X', 'T', 'a', 'p', 'e', '!', 0x1A, 1, 20};
    auto append = [&](std::initializer_list<unsigned> values) {
        for (unsigned value : values)
            file.push_back(static_cast<uint8_t>(value));
    };
    append({0x30, 4, 'T', 'E', 'S', 'T'});                     // description
    append({0x12, 0x2C, 0x01, 0x04, 0x00});                    // 4 pulses of 300
    append({0x13, 2, 0x0A, 0x00, 0x14, 0x00});                 // 10, 20
    return QByteArray(reinterpret_cast<const char*>(file.data()), static_cast<qsizetype>(file.size()));
}

}  // namespace

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    QTemporaryDir folder;
    Settings::setFile(folder.filePath(QStringLiteral("MacAPE.ini")));
    const QString socketPath = QDir(QDir::tempPath())
                                   .filePath(QStringLiteral("macape-exhaustive-%1.sock").arg(QCoreApplication::applicationPid()));
    QFile::remove(socketPath);
    qputenv("MACAPE_MCP_SOCKET", socketPath.toLocal8Bit());

    Emulator emulator;
    if (!emulator.setupMachine(tuxape::stockMachine(tuxape::CpcModel::Cpc6128), true).isEmpty()) {
        std::printf("ROM images not found; skipping\n");
        return 77;
    }
    MainWindow window(&emulator);
    Settings settings;
    settings.soundOn = false;
    settings.speedPercent = 1000;
    settings.mcpEnabled = true;
    settings.machine = tuxape::stockMachine(tuxape::CpcModel::Cpc6128);
    window.applySettings(settings);
    emulator.start();

    auto waitPaused = [&](bool wanted = true) {
        return QTest::qWaitFor([&] { return emulator.isPaused() == wanted; }, 3000);
    };
    Rpc rpc(socketPath);
    CHECK(rpc.connectSocket());
    if (!rpc.isOpen())
        return checkSummary("mcp_exhaustive");

    auto callTool = [&](const QString& tool, const QJsonObject& args = {}, int timeout = 15000) {
        return rpc.call(tool, args, timeout);
    };
    auto readMem = [&](uint16_t address, int length = 1) -> QByteArray {
        const QJsonObject got = dataOf(rpc.call(QStringLiteral("memory_read"),
                                                 obj({{QStringLiteral("address"), static_cast<int>(address)},
                                                      {QStringLiteral("length"), length}})));
        return QByteArray::fromHex(got.value(QStringLiteral("hex")).toString().toLatin1());
    };

    // ---- protocol: initialize, notifications, errors, framing, two clients ----
    QSet<QString> catalogNames;
    {
        const QJsonObject tools = rpc.request(QStringLiteral("tools/list")).value(QStringLiteral("result")).toObject();
        const QJsonArray list = tools.value(QStringLiteral("tools")).toArray();
        CHECK_EQ(list.size(), 123);
        for (const QJsonValue& value : list) {
            const QJsonObject tool = value.toObject();
            const QString name = tool.value(QStringLiteral("name")).toString();
            CHECK(!name.isEmpty());
            CHECK(!catalogNames.contains(name));
            catalogNames.insert(name);
            CHECK(!tool.value(QStringLiteral("description")).toString().isEmpty());
            const QJsonObject schema = tool.value(QStringLiteral("inputSchema")).toObject();
            CHECK(schema.value(QStringLiteral("type")).toString() == QLatin1String("object"));
            const QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
            CHECK(schema.contains(QStringLiteral("properties")));
            for (const QJsonValue& required : schema.value(QStringLiteral("required")).toArray())
                CHECK(properties.contains(required.toString()));
            const QJsonObject annotations = tool.value(QStringLiteral("annotations")).toObject();
            CHECK(annotations.value(QStringLiteral("readOnlyHint")).isBool());
            CHECK(annotations.value(QStringLiteral("destructiveHint")).isBool());
            CHECK(annotations.value(QStringLiteral("idempotentHint")).isBool());
            if (annotations.value(QStringLiteral("readOnlyHint")).toBool())
                CHECK(annotations.value(QStringLiteral("idempotentHint")).toBool());
        }
        CHECK(catalogNames.contains(QStringLiteral("assembler_save")));
        CHECK(catalogNames.contains(QStringLiteral("breakpoints_set_enabled")));
        CHECK(!catalogNames.contains(QStringLiteral("input_joystick")));
        CHECK(!catalogNames.contains(QStringLiteral("debugger_set_enabled")));

        const QString latest = QStringLiteral("2025-06-18");
        const QJsonObject old = rpc.request(QStringLiteral("initialize"),
                                            obj({{QStringLiteral("protocolVersion"), QStringLiteral("2024-11-05")}}));
        CHECK(old.value(QStringLiteral("result")).toObject().value(QStringLiteral("protocolVersion")).toString()
              == QLatin1String("2024-11-05"));
        const QJsonObject bogus = rpc.request(
            QStringLiteral("initialize"), obj({{QStringLiteral("protocolVersion"), QStringLiteral("v-bogus")}}));
        CHECK(bogus.value(QStringLiteral("result")).toObject().value(QStringLiteral("protocolVersion")).toString() == latest);
        const QJsonObject bare = rpc.request(QStringLiteral("initialize"));
        CHECK(bare.value(QStringLiteral("result")).toObject().value(QStringLiteral("protocolVersion")).toString() == latest);
        rpc.notify(QStringLiteral("notifications/initialized"));

        const QJsonObject ping = rpc.request(QStringLiteral("ping"));
        CHECK(!ping.contains(QStringLiteral("error")));
        CHECK(ping.value(QStringLiteral("result")).toObject().isEmpty());
        const QJsonObject stringId = rpc.requestId(QStringLiteral("ping"), {}, QJsonValue(QStringLiteral("abc-1")));
        CHECK(stringId.value(QStringLiteral("id")).toString() == QLatin1String("abc-1"));

        const QJsonObject unknown = rpc.request(QStringLiteral("no/such/method"));
        CHECK_EQ(unknown.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(), -32601);

        rpc.sendRaw("{not json\n");
        const QJsonObject parseError = rpc.readObject();
        CHECK_EQ(parseError.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(), -32700);
        CHECK(parseError.value(QStringLiteral("id")).isNull());

        rpc.sendRaw("[1,2,3]\n");
        const QJsonObject arrayError = rpc.readObject();
        CHECK_EQ(arrayError.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(), -32600);

        rpc.sendRaw("{\"jsonrpc\":\"2.0\",\"id\":7}\n");
        const QJsonObject missingMethod = rpc.readObject();
        CHECK_EQ(missingMethod.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(), -32600);
        CHECK_EQ(missingMethod.value(QStringLiteral("id")).toInt(), 7);

        rpc.sendRaw("{\"jsonrpc\":\"2.0\",\"method\":\"no/such/notification\"}\n");
        const QJsonObject afterNotification = rpc.request(QStringLiteral("ping"));
        CHECK(!afterNotification.contains(QStringLiteral("error")));

        rpc.sendRaw("{\"jsonrpc\":\"2.0\",\"id\":20,\"method\":\"tools/call\",\"params\":[]}\n");
        CHECK_EQ(rpc.readObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(), -32602);
        rpc.sendRaw("{\"jsonrpc\":\"2.0\",\"id\":21,\"method\":\"tools/call\",\"params\":{}}\n");
        CHECK_EQ(rpc.readObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(), -32602);
        rpc.sendRaw("{\"jsonrpc\":\"2.0\",\"id\":22,\"method\":\"tools/call\",\"params\":{\"name\":5}}\n");
        CHECK_EQ(rpc.readObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(), -32602);
        rpc.sendRaw("{\"jsonrpc\":\"2.0\",\"id\":23,\"method\":\"tools/call\","
                    "\"params\":{\"name\":\"tape_status\",\"arguments\":[]}}\n");
        CHECK_EQ(rpc.readObject().value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(), -32602);
        rpc.sendRaw("{\"jsonrpc\":\"2.0\",\"id\":24,\"method\":\"tools/call\","
                    "\"params\":{\"name\":\"tape_status\"}}\n");
        const QJsonObject noArguments = rpc.readObject();
        CHECK_EQ(noArguments.value(QStringLiteral("id")).toInt(), 24);
        CHECK(noArguments.contains(QStringLiteral("result")));

        const QJsonObject unknownTool = rpc.request(
            QStringLiteral("tools/call"),
            obj({{QStringLiteral("name"), QStringLiteral("does_not_exist")},
                 {QStringLiteral("arguments"), QJsonObject()}}));
        CHECK_EQ(unknownTool.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(), -32602);

        QJsonObject first;
        first.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
        first.insert(QStringLiteral("id"), 100);
        first.insert(QStringLiteral("method"), QStringLiteral("ping"));
        QJsonObject second;
        second.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
        second.insert(QStringLiteral("id"), 101);
        second.insert(QStringLiteral("method"), QStringLiteral("tools/list"));
        rpc.sendRaw(QJsonDocument(first).toJson(QJsonDocument::Compact) + '\n'
                    + QJsonDocument(second).toJson(QJsonDocument::Compact) + '\n');
        const QJsonObject piped1 = rpc.readObject();
        const QJsonObject piped2 = rpc.readObject();
        CHECK_EQ(piped1.value(QStringLiteral("id")).toInt(), 100);
        CHECK_EQ(piped2.value(QStringLiteral("id")).toInt(), 101);
        CHECK(piped2.value(QStringLiteral("result")).toObject().contains(QStringLiteral("tools")));

        QJsonObject chunked;
        chunked.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
        chunked.insert(QStringLiteral("id"), 102);
        chunked.insert(QStringLiteral("method"), QStringLiteral("ping"));
        const QByteArray chunkedLine = QJsonDocument(chunked).toJson(QJsonDocument::Compact) + '\n';
        rpc.sendRaw(chunkedLine.left(chunkedLine.size() / 2));
        QTest::qWait(30);
        rpc.sendRaw(chunkedLine.mid(chunkedLine.size() / 2));
        CHECK_EQ(rpc.readObject().value(QStringLiteral("id")).toInt(), 102);

        Rpc other(socketPath);
        CHECK(other.connectSocket());
        CHECK(!other.request(QStringLiteral("ping")).contains(QStringLiteral("error")));
        CHECK(!rpc.request(QStringLiteral("ping")).contains(QStringLiteral("error")));
        other.disconnectSocket();
        CHECK(!rpc.request(QStringLiteral("ping")).contains(QStringLiteral("error")));
    }

    // ---- stdio bridge without a running app ----
    {
        const QString missingSocket = QDir(QDir::tempPath())
                                          .filePath(QStringLiteral("macape-missing-%1.sock").arg(QCoreApplication::applicationPid()));
        QFile::remove(missingSocket);
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("MACAPE_MCP_SOCKET"), missingSocket);
        QJsonObject request;
        request.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
        request.insert(QStringLiteral("id"), 1);
        request.insert(QStringLiteral("method"), QStringLiteral("initialize"));
        const ProcessRun run = runProcess(QStringLiteral(MACAPE_MCP_BIN),
                                          QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n', env, 5000);
        CHECK(run.finished);
        CHECK_EQ(run.exitCode, 0);
        const QList<QByteArray> lines = run.output.trimmed().split('\n');
        CHECK(!lines.isEmpty());
        if (!lines.isEmpty()) {
            const QJsonObject response = QJsonDocument::fromJson(lines.first()).object();
            CHECK_EQ(response.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(), -32000);
            CHECK(response.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString()
                  .contains(QStringLiteral("not running")));
        }
    }

    // ---- boot, status and screen ----
    CHECK(waitForText(emulator, QStringLiteral("Ready"), 15000));
    {
        const QJsonObject status = dataOf(callTool(QStringLiteral("macape_status")));
        CHECK(status.value(QStringLiteral("model")).toString().contains(QStringLiteral("6128")));
        CHECK(!status.value(QStringLiteral("paused")).toBool());
        CHECK_EQ(status.value(QStringLiteral("speed_percent")).toInt(), 1000);
        CHECK_EQ(status.value(QStringLiteral("drives")).toArray().size(), 2);
        CHECK(status.value(QStringLiteral("mcp_socket")).toString() == socketPath);
        CHECK(status.value(QStringLiteral("tape")).toObject().value(QStringLiteral("loaded")).toBool() == false);
        CHECK(status.value(QStringLiteral("debugger")).toObject().contains(QStringLiteral("breakpoints")));
        CHECK(status.value(QStringLiteral("assembler")).toObject().contains(QStringLiteral("open")));
        CHECK(status.value(QStringLiteral("recordings")).toObject().contains(QStringLiteral("session_recording")));

        const QJsonObject text = dataOf(callTool(QStringLiteral("screen_text")));
        CHECK(text.value(QStringLiteral("text")).toString().contains(QStringLiteral("Ready")));

        const QJsonObject normal = callTool(QStringLiteral("screen_capture"));
        const QJsonObject normalResult = normal.value(QStringLiteral("result")).toObject();
        const QJsonArray normalContent = normalResult.value(QStringLiteral("content")).toArray();
        CHECK_EQ(normalContent.size(), 2);
        const QJsonObject normalMeta = QJsonDocument::fromJson(
            normalContent[0].toObject().value(QStringLiteral("text")).toString().toUtf8()).object();
        CHECK_EQ(normalMeta.value(QStringLiteral("width")).toInt(), 768);
        CHECK_EQ(normalMeta.value(QStringLiteral("height")).toInt(), 270);
        CHECK(!normalMeta.value(QStringLiteral("whole_raster")).toBool());
        const QByteArray normalPng = QByteArray::fromBase64(
            normalContent[1].toObject().value(QStringLiteral("data")).toString().toLatin1());
        CHECK(normalPng.startsWith("\x89PNG"));
        QImage normalImage;
        CHECK(normalImage.loadFromData(normalPng, "PNG"));
        CHECK_EQ(normalImage.width(), 768);
        CHECK_EQ(normalImage.height(), 270);

        const QString savedPng = folder.filePath(QStringLiteral("screen.png"));
        const QJsonObject whole = callTool(
            QStringLiteral("screen_capture"),
            obj({{QStringLiteral("whole_raster"), true}, {QStringLiteral("save_path"), savedPng}}));
        CHECK(!failed(whole));
        const QJsonArray wholeContent = whole.value(QStringLiteral("result")).toObject()
                                            .value(QStringLiteral("content")).toArray();
        const QJsonObject wholeMeta = QJsonDocument::fromJson(
            wholeContent[0].toObject().value(QStringLiteral("text")).toString().toUtf8()).object();
        CHECK(wholeMeta.value(QStringLiteral("whole_raster")).toBool());
        CHECK(wholeMeta.value(QStringLiteral("width")).toInt() > 768);
        CHECK(wholeMeta.value(QStringLiteral("height")).toInt() > 270);
        CHECK(wholeMeta.value(QStringLiteral("saved")).toString() == savedPng);
        CHECK(QFileInfo::exists(savedPng));
        QFile savedFile(savedPng);
        CHECK(savedFile.open(QIODevice::ReadOnly));
        CHECK(savedFile.read(4) == QByteArray("\x89PNG", 4));

        const QJsonObject restored = dataOf(callTool(QStringLiteral("screen_capture")));
        CHECK_EQ(restored.value(QStringLiteral("width")).toInt(), 768);
        CHECK(!restored.value(QStringLiteral("whole_raster")).toBool());

        CHECK(failed(callTool(QStringLiteral("screen_capture"),
                              obj({{QStringLiteral("save_path"), folder.filePath(QStringLiteral("no/dir/x.png"))}}))));
        CHECK(failed(callTool(QStringLiteral("screen_capture"), obj({{QStringLiteral("save_path"), QString()}}))));
        CHECK(failed(callTool(QStringLiteral("machine_multiface_stop"))));
    }

    // ---- Auto-Type edge cases ----
    {
        const QJsonObject empty = callTool(QStringLiteral("input_type"), obj({{QStringLiteral("text"), QString()}}));
        CHECK(!failed(empty));
        CHECK(dataOf(empty).value(QStringLiteral("completed")).toBool());
        CHECK(failed(callTool(QStringLiteral("input_type"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("input_type"), obj({{QStringLiteral("text"), 12}}))));
        const QString longText(500, QLatin1Char('A'));
        const QJsonObject timed = callTool(QStringLiteral("input_type"),
                                           obj({{QStringLiteral("text"), longText},
                                                {QStringLiteral("timeout_ms"), 1}}));
        CHECK(!failed(timed));
        CHECK(!dataOf(timed).value(QStringLiteral("completed")).toBool());
        CHECK(dataOf(timed).value(QStringLiteral("still_typing")).toBool());
        const QJsonObject reset = callTool(QStringLiteral("machine_reset"),
                                           obj({{QStringLiteral("cold"), true}}));
        CHECK(!failed(reset));
        CHECK(!emulator.autoTyping());
    }

    // ---- speed, turbo, pause and keys ----
    {
        const QJsonObject speed = callTool(QStringLiteral("machine_set_speed"),
                                           obj({{QStringLiteral("percent"), 1000}}));
        CHECK(!failed(speed));
        CHECK_EQ(dataOf(speed).value(QStringLiteral("speed_percent")).toInt(), 1000);
        CHECK(failed(callTool(QStringLiteral("machine_set_speed"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("machine_set_speed"), obj({{QStringLiteral("percent"), 4}}))));
        CHECK(failed(callTool(QStringLiteral("machine_set_speed"), obj({{QStringLiteral("percent"), 1001}}))));
        CHECK(failed(callTool(QStringLiteral("machine_set_speed"), obj({{QStringLiteral("percent"), QStringLiteral("fast")}}))));

        CHECK(failed(callTool(QStringLiteral("machine_set_turbo"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("machine_set_turbo"), obj({{QStringLiteral("enabled"), QStringLiteral("yes")}}))));
        const QJsonObject turboOn = callTool(QStringLiteral("machine_set_turbo"),
                                             obj({{QStringLiteral("enabled"), true}}));
        CHECK(!failed(turboOn));
        CHECK(dataOf(turboOn).value(QStringLiteral("turbo")).toBool());
        const QJsonObject turboOff = callTool(QStringLiteral("machine_set_turbo"),
                                              obj({{QStringLiteral("enabled"), false}}));
        CHECK(!failed(turboOff));
        CHECK(!dataOf(turboOff).value(QStringLiteral("turbo")).toBool());

        CHECK(failed(callTool(QStringLiteral("machine_step"))));
        const QJsonObject paused = callTool(QStringLiteral("machine_pause"));
        CHECK(!failed(paused));
        CHECK(dataOf(paused).value(QStringLiteral("paused")).toBool());
        CHECK(dataOf(callTool(QStringLiteral("machine_pause"))).value(QStringLiteral("paused")).toBool());
        const QJsonObject run = callTool(QStringLiteral("machine_run"));
        CHECK(!failed(run));
        CHECK(!dataOf(run).value(QStringLiteral("paused")).toBool());
        CHECK(!failed(callTool(QStringLiteral("machine_pause"))));

        auto pressed = [&](tuxape::CpcKey key) {
            return emulator.withMachine([key](tuxape::Cpc& cpc) { return cpc.keyboard().pressed(key); });
        };
        CHECK(failed(callTool(QStringLiteral("input_key"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), 7}}))));
        CHECK(failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), QStringLiteral("NoSuchKey")}}))));
        CHECK(failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), QStringLiteral("A")},
                                                                {QStringLiteral("action"), QStringLiteral("hold")}}))));
        CHECK(!failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), QStringLiteral("A")},
                                                                 {QStringLiteral("action"), QStringLiteral("down")}}))));
        CHECK(pressed(tuxape::CpcKey::A));
        CHECK(!failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), QStringLiteral("A")},
                                                                 {QStringLiteral("action"), QStringLiteral("up")}}))));
        CHECK(!pressed(tuxape::CpcKey::A));
        CHECK(!failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), QStringLiteral("JoyUp")},
                                                                 {QStringLiteral("action"), QStringLiteral("down")}}))));
        CHECK(pressed(tuxape::CpcKey::JoyUp));
        CHECK(emulator.joystickEnabled());
        CHECK(!failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), QStringLiteral("JoyUp")},
                                                                 {QStringLiteral("action"), QStringLiteral("up")}}))));
        CHECK(!pressed(tuxape::CpcKey::JoyUp));
        CHECK(!failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), QStringLiteral("A")},
                                                                 {QStringLiteral("action"), QStringLiteral("down")}}))));
        CHECK(!failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), QStringLiteral("JoyFire1")},
                                                                 {QStringLiteral("action"), QStringLiteral("down")}}))));
        CHECK(!failed(callTool(QStringLiteral("input_release_all"))));
        CHECK(!pressed(tuxape::CpcKey::A));
        CHECK(!pressed(tuxape::CpcKey::JoyFire1));
        CHECK(emulator.joystickEnabled());

        // A second tap on a key replaces the first one's release time.
        auto pumpUntil = [&](qint64 ms) {
            QElapsedTimer timer;
            timer.start();
            while (timer.elapsed() < ms)
                QTest::qWait(10);
        };
        CHECK(!failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), QStringLiteral("B")},
                                                                 {QStringLiteral("action"), QStringLiteral("tap")},
                                                                 {QStringLiteral("frames"), 50}}))));
        pumpUntil(200);
        CHECK(pressed(tuxape::CpcKey::B));
        CHECK(!failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), QStringLiteral("B")},
                                                                 {QStringLiteral("action"), QStringLiteral("tap")},
                                                                 {QStringLiteral("frames"), 50}}))));
        pumpUntil(900);
        CHECK(pressed(tuxape::CpcKey::B));
        pumpUntil(250);
        CHECK(!pressed(tuxape::CpcKey::B));

        // A manual hold cancels a pending tap.
        CHECK(!failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), QStringLiteral("C")},
                                                                 {QStringLiteral("action"), QStringLiteral("tap")},
                                                                 {QStringLiteral("frames"), 10}}))));
        QTest::qWait(40);
        CHECK(!failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), QStringLiteral("C")},
                                                                 {QStringLiteral("action"), QStringLiteral("down")}}))));
        pumpUntil(300);
        CHECK(pressed(tuxape::CpcKey::C));
        CHECK(!failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), QStringLiteral("C")},
                                                                 {QStringLiteral("action"), QStringLiteral("up")}}))));
        CHECK(!pressed(tuxape::CpcKey::C));

        CHECK(!failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), QStringLiteral("D")},
                                                                 {QStringLiteral("action"), QStringLiteral("tap")},
                                                                 {QStringLiteral("frames"), 5}}))));
        CHECK(!failed(callTool(QStringLiteral("input_key"), obj({{QStringLiteral("key"), QStringLiteral("D")},
                                                                 {QStringLiteral("action"), QStringLiteral("up")}}))));
        pumpUntil(200);
        CHECK(!pressed(tuxape::CpcKey::D));

        CHECK(failed(callTool(QStringLiteral("input_amx_mouse"),
                              obj({{QStringLiteral("enabled"), QStringLiteral("no")}}))));
        CHECK(!failed(callTool(QStringLiteral("input_amx_mouse"),
                               obj({{QStringLiteral("enabled"), false}}))));
        CHECK(!emulator.amxMouse());
        const QJsonObject mouse = callTool(QStringLiteral("input_amx_mouse"),
                                           obj({{QStringLiteral("dx"), 10},
                                                {QStringLiteral("dy"), -5},
                                                {QStringLiteral("buttons"), 3}}));
        CHECK(!failed(mouse));
        CHECK(emulator.amxMouse());
        CHECK(dataOf(mouse).value(QStringLiteral("enabled")).toBool());
        CHECK(failed(callTool(QStringLiteral("input_amx_mouse"),
                              obj({{QStringLiteral("buttons"), 8}}))));
        CHECK(!failed(callTool(QStringLiteral("input_amx_mouse"),
                               obj({{QStringLiteral("enabled"), false}}))));
        CHECK(!emulator.amxMouse());
    }

    // ---- registers, memory, stepping, breakpoints and symbols ----
    {
        const QJsonObject regs = dataOf(callTool(QStringLiteral("registers_get")));
        for (const char* name : {"AF", "BC", "DE", "HL", "IX", "IY", "SP", "PC", "I", "R", "IM", "IFF1",
                                 "IFF2", "AF'", "BC'", "DE'", "HL'", "F"})
            CHECK(regs.contains(q(name)));

        // Program at $8000: ld a,5 ; call $8010 ; jr $ ; $8010: inc a ; ret
        const QByteArray program = QByteArray::fromHex("3E05CD078018FE3CC9");
        CHECK(!failed(callTool(QStringLiteral("memory_write"),
                               obj({{QStringLiteral("address"), 0x8000},
                                    {QStringLiteral("hex"), QString::fromLatin1(program.toHex())}}))));
        CHECK(!failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("PC")},
                                                                     {QStringLiteral("value"), QStringLiteral("0x8000")}}))));
        CHECK(!failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("SP")},
                                                                     {QStringLiteral("value"), QStringLiteral("0xBFF0")}}))));
        CHECK(!failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("IFF")},
                                                                     {QStringLiteral("value"), false}}))));

        CHECK(failed(callTool(QStringLiteral("register_set"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("NOPE")},
                                                                   {QStringLiteral("value"), 1}}))));
        CHECK(failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("PC")},
                                                                   {QStringLiteral("value"), QStringLiteral("zz")}}))));
        CHECK(failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("PC")},
                                                                   {QStringLiteral("value"), 0x10000}}))));
        CHECK(failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("I")},
                                                                   {QStringLiteral("value"), 0x100}}))));
        CHECK(failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("F")},
                                                                   {QStringLiteral("value"), 0x100}}))));
        CHECK(failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("IM")},
                                                                   {QStringLiteral("value"), 3}}))));
        CHECK(failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("IFF")},
                                                                   {QStringLiteral("value"), 2}}))));
        CHECK(!failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("PC")},
                                                                     {QStringLiteral("value"), 0x8000}}))));

        const QJsonObject step1 = dataOf(callTool(QStringLiteral("machine_step")));
        CHECK_EQ(step1.value(QStringLiteral("pc")).toInt(), 0x8002);
        const QJsonObject afterOne = dataOf(callTool(QStringLiteral("registers_get")));
        CHECK_EQ(afterOne.value(QStringLiteral("AF")).toInt() >> 8, 0x05);
        const QJsonObject over = callTool(QStringLiteral("machine_step_over"));
        CHECK(!failed(over));
        CHECK(waitPaused(true));
        const QJsonObject afterOver = dataOf(callTool(QStringLiteral("registers_get")));
        CHECK_EQ(afterOver.value(QStringLiteral("PC")).toInt(), 0x8005);
        CHECK_EQ(afterOver.value(QStringLiteral("AF")).toInt() >> 8, 0x06);

        CHECK(!failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("PC")},
                                                                     {QStringLiteral("value"), QStringLiteral("0x8000")}}))));
        const QJsonObject runTo = callTool(QStringLiteral("machine_run_to"),
                                           obj({{QStringLiteral("address"), QStringLiteral("0x8002")}}));
        CHECK(!failed(runTo));
        CHECK(waitPaused(true));
        CHECK_EQ(dataOf(callTool(QStringLiteral("registers_get"))).value(QStringLiteral("PC")).toInt(), 0x8002);
        CHECK(failed(callTool(QStringLiteral("machine_run_to"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("machine_run_to"), obj({{QStringLiteral("address"), 0x10000}}))));

        // Step over through debug_step.
        CHECK(!failed(callTool(QStringLiteral("debug_step"), obj({{QStringLiteral("over"), true}}))));
        CHECK(waitPaused(true));
        const QJsonObject afterDebugOver = dataOf(callTool(QStringLiteral("registers_get")));
        CHECK_EQ(afterDebugOver.value(QStringLiteral("PC")).toInt(), 0x8005);
        CHECK_EQ(afterDebugOver.value(QStringLiteral("AF")).toInt() >> 8, 0x06);

        // Memory edge cases.
        CHECK(failed(callTool(QStringLiteral("memory_read"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("memory_read"),
                              obj({{QStringLiteral("address"), 0x10000}, {QStringLiteral("length"), 1}}))));
        CHECK(failed(callTool(QStringLiteral("memory_read"),
                              obj({{QStringLiteral("address"), 0}, {QStringLiteral("length"), 0}}))));
        CHECK(failed(callTool(QStringLiteral("memory_read"),
                              obj({{QStringLiteral("address"), 0xFFFF}, {QStringLiteral("length"), 2}}))));
        CHECK(failed(callTool(QStringLiteral("memory_write"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("memory_write"),
                              obj({{QStringLiteral("address"), 0x9000}, {QStringLiteral("hex"), QStringLiteral("ABC")}}))));
        CHECK(failed(callTool(QStringLiteral("memory_write"),
                              obj({{QStringLiteral("address"), 0x9000}, {QStringLiteral("hex"), QStringLiteral("ZZ")}}))));
        CHECK(failed(callTool(QStringLiteral("memory_write"),
                              obj({{QStringLiteral("address"), 0x9000}, {QStringLiteral("base64"), QStringLiteral("!!!")}}))));
        CHECK(failed(callTool(QStringLiteral("memory_write"),
                              obj({{QStringLiteral("address"), 0x9000},
                                   {QStringLiteral("bytes"), QJsonArray{1, 2, 300}}}))));
        CHECK(failed(callTool(QStringLiteral("memory_write"),
                              obj({{QStringLiteral("address"), 0xFFFF}, {QStringLiteral("text"), QStringLiteral("XY")}}))));
        CHECK(!failed(callTool(QStringLiteral("memory_write"),
                               obj({{QStringLiteral("address"), 0x9200},
                                    {QStringLiteral("bytes"), QJsonArray{1, 2, 3}}}))));
        CHECK(readMem(0x9200, 3) == QByteArray("\x01\x02\x03", 3));
        CHECK(!failed(callTool(QStringLiteral("memory_write"),
                               obj({{QStringLiteral("address"), 0x9203}, {QStringLiteral("text"), QStringLiteral("Z")}}))));
        CHECK(readMem(0x9203, 1) == QByteArray("Z", 1));
        const QJsonObject big = callTool(QStringLiteral("memory_read"),
                                         obj({{QStringLiteral("address"), 0}, {QStringLiteral("length"), 65536}}));
        CHECK(!failed(big));
        CHECK_EQ(dataOf(big).value(QStringLiteral("hex")).toString().size(), 131072);
        const QJsonObject disOk = dataOf(callTool(QStringLiteral("memory_disassemble"),
                                                  obj({{QStringLiteral("address"), QStringLiteral("0x8000")},
                                                       {QStringLiteral("count"), 3}})));
        CHECK_EQ(disOk.value(QStringLiteral("instructions")).toArray().size(), 3);
        CHECK(dataOf(callTool(QStringLiteral("memory_disassemble"),
                              obj({{QStringLiteral("address"), 0xFFFF}, {QStringLiteral("count"), 4}})))
                  .value(QStringLiteral("instructions")).toArray().size() >= 1);
        CHECK(failed(callTool(QStringLiteral("memory_disassemble"), QJsonObject())));

        // Breakpoints validation and behavior.
        CHECK(failed(callTool(QStringLiteral("breakpoint_set"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("breakpoint_set"),
                              obj({{QStringLiteral("address"), 0x8002}, {QStringLiteral("condition"), QStringLiteral("(")}}))));
        CHECK(failed(callTool(QStringLiteral("breakpoint_set"),
                              obj({{QStringLiteral("address"), 0x8002}, {QStringLiteral("pass_count"), -1}}))));
        CHECK(failed(callTool(QStringLiteral("breakpoints_set_enabled"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("breakpoints_set_enabled"),
                              obj({{QStringLiteral("enabled"), QStringLiteral("yes")}}))));
        CHECK(!failed(callTool(QStringLiteral("breakpoints_set_enabled"),
                               obj({{QStringLiteral("enabled"), true}}))));

        // Timeout leaves the machine paused and reports it.
        CHECK(!failed(callTool(QStringLiteral("breakpoint_clear"))));
        // $8005 is `jr $` now? Program at $8005 is `jr -2` from 0x8005 to 0x8005.
        CHECK(!failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("PC")},
                                                                     {QStringLiteral("value"), 0x8005}}))));
        const QJsonObject timeoutRun = dataOf(callTool(QStringLiteral("debug_run_until_stopped"),
                                                       obj({{QStringLiteral("timeout_ms"), 80}})));
        CHECK(!timeoutRun.value(QStringLiteral("stopped")).toBool());
        CHECK(timeoutRun.value(QStringLiteral("timeout")).toBool());
        CHECK(timeoutRun.value(QStringLiteral("paused")).toBool());
        CHECK_EQ(timeoutRun.value(QStringLiteral("PC")).toInt(), 0x8005);

        // Disabled breakpoints do not stop the machine.
        CHECK(!failed(callTool(QStringLiteral("breakpoint_set"),
                               obj({{QStringLiteral("address"), 0x8005}}))));
        CHECK(!failed(callTool(QStringLiteral("breakpoints_set_enabled"),
                               obj({{QStringLiteral("enabled"), false}}))));
        const QJsonObject disabledRun = dataOf(callTool(QStringLiteral("debug_run_until_stopped"),
                                                        obj({{QStringLiteral("timeout_ms"), 80}})));
        CHECK(!disabledRun.value(QStringLiteral("stopped")).toBool());
        CHECK(!failed(callTool(QStringLiteral("breakpoints_set_enabled"),
                               obj({{QStringLiteral("enabled"), true}}))));
        const QJsonObject enabledRun = dataOf(callTool(QStringLiteral("debug_run_until_stopped"),
                                                       obj({{QStringLiteral("timeout_ms"), 1000}})));
        CHECK(enabledRun.value(QStringLiteral("stopped")).toBool());
        CHECK_EQ(enabledRun.value(QStringLiteral("PC")).toInt(), 0x8005);
        CHECK_EQ(dataOf(callTool(QStringLiteral("breakpoint_list"))).value(QStringLiteral("breakpoints")).toArray().size(), 1);
        CHECK(!failed(callTool(QStringLiteral("breakpoint_clear"),
                               obj({{QStringLiteral("address"), 0x8005}}))));
        CHECK(dataOf(callTool(QStringLiteral("breakpoint_list"))).value(QStringLiteral("breakpoints")).toArray().isEmpty());
        CHECK(!failed(callTool(QStringLiteral("breakpoint_clear"))));

        // Pass count and condition.
        const QByteArray counter = QByteArray::fromHex("3E00 3C 18FD");  // ld a,0 ; inc a ; jr -3
        CHECK(!failed(callTool(QStringLiteral("memory_write"),
                               obj({{QStringLiteral("address"), 0x8100},
                                    {QStringLiteral("hex"), QString::fromLatin1(counter.toHex())}}))));
        CHECK(!failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("PC")},
                                                                     {QStringLiteral("value"), 0x8100}}))));
        CHECK(!failed(callTool(QStringLiteral("breakpoint_set"),
                               obj({{QStringLiteral("address"), 0x8102},
                                    {QStringLiteral("condition"), QStringLiteral("A = 4")}}))));
        const QJsonObject conditional = dataOf(callTool(QStringLiteral("debug_run_until_stopped"),
                                                        obj({{QStringLiteral("timeout_ms"), 1500}})));
        CHECK(conditional.value(QStringLiteral("stopped")).toBool());
        CHECK_EQ(conditional.value(QStringLiteral("PC")).toInt(), 0x8102);
        CHECK_EQ(conditional.value(QStringLiteral("AF")).toInt() >> 8, 4);
        CHECK(!failed(callTool(QStringLiteral("breakpoint_clear"))));

        CHECK(!failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("PC")},
                                                                     {QStringLiteral("value"), 0x8100}}))));
        CHECK(!failed(callTool(QStringLiteral("breakpoint_set"),
                               obj({{QStringLiteral("address"), 0x8102},
                                    {QStringLiteral("pass_count"), 3}}))));
        const QJsonObject passRun = dataOf(callTool(QStringLiteral("debug_run_until_stopped"),
                                                    obj({{QStringLiteral("timeout_ms"), 1500}})));
        CHECK(passRun.value(QStringLiteral("stopped")).toBool());
        CHECK_EQ(passRun.value(QStringLiteral("PC")).toInt(), 0x8102);
        CHECK_EQ(passRun.value(QStringLiteral("AF")).toInt() >> 8, 2);
        const QJsonObject passList = dataOf(callTool(QStringLiteral("breakpoint_list")));
        CHECK_EQ(passList.value(QStringLiteral("breakpoints")).toArray()[0].toObject()
                     .value(QStringLiteral("pass_count")).toInt(), 3);
        CHECK(!failed(callTool(QStringLiteral("breakpoint_clear"))));

        // Memory write breakpoint triggers on the store.
        const QByteArray writer = QByteArray::fromHex("3E42 320090 18FE");
        CHECK(!failed(callTool(QStringLiteral("memory_write"),
                               obj({{QStringLiteral("address"), 0x8200},
                                    {QStringLiteral("hex"), QString::fromLatin1(writer.toHex())}}))));
        CHECK(!failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("PC")},
                                                                     {QStringLiteral("value"), 0x8200}}))));
        CHECK(failed(callTool(QStringLiteral("breakpoint_memory_add"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("breakpoint_memory_add"),
                              obj({{QStringLiteral("address"), 0x9000}, {QStringLiteral("size"), 0}}))));
        CHECK(failed(callTool(QStringLiteral("breakpoint_memory_add"),
                              obj({{QStringLiteral("address"), 0xFFFF}, {QStringLiteral("size"), 2}}))));
        CHECK(failed(callTool(QStringLiteral("breakpoint_memory_add"),
                              obj({{QStringLiteral("address"), 0x9000}, {QStringLiteral("condition"), QStringLiteral("(")}}))));
        CHECK(failed(callTool(QStringLiteral("breakpoint_memory_add"),
                              obj({{QStringLiteral("address"), 0x9000}, {QStringLiteral("pass_count"), -1}}))));
        const QJsonObject memAdd = callTool(QStringLiteral("breakpoint_memory_add"),
                                            obj({{QStringLiteral("address"), 0x9000},
                                                 {QStringLiteral("size"), 1},
                                                 {QStringLiteral("write"), true}}));
        CHECK(!failed(memAdd));
        CHECK_EQ(dataOf(callTool(QStringLiteral("breakpoint_memory_list")))
                     .value(QStringLiteral("breakpoints")).toArray().size(), 1);
        const QJsonObject memStop = dataOf(callTool(QStringLiteral("debug_run_until_stopped"),
                                                    obj({{QStringLiteral("timeout_ms"), 1000}})));
        CHECK(memStop.value(QStringLiteral("stopped")).toBool());
        CHECK(readMem(0x9000, 1) == QByteArray("\x42", 1));
        CHECK(failed(callTool(QStringLiteral("breakpoint_memory_remove"),
                              obj({{QStringLiteral("index"), 3}}))));
        CHECK(failed(callTool(QStringLiteral("breakpoint_memory_remove"), QJsonObject())));
        CHECK(!failed(callTool(QStringLiteral("breakpoint_memory_remove"),
                               obj({{QStringLiteral("index"), 0}}))));
        CHECK(dataOf(callTool(QStringLiteral("breakpoint_memory_list")))
                  .value(QStringLiteral("breakpoints")).toArray().isEmpty());
        CHECK(!failed(callTool(QStringLiteral("breakpoint_memory_add"),
                               obj({{QStringLiteral("address"), 0x9000},
                                    {QStringLiteral("write"), true}}))));
        CHECK(!failed(callTool(QStringLiteral("breakpoint_memory_remove"),
                               obj({{QStringLiteral("address"), 0x9000},
                                    {QStringLiteral("write"), true}}))));

        // Read memory breakpoint on the same program (update it to load).
        const QByteArray reader = QByteArray::fromHex("3A0090 18FE");
        CHECK(!failed(callTool(QStringLiteral("memory_write"),
                               obj({{QStringLiteral("address"), 0x8200},
                                    {QStringLiteral("hex"), QString::fromLatin1(reader.toHex())}}))));
        CHECK(!failed(callTool(QStringLiteral("memory_write"),
                               obj({{QStringLiteral("address"), 0x9000}, {QStringLiteral("text"), QStringLiteral("Q")}}))));
        CHECK(!failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("PC")},
                                                                     {QStringLiteral("value"), 0x8200}}))));
        CHECK(!failed(callTool(QStringLiteral("breakpoint_memory_add"),
                               obj({{QStringLiteral("address"), 0x9000},
                                    {QStringLiteral("write"), false}}))));
        const QJsonObject readStop = dataOf(callTool(QStringLiteral("debug_run_until_stopped"),
                                                     obj({{QStringLiteral("timeout_ms"), 1000}})));
        CHECK(readStop.value(QStringLiteral("stopped")).toBool());
        CHECK_EQ(readStop.value(QStringLiteral("AF")).toInt() >> 8, 0x51);
        CHECK(!failed(callTool(QStringLiteral("breakpoint_memory_remove"),
                               obj({{QStringLiteral("index"), 0}}))));
        CHECK(!failed(callTool(QStringLiteral("breakpoint_clear"))));

        // I/O breakpoints and filter validation.
        const QByteArray outProgram = QByteArray::fromHex("3E12 D334 18FE");  // ld a,$12 ; out ($34),a ; jr $
        CHECK(!failed(callTool(QStringLiteral("memory_write"),
                               obj({{QStringLiteral("address"), 0x8300},
                                    {QStringLiteral("hex"), QString::fromLatin1(outProgram.toHex())}}))));
        CHECK(!failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("PC")},
                                                                     {QStringLiteral("value"), 0x8300}}))));
        CHECK(failed(callTool(QStringLiteral("breakpoint_io_add"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("breakpoint_io_add"),
                              obj({{QStringLiteral("port"), 0x1234},
                                   {QStringLiteral("filter"), QStringLiteral("(")}}))));
        CHECK(failed(callTool(QStringLiteral("breakpoint_io_add"),
                              obj({{QStringLiteral("port"), 0x1234},
                                   {QStringLiteral("condition"), QStringLiteral("(")}}))));
        CHECK(failed(callTool(QStringLiteral("breakpoint_io_add"),
                              obj({{QStringLiteral("port"), 0x1234}, {QStringLiteral("pass_count"), -1}}))));
        const QJsonObject ioAdd = callTool(
            QStringLiteral("breakpoint_io_add"),
            obj({{QStringLiteral("port"), 0x1234},
                 {QStringLiteral("mask"), 0xFFFF},
                 {QStringLiteral("input"), false},
                 {QStringLiteral("output"), true},
                 {QStringLiteral("filter"), QStringLiteral("value = #12")},
                 {QStringLiteral("description"), QStringLiteral("test out")}}));
        CHECK(!failed(ioAdd));
        CHECK_EQ(dataOf(callTool(QStringLiteral("breakpoint_io_list")))
                     .value(QStringLiteral("breakpoints")).toArray().size(), 1);
        const QJsonObject ioStop = dataOf(callTool(QStringLiteral("debug_run_until_stopped"),
                                                    obj({{QStringLiteral("timeout_ms"), 1000}})));
        CHECK(ioStop.value(QStringLiteral("stopped")).toBool());
        CHECK_EQ(ioStop.value(QStringLiteral("AF")).toInt() >> 8, 0x12);
        CHECK(failed(callTool(QStringLiteral("breakpoint_io_remove"),
                              obj({{QStringLiteral("index"), 4}}))));
        CHECK(failed(callTool(QStringLiteral("breakpoint_io_remove"), QJsonObject())));
        CHECK(!failed(callTool(QStringLiteral("breakpoint_io_remove"),
                               obj({{QStringLiteral("index"), 0}}))));
        CHECK(!failed(callTool(QStringLiteral("breakpoint_io_add"),
                               obj({{QStringLiteral("port"), 0x1234}}))));
        CHECK(!failed(callTool(QStringLiteral("breakpoint_io_remove"),
                               obj({{QStringLiteral("port"), 0x1234}}))));
        CHECK(failed(callTool(QStringLiteral("breakpoint_io_remove"),
                              obj({{QStringLiteral("port"), 0x1234}}))));

        // ED FF break instruction.
        CHECK(failed(callTool(QStringLiteral("debugger_set_break_instructions"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("debugger_set_break_instructions"),
                              obj({{QStringLiteral("enabled"), 1}}))));
        CHECK(!failed(callTool(QStringLiteral("debugger_set_break_instructions"),
                               obj({{QStringLiteral("enabled"), true}}))));
        CHECK(dataOf(callTool(QStringLiteral("macape_status")))
                  .value(QStringLiteral("debugger")).toObject()
                  .value(QStringLiteral("break_instructions")).toBool());
        CHECK(!failed(callTool(QStringLiteral("memory_write"),
                               obj({{QStringLiteral("address"), 0x8400}, {QStringLiteral("hex"), QStringLiteral("EDFF")}}))));
        CHECK(!failed(callTool(QStringLiteral("register_set"), obj({{QStringLiteral("name"), QStringLiteral("PC")},
                                                                     {QStringLiteral("value"), 0x8400}}))));
        const QJsonObject breakStop = dataOf(callTool(QStringLiteral("debug_run_until_stopped"),
                                                      obj({{QStringLiteral("timeout_ms"), 1000}})));
        CHECK(breakStop.value(QStringLiteral("stopped")).toBool());
        CHECK(!failed(callTool(QStringLiteral("debugger_set_break_instructions"),
                               obj({{QStringLiteral("enabled"), false}}))));
        CHECK(!dataOf(callTool(QStringLiteral("macape_status")))
                   .value(QStringLiteral("debugger")).toObject()
                   .value(QStringLiteral("break_instructions")).toBool());

        // Symbols.
        CHECK(failed(callTool(QStringLiteral("symbols_load"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("symbols_load"),
                              obj({{QStringLiteral("path"), folder.filePath(QStringLiteral("nope.sym"))}}))));
        const QString badSymbols = folder.filePath(QStringLiteral("bad.sym"));
        QFile badSymbolsFile(badSymbols);
        CHECK(badSymbolsFile.open(QIODevice::WriteOnly));
        badSymbolsFile.write("just a comment\n");
        badSymbolsFile.close();
        CHECK(failed(callTool(QStringLiteral("symbols_load"), obj({{QStringLiteral("path"), badSymbols}}))));
        const QString symbolsPath = folder.filePath(QStringLiteral("test.sym"));
        QFile symbolsFile(symbolsPath);
        CHECK(symbolsFile.open(QIODevice::WriteOnly));
        symbolsFile.write("FOO equ #1234\nBAR equ #8000\n");
        symbolsFile.close();
        const QJsonObject loadedSymbols = callTool(QStringLiteral("symbols_load"),
                                                   obj({{QStringLiteral("path"), symbolsPath}}));
        CHECK(!failed(loadedSymbols));
        CHECK_EQ(dataOf(loadedSymbols).value(QStringLiteral("count")).toInt(), 2);
        CHECK(dataOf(loadedSymbols).value(QStringLiteral("has_loaded")).toBool());
        const QJsonObject filtered = dataOf(callTool(QStringLiteral("symbols_list"),
                                                     obj({{QStringLiteral("filter"), QStringLiteral("foo")}})));
        CHECK_EQ(filtered.value(QStringLiteral("symbols")).toArray().size(), 1);
        const QJsonObject symbol = filtered.value(QStringLiteral("symbols")).toArray()[0].toObject();
        CHECK_EQ(symbol.value(QStringLiteral("value")).toInt(), 0x1234);
        CHECK(symbol.value(QStringLiteral("loaded")).toBool());
        CHECK_EQ(dataOf(callTool(QStringLiteral("symbols_list"))).value(QStringLiteral("symbols")).toArray().size(), 2);
        CHECK(!failed(callTool(QStringLiteral("symbols_clear_loaded"))));
        const QJsonObject clearedSymbols = dataOf(callTool(QStringLiteral("symbols_list")));
        CHECK_EQ(clearedSymbols.value(QStringLiteral("symbols")).toArray().size(), 0);
        CHECK(!clearedSymbols.value(QStringLiteral("has_loaded")).toBool());
    }

    // ---- assembler ----
    {
        const QJsonObject initial = dataOf(callTool(QStringLiteral("assembler_result")));
        CHECK(!initial.value(QStringLiteral("assembled")).toBool());
        CHECK(failed(callTool(QStringLiteral("assembler_set_text"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("assembler_set_text"), obj({{QStringLiteral("text"), 4}}))));
        CHECK(failed(callTool(QStringLiteral("assembler_set_text"),
                              obj({{QStringLiteral("text"), QStringLiteral("nop")}, {QStringLiteral("index"), 99}}))));
        CHECK(failed(callTool(QStringLiteral("assembler_get_text"), obj({{QStringLiteral("index"), 99}}))));
        CHECK(failed(callTool(QStringLiteral("assembler_open"),
                              obj({{QStringLiteral("path"), folder.filePath(QStringLiteral("missing.asm"))}}))));
        const QString sourcePath = folder.filePath(QStringLiteral("source.asm"));
        {
            QFile file(sourcePath);
            CHECK(file.open(QIODevice::WriteOnly));
            file.write("nop\n");
        }
        const QJsonObject opened = callTool(QStringLiteral("assembler_open"),
                                            obj({{QStringLiteral("path"), sourcePath}}));
        CHECK(!failed(opened));
        CHECK(dataOf(opened).value(QStringLiteral("text")).toString() == QStringLiteral("nop\n"));
        CHECK(dataOf(opened).value(QStringLiteral("path")).toString() == QFileInfo(sourcePath).absoluteFilePath());
        CHECK(!failed(callTool(QStringLiteral("assembler_open"))));

        // Syntax error.
        CHECK(!failed(callTool(QStringLiteral("assembler_set_text"),
                               obj({{QStringLiteral("text"), QStringLiteral("org #8000\nld a,\n")},
                                    {QStringLiteral("index"), 0}}))));
        const QJsonObject badAsm = dataOf(callTool(QStringLiteral("assembler_assemble"), obj({{QStringLiteral("index"), 0}})));
        CHECK(!badAsm.value(QStringLiteral("ok")).toBool());
        CHECK(!badAsm.value(QStringLiteral("errors")).toArray().isEmpty());
        CHECK(!badAsm.value(QStringLiteral("error_messages")).toArray().isEmpty());
        const QJsonObject badRun = dataOf(callTool(QStringLiteral("assembler_run"), obj({{QStringLiteral("index"), 0}})));
        CHECK(!badRun.value(QStringLiteral("started")).toBool());
        CHECK(!badRun.value(QStringLiteral("ok")).toBool());
        const QJsonObject badResult = dataOf(callTool(QStringLiteral("assembler_result")));
        CHECK(!badResult.value(QStringLiteral("ok")).toBool());
        CHECK(!badResult.value(QStringLiteral("errors")).toArray().isEmpty());
        CHECK(dataOf(callTool(QStringLiteral("assembler_get_text"), obj({{QStringLiteral("index"), 0}})))
                  .value(QStringLiteral("text")).toString().contains(QStringLiteral("ld a,")));

        // No run directive.
        CHECK(!failed(callTool(QStringLiteral("assembler_set_text"),
                               obj({{QStringLiteral("text"), QStringLiteral("org #8000\nld a,1\n")},
                                    {QStringLiteral("index"), 0}}))));
        const QJsonObject noRunAsm = dataOf(callTool(QStringLiteral("assembler_assemble"), obj({{QStringLiteral("index"), 0}})));
        CHECK(noRunAsm.value(QStringLiteral("ok")).toBool());
        const QJsonObject noRun = dataOf(callTool(QStringLiteral("assembler_run"), obj({{QStringLiteral("index"), 0}})));
        CHECK(!noRun.value(QStringLiteral("started")).toBool());
        CHECK(!noRun.value(QStringLiteral("ok")).toBool());
        bool hasNoRun = false;
        for (const QJsonValue& value : noRun.value(QStringLiteral("errors")).toArray())
            if (value.toObject().value(QStringLiteral("message")).toString().contains(QStringLiteral("Nothing to run")))
                hasNoRun = true;
        CHECK(hasNoRun);

        // Store failure: writing directly to a drive with no disc.
        CHECK(!failed(callTool(QStringLiteral("assembler_set_text"),
                               obj({{QStringLiteral("text"),
                                     QStringLiteral("org #8000\nrun start\nstart\nld a,1\n"
                                                    "write direct \"B:FAIL.BIN\"\n")},
                                    {QStringLiteral("index"), 0}}))));
        const QJsonObject storeFail = dataOf(callTool(QStringLiteral("assembler_assemble"), obj({{QStringLiteral("index"), 0}})));
        CHECK(!storeFail.value(QStringLiteral("ok")).toBool());
        CHECK(!storeFail.value(QStringLiteral("error_messages")).toArray().isEmpty());
        CHECK(storeFail.value(QStringLiteral("errors")).toArray().isEmpty());

        // Successful assemble and run.
        CHECK(!failed(callTool(QStringLiteral("assembler_set_text"),
                               obj({{QStringLiteral("text"),
                                     QStringLiteral("org #8500\nrun start\nstart\nld a,#77\n"
                                                    "ld (#9001),a\nloop jr loop\n")},
                                    {QStringLiteral("index"), 0}}))));
        const QJsonObject assembled = dataOf(callTool(QStringLiteral("assembler_assemble"), obj({{QStringLiteral("index"), 0}})));
        CHECK(assembled.value(QStringLiteral("ok")).toBool());
        CHECK_EQ(assembled.value(QStringLiteral("run_address")).toInt(), 0x8500);
        CHECK(!assembled.value(QStringLiteral("symbols")).toArray().isEmpty());
        CHECK(!assembled.value(QStringLiteral("listing")).toArray().isEmpty());
        CHECK(!assembled.value(QStringLiteral("memory")).toArray().isEmpty());
        CHECK(readMem(0x8500, 2) == QByteArray::fromHex("3E77"));
        const QJsonObject ran = dataOf(callTool(QStringLiteral("assembler_run"), obj({{QStringLiteral("index"), 0}})));
        CHECK(ran.value(QStringLiteral("started")).toBool());
        CHECK(ran.value(QStringLiteral("ok")).toBool());
        CHECK(waitPaused(false));
        CHECK(QTest::qWaitFor([&] { return readMem(0x9001, 1) == QByteArray("\x77", 1); }, 2000));
        CHECK(!failed(callTool(QStringLiteral("machine_pause"))));

        // Save: explicit path, implicit path, and errors.
        CHECK(failed(callTool(QStringLiteral("assembler_save"), obj({{QStringLiteral("index"), 9}}))));
        CHECK(failed(callTool(QStringLiteral("assembler_save"),
                              obj({{QStringLiteral("index"), 0},
                                   {QStringLiteral("path"), folder.filePath(QStringLiteral("missing_dir/x.asm"))}}))));
        const QString savedAsm = folder.filePath(QStringLiteral("saved.asm"));
        const QJsonObject saved = callTool(QStringLiteral("assembler_save"),
                                           obj({{QStringLiteral("index"), 0},
                                                {QStringLiteral("path"), savedAsm}}));
        CHECK(!failed(saved));
        CHECK(QFileInfo::exists(savedAsm));
        QFile savedFile(savedAsm);
        CHECK(savedFile.open(QIODevice::ReadOnly));
        CHECK(QString::fromUtf8(savedFile.readAll()).contains(QStringLiteral("ld a,#77")));
        CHECK(!failed(callTool(QStringLiteral("assembler_set_text"),
                               obj({{QStringLiteral("text"), QStringLiteral("nop\n")},
                                    {QStringLiteral("index"), 0}}))));
        CHECK(!failed(callTool(QStringLiteral("assembler_save"), obj({{QStringLiteral("index"), 0}}))));
        {
            QFile reread(savedAsm);
            CHECK(reread.open(QIODevice::ReadOnly));
            CHECK(QString::fromUtf8(reread.readAll()) == QStringLiteral("nop\n"));
        }

        // Options: library path is used for `read`.
        const QString libDir = folder.filePath(QStringLiteral("lib"));
        CHECK(QDir().mkpath(libDir));
        {
            QFile lib(QDir(libDir).filePath(QStringLiteral("lib.inc")));
            CHECK(lib.open(QIODevice::WriteOnly));
            lib.write("LIBVAL equ #55\n");
        }
        CHECK(!failed(callTool(QStringLiteral("assembler_set_text"),
                               obj({{QStringLiteral("text"),
                                     QStringLiteral("org #8600\nread \"lib.inc\"\nld a,LIBVAL\n")},
                                    {QStringLiteral("index"), 0}}))));
        const QJsonObject missingLib = dataOf(callTool(QStringLiteral("assembler_assemble"), obj({{QStringLiteral("index"), 0}})));
        CHECK(!missingLib.value(QStringLiteral("ok")).toBool());
        const QJsonObject options = callTool(
            QStringLiteral("assembler_set_options"),
            obj({{QStringLiteral("library_path"), libDir},
                 {QStringLiteral("push_pc_on_run"), false},
                 {QStringLiteral("hide_output"), true}}));
        CHECK(!failed(options));
        CHECK(dataOf(options).value(QStringLiteral("library_path")).toString() == libDir);
        CHECK(dataOf(options).value(QStringLiteral("hide_output")).toBool());
        const QJsonObject withLib = dataOf(callTool(QStringLiteral("assembler_assemble"), obj({{QStringLiteral("index"), 0}})));
        CHECK(withLib.value(QStringLiteral("ok")).toBool());
        CHECK(readMem(0x8600, 2) == QByteArray::fromHex("3E55"));

        // Closing tabs: invalid index, closing last leaves an empty tab.
        CHECK(failed(callTool(QStringLiteral("assembler_close"), obj({{QStringLiteral("index"), 99}}))));
        for (;;) {
            const QJsonObject status = dataOf(callTool(QStringLiteral("macape_status")));
            const QJsonObject asmInfo = status.value(QStringLiteral("assembler")).toObject();
            if (asmInfo.value(QStringLiteral("tabs")).toInt() <= 1)
                break;
            CHECK(!failed(callTool(QStringLiteral("assembler_close"), obj({{QStringLiteral("index"), 0}}))));
        }
        CHECK(!failed(callTool(QStringLiteral("assembler_close"), obj({{QStringLiteral("index"), 0}}))));
        const QJsonObject closedTab = dataOf(callTool(QStringLiteral("assembler_get_text"),
                                                      obj({{QStringLiteral("index"), 0}})));
        CHECK(closedTab.value(QStringLiteral("text")).toString().isEmpty());
        CHECK_EQ(closedTab.value(QStringLiteral("tabs")).toInt(), 1);
    }

    // ---- discs and CP/M files ----
    {
        const QJsonObject list0 = dataOf(callTool(QStringLiteral("disc_list")));
        CHECK_EQ(list0.value(QStringLiteral("drives")).toArray().size(), 2);
        CHECK(!list0.value(QStringLiteral("four_drives")).toBool());
        CHECK(failed(callTool(QStringLiteral("disc_eject"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("disc_eject"), obj({{QStringLiteral("drive"), QStringLiteral("E")}}))));
        CHECK(failed(callTool(QStringLiteral("disc_eject"), obj({{QStringLiteral("drive"), 4}}))));
        CHECK(failed(callTool(QStringLiteral("disc_eject"), obj({{QStringLiteral("drive"), -1}}))));
        CHECK(failed(callTool(QStringLiteral("disc_eject"), obj({{QStringLiteral("drive"), QStringLiteral("C")}}))));
        CHECK(failed(callTool(QStringLiteral("disc_eject"), obj({{QStringLiteral("drive"), QStringLiteral("A:")}}))));
        CHECK(failed(callTool(QStringLiteral("disc_files_list"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}))));
        CHECK(failed(callTool(QStringLiteral("disc_save"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}))));
        CHECK(failed(callTool(QStringLiteral("disc_insert"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("disc_insert"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")}, {QStringLiteral("path"), QString()}}))));
        CHECK(failed(callTool(QStringLiteral("disc_insert"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                   {QStringLiteral("path"), folder.filePath(QStringLiteral("nope.dsk"))}}))));
        CHECK(failed(callTool(QStringLiteral("disc_insert"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")}, {QStringLiteral("path"), folder.path()}}))));
        const QString badImage = folder.filePath(QStringLiteral("bad.dsk"));
        {
            QFile file(badImage);
            CHECK(file.open(QIODevice::WriteOnly));
            file.write("this is not a disc image");
        }
        CHECK(failed(callTool(QStringLiteral("disc_insert"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")}, {QStringLiteral("path"), badImage}}))));
        CHECK(failed(callTool(QStringLiteral("disc_new_blank"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("disc_new_blank"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")}, {QStringLiteral("path"), QString()}}))));
        CHECK(failed(callTool(QStringLiteral("disc_new_blank"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                   {QStringLiteral("path"), folder.filePath(QStringLiteral("x.dsk"))},
                                   {QStringLiteral("format"), QStringLiteral("NO SUCH FORMAT")}}))));

        const QString discA = folder.filePath(QStringLiteral("a.dsk"));
        const QJsonObject created = callTool(
            QStringLiteral("disc_new_blank"),
            obj({{QStringLiteral("drive"), QStringLiteral("a:")}, {QStringLiteral("path"), discA}}));
        CHECK(!failed(created));
        CHECK(dataOf(created).value(QStringLiteral("present")).toBool());
        CHECK(!dataOf(created).value(QStringLiteral("modified")).toBool());
        CHECK(dataOf(created).value(QStringLiteral("path")).toString() == discA);
        CHECK(QFileInfo::exists(discA));
        CHECK(failed(callTool(QStringLiteral("disc_format"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                   {QStringLiteral("format"), QStringLiteral("BAD")}}))));
        const QJsonObject formatted = callTool(
            QStringLiteral("disc_format"),
            obj({{QStringLiteral("drive"), QStringLiteral("A")},
                 {QStringLiteral("format"), QStringLiteral("DATA (SS 40)")},
                 {QStringLiteral("clear_unused"), true}}));
        CHECK(!failed(formatted));
        CHECK(dataOf(formatted).value(QStringLiteral("format")).toString() == QStringLiteral("DATA (SS 40)"));

        const QJsonObject emptyList = dataOf(callTool(QStringLiteral("disc_files_list"),
                                                      obj({{QStringLiteral("drive"), QStringLiteral("A")}})));
        CHECK(emptyList.value(QStringLiteral("files")).toArray().isEmpty());
        CHECK(emptyList.value(QStringLiteral("free_bytes")).toInt() > 0);
        CHECK(emptyList.value(QStringLiteral("format")).toString() == QStringLiteral("DATA (SS 40)"));

        auto writeFile = [&](const QString& name, const QJsonObject& data, const QJsonValue& user = 0) {
            QJsonObject args = data;
            args.insert(QStringLiteral("drive"), QStringLiteral("A"));
            args.insert(QStringLiteral("name"), name);
            if (!user.isNull())
                args.insert(QStringLiteral("user"), user);
            return callTool(QStringLiteral("disc_file_write"), args);
        };
        auto readFile = [&](const QString& name, const QJsonValue& user = QJsonValue(), bool raw = false) {
            QJsonObject args = obj({{QStringLiteral("drive"), QStringLiteral("A")}, {QStringLiteral("name"), name}});
            if (!user.isNull())
                args.insert(QStringLiteral("user"), user);
            if (raw)
                args.insert(QStringLiteral("raw"), true);
            return callTool(QStringLiteral("disc_file_read"), args);
        };

        CHECK(failed(callTool(QStringLiteral("disc_file_write"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                   {QStringLiteral("name"), QStringLiteral("X.TXT")}}))));
        CHECK(failed(callTool(QStringLiteral("disc_file_write"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")}}))));
        CHECK(failed(writeFile(QStringLiteral("X.TXT"), obj({{QStringLiteral("hex"), QStringLiteral("ABC")}}))));
        CHECK(failed(writeFile(QStringLiteral("X.TXT"), obj({{QStringLiteral("hex"), QStringLiteral("ZZ")}}))));
        CHECK(failed(writeFile(QStringLiteral("X.TXT"), obj({{QStringLiteral("base64"), QStringLiteral("!!!")}}))));
        CHECK(failed(writeFile(QStringLiteral("X.TXT"), obj({{QStringLiteral("bytes"), QStringLiteral("no")}}))));
        CHECK(failed(writeFile(QStringLiteral("X.TXT"), obj({{QStringLiteral("bytes"), QJsonArray{1, 2, 256}}}))));
        CHECK(failed(writeFile(QStringLiteral("X.TXT"), obj({{QStringLiteral("text"), 12}}))));
        CHECK(failed(writeFile(QStringLiteral("ABCDEFGHI.TXT"), obj({{QStringLiteral("text"), QStringLiteral("x")}}))));
        CHECK(failed(writeFile(QStringLiteral("ABCDEFGH.TEXT"), obj({{QStringLiteral("text"), QStringLiteral("x")}}))));
        CHECK(failed(writeFile(QStringLiteral("X.TXT"), obj({{QStringLiteral("text"), QStringLiteral("x")}}), 16)));
        CHECK(failed(writeFile(QStringLiteral("X.TXT"), obj({{QStringLiteral("text"), QStringLiteral("x")}}), -1)));

        const QJsonObject hello = writeFile(QStringLiteral("HELLO.TXT"), obj({{QStringLiteral("text"), QStringLiteral("HI")}}));
        CHECK(!failed(hello));
        CHECK(dataOf(hello).value(QStringLiteral("written")).toBool());
        CHECK(dataOf(hello).value(QStringLiteral("drive")).toObject().value(QStringLiteral("modified")).toBool());
        const QJsonObject helloRead = dataOf(readFile(QStringLiteral("HELLO.TXT")));
        CHECK(helloRead.value(QStringLiteral("text")).toString() == QStringLiteral("HI"));
        CHECK_EQ(helloRead.value(QStringLiteral("length")).toInt(), 2);
        CHECK_EQ(helloRead.value(QStringLiteral("record_bytes")).toInt(), 128);
        CHECK(helloRead.value(QStringLiteral("base64")).toString() == QStringLiteral("SEk="));
        const QJsonObject helloRaw = dataOf(readFile(QStringLiteral("HELLO.TXT"), QJsonValue(), true));
        CHECK(helloRaw.value(QStringLiteral("raw")).toBool());
        CHECK_EQ(helloRaw.value(QStringLiteral("length")).toInt(), 128);
        CHECK_EQ(helloRaw.value(QStringLiteral("record_bytes")).toInt(), 128);

        const QJsonObject rawBytes = writeFile(QStringLiteral("BIN.DAT"), obj({{QStringLiteral("bytes"), QJsonArray{0, 1, 2, 255}}}));
        CHECK(!failed(rawBytes));
        const QJsonObject binRead = dataOf(readFile(QStringLiteral("BIN.DAT")));
        CHECK(QByteArray::fromBase64(binRead.value(QStringLiteral("base64")).toString().toLatin1())
              == QByteArray("\x00\x01\x02\xff", 4));
        CHECK(!binRead.contains(QStringLiteral("text")));

        CHECK(!failed(writeFile(QStringLiteral("HEX.BIN"), obj({{QStringLiteral("hex"), QStringLiteral("41 42 43")}}))));
        CHECK(dataOf(readFile(QStringLiteral("HEX.BIN"))).value(QStringLiteral("text")).toString() == QStringLiteral("ABC"));
        CHECK(!failed(writeFile(QStringLiteral("B64.BIN"), obj({{QStringLiteral("base64"), QStringLiteral("WFla")}}))));
        CHECK(dataOf(readFile(QStringLiteral("B64.BIN"))).value(QStringLiteral("text")).toString() == QStringLiteral("XYZ"));

        CHECK(!failed(writeFile(QStringLiteral("USER.TXT"), obj({{QStringLiteral("text"), QStringLiteral("U3")}}), 3)));
        CHECK(failed(readFile(QStringLiteral("USER.TXT"))));
        CHECK(dataOf(readFile(QStringLiteral("USER.TXT"), 3)).value(QStringLiteral("text")).toString() == QStringLiteral("U3"));
        CHECK(failed(readFile(QStringLiteral("USER.TXT"), 16)));
        CHECK(failed(readFile(QStringLiteral("USER.TXT"), -1)));

        CHECK(!failed(writeFile(QStringLiteral("EMPTY.TXT"), obj({{QStringLiteral("text"), QString()}}))));
        const QJsonObject emptyRead = dataOf(readFile(QStringLiteral("EMPTY.TXT")));
        CHECK(emptyRead.value(QStringLiteral("length")).toInt() == 0);
        CHECK(emptyRead.value(QStringLiteral("text")).toString().isEmpty());

        CHECK(!failed(writeFile(QStringLiteral("HELLO.TXT"), obj({{QStringLiteral("text"), QStringLiteral("HELLO WORLD")}}))));
        CHECK(dataOf(readFile(QStringLiteral("HELLO.TXT"))).value(QStringLiteral("text")).toString()
              == QStringLiteral("HELLO WORLD"));
        CHECK_EQ(dataOf(callTool(QStringLiteral("disc_files_list"), obj({{QStringLiteral("drive"), QStringLiteral("A")}})))
                     .value(QStringLiteral("files")).toArray().size(), 6);

        CHECK(failed(readFile(QStringLiteral("MISSING.TXT"))));
        CHECK(failed(callTool(QStringLiteral("disc_file_read"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                   {QStringLiteral("name"), QStringLiteral("HELLO.TXT")}, {QStringLiteral("user"), 16}}))));
        CHECK(failed(callTool(QStringLiteral("disc_file_read"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}))));

        // Rename and attributes.
        CHECK(failed(callTool(QStringLiteral("disc_file_rename"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                   {QStringLiteral("name"), QStringLiteral("HELLO.TXT")}}))));
        CHECK(failed(callTool(QStringLiteral("disc_file_rename"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                   {QStringLiteral("name"), QStringLiteral("HELLO.TXT")},
                                   {QStringLiteral("new_name"), QStringLiteral("ABCDEFGHI.TXT")}}))));
        CHECK(failed(callTool(QStringLiteral("disc_file_rename"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                   {QStringLiteral("name"), QStringLiteral("MISSING.TXT")},
                                   {QStringLiteral("new_name"), QStringLiteral("OTHER.TXT")}}))));
        CHECK(failed(callTool(QStringLiteral("disc_file_rename"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                   {QStringLiteral("name"), QStringLiteral("HELLO.TXT")},
                                   {QStringLiteral("new_name"), QStringLiteral("BIN.DAT")}}))));
        const QJsonObject renamed = callTool(QStringLiteral("disc_file_rename"),
                                             obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                                  {QStringLiteral("name"), QStringLiteral("HELLO.TXT")},
                                                  {QStringLiteral("new_name"), QStringLiteral("GREET.TXT")}}));
        CHECK(!failed(renamed));
        CHECK(dataOf(renamed).value(QStringLiteral("name")).toString() == QStringLiteral("GREET.TXT"));
        CHECK(failed(readFile(QStringLiteral("HELLO.TXT"))));
        CHECK(dataOf(readFile(QStringLiteral("GREET.TXT"))).value(QStringLiteral("text")).toString()
              == QStringLiteral("HELLO WORLD"));
        CHECK(!failed(callTool(QStringLiteral("disc_file_rename"),
                               obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                    {QStringLiteral("name"), QStringLiteral("BIN.DAT")},
                                    {QStringLiteral("new_name"), QStringLiteral("BIN2.DAT")}}))));

        CHECK(failed(callTool(QStringLiteral("disc_file_set_attributes"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                   {QStringLiteral("name"), QStringLiteral("MISSING.TXT")},
                                   {QStringLiteral("read_only"), true}}))));
        const QJsonObject attrs = callTool(
            QStringLiteral("disc_file_set_attributes"),
            obj({{QStringLiteral("drive"), QStringLiteral("A")},
                 {QStringLiteral("name"), QStringLiteral("GREET.TXT")},
                 {QStringLiteral("read_only"), true},
                 {QStringLiteral("system"), true}}));
        CHECK(!failed(attrs));
        auto fileEntry = [&](const QString& name, int user = 0) {
            for (const QJsonValue& value : dataOf(callTool(QStringLiteral("disc_files_list"),
                                                           obj({{QStringLiteral("drive"), QStringLiteral("A")}})))
                                                .value(QStringLiteral("files")).toArray()) {
                const QJsonObject entry = value.toObject();
                if (entry.value(QStringLiteral("name")).toString() == name
                    && entry.value(QStringLiteral("user")).toInt() == user)
                    return entry;
            }
            return QJsonObject();
        };
        CHECK(fileEntry(QStringLiteral("GREET.TXT")).value(QStringLiteral("read_only")).toBool());
        CHECK(fileEntry(QStringLiteral("GREET.TXT")).value(QStringLiteral("system")).toBool());
        CHECK(!failed(callTool(QStringLiteral("disc_file_set_attributes"),
                               obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                    {QStringLiteral("name"), QStringLiteral("GREET.TXT")},
                                    {QStringLiteral("system"), false}}))));
        CHECK(fileEntry(QStringLiteral("GREET.TXT")).value(QStringLiteral("read_only")).toBool());
        CHECK(!fileEntry(QStringLiteral("GREET.TXT")).value(QStringLiteral("system")).toBool());
        CHECK(!failed(callTool(QStringLiteral("disc_file_set_attributes"),
                               obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                    {QStringLiteral("name"), QStringLiteral("GREET.TXT")},
                                    {QStringLiteral("read_only"), false}}))));
        CHECK(!fileEntry(QStringLiteral("GREET.TXT")).value(QStringLiteral("read_only")).toBool());

        // Remove validation and removal.
        CHECK(failed(callTool(QStringLiteral("disc_file_remove"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("disc_file_remove"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                   {QStringLiteral("name"), QStringLiteral("MISSING.TXT")}}))));
        CHECK(failed(callTool(QStringLiteral("disc_file_remove"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                   {QStringLiteral("name"), QStringLiteral("HEX.BIN")},
                                   {QStringLiteral("user"), 16}}))));
        CHECK(!failed(callTool(QStringLiteral("disc_file_remove"),
                               obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                    {QStringLiteral("name"), QStringLiteral("HEX.BIN")}}))));
        CHECK(failed(readFile(QStringLiteral("HEX.BIN"))));
        CHECK(failed(callTool(QStringLiteral("disc_file_remove"),
                              obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                   {QStringLiteral("name"), QStringLiteral("USER.TXT")},
                                   {QStringLiteral("user"), 0}}))));
        CHECK(!failed(callTool(QStringLiteral("disc_file_remove"),
                               obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                    {QStringLiteral("name"), QStringLiteral("USER.TXT")},
                                    {QStringLiteral("user"), 3}}))));

        // Save, eject, insert again: persistence.
        const QJsonObject saved = callTool(QStringLiteral("disc_save"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}));
        CHECK(!failed(saved));
        CHECK(dataOf(saved).value(QStringLiteral("saved")).toBool());
        CHECK(!dataOf(saved).value(QStringLiteral("modified")).toBool());
        CHECK(!failed(callTool(QStringLiteral("disc_eject"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}))));
        CHECK(!dataOf(callTool(QStringLiteral("disc_list"))).value(QStringLiteral("drives")).toArray()[0].toObject()
                   .value(QStringLiteral("present")).toBool());
        CHECK(failed(callTool(QStringLiteral("disc_save"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}))));
        CHECK(failed(callTool(QStringLiteral("disc_files_list"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}))));
        const QJsonObject reinserted = callTool(QStringLiteral("disc_insert"),
                                                obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                                     {QStringLiteral("path"), discA}}));
        CHECK(!failed(reinserted));
        CHECK(dataOf(readFile(QStringLiteral("GREET.TXT"))).value(QStringLiteral("text")).toString()
              == QStringLiteral("HELLO WORLD"));
        CHECK(!fileEntry(QStringLiteral("BIN2.DAT")).isEmpty());
        CHECK(fileEntry(QStringLiteral("EMPTY.TXT")).value(QStringLiteral("size")).toInt() == 0);

        // Drive with a read-only image.
        const QString roDisc = folder.filePath(QStringLiteral("ro.dsk"));
        CHECK(!failed(callTool(QStringLiteral("disc_new_blank"),
                               obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                    {QStringLiteral("path"), roDisc}}))));
        CHECK(!failed(callTool(QStringLiteral("disc_eject"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}))));
        CHECK(QFile::setPermissions(roDisc, QFileDevice::ReadOwner));
        CHECK(!QFileInfo(roDisc).isWritable());
        const QJsonObject roInserted = callTool(QStringLiteral("disc_insert"),
                                                obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                                     {QStringLiteral("path"), roDisc}}));
        CHECK(!failed(roInserted));
        CHECK(dataOf(roInserted).value(QStringLiteral("read_only")).toBool());
        CHECK(failed(callTool(QStringLiteral("disc_save"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}))));
        CHECK(failed(writeFile(QStringLiteral("RO.TXT"), obj({{QStringLiteral("text"), QStringLiteral("no")}}))));
        CHECK(failed(callTool(QStringLiteral("disc_format"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}))));
        CHECK(!failed(callTool(QStringLiteral("disc_files_list"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}))));
        CHECK(!failed(callTool(QStringLiteral("disc_eject"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}))));
        CHECK(QFile::setPermissions(roDisc, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadGroup));
        CHECK(!failed(callTool(QStringLiteral("disc_insert"),
                               obj({{QStringLiteral("drive"), QStringLiteral("A")}, {QStringLiteral("path"), discA}}))));

        // Drive B, swap and flip.
        const QString discB = folder.filePath(QStringLiteral("b.dsk"));
        CHECK(!failed(callTool(QStringLiteral("disc_new_blank"),
                               obj({{QStringLiteral("drive"), QStringLiteral("B")}, {QStringLiteral("path"), discB}}))));
        CHECK(!failed(callTool(QStringLiteral("disc_file_write"),
                               obj({{QStringLiteral("drive"), QStringLiteral("B")},
                                    {QStringLiteral("name"), QStringLiteral("B.TXT")},
                                    {QStringLiteral("text"), QStringLiteral("from b")}}))));
        const QJsonObject swapped = callTool(QStringLiteral("disc_swap"));
        CHECK(!failed(swapped));
        const QJsonArray swappedDrives = dataOf(swapped).value(QStringLiteral("drives")).toArray();
        CHECK(swappedDrives[0].toObject().value(QStringLiteral("path")).toString() == discB);
        CHECK(swappedDrives[1].toObject().value(QStringLiteral("path")).toString() == discA);
        CHECK(dataOf(callTool(QStringLiteral("disc_files_list"), obj({{QStringLiteral("drive"), QStringLiteral("A")}})))
                  .value(QStringLiteral("files")).toArray()[0].toObject()
                  .value(QStringLiteral("name")).toString() == QStringLiteral("B.TXT"));
        CHECK(!failed(callTool(QStringLiteral("disc_swap"))));

        // Flip with unsaved changes keeps them in the spare; flip back restores.
        CHECK(!failed(writeFile(QStringLiteral("FLIP.TXT"), obj({{QStringLiteral("text"), QStringLiteral("unsaved")}}))));
        const QJsonObject flipped = callTool(QStringLiteral("disc_flip"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}));
        CHECK(!failed(flipped));
        CHECK(!dataOf(flipped).value(QStringLiteral("present")).toBool());
        const QJsonObject flippedBack = callTool(QStringLiteral("disc_flip"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}));
        CHECK(!failed(flippedBack));
        CHECK(dataOf(flippedBack).value(QStringLiteral("present")).toBool());
        CHECK(dataOf(flippedBack).value(QStringLiteral("modified")).toBool());
        CHECK(dataOf(readFile(QStringLiteral("FLIP.TXT"))).value(QStringLiteral("text")).toString()
              == QStringLiteral("unsaved"));

        // A path with no suffix becomes .dsk.
        CHECK(!failed(callTool(QStringLiteral("disc_eject"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}))));
        const QString noExt = folder.filePath(QStringLiteral("noext"));
        const QJsonObject madeNoExt = callTool(QStringLiteral("disc_new_blank"),
                                               obj({{QStringLiteral("drive"), QStringLiteral("A")},
                                                    {QStringLiteral("path"), noExt}}));
        CHECK(!failed(madeNoExt));
        CHECK(dataOf(madeNoExt).value(QStringLiteral("path")).toString() == noExt + QStringLiteral(".dsk"));
        CHECK(QFileInfo::exists(noExt + QStringLiteral(".dsk")));
        CHECK(!failed(callTool(QStringLiteral("disc_eject"), obj({{QStringLiteral("drive"), QStringLiteral("B")}}))));
        CHECK(!failed(callTool(QStringLiteral("disc_eject"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}))));
    }

    // ---- tape ----
    {
        const QJsonObject initial = dataOf(callTool(QStringLiteral("tape_status")));
        CHECK(!initial.value(QStringLiteral("loaded")).toBool());
        CHECK(!initial.value(QStringLiteral("playing")).toBool());
        CHECK(!initial.value(QStringLiteral("recording")).toBool());
        CHECK_EQ(initial.value(QStringLiteral("block_count")).toInt(), 0);
        const QJsonObject noBlocks = dataOf(callTool(QStringLiteral("tape_blocks")));
        CHECK(!noBlocks.value(QStringLiteral("loaded")).toBool());
        CHECK(noBlocks.value(QStringLiteral("blocks")).toArray().isEmpty());
        CHECK(failed(callTool(QStringLiteral("tape_control"), obj({{QStringLiteral("action"), QStringLiteral("pause")}}))));
        CHECK(failed(callTool(QStringLiteral("tape_control"), obj({{QStringLiteral("action"), QStringLiteral("play")}}))));
        CHECK(failed(callTool(QStringLiteral("tape_insert"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("tape_insert"), obj({{QStringLiteral("path"), QString()}}))));
        CHECK(failed(callTool(QStringLiteral("tape_insert"),
                              obj({{QStringLiteral("path"), folder.filePath(QStringLiteral("missing.cdt"))}}))));
        const QString badTape = folder.filePath(QStringLiteral("bad.cdt"));
        {
            QFile file(badTape);
            CHECK(file.open(QIODevice::WriteOnly));
            file.write("not a tape");
        }
        CHECK(failed(callTool(QStringLiteral("tape_insert"), obj({{QStringLiteral("path"), badTape}}))));
        CHECK(!failed(callTool(QStringLiteral("tape_eject"))));

        const QString tapePath = folder.filePath(QStringLiteral("test.cdt"));
        {
            QFile file(tapePath);
            CHECK(file.open(QIODevice::WriteOnly));
            file.write(makeCdt());
        }
        const QJsonObject inserted = callTool(QStringLiteral("tape_insert"),
                                              obj({{QStringLiteral("path"), tapePath}}));
        CHECK(!failed(inserted));
        CHECK(dataOf(inserted).value(QStringLiteral("loaded")).toBool());
        CHECK(dataOf(inserted).value(QStringLiteral("playing")).toBool());
        CHECK_EQ(dataOf(inserted).value(QStringLiteral("block_count")).toInt(), 3);
        CHECK(dataOf(inserted).value(QStringLiteral("pulse_count")).toInt() > 0);
        CHECK(dataOf(inserted).value(QStringLiteral("path")).toString() == tapePath);
        CHECK(failed(callTool(QStringLiteral("tape_control"),
                              obj({{QStringLiteral("action"), QStringLiteral("seek_block")}}))));
        CHECK(failed(callTool(QStringLiteral("tape_control"),
                              obj({{QStringLiteral("action"), QStringLiteral("seek_block")},
                                   {QStringLiteral("block"), -1}}))));
        CHECK(failed(callTool(QStringLiteral("tape_control"),
                              obj({{QStringLiteral("action"), QStringLiteral("seek_block")},
                                   {QStringLiteral("block"), 999}}))));
        const QJsonObject blocks = dataOf(callTool(QStringLiteral("tape_blocks")));
        CHECK(blocks.value(QStringLiteral("loaded")).toBool());
        const QJsonArray blockList = blocks.value(QStringLiteral("blocks")).toArray();
        CHECK_EQ(blockList.size(), 3);
        if (blockList.size() == 3) {
            CHECK_EQ(blockList[0].toObject().value(QStringLiteral("id")).toInt(), 0x30);
            CHECK_EQ(blockList[1].toObject().value(QStringLiteral("id")).toInt(), 0x12);
            CHECK_EQ(blockList[2].toObject().value(QStringLiteral("id")).toInt(), 0x13);
        }
        const QJsonObject stopped = dataOf(callTool(QStringLiteral("tape_control"),
                                                    obj({{QStringLiteral("action"), QStringLiteral("stop")}})));
        CHECK(!stopped.value(QStringLiteral("playing")).toBool());
        CHECK(!failed(callTool(QStringLiteral("tape_control"),
                               obj({{QStringLiteral("action"), QStringLiteral("rewind")}}))));
        const QJsonObject toOne = dataOf(callTool(QStringLiteral("tape_control"),
                                                 obj({{QStringLiteral("action"), QStringLiteral("seek_block")},
                                                      {QStringLiteral("block"), 1}})));
        CHECK_EQ(toOne.value(QStringLiteral("block")).toInt(), 1);
        const QJsonObject toEnd = dataOf(callTool(QStringLiteral("tape_control"),
                                                  obj({{QStringLiteral("action"), QStringLiteral("seek_block")},
                                                       {QStringLiteral("block"), 3}})));
        CHECK(toEnd.value(QStringLiteral("at_end")).toBool());
        const QJsonObject played = dataOf(callTool(QStringLiteral("tape_control"),
                                                   obj({{QStringLiteral("action"), QStringLiteral("play")}})));
        CHECK(!played.value(QStringLiteral("playing")).toBool());
        CHECK(!failed(callTool(QStringLiteral("tape_control"),
                               obj({{QStringLiteral("action"), QStringLiteral("rewind")}}))));
        const QJsonObject ejected = callTool(QStringLiteral("tape_eject"));
        CHECK(!failed(ejected));
        CHECK(!dataOf(ejected).value(QStringLiteral("loaded")).toBool());
        CHECK(dataOf(ejected).value(QStringLiteral("path")).toString().isEmpty());
        CHECK(!failed(callTool(QStringLiteral("tape_eject"))));

        // Recording: errors and an empty recording.
        CHECK(failed(callTool(QStringLiteral("tape_record_stop"))));
        CHECK(failed(callTool(QStringLiteral("tape_record_start"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("tape_record_start"), obj({{QStringLiteral("path"), QString()}}))));
        const QString recEmpty = folder.filePath(QStringLiteral("empty.cdt"));
        CHECK(!failed(callTool(QStringLiteral("tape_record_start"), obj({{QStringLiteral("path"), recEmpty}}))));
        const QJsonObject recStatus = dataOf(callTool(QStringLiteral("tape_status")));
        CHECK(recStatus.value(QStringLiteral("recording")).toBool());
        CHECK(recStatus.value(QStringLiteral("recording_path")).toString() == recEmpty);
        CHECK(failed(callTool(QStringLiteral("tape_record_start"),
                              obj({{QStringLiteral("path"), folder.filePath(QStringLiteral("second.cdt"))}}))));
        CHECK(failed(callTool(QStringLiteral("tape_insert"), obj({{QStringLiteral("path"), tapePath}}))));
        CHECK(failed(callTool(QStringLiteral("tape_eject"))));
        CHECK(failed(callTool(QStringLiteral("tape_control"),
                              obj({{QStringLiteral("action"), QStringLiteral("play")}}))));
        CHECK(failed(callTool(QStringLiteral("tape_control"),
                              obj({{QStringLiteral("action"), QStringLiteral("stop")}}))));
        const QJsonObject emptyStop = callTool(QStringLiteral("tape_record_stop"));
        CHECK(failed(emptyStop));
        CHECK(!QFileInfo::exists(recEmpty));
        CHECK(!dataOf(callTool(QStringLiteral("tape_status"))).value(QStringLiteral("recording")).toBool());

        auto fakeTapeWrites = [&] {
            emulator.withMachine([](tuxape::Cpc& cpc) {
                const uint64_t t = cpc.microseconds();
                auto& deck = cpc.tape();
                deck.setMotor(true, t);
                deck.write(true, t + 100);
                deck.write(false, t + 200);
                deck.write(true, t + 300);
                deck.write(false, t + 400);
                deck.setMotor(false, t + 500);
            });
        };
        const QString recGood = folder.filePath(QStringLiteral("recorded.cdt"));
        CHECK(!failed(callTool(QStringLiteral("tape_record_start"), obj({{QStringLiteral("path"), recGood}}))));
        fakeTapeWrites();
        const QJsonObject goodStop = callTool(QStringLiteral("tape_record_stop"));
        CHECK(!failed(goodStop));
        CHECK(QFileInfo::exists(recGood));
        CHECK(dataOf(goodStop).value(QStringLiteral("bytes")).toInt() > 10);
        CHECK(!dataOf(goodStop).value(QStringLiteral("inserted")).toBool());
        {
            QFile file(recGood);
            CHECK(file.open(QIODevice::ReadOnly));
            CHECK(file.read(8) == QByteArray("ZXTape!\x1A", 8));
        }
        const QJsonObject insertedRec = callTool(QStringLiteral("tape_insert"),
                                                 obj({{QStringLiteral("path"), recGood}}));
        CHECK(!failed(insertedRec));
        CHECK(dataOf(insertedRec).value(QStringLiteral("loaded")).toBool());
        CHECK(dataOf(insertedRec).value(QStringLiteral("block_count")).toInt() >= 1);
        CHECK(!failed(callTool(QStringLiteral("tape_eject"))));

        const QString recInsert = folder.filePath(QStringLiteral("recorded-insert.cdt"));
        CHECK(!failed(callTool(QStringLiteral("tape_record_start"), obj({{QStringLiteral("path"), recInsert}}))));
        fakeTapeWrites();
        const QJsonObject insertStop = callTool(QStringLiteral("tape_record_stop"),
                                                obj({{QStringLiteral("insert"), true}}));
        CHECK(!failed(insertStop));
        CHECK(dataOf(insertStop).value(QStringLiteral("inserted")).toBool());
        CHECK(dataOf(insertStop).value(QStringLiteral("loaded")).toBool());
        CHECK(dataOf(insertStop).value(QStringLiteral("path")).toString() == recInsert);
        CHECK(!failed(callTool(QStringLiteral("tape_eject"))));

        const QString recBad = folder.filePath(QStringLiteral("missing_dir/rec.cdt"));
        CHECK(!failed(callTool(QStringLiteral("tape_record_start"), obj({{QStringLiteral("path"), recBad}}))));
        fakeTapeWrites();
        CHECK(failed(callTool(QStringLiteral("tape_record_stop"))));
        CHECK(!dataOf(callTool(QStringLiteral("tape_status"))).value(QStringLiteral("recording")).toBool());
    }

    // ---- snapshots ----
    {
        CHECK(!failed(callTool(QStringLiteral("memory_write"),
                               obj({{QStringLiteral("address"), 0x9100}, {QStringLiteral("text"), QStringLiteral("A")}}))));
        const QString snapPath = folder.filePath(QStringLiteral("state.sna"));
        CHECK(failed(callTool(QStringLiteral("snapshot_save"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("snapshot_save"), obj({{QStringLiteral("path"), QString()}}))));
        const QJsonObject saved = callTool(QStringLiteral("snapshot_save"), obj({{QStringLiteral("path"), snapPath}}));
        CHECK(!failed(saved));
        CHECK(QFileInfo::exists(snapPath));
        CHECK(dataOf(saved).value(QStringLiteral("bytes")).toInt() > 0);
        CHECK(!failed(callTool(QStringLiteral("memory_write"),
                               obj({{QStringLiteral("address"), 0x9100}, {QStringLiteral("text"), QStringLiteral("B")}}))));
        CHECK(readMem(0x9100, 1) == QByteArray("B", 1));
        const QJsonObject loaded = callTool(QStringLiteral("snapshot_load"), obj({{QStringLiteral("path"), snapPath}}));
        CHECK(!failed(loaded));
        CHECK(dataOf(loaded).value(QStringLiteral("loaded")).toBool());
        CHECK(readMem(0x9100, 1) == QByteArray("A", 1));
        CHECK(failed(callTool(QStringLiteral("snapshot_load"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("snapshot_load"),
                              obj({{QStringLiteral("path"), folder.filePath(QStringLiteral("missing.sna"))}}))));
        const QString corrupt = folder.filePath(QStringLiteral("corrupt.sna"));
        {
            QFile file(corrupt);
            CHECK(file.open(QIODevice::WriteOnly));
            file.write("garbage");
        }
        CHECK(failed(callTool(QStringLiteral("snapshot_load"), obj({{QStringLiteral("path"), corrupt}}))));

        const QJsonObject quickSaved = callTool(QStringLiteral("snapshot_quick_save"));
        CHECK(!failed(quickSaved));
        const QString quickPath = dataOf(quickSaved).value(QStringLiteral("path")).toString();
        CHECK(!quickPath.isEmpty());
        CHECK(QFileInfo::exists(quickPath));
        CHECK(QFileInfo(quickPath).absolutePath().startsWith(QDir(folder.path()).absolutePath()));
        CHECK(!failed(callTool(QStringLiteral("memory_write"),
                               obj({{QStringLiteral("address"), 0x9100}, {QStringLiteral("text"), QStringLiteral("C")}}))));
        const QJsonObject quickLoaded = callTool(QStringLiteral("snapshot_quick_load"));
        CHECK(!failed(quickLoaded));
        CHECK(readMem(0x9100, 1) == QByteArray("A", 1));
        QFile::remove(quickPath);
        CHECK(failed(callTool(QStringLiteral("snapshot_quick_load"))));
        CHECK(!failed(callTool(QStringLiteral("snapshot_quick_save"))));
    }

    // ---- sessions ----
    {
        const QJsonObject initial = dataOf(callTool(QStringLiteral("session_status")));
        CHECK(!initial.value(QStringLiteral("recording")).toBool());
        CHECK(!initial.value(QStringLiteral("playing")).toBool());
        CHECK(failed(callTool(QStringLiteral("session_record_stop"))));
        CHECK(failed(callTool(QStringLiteral("session_play"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("session_play"),
                              obj({{QStringLiteral("path"), folder.filePath(QStringLiteral("nope.snr"))}}))));
        const QString junkSession = folder.filePath(QStringLiteral("junk.snr"));
        {
            QFile file(junkSession);
            CHECK(file.open(QIODevice::WriteOnly));
            file.write("not a session");
        }
        CHECK(failed(callTool(QStringLiteral("session_play"), obj({{QStringLiteral("path"), junkSession}}))));
        CHECK(!failed(callTool(QStringLiteral("session_stop"))));
        CHECK(failed(callTool(QStringLiteral("session_record_start"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("session_record_start"), obj({{QStringLiteral("path"), QString()}}))));

        const QString sessionPath = folder.filePath(QStringLiteral("session.snr"));
        CHECK(!failed(callTool(QStringLiteral("machine_run"))));
        const QJsonObject started = callTool(QStringLiteral("session_record_start"),
                                             obj({{QStringLiteral("path"), sessionPath}}));
        CHECK(!failed(started));
        CHECK(dataOf(started).value(QStringLiteral("recording")).toBool());
        CHECK(dataOf(callTool(QStringLiteral("session_status"))).value(QStringLiteral("recording")).toBool());
        CHECK(failed(callTool(QStringLiteral("session_record_start"),
                              obj({{QStringLiteral("path"), folder.filePath(QStringLiteral("other.snr"))}}))));
        CHECK(failed(callTool(QStringLiteral("session_play"),
                              obj({{QStringLiteral("path"), sessionPath}}))));
        QTest::qWait(150);
        const QJsonObject recorded = callTool(QStringLiteral("session_record_stop"));
        CHECK(!failed(recorded));
        CHECK(QFileInfo::exists(sessionPath));
        CHECK(dataOf(recorded).value(QStringLiteral("bytes")).toInt() > 0);
        CHECK(!dataOf(recorded).value(QStringLiteral("recording")).toBool());
        CHECK(!failed(callTool(QStringLiteral("machine_pause"))));

        const QJsonObject playing = callTool(QStringLiteral("session_play"),
                                              obj({{QStringLiteral("path"), sessionPath}}));
        CHECK(!failed(playing));
        CHECK(dataOf(playing).value(QStringLiteral("playing")).toBool());
        CHECK(dataOf(playing).value(QStringLiteral("frames")).toInt() > 0);
        const QJsonObject playStatus = dataOf(callTool(QStringLiteral("session_status")));
        CHECK(playStatus.value(QStringLiteral("playing")).toBool());
        CHECK(playStatus.value(QStringLiteral("frames")).toInt() > 0);
        CHECK(failed(callTool(QStringLiteral("session_play"),
                              obj({{QStringLiteral("path"), sessionPath}}))));
        QTest::qWait(50);
        const QJsonObject stopped = callTool(QStringLiteral("session_stop"));
        CHECK(!failed(stopped));
        CHECK(!dataOf(stopped).value(QStringLiteral("playing")).toBool());
        CHECK(!dataOf(callTool(QStringLiteral("session_status"))).value(QStringLiteral("playing")).toBool());
        const QJsonObject replay = callTool(QStringLiteral("session_play"),
                                            obj({{QStringLiteral("path"), sessionPath}}));
        CHECK(!failed(replay));
        CHECK(dataOf(replay).value(QStringLiteral("playing")).toBool());
        CHECK(!failed(callTool(QStringLiteral("session_stop"))));
        CHECK(!failed(callTool(QStringLiteral("machine_pause"))));

        // Cold-reset recording and write failure.
        const QString coldSession = folder.filePath(QStringLiteral("cold.snr"));
        const QJsonObject cold = callTool(
            QStringLiteral("session_record_start"),
            obj({{QStringLiteral("path"), coldSession}, {QStringLiteral("from_cold_reset"), true}}));
        CHECK(!failed(cold));
        CHECK(dataOf(cold).value(QStringLiteral("from_cold_reset")).toBool());
        QTest::qWait(80);
        const QJsonObject coldStopped = callTool(QStringLiteral("session_record_stop"));
        CHECK(!failed(coldStopped));
        CHECK(QFileInfo::exists(coldSession));
        CHECK(!failed(callTool(QStringLiteral("machine_pause"))));

        const QString badSession = folder.filePath(QStringLiteral("missing_dir/session.snr"));
        CHECK(!failed(callTool(QStringLiteral("session_record_start"),
                               obj({{QStringLiteral("path"), badSession}}))));
        QTest::qWait(40);
        CHECK(failed(callTool(QStringLiteral("session_record_stop"))));
        CHECK(!dataOf(callTool(QStringLiteral("session_status"))).value(QStringLiteral("recording")).toBool());
    }

    // ---- phase 2: hardware, diagnostics, graphics, library, media, printer, settings, plugins ----
    {
        // Diagnostics: CRTC, ASIC, FDC, timers, memory search/compare/mark.
        const QJsonObject crtc = dataOf(callTool(QStringLiteral("crtc_registers")));
        CHECK_EQ(crtc.value(QStringLiteral("registers")).toArray().size(), 32);
        CHECK(crtc.contains(QStringLiteral("type_name")));
        CHECK(crtc.contains(QStringLiteral("frame_line")));
        const QJsonObject asic = dataOf(callTool(QStringLiteral("asic_registers")));
        CHECK_EQ(asic.value(QStringLiteral("palette")).toArray().size(), 32);
        CHECK_EQ(asic.value(QStringLiteral("sprites")).toArray().size(), 16);
        CHECK_EQ(asic.value(QStringLiteral("channels")).toArray().size(), 3);
        CHECK(asic.contains(QStringLiteral("unlocked")));
        const QJsonObject fdc = dataOf(callTool(QStringLiteral("fdc_status")));
        CHECK(fdc.value(QStringLiteral("phase")).isString());
        CHECK_EQ(fdc.value(QStringLiteral("units")).toArray().size(), 4);
        CHECK_EQ(fdc.value(QStringLiteral("drives")).toArray().size(), 4);
        CHECK(fdc.contains(QStringLiteral("status_bits")));
        const QJsonObject fdcLog = dataOf(callTool(QStringLiteral("fdc_log")));
        CHECK(fdcLog.value(QStringLiteral("commands")).isArray());
        CHECK(fdcLog.contains(QStringLiteral("commands_given")));
        const QJsonObject timers0 = dataOf(callTool(QStringLiteral("timers_list")));
        CHECK(timers0.value(QStringLiteral("timers")).isArray());
        CHECK(!failed(callTool(QStringLiteral("timers_clear"))));

        CHECK(!failed(callTool(QStringLiteral("memory_write"),
                               obj({{QStringLiteral("address"), 0x9200}, {QStringLiteral("text"), QStringLiteral("UNIQUE-PATTERN")}}))));
        CHECK(!failed(callTool(QStringLiteral("memory_write"),
                               obj({{QStringLiteral("address"), 0x9300}, {QStringLiteral("text"), QStringLiteral("ABCD")}}))));
        CHECK(!failed(callTool(QStringLiteral("memory_write"),
                               obj({{QStringLiteral("address"), 0x9310}, {QStringLiteral("text"), QStringLiteral("ABXD")}}))));
        const QJsonObject search = dataOf(callTool(QStringLiteral("memory_search"),
                                                   obj({{QStringLiteral("text"), QStringLiteral("UNIQUE")},
                                                        {QStringLiteral("address"), 0x9200},
                                                        {QStringLiteral("length"), 32}})));
        CHECK_EQ(search.value(QStringLiteral("count")).toInt(), 1);
        CHECK_EQ(search.value(QStringLiteral("matches")).toArray().at(0).toObject().value(QStringLiteral("address")).toInt(), 0x9200);
        CHECK(failed(callTool(QStringLiteral("memory_search"), obj({{QStringLiteral("text"), QString()}}))));
        CHECK(failed(callTool(QStringLiteral("memory_search"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("memory_search"),
                              obj({{QStringLiteral("text"), QStringLiteral("A")}, {QStringLiteral("length"), 70000}}))));
        const QJsonObject compare = dataOf(callTool(QStringLiteral("memory_compare"),
                                                    obj({{QStringLiteral("address_a"), 0x9300},
                                                         {QStringLiteral("address_b"), 0x9310},
                                                         {QStringLiteral("length"), 4}})));
        CHECK(!compare.value(QStringLiteral("equal")).toBool());
        CHECK_EQ(compare.value(QStringLiteral("count")).toInt(), 1);
        CHECK_EQ(compare.value(QStringLiteral("differences")).toArray().at(0).toObject().value(QStringLiteral("offset")).toInt(), 2);
        CHECK(failed(callTool(QStringLiteral("memory_compare"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("memory_compare"),
                              obj({{QStringLiteral("address_a"), 0xFFFF},
                                   {QStringLiteral("address_b"), 0x9300},
                                   {QStringLiteral("length"), 4}}))));
        CHECK(failed(callTool(QStringLiteral("memory_mark_data"), QJsonObject())));
        const QJsonObject marked = dataOf(callTool(QStringLiteral("memory_mark_data"),
                                                   obj({{QStringLiteral("address"), 0x9200}, {QStringLiteral("length"), 16}})));
        CHECK_EQ(marked.value(QStringLiteral("data_areas")).toArray().size(), 1);
        CHECK_EQ(marked.value(QStringLiteral("data_areas")).toArray().at(0).toObject().value(QStringLiteral("start")).toInt(), 0x9200);
        CHECK(failed(callTool(QStringLiteral("memory_mark_data"),
                              obj({{QStringLiteral("address"), 0x10000}, {QStringLiteral("length"), 1}}))));

        // Graphics Finder tools.
        const QJsonObject gview = callTool(QStringLiteral("graphics_view"),
                                           obj({{QStringLiteral("mode"), 0}, {QStringLiteral("zoom"), 2},
                                                {QStringLiteral("address"), 0xC000}, {QStringLiteral("width"), 2},
                                                {QStringLiteral("height"), 8}, {QStringLiteral("encoding"), QStringLiteral("cpc")}}));
        CHECK(!failed(gview));
        {
            const QJsonArray content = gview.value(QStringLiteral("result")).toObject().value(QStringLiteral("content")).toArray();
            bool image = false;
            for (const QJsonValue& value : content) {
                const QJsonObject part = value.toObject();
                if (part.value(QStringLiteral("type")).toString() == QLatin1String("image")) {
                    CHECK(part.value(QStringLiteral("mimeType")).toString() == QLatin1String("image/png"));
                    CHECK(QByteArray::fromBase64(part.value(QStringLiteral("data")).toString().toLatin1()).startsWith("\x89PNG"));
                    image = true;
                }
            }
            CHECK(image);
        }
        CHECK_EQ(dataOf(gview).value(QStringLiteral("width")).toInt(), 2);
        CHECK_EQ(dataOf(gview).value(QStringLiteral("height")).toInt(), 8);
        CHECK(dataOf(gview).value(QStringLiteral("tile_count")).toInt() >= 1);
        const QJsonObject gset = dataOf(callTool(QStringLiteral("graphics_set_view"),
                                                 obj({{QStringLiteral("mode"), 1}, {QStringLiteral("zoom"), 1},
                                                      {QStringLiteral("address"), QStringLiteral("0xC100")},
                                                      {QStringLiteral("encoding"), QStringLiteral("screen")}})));
        CHECK_EQ(gset.value(QStringLiteral("mode")).toInt(), 1);
        CHECK_EQ(gset.value(QStringLiteral("address")).toInt(), 0xC100);
        CHECK(gset.value(QStringLiteral("encoding")).toString() == QStringLiteral("screen"));
        CHECK(failed(callTool(QStringLiteral("graphics_set_view"), obj({{QStringLiteral("mode"), 9}}))));
        CHECK(failed(callTool(QStringLiteral("graphics_select"), obj({{QStringLiteral("start"), 999999}}))));
        CHECK(!failed(callTool(QStringLiteral("graphics_set_view"),
                               obj({{QStringLiteral("mode"), 0}, {QStringLiteral("address"), 0xC000},
                                    {QStringLiteral("width"), 2}, {QStringLiteral("height"), 8},
                                    {QStringLiteral("encoding"), QStringLiteral("cpc")}}))));
        const QJsonObject select = dataOf(callTool(QStringLiteral("graphics_select"),
                                                   obj({{QStringLiteral("start"), 0}, {QStringLiteral("count"), 1}})));
        CHECK(select.value(QStringLiteral("selected")).toBool());
        CHECK_EQ(select.value(QStringLiteral("selection_count")).toInt(), 1);
        const QJsonObject gsel = callTool(QStringLiteral("graphics_selection"),
                                          obj({{QStringLiteral("merged"), true}}));
        CHECK(!failed(gsel));
        CHECK_EQ(dataOf(gsel).value(QStringLiteral("bytes")).toInt(), 16);
        CHECK(QByteArray::fromHex(dataOf(gsel).value(QStringLiteral("bytes_hex")).toString().toLatin1()).size() == 16);
        CHECK(dataOf(gsel).value(QStringLiteral("text")).toString().contains(QStringLiteral("db")));
        const QJsonObject gmarks = dataOf(callTool(QStringLiteral("graphics_mark_as_data")));
        CHECK(!gmarks.value(QStringLiteral("data_areas")).toArray().isEmpty());
        const QJsonObject gclear = dataOf(callTool(QStringLiteral("graphics_mark_data_clear"),
                                                   obj({{QStringLiteral("address"), 0xC000}, {QStringLiteral("length"), 16}})));
        CHECK_EQ(gclear.value(QStringLiteral("cleared")).toInt(), 1);
        CHECK_EQ(gclear.value(QStringLiteral("data_areas")).toArray().size(), 1);
        const QJsonObject gclearAll = dataOf(callTool(QStringLiteral("graphics_mark_data_clear")));
        CHECK_EQ(gclearAll.value(QStringLiteral("cleared")).toInt(), 1);
        CHECK(gclearAll.value(QStringLiteral("data_areas")).toArray().isEmpty());
        CHECK(!failed(callTool(QStringLiteral("graphics_select"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("graphics_selection"))));

        // Library: folders, scan, search, categories, insert, thumbnails.
        const QString libraryDir = folder.filePath(QStringLiteral("library"));
        CHECK(QDir().mkpath(libraryDir));
        const QJsonObject foldersSet = dataOf(callTool(QStringLiteral("library_set_folders"),
                                                       obj({{QStringLiteral("folders"), QJsonArray{libraryDir}}})));
        CHECK(foldersSet.value(QStringLiteral("saved")).toBool());
        CHECK(failed(callTool(QStringLiteral("library_set_folders"),
                              obj({{QStringLiteral("folders"), QStringLiteral("not-an-array")}}))));
        const QString libDisc = libraryDir + QStringLiteral("/Testing Game (1990).dsk");
        CHECK(!failed(callTool(QStringLiteral("disc_new_blank"),
                               obj({{QStringLiteral("drive"), QStringLiteral("A")}, {QStringLiteral("path"), libDisc}}))));
        CHECK(!failed(callTool(QStringLiteral("disc_eject"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}))));
        const QJsonObject libSearch = dataOf(callTool(QStringLiteral("library_search"),
                                                      obj({{QStringLiteral("query"), QStringLiteral("Testing")}})));
        CHECK_EQ(libSearch.value(QStringLiteral("count")).toInt(), 1);
        const QJsonObject libEntry = libSearch.value(QStringLiteral("entries")).toArray().at(0).toObject();
        CHECK(libEntry.value(QStringLiteral("title")).toString() == QStringLiteral("Testing Game"));
        CHECK(libEntry.value(QStringLiteral("year")).toString() == QStringLiteral("1990"));
        CHECK(libEntry.value(QStringLiteral("kind")).toString() == QStringLiteral("disc"));
        CHECK(!dataOf(callTool(QStringLiteral("library_search"),
                               obj({{QStringLiteral("query"), QStringLiteral("Testing")}, {QStringLiteral("machine"), QStringLiteral("plus")}})))
                   .value(QStringLiteral("count")).toInt());
        CHECK(!dataOf(callTool(QStringLiteral("library_search"),
                               obj({{QStringLiteral("query"), QStringLiteral("Testing")}, {QStringLiteral("kinds"), QJsonArray{QStringLiteral("tape")}}})))
                   .value(QStringLiteral("count")).toInt());
        CHECK(failed(callTool(QStringLiteral("library_search"), obj({{QStringLiteral("limit"), 0}}))));
        const QJsonObject libCats = dataOf(callTool(QStringLiteral("library_categories")));
        CHECK_EQ(libCats.value(QStringLiteral("total")).toInt(), 1);
        CHECK_EQ(libCats.value(QStringLiteral("categories")).toArray().size(), 8);
        CHECK(failed(callTool(QStringLiteral("library_insert"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("library_insert"), obj({{QStringLiteral("title"), QStringLiteral("No Such Game")}}))));
        const QJsonObject insertedLib = callTool(QStringLiteral("library_insert"),
                                                 obj({{QStringLiteral("title"), QStringLiteral("Testing Game")},
                                                      {QStringLiteral("drive"), QStringLiteral("B")}}));
        CHECK(!failed(insertedLib));
        CHECK(dataOf(insertedLib).value(QStringLiteral("inserted")).toBool());
        CHECK(dataOf(insertedLib).value(QStringLiteral("drive")).toObject().value(QStringLiteral("present")).toBool());
        const QJsonObject thumb = dataOf(callTool(QStringLiteral("thumbnail_save"),
                                                  obj({{QStringLiteral("mode"), QStringLiteral("replace")}})));
        CHECK(!thumb.value(QStringLiteral("path")).toString().isEmpty());
        CHECK(QFileInfo::exists(thumb.value(QStringLiteral("path")).toString()));
        const QJsonObject thumbAdd = dataOf(callTool(QStringLiteral("thumbnail_save"),
                                                     obj({{QStringLiteral("mode"), QStringLiteral("add")}})));
        CHECK(QFileInfo::exists(thumbAdd.value(QStringLiteral("path")).toString()));
        CHECK(thumbAdd.value(QStringLiteral("added")).toBool());
        CHECK(failed(callTool(QStringLiteral("thumbnail_save"), obj({{QStringLiteral("mode"), QStringLiteral("bogus")}}))));
        CHECK(!failed(callTool(QStringLiteral("disc_eject"), obj({{QStringLiteral("drive"), QStringLiteral("B")}}))));
        CHECK(failed(callTool(QStringLiteral("thumbnail_save"))));

        // Recordings and screenshots.
        CHECK(!failed(callTool(QStringLiteral("machine_run"))));
        QTest::qWait(180);
        for (const QString& kind : {QStringLiteral("wav"), QStringLiteral("ym"), QStringLiteral("avi")}) {
            const QString recPath = folder.filePath(QStringLiteral("phase2.") + kind);
            const QJsonObject started = callTool(QStringLiteral("recording_start"),
                                                 obj({{QStringLiteral("kind"), kind}, {QStringLiteral("path"), recPath}}));
            CHECK(!failed(started));
            CHECK(dataOf(started).value(QStringLiteral("recording")).toBool());
            CHECK(failed(callTool(QStringLiteral("recording_start"),
                                  obj({{QStringLiteral("kind"), kind}, {QStringLiteral("path"), recPath}}))));
            QTest::qWait(kind == QLatin1String("avi") ? 350 : 180);
            const QJsonObject stopped = callTool(QStringLiteral("recording_stop"),
                                                 obj({{QStringLiteral("kind"), kind}}));
            CHECK(!failed(stopped));
            CHECK(dataOf(stopped).value(QStringLiteral("stopped")).toArray().contains(kind));
            CHECK(QFileInfo::exists(recPath));
            CHECK(QFileInfo(recPath).size() > 0);
        }
        CHECK(failed(callTool(QStringLiteral("recording_start"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("recording_start"),
                              obj({{QStringLiteral("kind"), QStringLiteral("ogg")}, {QStringLiteral("path"), folder.filePath(QStringLiteral("x"))}}))));
        CHECK(failed(callTool(QStringLiteral("recording_start"),
                              obj({{QStringLiteral("kind"), QStringLiteral("wav")},
                                   {QStringLiteral("path"), folder.filePath(QStringLiteral("missing_dir/a.wav"))}}))));
        CHECK(failed(callTool(QStringLiteral("recording_stop"))));
        CHECK(failed(callTool(QStringLiteral("recording_stop"), obj({{QStringLiteral("kind"), QStringLiteral("wav")}}))));
        const QString shot = folder.filePath(QStringLiteral("shot.png"));
        const QJsonObject shotSaved = callTool(QStringLiteral("screenshot_save"),
                                               obj({{QStringLiteral("path"), shot},
                                                    {QStringLiteral("half_size"), true},
                                                    {QStringLiteral("half_height"), true},
                                                    {QStringLiteral("on_flyback"), true}}));
        CHECK(!failed(shotSaved));
        CHECK(QFileInfo::exists(shot));
        CHECK(dataOf(shotSaved).value(QStringLiteral("bytes")).toInt() > 0);
        QImage shotImage(shot);
        CHECK(!shotImage.isNull());
        CHECK_EQ(shotImage.width(), dataOf(shotSaved).value(QStringLiteral("width")).toInt());
        CHECK_EQ(shotImage.height(), dataOf(shotSaved).value(QStringLiteral("height")).toInt());
        CHECK(failed(callTool(QStringLiteral("screenshot_save"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("screenshot_save"), obj({{QStringLiteral("path"), QString()}}))));

        // Printer and DMP2000.
        CHECK_EQ(dataOf(callTool(QStringLiteral("printer_get_output"))).value(QStringLiteral("bytes")).toInt(), 0);
        CHECK(!failed(callTool(QStringLiteral("printer_clear_output"))));
        CHECK(!failed(callTool(QStringLiteral("printer_set_mode"), obj({{QStringLiteral("mode"), QStringLiteral("assembler")}}))));
        emulator.withMachine([](tuxape::Cpc& cpc) {
            for (const char c : QByteArray("HELLO\n")) {
                cpc.out(0xEF00, static_cast<uint8_t>(c));
                cpc.out(0xEF00, static_cast<uint8_t>(static_cast<uint8_t>(c) | 0x80));
            }
        });
        const QJsonObject pout = callTool(QStringLiteral("printer_get_output"));
        CHECK(!failed(pout));
        CHECK(dataOf(pout).value(QStringLiteral("text")).toString() == QStringLiteral("HELLO\n"));
        CHECK(dataOf(pout).value(QStringLiteral("bytes")).toInt() == 6);
        const QJsonObject pclear = callTool(QStringLiteral("printer_clear_output"));
        CHECK(!failed(pclear));
        CHECK_EQ(dataOf(pclear).value(QStringLiteral("cleared")).toInt(), 6);
        CHECK_EQ(dataOf(callTool(QStringLiteral("printer_get_output"))).value(QStringLiteral("bytes")).toInt(), 0);
        const QString printerFile = folder.filePath(QStringLiteral("printer.txt"));
        CHECK(!failed(callTool(QStringLiteral("printer_set_mode"),
                               obj({{QStringLiteral("mode"), QStringLiteral("file")}, {QStringLiteral("file"), printerFile}}))));
        emulator.withMachine([](tuxape::Cpc& cpc) {
            for (const char c : QByteArray("FILEOUT")) {
                cpc.out(0xEF00, static_cast<uint8_t>(c));
                cpc.out(0xEF00, static_cast<uint8_t>(static_cast<uint8_t>(c) | 0x80));
            }
        });
        CHECK(!failed(callTool(QStringLiteral("printer_set_mode"), obj({{QStringLiteral("mode"), QStringLiteral("disabled")}}))));
        {
            QFile file(printerFile);
            CHECK(file.open(QIODevice::ReadOnly));
            CHECK(file.readAll() == QByteArray("FILEOUT"));
        }
        CHECK(failed(callTool(QStringLiteral("printer_set_mode"), obj({{QStringLiteral("mode"), QStringLiteral("file")}}))));
        CHECK(failed(callTool(QStringLiteral("printer_set_mode"), obj({{QStringLiteral("mode"), QStringLiteral("bogus")}}))));
        const QJsonObject paperSet = callTool(QStringLiteral("dmp2000_paper"),
                                              obj({{QStringLiteral("paper"), QStringLiteral("fanfold11")},
                                                   {QStringLiteral("lever"), 3},
                                                   {QStringLiteral("ds1"), 5},
                                                   {QStringLiteral("ds2"), 33}}));
        CHECK(!failed(paperSet));
        CHECK(dataOf(paperSet).value(QStringLiteral("paper")).toString() == QStringLiteral("fanfold11"));
        CHECK_EQ(dataOf(paperSet).value(QStringLiteral("lever")).toInt(), 3);
        CHECK_EQ(dataOf(paperSet).value(QStringLiteral("ds1")).toInt(), 5);
        CHECK_EQ(dataOf(paperSet).value(QStringLiteral("ds2")).toInt(), 33);
        CHECK(failed(callTool(QStringLiteral("dmp2000_paper"), obj({{QStringLiteral("lever"), 9}}))));
        const QJsonObject dmpMode = callTool(QStringLiteral("printer_set_mode"), obj({{QStringLiteral("mode"), QStringLiteral("dmp2000")}}));
        const bool dmpAvailable = !failed(dmpMode);
        const QJsonObject dmpSt = dataOf(callTool(QStringLiteral("dmp2000_status")));
        CHECK_EQ(dmpSt.value(QStringLiteral("present")).toBool(), dmpAvailable);
        CHECK(dmpSt.value(QStringLiteral("paper")).toString() == QStringLiteral("fanfold11"));
        const QJsonObject dmpBtn = callTool(QStringLiteral("dmp2000_button"), obj({{QStringLiteral("button"), QStringLiteral("online")}}));
        CHECK_EQ(!failed(dmpBtn), dmpAvailable);
        CHECK(failed(callTool(QStringLiteral("dmp2000_button"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("printer_export_pdf"),
                              obj({{QStringLiteral("path"), folder.filePath(QStringLiteral("print.pdf"))}}))));
        CHECK(!failed(callTool(QStringLiteral("printer_set_mode"), obj({{QStringLiteral("mode"), QStringLiteral("disabled")}}))));

        // Settings and profiles.
        const QJsonObject sett = dataOf(callTool(QStringLiteral("settings_get")));
        CHECK(sett.value(QStringLiteral("mcp_enabled")).toBool());
        CHECK_EQ(sett.value(QStringLiteral("speed_percent")).toInt(), 1000);
        CHECK(sett.value(QStringLiteral("machine")).isObject());
        const QJsonObject upd = callTool(QStringLiteral("settings_update"),
                                         obj({{QStringLiteral("speed_percent"), 250},
                                              {QStringLiteral("turbo"), true},
                                              {QStringLiteral("brightness"), 12},
                                              {QStringLiteral("sound_volume"), 4},
                                              {QStringLiteral("screenshot_folder"), folder.path()}}));
        CHECK(!failed(upd));
        CHECK(dataOf(upd).value(QStringLiteral("settings")).toObject().value(QStringLiteral("speed_percent")).toInt() == 250);
        CHECK(dataOf(upd).value(QStringLiteral("settings")).toObject().value(QStringLiteral("turbo")).toBool());
        CHECK(!failed(callTool(QStringLiteral("settings_update"),
                               obj({{QStringLiteral("speed_percent"), 1000}, {QStringLiteral("turbo"), false},
                                    {QStringLiteral("brightness"), 0}, {QStringLiteral("sound_volume"), 7}}))));
        CHECK(failed(callTool(QStringLiteral("settings_update"), obj({{QStringLiteral("nope"), 1}}))));
        CHECK(failed(callTool(QStringLiteral("settings_update"), obj({{QStringLiteral("speed_percent"), 4}}))));
        CHECK(failed(callTool(QStringLiteral("settings_update"), obj({{QStringLiteral("turbo"), QStringLiteral("yes")}}))));
        CHECK(dataOf(callTool(QStringLiteral("settings_get"))).value(QStringLiteral("mcp_enabled")).toBool());
        const QJsonObject plist = dataOf(callTool(QStringLiteral("profiles_list")));
        CHECK(plist.value(QStringLiteral("profiles")).isArray());
        const QString profPath = folder.filePath(QStringLiteral("phase2.tpf"));
        const QJsonObject psave = callTool(QStringLiteral("profile_save"),
                                           obj({{QStringLiteral("path"), profPath},
                                                {QStringLiteral("parts"), QJsonArray{QStringLiteral("crtc"), QStringLiteral("speed"), QStringLiteral("ram"), QStringLiteral("roms")}}}));
        CHECK(!failed(psave));
        CHECK(QFileInfo::exists(profPath));
        CHECK(dataOf(psave).value(QStringLiteral("bytes")).toInt() > 0);
        CHECK(!failed(callTool(QStringLiteral("profile_save"), obj({{QStringLiteral("path"), folder.filePath(QStringLiteral("phase2b.tpf"))}}))));
        CHECK(failed(callTool(QStringLiteral("profile_save"), QJsonObject())));
        const QJsonObject pload = callTool(QStringLiteral("profile_load"), obj({{QStringLiteral("path"), profPath}}));
        CHECK(!failed(pload));
        CHECK(dataOf(pload).value(QStringLiteral("loaded")).toBool());
        CHECK(dataOf(callTool(QStringLiteral("settings_get"))).value(QStringLiteral("mcp_enabled")).toBool());
        CHECK(failed(callTool(QStringLiteral("profile_load"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("profile_load"),
                              obj({{QStringLiteral("path"), folder.filePath(QStringLiteral("missing.tpf"))}}))));
        CHECK(failed(callTool(QStringLiteral("profile_load"),
                              obj({{QStringLiteral("name"), QStringLiteral("No Such Profile")}}))));
        const QJsonObject plugins = dataOf(callTool(QStringLiteral("plugins_list")));
        CHECK(plugins.value(QStringLiteral("plugins")).isArray());
        CHECK(plugins.value(QStringLiteral("count")).isDouble());
        CHECK(plugins.contains(QStringLiteral("folder")));

        // Expansions and cartridges.
        const QString keyDir = folder.filePath(QStringLiteral("gotek-key"));
        CHECK(QDir().mkpath(keyDir));
        CHECK(!failed(callTool(QStringLiteral("gotek_status"))));
        CHECK(!failed(callTool(QStringLiteral("gotek_set_key"), obj({{QStringLiteral("path"), keyDir}}))));
        const QJsonObject gotekOn = callTool(QStringLiteral("gotek_set_drive"), obj({{QStringLiteral("drive"), QStringLiteral("A")}}));
        CHECK(!failed(gotekOn));
        CHECK(dataOf(gotekOn).value(QStringLiteral("drive")).toInt() == 0);
        CHECK(dataOf(gotekOn).value(QStringLiteral("key_in")).toBool());
        CHECK(!failed(callTool(QStringLiteral("gotek_press"), obj({{QStringLiteral("buttons"), QStringLiteral("left")}}))));
        CHECK(!failed(callTool(QStringLiteral("gotek_press"), obj({{QStringLiteral("buttons"), QStringLiteral("both")}}))));
        const QJsonObject gotekOff = callTool(QStringLiteral("gotek_set_drive"), obj({{QStringLiteral("drive"), QStringLiteral("none")}}));
        CHECK(!failed(gotekOff));
        CHECK(!dataOf(gotekOff).value(QStringLiteral("fitted")).toBool());
        CHECK(failed(callTool(QStringLiteral("gotek_press"), obj({{QStringLiteral("buttons"), QStringLiteral("left")}}))));
        CHECK(failed(callTool(QStringLiteral("gotek_set_drive"), obj({{QStringLiteral("drive"), QStringLiteral("Z")}}))));
        CHECK(!failed(callTool(QStringLiteral("gotek_set_key"), obj({{QStringLiteral("path"), QString()}}))));
        CHECK(failed(callTool(QStringLiteral("gotek_set_key"), obj({{QStringLiteral("path"), folder.filePath(QStringLiteral("no-key"))}}))));

        const QString xmemFile = folder.filePath(QStringLiteral("xmem.flash"));
        QJsonObject romItem;
        romItem.insert(QStringLiteral("place"), 3);
        romItem.insert(QStringLiteral("hex"), QStringLiteral("DEADBEEF"));
        const QJsonObject xmemWrite = callTool(QStringLiteral("xmem_write_roms"),
                                               obj({{QStringLiteral("roms"), QJsonArray{romItem}},
                                                    {QStringLiteral("file"), xmemFile}}));
        CHECK(!failed(xmemWrite));
        CHECK(QFileInfo(xmemFile).size() == 512 * 1024);
        const QJsonObject xmemInfo = dataOf(callTool(QStringLiteral("xmem_flash_info"), obj({{QStringLiteral("file"), xmemFile}})));
        CHECK_EQ(xmemInfo.value(QStringLiteral("flash_bytes")).toInt(), 512 * 1024);
        CHECK_EQ(xmemInfo.value(QStringLiteral("roms")).toArray().size(), 32);
        CHECK(failed(callTool(QStringLiteral("xmem_write_roms"), obj({{QStringLiteral("roms"), QJsonArray{}}}))));
        QJsonObject badRom;
        badRom.insert(QStringLiteral("place"), 32);
        badRom.insert(QStringLiteral("hex"), QStringLiteral("00"));
        CHECK(failed(callTool(QStringLiteral("xmem_write_roms"), obj({{QStringLiteral("roms"), QJsonArray{badRom}}}))));
        CHECK(failed(callTool(QStringLiteral("xmem_flash_info"),
                              obj({{QStringLiteral("file"), folder.filePath(QStringLiteral("missing.flash"))}}))));

        const QString dandanatorFile = folder.filePath(QStringLiteral("test.des"));
        {
            QFile file(dandanatorFile);
            CHECK(file.open(QIODevice::WriteOnly));
            file.write(QByteArray(0x4000, '\0'));
        }
        const QJsonObject ddn = callTool(QStringLiteral("dandanator_config"),
                                         obj({{QStringLiteral("file"), dandanatorFile},
                                              {QStringLiteral("boot"), QStringLiteral("slot31")},
                                              {QStringLiteral("place"), 0}}));
        CHECK(!failed(ddn));
        CHECK(dataOf(ddn).value(QStringLiteral("dandanator_boot")).toString() == QStringLiteral("slot31"));
        CHECK(dataOf(ddn).value(QStringLiteral("present")).toBool());
        CHECK(dataOf(ddn).value(QStringLiteral("flash_bytes")).toInt() == 512 * 1024);
        CHECK(failed(callTool(QStringLiteral("dandanator_config"),
                              obj({{QStringLiteral("file"), folder.filePath(QStringLiteral("missing.des"))}}))));
        CHECK(failed(callTool(QStringLiteral("dandanator_config"), obj({{QStringLiteral("place"), 9}}))));

        const QString c4cpcDir = folder.filePath(QStringLiteral("c4cpc-card"));
        CHECK(QDir().mkpath(c4cpcDir));
        CHECK(failed(callTool(QStringLiteral("c4cpc_config"),
                              obj({{QStringLiteral("fitted"), true}, {QStringLiteral("card"), folder.filePath(QStringLiteral("missing-card"))}}))));
        const QJsonObject c4 = callTool(QStringLiteral("c4cpc_config"),
                                        obj({{QStringLiteral("fitted"), true}, {QStringLiteral("card"), c4cpcDir},
                                             {QStringLiteral("switches"), 5}}));
        CHECK(!failed(c4));
        CHECK(dataOf(c4).value(QStringLiteral("c4cpc")).toBool());
        CHECK_EQ(dataOf(c4).value(QStringLiteral("c4cpc_switches")).toInt(), 5);
        const QJsonObject c4off = callTool(QStringLiteral("c4cpc_config"), obj({{QStringLiteral("fitted"), false}}));
        CHECK(!failed(c4off));
        CHECK(!dataOf(c4off).value(QStringLiteral("c4cpc")).toBool());

        const QString cartridgePath = QString::fromStdString(tuxape::findRom(std::string("CPC_PLUS.CPR"), tuxape::defaultRomDir()).string());
        CHECK(QFileInfo::exists(cartridgePath));
        const QString junkCartridge = folder.filePath(QStringLiteral("junk.cpr"));
        {
            QFile file(junkCartridge);
            CHECK(file.open(QIODevice::WriteOnly));
            file.write("not a cartridge");
        }
        CHECK(failed(callTool(QStringLiteral("cartridge_insert"), obj({{QStringLiteral("path"), junkCartridge}}))));
        const QJsonObject cart = callTool(QStringLiteral("cartridge_insert"), obj({{QStringLiteral("path"), cartridgePath}}));
        CHECK(!failed(cart));
        CHECK(dataOf(cart).value(QStringLiteral("plus")).toBool());
        CHECK(dataOf(cart).value(QStringLiteral("inserted")).toBool());
        const QJsonObject ej = callTool(QStringLiteral("cartridge_eject"));
        CHECK(!failed(ej));
        CHECK(!dataOf(ej).value(QStringLiteral("plus")).toBool());
        CHECK(failed(callTool(QStringLiteral("cartridge_eject"))));

        const QJsonObject cfg = callTool(QStringLiteral("machine_configure"),
                                         obj({{QStringLiteral("model"), QStringLiteral("cpc6128")},
                                              {QStringLiteral("ram"), QStringLiteral("128k")},
                                              {QStringLiteral("cards"), QJsonArray{QStringLiteral("xmem")}},
                                              {QStringLiteral("xmem_switches"), obj({{QStringLiteral("boot_rom"), true},
                                                                                      {QStringLiteral("rom_free"), true}})}}));
        CHECK(!failed(cfg));
        CHECK(dataOf(cfg).value(QStringLiteral("model")).toString().contains(QStringLiteral("6128")));
        CHECK(dataOf(cfg).value(QStringLiteral("cards")).toArray().at(0).toString() == QStringLiteral("xmem"));
        CHECK(dataOf(cfg).value(QStringLiteral("xmem_switches")).toObject().value(QStringLiteral("boot_rom")).toBool());
        const QJsonObject restore = callTool(QStringLiteral("machine_configure"),
                                             obj({{QStringLiteral("model"), QStringLiteral("cpc6128")}}));
        CHECK(!failed(restore));
        CHECK(dataOf(restore).value(QStringLiteral("model")).toString().contains(QStringLiteral("6128")));
        CHECK(failed(callTool(QStringLiteral("machine_configure"), QJsonObject())));
        CHECK(failed(callTool(QStringLiteral("machine_configure"), obj({{QStringLiteral("model"), QStringLiteral("cpc9999")}}))));
    }

    // ---- WinAPE session playback through session_play ----
    {
        const QString base = folder.filePath(QStringLiteral("winape-base.sna"));
        const QJsonObject saved = callTool(QStringLiteral("snapshot_save"), obj({{QStringLiteral("path"), base}}));
        CHECK(!failed(saved));
        QFile baseFile(base);
        CHECK(baseFile.open(QIODevice::ReadOnly));
        QByteArray file = baseFile.readAll();
        baseFile.close();
        file.replace(0, 8, "RW - SNR");
        const auto chunk = [&](const char* id, const QByteArray& data, bool toTheEnd = false) {
            const quint32 length = toTheEnd ? 0xFFFFFFFFu : static_cast<quint32>(data.size());
            file += QByteArray(id, 4);
            for (int n = 0; n < 4; ++n)
                file += static_cast<char>(length >> (8 * n));
            file += data;
        };
        chunk("ROMS", QByteArray("A\0OS6128\0BASIC1-1\0\0\0\0\0\0\0AMSDOS\0\0\0\0\0\0\0\0\0", 39));
        chunk("DSCA", QByteArray());
        chunk("DSCB", QByteArray());
        chunk("SNRV", QByteArray(1, '\1'));
        chunk("SNR ", QByteArray(78, '\0') + QByteArray("\x32\x01\x2F\x05\x7F\xC8", 6), true);
        const QString winSnr = folder.filePath(QStringLiteral("winape.snr"));
        QFile winFile(winSnr);
        CHECK(winFile.open(QIODevice::WriteOnly));
        CHECK_EQ(winFile.write(file), static_cast<qlonglong>(file.size()));
        winFile.close();
        if (emulator.recordingSession())
            CHECK(!failed(callTool(QStringLiteral("session_record_stop"))));
        const QJsonObject played = callTool(QStringLiteral("session_play"), obj({{QStringLiteral("path"), winSnr}}));
        CHECK(!failed(played));
        CHECK(dataOf(played).value(QStringLiteral("format")).toString() == QStringLiteral("winape"));
        CHECK(dataOf(played).value(QStringLiteral("playing")).toBool());
        CHECK(!failed(callTool(QStringLiteral("session_stop"))));
    }

    // ---- every catalogued tool was called ----
    {
        QStringList missing;
        for (const QString& name : catalogNames)
            if (!rpc.called.contains(name))
                missing << name;
        if (!missing.isEmpty())
            std::printf("tools not exercised: %s\n", missing.join(QStringLiteral(", ")).toUtf8().constData());
        CHECK(missing.isEmpty());
    }

    // ---- disabling MCP stops the server and drops existing clients ----
    {
        Settings off = settings;
        off.mcpEnabled = false;
        window.applySettings(off);
        CHECK(QTest::qWaitFor([&] { return !rpc.isOpen(); }, 3000));
        Rpc refused(socketPath);
        CHECK(!refused.connectSocket(300));
        Settings on = settings;
        on.mcpEnabled = true;
        window.applySettings(on);
        QTest::qWaitFor([&] { return QFileInfo::exists(socketPath); }, 3000);
        Rpc again(socketPath);
        CHECK(again.connectSocket());
        CHECK(!again.request(QStringLiteral("ping")).contains(QStringLiteral("error")));
        again.disconnectSocket();
    }

    emulator.stop();
    QFile::remove(socketPath);
    return checkSummary("mcp_exhaustive");
}
