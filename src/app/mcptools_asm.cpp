#include "mcpserver.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>

#include "assemblerdialog.h"
#include "emulator.h"
#include "mainwindow.h"
#include "mcputil.h"

namespace {

using namespace mcputil;

QJsonObject tabInfo(AssemblerDialog* assembler, int index)
{
    QJsonObject o;
    o.insert(QStringLiteral("index"), index);
    o.insert(QStringLiteral("current"), assembler->currentFile());
    o.insert(QStringLiteral("tabs"), assembler->fileCount());
    if (index >= 0 && index < assembler->fileCount()) {
        o.insert(QStringLiteral("path"), assembler->filePath(index));
        o.insert(QStringLiteral("title"), assembler->fileTitle(index));
        o.insert(QStringLiteral("tab"), assembler->tabText(index));
        o.insert(QStringLiteral("lines"), assembler->text(index).split(QLatin1Char('\n')).size());
    }
    return o;
}

QJsonObject resultJson(AssemblerDialog* assembler)
{
    const tuxape::AsmResult& result = assembler->result();
    const QStringList errorTexts = assembler->errorTexts();
    QJsonObject o;
    o.insert(QStringLiteral("ok"), result.ok() && errorTexts.isEmpty());
    o.insert(QStringLiteral("assembled"), result.lines > 0 || !result.errors.empty() || result.bytes > 0);
    o.insert(QStringLiteral("lines"), result.lines);
    o.insert(QStringLiteral("bytes"), result.bytes);
    if (result.run)
        o.insert(QStringLiteral("run_address"), static_cast<int>(*result.run));
    else
        o.insert(QStringLiteral("run_address"), QJsonValue());
    if (result.breakpoint)
        o.insert(QStringLiteral("breakpoint_address"), static_cast<int>(*result.breakpoint));
    else
        o.insert(QStringLiteral("breakpoint_address"), QJsonValue());
    QJsonArray errors;
    for (const tuxape::AsmError& error : result.errors) {
        QJsonObject e;
        e.insert(QStringLiteral("file"), QString::fromStdString(error.file));
        e.insert(QStringLiteral("line"), error.line);
        e.insert(QStringLiteral("message"), QString::fromStdString(error.message));
        errors.append(e);
    }
    o.insert(QStringLiteral("errors"), errors);
    QJsonArray messages;
    for (const QString& text : errorTexts)
        messages.append(text);
    o.insert(QStringLiteral("error_messages"), messages);
    QJsonArray symbols;
    for (const tuxape::AsmSymbol& symbol : result.symbols) {
        QJsonObject s;
        s.insert(QStringLiteral("name"), QString::fromStdString(symbol.name));
        s.insert(QStringLiteral("value"), symbol.value);
        s.insert(QStringLiteral("used"), symbol.used);
        s.insert(QStringLiteral("file"), QString::fromStdString(symbol.file));
        s.insert(QStringLiteral("line"), symbol.line);
        symbols.append(s);
    }
    o.insert(QStringLiteral("symbols"), symbols);
    QJsonArray listing;
    for (const std::string& line : result.output)
        listing.append(QString::fromStdString(line));
    o.insert(QStringLiteral("listing"), listing);
    QJsonArray memory;
    for (const tuxape::AsmBlock& block : result.memory) {
        QJsonObject m;
        m.insert(QStringLiteral("address"), static_cast<int>(block.address));
        m.insert(QStringLiteral("bank"), block.bank);
        m.insert(QStringLiteral("size"), static_cast<int>(block.data.size()));
        memory.append(m);
    }
    o.insert(QStringLiteral("memory"), memory);
    QJsonArray files;
    for (const tuxape::AsmFile& file : result.files) {
        QJsonObject f;
        f.insert(QStringLiteral("name"), QString::fromStdString(file.name));
        f.insert(QStringLiteral("direct"), file.direct);
        f.insert(QStringLiteral("load_address"), static_cast<int>(file.loadAddress));
        f.insert(QStringLiteral("exec_address"), file.execAddress);
        f.insert(QStringLiteral("size"), static_cast<int>(file.data.size()));
        files.append(f);
    }
    o.insert(QStringLiteral("files"), files);
    QJsonArray saves;
    for (const tuxape::AsmSave& save : result.saves) {
        QJsonObject s;
        s.insert(QStringLiteral("name"), QString::fromStdString(save.name));
        s.insert(QStringLiteral("direct"), save.direct);
        s.insert(QStringLiteral("exec_address"), save.execAddress);
        s.insert(QStringLiteral("regions"), static_cast<int>(save.regions.size()));
        saves.append(s);
    }
    o.insert(QStringLiteral("saves"), saves);
    o.insert(QStringLiteral("addresses"), static_cast<int>(result.addresses.size()));
    return o;
}

}  // namespace

