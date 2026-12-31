// MCP server over its local socket: initialize, tools/list, status, screen
// capture, text input, snapshots, memory, breakpoints, assembler and disc
// files. Runs without a display (QT_QPA_PLATFORM=offscreen).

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
#include <QTemporaryDir>
#include <QTest>

#include "check.h"
#include "core/cpc.h"
#include "core/screen_text.h"
#include "core/setup.h"
#include "emulator.h"
#include "mainwindow.h"
#include "settings.h"

namespace {

class Rpc {
public:
    explicit Rpc(QString path)
        : path_(std::move(path))
    {
    }

    bool connectSocket()
    {
        socket_.connectToServer(path_);
        return socket_.waitForConnected(3000);
    }

    bool isOpen() const { return socket_.state() == QLocalSocket::ConnectedState; }

    QJsonObject request(const QString& method, const QJsonObject& params = {})
    {
        QJsonObject object;
        object.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
        object.insert(QStringLiteral("id"), ++id_);
        object.insert(QStringLiteral("method"), method);
        if (!params.isEmpty())
            object.insert(QStringLiteral("params"), params);
        return sendObject(object, id_);
    }

    void notify(const QString& method)
    {
        QJsonObject object;
        object.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
        object.insert(QStringLiteral("method"), method);
        socket_.write(QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n');
        socket_.flush();
    }

    QJsonObject call(const QString& tool, const QJsonObject& args = {})
    {
        QJsonObject params;
        params.insert(QStringLiteral("name"), tool);
        params.insert(QStringLiteral("arguments"), args);
        return request(QStringLiteral("tools/call"), params);
    }

private:
    QJsonObject sendObject(const QJsonObject& object, int id)
    {
        socket_.write(QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n');
        socket_.flush();
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 15000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            incoming_ += socket_.readAll();
            for (;;) {
                const qsizetype newline = incoming_.indexOf('\n');
                if (newline < 0)
                    break;
                const QByteArray line = incoming_.left(newline).trimmed();
                incoming_.remove(0, newline + 1);
                if (line.isEmpty())
                    continue;
                const QJsonDocument doc = QJsonDocument::fromJson(line);
                if (!doc.isObject())
                    continue;
                const QJsonObject response = doc.object();
                if (response.value(QStringLiteral("id")).toInt() == id)
                    return response;
            }
            QTest::qWait(5);
        }
        return {};
    }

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

bool waitForText(Emulator& emulator, const QString& needle, int timeoutMs)
{
    return QTest::qWaitFor([&] {
        const std::string text = emulator.withMachine([](tuxape::Cpc& cpc) { return tuxape::readScreenText(cpc); });
        return QString::fromStdString(text).contains(needle, Qt::CaseInsensitive);
    }, timeoutMs);
}

}  // namespace

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    QTemporaryDir folder;
    Settings::setFile(folder.filePath("MacAPE.ini"));
    const QString socketPath = QDir(QDir::tempPath()).filePath(QStringLiteral("macape-test-%1.sock").arg(QCoreApplication::applicationPid()));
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

    Rpc rpc(socketPath);
    CHECK(rpc.connectSocket());
    if (!rpc.isOpen())
        return checkSummary("mcp");

