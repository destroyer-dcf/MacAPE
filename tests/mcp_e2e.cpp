// End to end MCP: the real MacAPE application started in its own temporary
// home folder, with MCP enabled, and the macape-mcp bridge talking to it
// through its stdio. Core checks need only the ROM images; when the user's
// real ROMS and DSK folders are given (MACAPE_REAL_ROMS_DIR,
// MACAPE_REAL_DSK_DIR, or the usual Downloads/ROMS and Downloads/DSK), it
// also indexes the Library, boots a Plus cartridge, and runs a real disc.
// Runs without a display (QT_QPA_PLATFORM=offscreen).

#include <cstdio>

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QTest>

#include "check.h"
#include "core/cpc.h"
#include "core/setup.h"

namespace {

class Bridge {
public:
    bool start(const QString& program, const QProcessEnvironment& env)
    {
        process_.setProcessEnvironment(env);
        process_.start(program);
        return process_.waitForStarted(5000);
    }

    void close()
    {
        if (process_.state() == QProcess::NotRunning)
            return;
        process_.closeWriteChannel();
        if (!process_.waitForFinished(2000)) {
            process_.terminate();
            if (!process_.waitForFinished(2000))
                process_.kill();
        }
    }

    QJsonObject request(const QString& method, const QJsonObject& params = {})
    {
        QJsonObject object;
        object.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
        object.insert(QStringLiteral("id"), ++id_);
        object.insert(QStringLiteral("method"), method);
        if (!params.isEmpty())
            object.insert(QStringLiteral("params"), params);
        process_.write(QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n');
        process_.waitForBytesWritten(3000);
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 20000) {
            if (process_.canReadLine()) {
                const QByteArray line = process_.readLine().trimmed();
                if (line.isEmpty())
                    continue;
                const QJsonObject response = QJsonDocument::fromJson(line).object();
                if (response.value(QStringLiteral("id")).toInt() == id_)
                    return response;
                continue;
            }
            if (process_.state() == QProcess::NotRunning)
                break;
            process_.waitForReadyRead(50);
        }
        return {};
    }