QJsonObject McpServer::runAssemblerTool(const QString& name, const QJsonObject& raw, bool& found)
{
    Args args{raw};
    const bool isOpen = name == QLatin1String("assembler_open");
    const bool isSetText = name == QLatin1String("assembler_set_text");
    const bool isGetText = name == QLatin1String("assembler_get_text");
    const bool isAssemble = name == QLatin1String("assembler_assemble");
    const bool isRun = name == QLatin1String("assembler_run");
    const bool isResult = name == QLatin1String("assembler_result");
    const bool isSave = name == QLatin1String("assembler_save");
    const bool isClose = name == QLatin1String("assembler_close");
    const bool isOptions = name == QLatin1String("assembler_set_options");
    if (!isOpen && !isSetText && !isGetText && !isAssemble && !isRun && !isResult && !isSave && !isClose
        && !isOptions)
        return {};
    found = true;
    AssemblerDialog* assembler = window_->assemblerInstance();
    if (!assembler)
        return errorResult(QStringLiteral("The assembler could not be created"));

    if (isOpen) {
        if (args.has("path")) {
            const QString path = args.str("path");
            if (!QFileInfo::exists(path))
                return errorResult(QStringLiteral("File not found: %1").arg(path));
            if (!assembler->openFile(path))
                return errorResult(QStringLiteral("Cannot read %1").arg(path));
        } else {
            assembler->newFile();
        }
        const int index = assembler->currentFile();
        QJsonObject o = tabInfo(assembler, index);
        o.insert(QStringLiteral("text"), assembler->text(index));
        return textResult(o);
    }
    if (isSetText) {
        QString error;
        const QString text = args.requireString("text", error);
        if (!error.isEmpty())
            return errorResult(error);
        int index = args.has("index") ? args.integer("index", -1) : assembler->currentFile();
        if (index < 0 || index >= assembler->fileCount())
            return errorResult(QStringLiteral("No assembler tab at index %1").arg(index));
        assembler->setText(text, index);
        return textResult(tabInfo(assembler, index));
    }
    if (isGetText) {
        const int index = args.has("index") ? args.integer("index", -1) : assembler->currentFile();
        if (index < 0 || index >= assembler->fileCount())
            return errorResult(QStringLiteral("No assembler tab at index %1").arg(index));
        QJsonObject o = tabInfo(assembler, index);
        o.insert(QStringLiteral("text"), assembler->text(index));
        return textResult(o);
    }
    if (isAssemble || isRun) {
        const int index = args.has("index") ? args.integer("index", -1) : assembler->currentFile();
        if (index < 0 || index >= assembler->fileCount())
            return errorResult(QStringLiteral("No assembler tab at index %1").arg(index));
        assembler->setCurrentFile(index);
        if (isAssemble) {
            const bool ok = assembler->assemble(false);
            QJsonObject o = resultJson(assembler);
            o.insert(QStringLiteral("ok"), ok && o.value(QStringLiteral("ok")).toBool());
            o.insert(QStringLiteral("tab"), tabInfo(assembler, assembler->currentFile()));
            return textResult(o);
        }
        const bool assembledOk = assembler->result().ok();
        const bool hasRun = assembler->result().run.has_value();
        const bool started = assembler->run(false);
        QJsonObject o = resultJson(assembler);
        QJsonArray errors = o.value(QStringLiteral("errors")).toArray();
        bool ok = o.value(QStringLiteral("ok")).toBool();
        if (!started && assembledOk && !hasRun) {
            QJsonObject error;
            error.insert(QStringLiteral("file"), QString());
            error.insert(QStringLiteral("line"), 0);
            error.insert(QStringLiteral("message"), QStringLiteral("Nothing to run: the program has no run directive"));
            errors.append(error);
            ok = false;
        }
        o.insert(QStringLiteral("errors"), errors);
        o.insert(QStringLiteral("ok"), ok && started);
        o.insert(QStringLiteral("started"), started);
        o.insert(QStringLiteral("paused"), window_->emulator_->isPaused());
        return textResult(o);
    }
    if (isResult) {
        QJsonObject o = resultJson(assembler);
        o.insert(QStringLiteral("information"), assembler->information());
        o.insert(QStringLiteral("tab"), tabInfo(assembler, assembler->currentFile()));
        return textResult(o);
    }
    if (isSave) {
        const int index = args.has("index") ? args.integer("index", -1) : assembler->currentFile();
        if (index < 0 || index >= assembler->fileCount())
            return errorResult(QStringLiteral("No assembler tab at index %1").arg(index));
        QString path = args.str("path");
        if (path.isEmpty())
            path = assembler->filePath(index);
        if (path.isEmpty())
            return errorResult(QStringLiteral("This tab has no file name; give 'path'"));
        if (!assembler->saveFileAs(index, path, false))
            return errorResult(QStringLiteral("Cannot write %1").arg(path));
        return textResult(tabInfo(assembler, index));
    }
    if (isClose) {
        const int index = args.has("index") ? args.integer("index", -1) : assembler->currentFile();
        if (index < 0 || index >= assembler->fileCount())
            return errorResult(QStringLiteral("No assembler tab at index %1").arg(index));
        if (!assembler->closeFileWithoutPrompt(index))
            return errorResult(QStringLiteral("Cannot close assembler tab %1").arg(index));
        return textResult(tabInfo(assembler, assembler->currentFile()));
    }
    if (isOptions) {
        const QString libraryPath = args.has("library_path") ? args.str("library_path") : assembler->libraryPath();
        const bool pushPc = args.has("push_pc_on_run") ? args.boolean("push_pc_on_run") : assembler->pushPcOnRun();
        const bool hideOutput = args.has("hide_output") ? args.boolean("hide_output") : assembler->hideOutput();
        assembler->setOptions(libraryPath, pushPc, hideOutput);
        QJsonObject o;
        o.insert(QStringLiteral("library_path"), assembler->libraryPath());
        o.insert(QStringLiteral("push_pc_on_run"), assembler->pushPcOnRun());
        o.insert(QStringLiteral("hide_output"), assembler->hideOutput());
        return textResult(o);
    }
    return {};
}