    // ---- initialize / notifications / tools/list ----
    {
        QJsonObject params;
        params.insert(QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18"));
        params.insert(QStringLiteral("clientInfo"), QJsonObject{{QStringLiteral("name"), QStringLiteral("test")}});
        const QJsonObject response = rpc.request(QStringLiteral("initialize"), params);
        const QJsonObject result = response.value(QStringLiteral("result")).toObject();
        CHECK(result.value(QStringLiteral("protocolVersion")).toString() == QLatin1String("2025-06-18"));
        CHECK(result.value(QStringLiteral("serverInfo")).toObject().value(QStringLiteral("name")).toString()
              == QLatin1String("macape"));
        CHECK(result.value(QStringLiteral("capabilities")).toObject().contains(QStringLiteral("tools")));
        rpc.notify(QStringLiteral("notifications/initialized"));
        CHECK(!rpc.request(QStringLiteral("ping")).contains(QStringLiteral("error")));
        const QJsonObject tools = rpc.request(QStringLiteral("tools/list")).value(QStringLiteral("result")).toObject();
        const QJsonArray list = tools.value(QStringLiteral("tools")).toArray();
        CHECK(list.size() >= 70);
        bool foundStatus = false, foundAsm = false, foundReadOnly = false, foundJoystick = false;
        for (const QJsonValue& value : list) {
            const QJsonObject tool = value.toObject();
            const QString name = tool.value(QStringLiteral("name")).toString();
            if (name == QLatin1String("input_joystick"))
                foundJoystick = true;
            if (name == QLatin1String("macape_status")) {
                foundStatus = true;
                foundReadOnly = tool.value(QStringLiteral("annotations")).toObject().value(QStringLiteral("readOnlyHint")).toBool();
                CHECK(tool.contains(QStringLiteral("inputSchema")));
            }
            if (name == QLatin1String("assembler_assemble"))
                foundAsm = true;
        }
        CHECK(foundStatus && foundAsm && foundReadOnly);
        CHECK(!foundJoystick);
    }

    // ---- status and screen ----
    {
        const QJsonObject status = dataOf(rpc.call(QStringLiteral("macape_status")));
        CHECK(status.value(QStringLiteral("model")).toString().contains(QStringLiteral("6128")));
        CHECK(!status.value(QStringLiteral("paused")).toBool());
        CHECK_EQ(status.value(QStringLiteral("drives")).toArray().size(), 2);
    }
    QTest::qWait(150);
    {
        const QJsonObject response = rpc.call(QStringLiteral("screen_capture"));
        const QJsonObject result = response.value(QStringLiteral("result")).toObject();
        const QJsonArray content = result.value(QStringLiteral("content")).toArray();
        CHECK(content.size() >= 2);
        bool imageFound = false;
        for (const QJsonValue& value : content) {
            const QJsonObject part = value.toObject();
            if (part.value(QStringLiteral("type")).toString() == QLatin1String("image")) {
                CHECK(part.value(QStringLiteral("mimeType")).toString() == QLatin1String("image/png"));
                const QByteArray png = QByteArray::fromBase64(part.value(QStringLiteral("data")).toString().toLatin1());
                CHECK(png.startsWith("\x89PNG"));
                QImage image;
                CHECK(image.loadFromData(png, "PNG"));
                CHECK(image.width() > 0 && image.height() > 0);
                imageFound = true;
            }
        }
        CHECK(imageFound);

        QJsonObject wholeArgs;
        wholeArgs.insert(QStringLiteral("whole_raster"), true);
        const QJsonObject wholeResult = rpc.call(QStringLiteral("screen_capture"), wholeArgs)
                                            .value(QStringLiteral("result")).toObject();
        const QJsonObject meta = QJsonDocument::fromJson(
            wholeResult.value(QStringLiteral("content")).toArray()[0].toObject().value(QStringLiteral("text"))
                .toString().toUtf8()).object();
        CHECK(meta.value(QStringLiteral("whole_raster")).toBool());
        CHECK(meta.value(QStringLiteral("width")).toInt() > 768);
        CHECK(meta.value(QStringLiteral("height")).toInt() > 270);
    }

    // ---- tape status ----
    {
        const QJsonObject tape = dataOf(rpc.call(QStringLiteral("tape_status")));
        CHECK(!tape.value(QStringLiteral("loaded")).toBool());
        QJsonObject play;
        play.insert(QStringLiteral("action"), QStringLiteral("play"));
        CHECK(isErrorResult(rpc.call(QStringLiteral("tape_control"), play)));
    }

    // ---- boot, Auto-Type, key press and screen text ----
    CHECK(waitForText(emulator, QStringLiteral("Ready"), 15000));
    {
        const QJsonObject text = dataOf(rpc.call(QStringLiteral("screen_text")));
        CHECK(text.value(QStringLiteral("text")).toString().contains(QStringLiteral("Ready")));
    }
    {
        QJsonObject args;
        args.insert(QStringLiteral("text"), QStringLiteral("PRINT 123"));
        args.insert(QStringLiteral("timeout_ms"), 8000);
        const QJsonObject typed = dataOf(rpc.call(QStringLiteral("input_type"), args));
        CHECK(typed.value(QStringLiteral("completed")).toBool());
        CHECK(waitForText(emulator, QStringLiteral("PRINT 123"), 3000));
        QJsonObject key;
        key.insert(QStringLiteral("key"), QStringLiteral("Enter"));
        const QJsonObject pressed = dataOf(rpc.call(QStringLiteral("input_key"), key));
        CHECK(pressed.value(QStringLiteral("key")).toString() == QLatin1String("Enter"));
        CHECK(waitForText(emulator, QStringLiteral("123"), 5000));
    }

    // ---- memory / snapshot ----
    {
        QJsonObject write;
        write.insert(QStringLiteral("address"), QStringLiteral("0x9000"));
        write.insert(QStringLiteral("hex"), QStringLiteral("A1B2"));
        CHECK(!isErrorResult(rpc.call(QStringLiteral("memory_write"), write)));
        QJsonObject read;
        read.insert(QStringLiteral("address"), QStringLiteral("0x9000"));
        read.insert(QStringLiteral("length"), 2);
        QJsonObject got = dataOf(rpc.call(QStringLiteral("memory_read"), read));
        CHECK(got.value(QStringLiteral("hex")).toString() == QLatin1String("a1b2"));

        const QString snapshot = folder.filePath("state.sna");
        QJsonObject path;
        path.insert(QStringLiteral("path"), snapshot);
        const QJsonObject saved = dataOf(rpc.call(QStringLiteral("snapshot_save"), path));
        CHECK(saved.value(QStringLiteral("path")).toString() == snapshot);
        CHECK(QFileInfo::exists(snapshot));

        write.insert(QStringLiteral("hex"), QStringLiteral("0000"));
        CHECK(!isErrorResult(rpc.call(QStringLiteral("memory_write"), write)));
        CHECK(!isErrorResult(rpc.call(QStringLiteral("snapshot_load"), path)));
        got = dataOf(rpc.call(QStringLiteral("memory_read"), read));
        CHECK(got.value(QStringLiteral("hex")).toString() == QLatin1String("a1b2"));

        QJsonObject dis;
        dis.insert(QStringLiteral("address"), QStringLiteral("0x0038"));
        dis.insert(QStringLiteral("count"), 2);
        const QJsonObject code = dataOf(rpc.call(QStringLiteral("memory_disassemble"), dis));
        CHECK_EQ(code.value(QStringLiteral("instructions")).toArray().size(), 2);
    }

    // ---- registers, breakpoints and stepping ----
    {
        CHECK(!isErrorResult(rpc.call(QStringLiteral("machine_pause"))));
        QJsonObject write;
        write.insert(QStringLiteral("address"), QStringLiteral("0x8000"));
        write.insert(QStringLiteral("hex"), QStringLiteral("3E2A3E2BC9"));
        CHECK(!isErrorResult(rpc.call(QStringLiteral("memory_write"), write)));
        QJsonObject reg;
        reg.insert(QStringLiteral("name"), QStringLiteral("PC"));
        reg.insert(QStringLiteral("value"), QStringLiteral("8000"));
        CHECK(!isErrorResult(rpc.call(QStringLiteral("register_set"), reg)));
        reg.insert(QStringLiteral("name"), QStringLiteral("SP"));
        reg.insert(QStringLiteral("value"), QStringLiteral("BFF0"));
        CHECK(!isErrorResult(rpc.call(QStringLiteral("register_set"), reg)));
        reg.insert(QStringLiteral("name"), QStringLiteral("IFF"));
        reg.insert(QStringLiteral("value"), false);
        CHECK(!isErrorResult(rpc.call(QStringLiteral("register_set"), reg)));
        const QJsonObject regs = dataOf(rpc.call(QStringLiteral("registers_get")));
        CHECK_EQ(regs.value(QStringLiteral("PC")).toInt(), 0x8000);

        QJsonObject bp;
        bp.insert(QStringLiteral("address"), QStringLiteral("0x8002"));
        const QJsonObject set = dataOf(rpc.call(QStringLiteral("breakpoint_set"), bp));
        CHECK_EQ(set.value(QStringLiteral("breakpoints")).toArray().size(), 1);
        QJsonObject timeout;
        timeout.insert(QStringLiteral("timeout_ms"), 2000);
        const QJsonObject stopped = dataOf(rpc.call(QStringLiteral("debug_run_until_stopped"), timeout));
        CHECK(stopped.value(QStringLiteral("stopped")).toBool());
        CHECK_EQ(stopped.value(QStringLiteral("PC")).toInt(), 0x8002);
        const QJsonObject cleared = dataOf(rpc.call(QStringLiteral("breakpoint_clear")));
        CHECK(cleared.value(QStringLiteral("breakpoints")).toArray().isEmpty());

        QJsonObject step;
        step.insert(QStringLiteral("over"), false);
        const QJsonObject stepped = dataOf(rpc.call(QStringLiteral("debug_step"), step));
        CHECK_EQ(stepped.value(QStringLiteral("PC")).toInt(), 0x8004);
        const QJsonObject regNow = dataOf(rpc.call(QStringLiteral("registers_get")));
        CHECK_EQ(regNow.value(QStringLiteral("AF")).toInt() >> 8, 0x2B);

        QJsonObject mbreak;
        mbreak.insert(QStringLiteral("address"), QStringLiteral("0x9000"));
        mbreak.insert(QStringLiteral("size"), 2);
        mbreak.insert(QStringLiteral("write"), true);
        CHECK_EQ(dataOf(rpc.call(QStringLiteral("breakpoint_memory_add"), mbreak))
                     .value(QStringLiteral("breakpoints")).toArray().size(), 1);
        CHECK_EQ(dataOf(rpc.call(QStringLiteral("breakpoint_io_list"))).value(QStringLiteral("breakpoints")).toArray().size(), 0);
        QJsonObject remove;
        remove.insert(QStringLiteral("index"), 0);
        CHECK(dataOf(rpc.call(QStringLiteral("breakpoint_memory_remove"), remove))
                  .value(QStringLiteral("breakpoints")).toArray().isEmpty());
    }

    // ---- assembler ----
    {
        QJsonObject text;
        text.insert(QStringLiteral("text"),
                    QStringLiteral("org #8000\nrun start\nstart\nld a,#42\nld (#9000),a\nloop jr loop\n"));
        CHECK(!isErrorResult(rpc.call(QStringLiteral("assembler_set_text"), text)));
        const QJsonObject assembled = dataOf(rpc.call(QStringLiteral("assembler_assemble")));
        CHECK(assembled.value(QStringLiteral("ok")).toBool());
        CHECK_EQ(assembled.value(QStringLiteral("run_address")).toInt(), 0x8000);
        const QJsonObject result = dataOf(rpc.call(QStringLiteral("assembler_result")));
        CHECK(result.value(QStringLiteral("symbols")).toArray().size() >= 1);
        const QJsonObject ran = dataOf(rpc.call(QStringLiteral("assembler_run")));
        CHECK(ran.value(QStringLiteral("started")).toBool());
        CHECK(QTest::qWaitFor([&] {
            return emulator.withMachine([](tuxape::Cpc& cpc) { return cpc.memory().readRam(0x9000) == 0x42; });
        }, 5000));
        const QJsonObject textBack = dataOf(rpc.call(QStringLiteral("assembler_get_text")));
        CHECK(textBack.value(QStringLiteral("text")).toString().contains(QStringLiteral("ld a,#42")));
        const QString savedPath = folder.filePath("program.asm");
        QJsonObject save;
        save.insert(QStringLiteral("index"), 0);
        save.insert(QStringLiteral("path"), savedPath);
        CHECK(!isErrorResult(rpc.call(QStringLiteral("assembler_save"), save)));
        CHECK(QFileInfo::exists(savedPath));
        QJsonObject close;
        close.insert(QStringLiteral("index"), 0);
        CHECK(!isErrorResult(rpc.call(QStringLiteral("assembler_close"), close)));
    }

    // ---- discs and CP/M files ----
    {
        const QString disc = folder.filePath("test.dsk");
        QJsonObject args;
        args.insert(QStringLiteral("drive"), QStringLiteral("A"));
        args.insert(QStringLiteral("path"), disc);
        const QJsonObject created = dataOf(rpc.call(QStringLiteral("disc_new_blank"), args));
        CHECK(created.value(QStringLiteral("present")).toBool());
        CHECK(QFileInfo::exists(disc));

        QJsonObject file;
        file.insert(QStringLiteral("drive"), QStringLiteral("A"));
        file.insert(QStringLiteral("name"), QStringLiteral("HELLO.TXT"));
        file.insert(QStringLiteral("text"), QStringLiteral("HI"));
        const QJsonObject written = dataOf(rpc.call(QStringLiteral("disc_file_write"), file));
        CHECK(written.value(QStringLiteral("written")).toBool());
        QJsonObject byName;
        byName.insert(QStringLiteral("drive"), QStringLiteral("A"));
        byName.insert(QStringLiteral("name"), QStringLiteral("HELLO.TXT"));
        const QJsonObject read = dataOf(rpc.call(QStringLiteral("disc_file_read"), byName));
        CHECK(read.value(QStringLiteral("text")).toString() == QLatin1String("HI"));
        QJsonObject byDrive;
        byDrive.insert(QStringLiteral("drive"), QStringLiteral("A"));
        const QJsonObject list = dataOf(rpc.call(QStringLiteral("disc_files_list"), byDrive));
        CHECK_EQ(list.value(QStringLiteral("files")).toArray().size(), 1);
        CHECK(!isErrorResult(rpc.call(QStringLiteral("disc_save"), byDrive)));
        CHECK(!isErrorResult(rpc.call(QStringLiteral("disc_file_remove"), byName)));
        CHECK(dataOf(rpc.call(QStringLiteral("disc_files_list"), byDrive)).value(QStringLiteral("files")).toArray().isEmpty());
        CHECK(!isErrorResult(rpc.call(QStringLiteral("disc_eject"), byDrive)));
    }

    // ---- unknown tool is a JSON-RPC error ----
    {
        QJsonObject params;
        params.insert(QStringLiteral("name"), QStringLiteral("does_not_exist"));
        params.insert(QStringLiteral("arguments"), QJsonObject());
        const QJsonObject response = rpc.request(QStringLiteral("tools/call"), params);
        const QJsonObject error = response.value(QStringLiteral("error")).toObject();
        CHECK_EQ(error.value(QStringLiteral("code")).toInt(), -32602);
    }

    // ---- the stdio bridge in front of the same socket ----
    {
        QProcess bridge;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("MACAPE_MCP_SOCKET"), socketPath);
        bridge.setProcessEnvironment(env);
        bridge.start(QStringLiteral(MACAPE_MCP_BIN));
        CHECK(bridge.waitForStarted(3000));
        QJsonObject init;
        init.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
        init.insert(QStringLiteral("id"), 1);
        init.insert(QStringLiteral("method"), QStringLiteral("initialize"));
        init.insert(QStringLiteral("params"), QJsonObject{{QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18")}});
        QJsonObject call;
        call.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
        call.insert(QStringLiteral("id"), 2);
        call.insert(QStringLiteral("method"), QStringLiteral("tools/call"));
        call.insert(QStringLiteral("params"),
                    QJsonObject{{QStringLiteral("name"), QStringLiteral("macape_status")},
                                {QStringLiteral("arguments"), QJsonObject()}});
        bridge.write(QJsonDocument(init).toJson(QJsonDocument::Compact) + '\n');
        bridge.write(QJsonDocument(call).toJson(QJsonDocument::Compact) + '\n');
        bridge.closeWriteChannel();
        QByteArray output;
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 5000
               && (output.count('\n') < 2 || bridge.state() != QProcess::NotRunning)) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            output += bridge.readAllStandardOutput();
            if (bridge.state() == QProcess::NotRunning && output.count('\n') >= 2)
                break;
            QTest::qWait(10);
        }
        output += bridge.readAllStandardOutput();
        if (bridge.state() != QProcess::NotRunning) {
            bridge.kill();
            bridge.waitForFinished(1000);
        }
        const QList<QByteArray> lines = output.split('\n');
        QByteArray first, second;
        for (const QByteArray& line : lines)
            if (!line.trimmed().isEmpty()) {
                if (first.isEmpty())
                    first = line;
                else if (second.isEmpty())
                    second = line;
            }
        const QJsonObject firstResponse = QJsonDocument::fromJson(first).object();
        const QJsonObject secondResponse = QJsonDocument::fromJson(second).object();
        CHECK_EQ(firstResponse.value(QStringLiteral("id")).toInt(), 1);
        CHECK(firstResponse.value(QStringLiteral("result")).toObject().contains(QStringLiteral("serverInfo")));
        CHECK_EQ(secondResponse.value(QStringLiteral("id")).toInt(), 2);
        const QJsonObject statusResult = secondResponse.value(QStringLiteral("result")).toObject();
        CHECK(statusResult.value(QStringLiteral("content")).toArray()[0].toObject().value(QStringLiteral("text"))
                  .toString().contains(QStringLiteral("\"model\"")));
        CHECK_EQ(bridge.exitCode(), 0);
    }

    emulator.stop();
    QFile::remove(socketPath);
    return checkSummary("mcp");
}