    void notify(const QString& method)
    {
        QJsonObject object;
        object.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
        object.insert(QStringLiteral("method"), method);
        process_.write(QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n');
        process_.waitForBytesWritten(3000);
    }

    QJsonObject call(const QString& tool, const QJsonObject& args = {})
    {
        QJsonObject params;
        params.insert(QStringLiteral("name"), tool);
        params.insert(QStringLiteral("arguments"), args);
        return request(QStringLiteral("tools/call"), params);
    }

private:
    QProcess process_;
    int id_ = 0;
};

QJsonObject resultOf(const QJsonObject& response)
{
    return response.value(QStringLiteral("result")).toObject();
}

QJsonObject dataOf(const QJsonObject& response)
{
    const QJsonArray content = resultOf(response).value(QStringLiteral("content")).toArray();
    if (content.isEmpty())
        return {};
    return QJsonDocument::fromJson(content[0].toObject().value(QStringLiteral("text")).toString().toUtf8()).object();
}

bool failed(const QJsonObject& response)
{
    return response.contains(QStringLiteral("error"))
           || resultOf(response).value(QStringLiteral("isError")).toBool();
}

bool hasPng(const QJsonObject& response)
{
    const QJsonArray content = resultOf(response).value(QStringLiteral("content")).toArray();
    for (const QJsonValue& value : content) {
        const QJsonObject item = value.toObject();
        if (item.value(QStringLiteral("type")).toString() != QLatin1String("image"))
            continue;
        const QByteArray data = QByteArray::fromBase64(item.value(QStringLiteral("data")).toString().toLatin1());
        return item.value(QStringLiteral("mimeType")).toString() == QLatin1String("image/png")
               && data.startsWith(QByteArray("\x89PNG\r\n\x1a\n", 8)) && data.size() > 1000;
    }
    return false;
}

bool captureWithPng(Bridge& rpc)
{
    const QJsonObject response = rpc.call(QStringLiteral("screen_capture"));
    CHECK(!failed(response));
    CHECK(hasPng(response));
    return hasPng(response);
}

QString screenText(Bridge& rpc)
{
    const QJsonObject response = rpc.call(QStringLiteral("screen_text"));
    return dataOf(response).value(QStringLiteral("text")).toString();
}

bool waitForScreen(Bridge& rpc, const QString& needle, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        if (screenText(rpc).contains(needle, Qt::CaseInsensitive))
            return true;
        QTest::qWait(100);
    }
    return false;
}

QString folderFromEnv(const char* variable, const QString& fallback)
{
    const QString set = qEnvironmentVariable(variable);
    if (!set.isEmpty())
        return set;
    return QDir::home().filePath(fallback);
}

}  // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    tuxape::Cpc probe;
    if (!tuxape::setupStockMachine(probe, tuxape::CpcModel::Cpc6128, tuxape::defaultRomDir(), nullptr)) {
        std::printf("ROM images not found; skipping\n");
        return 77;
    }

    QTemporaryDir folder;
    const QString home = folder.filePath(QStringLiteral("home"));
    QDir().mkpath(home + QStringLiteral("/MacAPE"));
    QFile ini(home + QStringLiteral("/MacAPE/MacAPE.ini"));
    CHECK(ini.open(QIODevice::WriteOnly | QIODevice::Truncate));
    ini.write("[MCP]\nEnabled=true\n");
    ini.close();
    const QString socketPath = folder.filePath(QStringLiteral("mcp.sock"));

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("HOME"), home);
    env.insert(QStringLiteral("XDG_CONFIG_HOME"), folder.filePath(QStringLiteral("config")));
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    env.insert(QStringLiteral("MACAPE_ROM_DIR"), QString::fromStdString(tuxape::defaultRomDir()));
    env.insert(QStringLiteral("MACAPE_MCP_SOCKET"), socketPath);

    QProcess application;
    application.setProcessEnvironment(env);
    application.start(QStringLiteral(MACAPE_APP_BIN));
    CHECK(application.waitForStarted(5000));
    bool arose = false;
    {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 20000) {
            if (QFileInfo::exists(socketPath)) {
                arose = true;
                break;
            }
            if (application.state() == QProcess::NotRunning)
                break;
            QTest::qWait(100);
        }
    }
    if (!arose) {
        std::printf("MacAPE did not open the MCP socket: %s\n",
                    application.readAllStandardOutput().constData());
        application.kill();
        return checkSummary("mcp_e2e");
    }

    Bridge rpc;
    CHECK(rpc.start(QStringLiteral(MACAPE_MCP_BIN), env));

    // ---- protocol, status and tools catalog ----
    {
        QJsonObject params;
        params.insert(QStringLiteral("protocolVersion"), QStringLiteral("2025-06-18"));
        params.insert(QStringLiteral("capabilities"), QJsonObject());
        params.insert(QStringLiteral("clientInfo"),
                      QJsonObject{{QStringLiteral("name"), QStringLiteral("mcp-e2e")},
                                  {QStringLiteral("version"), QStringLiteral("1")}});
        const QJsonObject response = rpc.request(QStringLiteral("initialize"), params);
        CHECK(!response.contains(QStringLiteral("error")));
        CHECK(resultOf(response).value(QStringLiteral("protocolVersion")).toString() == QLatin1String("2025-06-18"));
        rpc.notify(QStringLiteral("notifications/initialized"));
        const QJsonObject tools = rpc.request(QStringLiteral("tools/list"));
        CHECK(tools.value(QStringLiteral("result")).toObject().value(QStringLiteral("tools")).toArray().size() == 123);
        const QJsonObject status = rpc.call(QStringLiteral("macape_status"));
        CHECK(!failed(status));
    }

    // ---- boot, screen text, Auto-Type and key ----
    CHECK(waitForScreen(rpc, QStringLiteral("Ready"), 20000));
    {
        QJsonObject args;
        args.insert(QStringLiteral("text"), QStringLiteral("PRINT 123"));
        args.insert(QStringLiteral("timeout_ms"), 8000);
        const QJsonObject typed = rpc.call(QStringLiteral("input_type"), args);
        CHECK(!failed(typed));
        CHECK(dataOf(typed).value(QStringLiteral("completed")).toBool());
        const QJsonObject key = rpc.call(QStringLiteral("input_key"),
                                         QJsonObject{{QStringLiteral("key"), QStringLiteral("Enter")}});
        CHECK(!failed(key));
        CHECK(waitForScreen(rpc, QStringLiteral("123"), 8000));
    }

    // ---- screen capture, screenshot, recordings and snapshot ----
    CHECK(captureWithPng(rpc));
    {
        const QString shot = folder.filePath(QStringLiteral("shot.png"));
        const QJsonObject saved = rpc.call(QStringLiteral("screenshot_save"),
                                           QJsonObject{{QStringLiteral("path"), shot}});
        CHECK(!failed(saved));
        CHECK(QFileInfo(shot).exists() && QFileInfo(shot).size() > 1000);
        QFile file(shot);
        CHECK(file.open(QIODevice::ReadOnly));
        CHECK(file.read(8) == QByteArray("\x89PNG\r\n\x1a\n", 8));

        const QString wav = folder.filePath(QStringLiteral("rec.wav"));
        CHECK(!failed(rpc.call(QStringLiteral("recording_start"),
                               QJsonObject{{QStringLiteral("kind"), QStringLiteral("wav")},
                                           {QStringLiteral("path"), wav}})));
        QTest::qWait(600);
        CHECK(!failed(rpc.call(QStringLiteral("recording_stop"),
                               QJsonObject{{QStringLiteral("kind"), QStringLiteral("wav")}})));
        CHECK(QFileInfo(wav).exists() && QFileInfo(wav).size() > 44);

        const QString ym = folder.filePath(QStringLiteral("rec.ym"));
        CHECK(!failed(rpc.call(QStringLiteral("recording_start"),
                               QJsonObject{{QStringLiteral("kind"), QStringLiteral("ym")},
                                           {QStringLiteral("path"), ym}})));
        QTest::qWait(500);
        CHECK(!failed(rpc.call(QStringLiteral("recording_stop"),
                               QJsonObject{{QStringLiteral("kind"), QStringLiteral("ym")}})));
        CHECK(QFileInfo(ym).exists() && QFileInfo(ym).size() > 0);

        const QString snapshot = folder.filePath(QStringLiteral("state.sna"));
        CHECK(!failed(rpc.call(QStringLiteral("snapshot_save"),
                               QJsonObject{{QStringLiteral("path"), snapshot}})));
        CHECK(QFileInfo(snapshot).exists() && QFileInfo(snapshot).size() > 0);
    }

    // ---- memory and assembler ----
    {
        CHECK(!failed(rpc.call(QStringLiteral("memory_write"),
                               QJsonObject{{QStringLiteral("address"), QStringLiteral("0x9000")},
                                           {QStringLiteral("hex"), QStringLiteral("A1B2")}})));
        const QJsonObject read = rpc.call(QStringLiteral("memory_read"),
                                          QJsonObject{{QStringLiteral("address"), QStringLiteral("0x9000")},
                                                      {QStringLiteral("length"), 2}});
        CHECK(dataOf(read).value(QStringLiteral("hex")).toString() == QLatin1String("a1b2"));

        CHECK(!failed(rpc.call(QStringLiteral("assembler_set_text"),
                               QJsonObject{{QStringLiteral("text"),
                                            QStringLiteral("org #8000\nrun start\nstart\nld a,#42\nld (#9100),a\nloop jr loop\n")}})));
        const QJsonObject assembled = rpc.call(QStringLiteral("assembler_assemble"));
        CHECK(!failed(assembled));
        CHECK(dataOf(assembled).value(QStringLiteral("ok")).toBool());
        const QJsonObject ran = rpc.call(QStringLiteral("assembler_run"));
        CHECK(!failed(ran));
        CHECK(dataOf(ran).value(QStringLiteral("started")).toBool());
        bool written = false;
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 5000) {
            const QJsonObject byte = rpc.call(QStringLiteral("memory_read"),
                                              QJsonObject{{QStringLiteral("address"), QStringLiteral("0x9100")},
                                                          {QStringLiteral("length"), 1}});
            if (dataOf(byte).value(QStringLiteral("hex")).toString() == QLatin1String("42")) {
                written = true;
                break;
            }
            QTest::qWait(100);
        }
        CHECK(written);
    }

    // ---- library without real folders ----
    {
        const QJsonObject result = rpc.call(QStringLiteral("library_search"),
                                            QJsonObject{{QStringLiteral("limit"), 3}});
        CHECK(!failed(result));
        CHECK(dataOf(result).contains(QStringLiteral("entries")));
    }

    // ---- real ROMS and DSK, when the user's folders are there ----
    const QString realRoms = folderFromEnv("MACAPE_REAL_ROMS_DIR", QStringLiteral("Downloads/ROMS"));
    const QString realDsk = folderFromEnv("MACAPE_REAL_DSK_DIR", QStringLiteral("Downloads/DSK"));
    const bool haveRoms = QDir(realRoms).exists();
    const bool haveDsk = QDir(realDsk).exists();
    if (!haveRoms)
        std::printf("real ROMS folder not found (%s); cartridge and library checks skipped\n",
                    qPrintable(realRoms));
    if (!haveDsk)
        std::printf("real DSK folder not found (%s); disc checks skipped\n", qPrintable(realDsk));

    if (haveRoms || haveDsk) {
        QJsonArray folders;
        if (haveDsk)
            folders.append(realDsk);
        if (haveRoms)
            folders.append(realRoms);
        const QJsonObject configured = rpc.call(QStringLiteral("library_set_folders"),
                                                QJsonObject{{QStringLiteral("folders"), folders}});
        CHECK(!failed(configured));
        if (haveDsk)
            CHECK(dataOf(configured).value(QStringLiteral("count")).toInt() > 800);
        if (haveRoms) {
            QJsonObject args;
            args.insert(QStringLiteral("query"), QStringLiteral("Burnin"));
            args.insert(QStringLiteral("limit"), 5);
            const QJsonObject found = rpc.call(QStringLiteral("library_search"), args);
            CHECK(!failed(found));
            CHECK(dataOf(found).value(QStringLiteral("count")).toInt() >= 1);
        }
    }

    if (haveRoms) {
        QString cartridge = QDir(realRoms).filePath(QStringLiteral("Pang/Pang (Ocean).cpr"));
        if (!QFileInfo::exists(cartridge)) {
            QDirIterator it(realRoms, QStringList{QStringLiteral("*.cpr")}, QDir::Files,
                            QDirIterator::Subdirectories);
            cartridge = it.hasNext() ? it.next() : QString();
        }
        if (cartridge.isEmpty()) {
            std::printf("no CPR cartridge in %s; cartridge check skipped\n", qPrintable(realRoms));
        } else {
            const QJsonObject inserted = rpc.call(QStringLiteral("cartridge_insert"),
                                                  QJsonObject{{QStringLiteral("path"), cartridge}});
            CHECK(!failed(inserted));
            CHECK(dataOf(inserted).value(QStringLiteral("inserted")).toBool());
            QTest::qWait(6000);
            CHECK(captureWithPng(rpc));
            const QJsonObject ejected = rpc.call(QStringLiteral("cartridge_eject"));
            CHECK(!failed(ejected));
        }
    }

    if (haveDsk) {
        const QString game = QDir(realDsk).filePath(QStringLiteral("Alien Break-In (UK) (1985).dsk"));
        if (!QFileInfo::exists(game)) {
            std::printf("Alien Break-In disc not found in %s; disc check skipped\n", qPrintable(realDsk));
        } else {
            const QString copy = folder.filePath(QStringLiteral("alien.dsk"));
            CHECK(QFile::copy(game, copy));
            const QJsonObject inserted = rpc.call(QStringLiteral("disc_insert"),
                                                  QJsonObject{{QStringLiteral("drive"), QStringLiteral("A")},
                                                              {QStringLiteral("path"), copy}});
            CHECK(!failed(inserted));
            const QJsonObject listed = rpc.call(QStringLiteral("disc_files_list"),
                                                QJsonObject{{QStringLiteral("drive"), QStringLiteral("A")}});
            CHECK(!failed(listed));
            const QJsonArray files = dataOf(listed).value(QStringLiteral("files")).toArray();
            bool hasMain = false;
            for (const QJsonValue& value : files)
                hasMain = hasMain || value.toObject().value(QStringLiteral("name")).toString() == QLatin1String("ABREAKIN");
            CHECK(hasMain);
            const QJsonObject file = rpc.call(QStringLiteral("disc_file_read"),
                                              QJsonObject{{QStringLiteral("drive"), QStringLiteral("A")},
                                                          {QStringLiteral("name"), QStringLiteral("ABREAKIN")}});
            CHECK(!failed(file));
            CHECK(!dataOf(file).value(QStringLiteral("base64")).toString().isEmpty());
            CHECK(!failed(rpc.call(QStringLiteral("machine_reset"),
                                   QJsonObject{{QStringLiteral("cold"), true}})));
            CHECK(waitForScreen(rpc, QStringLiteral("Ready"), 15000));
            CHECK(!failed(rpc.call(QStringLiteral("input_type"),
                                   QJsonObject{{QStringLiteral("text"), QStringLiteral("RUN\"ABREAKIN")},
                                               {QStringLiteral("timeout_ms"), 8000}})));
            CHECK(!failed(rpc.call(QStringLiteral("input_key"),
                                   QJsonObject{{QStringLiteral("key"), QStringLiteral("Enter")}})));
            CHECK(waitForScreen(rpc, QStringLiteral("Clive"), 15000));
        }
    }

    rpc.close();
    application.terminate();
    if (!application.waitForFinished(5000)) {
        application.kill();
        application.waitForFinished(2000);
    }
    return checkSummary("mcp_e2e");
}
