#include "mcpserver.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QStringList>

#include "debuggerdialog.h"
#include "discmanager.h"
#include "emulator.h"
#include "graphicsdialog.h"
#include "librarydialog.h"
#include "mainwindow.h"
#include "mcputil.h"
#include "printerwindow.h"
#include "screenwidget.h"
#include "settings.h"
#include "tooldialogs.h"

#include "core/cpc.h"
#include "core/files.h"
#include "core/session.h"
#include "core/setup.h"
#include "core/snapshot.h"
#include "core/tape.h"
#include "core/winape_session.h"

namespace {

using namespace mcputil;

QJsonObject imageResult(const QJsonObject& meta, const QByteArray& png)
{
    QJsonObject text;
    text.insert(QStringLiteral("type"), QStringLiteral("text"));
    text.insert(QStringLiteral("text"), QString::fromUtf8(QJsonDocument(meta).toJson(QJsonDocument::Compact)));
    QJsonObject picture;
    picture.insert(QStringLiteral("type"), QStringLiteral("image"));
    picture.insert(QStringLiteral("mimeType"), QStringLiteral("image/png"));
    picture.insert(QStringLiteral("data"), QString::fromLatin1(png.toBase64()));
    QJsonArray content;
    content.append(text);
    content.append(picture);
    QJsonObject result;
    result.insert(QStringLiteral("content"), content);
    result.insert(QStringLiteral("isError"), false);
    return result;
}

QByteArray pngOf(const QImage& image)
{
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "PNG"))
        return {};
    return png;
}

const char* encodingName(GraphicsDialog::Encoding encoding)
{
    switch (encoding) {
    case GraphicsDialog::Cpc: return "cpc";
    case GraphicsDialog::Screen: return "screen";
    case GraphicsDialog::Linear: return "linear";
    case GraphicsDialog::Reverse: return "reverse";
    }
    return "cpc";
}

bool encodingFromName(const QString& text, GraphicsDialog::Encoding& encoding)
{
    const QString key = text.trimmed().toLower();
    if (key == QLatin1String("cpc"))
        encoding = GraphicsDialog::Cpc;
    else if (key == QLatin1String("screen"))
        encoding = GraphicsDialog::Screen;
    else if (key == QLatin1String("linear"))
        encoding = GraphicsDialog::Linear;
    else if (key == QLatin1String("reverse"))
        encoding = GraphicsDialog::Reverse;
    else
        return false;
    return true;
}

QJsonArray dataAreasJsonFromWindow(MainWindow* window)
{
    QJsonArray areas;
    DebuggerDialog* debugger = window->debugger();
    if (!debugger)
        return areas;
    for (const DisassemblyView::DataArea& area : debugger->dataAreas()) {
        QJsonObject item;
        item.insert(QStringLiteral("start"), static_cast<int>(area.start));
        item.insert(QStringLiteral("size"), area.size);
        item.insert(QStringLiteral("words"), area.words);
        item.insert(QStringLiteral("labels"), area.labels);
        areas.append(item);
    }
    return areas;
}

QJsonObject graphicsMeta(MainWindow* window, GraphicsDialog* graphics)
{
    QJsonObject o;
    o.insert(QStringLiteral("mode"), graphics->mode());
    o.insert(QStringLiteral("zoom"), graphics->zoom());
    o.insert(QStringLiteral("address"), static_cast<int>(graphics->address()));
    o.insert(QStringLiteral("width"), graphics->tileWidth());
    o.insert(QStringLiteral("height"), graphics->tileHeight());
    o.insert(QStringLiteral("encoding"), QString::fromLatin1(encodingName(graphics->encoding())));
    o.insert(QStringLiteral("columns"), graphics->columns());
    o.insert(QStringLiteral("rows"), graphics->columns() > 0 ? graphics->tileCount() / graphics->columns() : 1);
    o.insert(QStringLiteral("tile_count"), graphics->tileCount());
    o.insert(QStringLiteral("pixels_wide"), graphics->pixelsWide());
    o.insert(QStringLiteral("current_pen"), graphics->currentPen());
    o.insert(QStringLiteral("current_paper"), graphics->currentPaper());
    o.insert(QStringLiteral("selection_start"), graphics->selectionStart());
    o.insert(QStringLiteral("selection_count"), graphics->selectionCount());
    o.insert(QStringLiteral("can_rotate"), graphics->canRotate());
    o.insert(QStringLiteral("data_areas"), dataAreasJsonFromWindow(window));
    return o;
}

bool applyGraphicsView(GraphicsDialog* graphics, const Args& args, QString& error)
{
    int mode = graphics->mode();
    int zoom = graphics->zoom();
    uint32_t address = graphics->address();
    int width = graphics->tileWidth();
    int height = graphics->tileHeight();
    GraphicsDialog::Encoding encoding = graphics->encoding();
    if (args.has("mode")) {
        mode = args.integer("mode", mode);
        if (mode < -1 || mode > 3) {
            error = QStringLiteral("Argument 'mode' must be -1 to 3");
            return false;
        }
    }
    if (args.has("zoom")) {
        zoom = args.integer("zoom", zoom);
        if (zoom < 1 || zoom > 16) {
            error = QStringLiteral("Argument 'zoom' must be 1 to 16");
            return false;
        }
    }
    if (args.has("address")) {
        if (!requireUInt(args, "address", address, error) || address > 0xFFFF) {
            if (error.isEmpty())
                error = QStringLiteral("Address must be 0 to 65535");
            return false;
        }
    }
    if (args.has("width")) {
        width = args.integer("width", width);
        if (width < 1 || width > 80) {
            error = QStringLiteral("Argument 'width' must be 1 to 80");
            return false;
        }
    }
    if (args.has("height")) {
        height = args.integer("height", height);
        if (height < 1 || height > 200) {
            error = QStringLiteral("Argument 'height' must be 1 to 200");
            return false;
        }
    }
    if (args.has("encoding")) {
        if (!encodingFromName(args.str("encoding"), encoding)) {
            error = QStringLiteral("Unknown encoding '%1'").arg(args.str("encoding"));
            return false;
        }
    }
    graphics->setView(mode, zoom, address, width, height, encoding);
    return true;
}

QString kindName(LibraryEntry::Kind kind)
{
    switch (kind) {
    case LibraryEntry::Disc: return QStringLiteral("disc");
    case LibraryEntry::Snapshot: return QStringLiteral("snapshot");
    case LibraryEntry::Tape: return QStringLiteral("tape");
    case LibraryEntry::Cartridge: return QStringLiteral("cartridge");
    case LibraryEntry::Session: return QStringLiteral("session");
    }
    return QStringLiteral("disc");
}

bool kindFromName(const QString& text, LibraryEntry::Kind& kind)
{
    const QString key = text.trimmed().toLower();
    if (key == QLatin1String("disc") || key == QLatin1String("dsk"))
        kind = LibraryEntry::Disc;
    else if (key == QLatin1String("snapshot") || key == QLatin1String("sna"))
        kind = LibraryEntry::Snapshot;
    else if (key == QLatin1String("tape") || key == QLatin1String("cdt"))
        kind = LibraryEntry::Tape;
    else if (key == QLatin1String("cartridge") || key == QLatin1String("cpr"))
        kind = LibraryEntry::Cartridge;
    else if (key == QLatin1String("session") || key == QLatin1String("snr"))
        kind = LibraryEntry::Session;
    else
        return false;
    return true;
}

QJsonObject libraryEntryJson(const LibraryEntry& entry)
{
    QJsonObject o;
    o.insert(QStringLiteral("path"), entry.path);
    o.insert(QStringLiteral("member"), entry.member);
    o.insert(QStringLiteral("kind"), kindName(entry.kind));
    o.insert(QStringLiteral("title"), entry.title);
    o.insert(QStringLiteral("year"), entry.year);
    o.insert(QStringLiteral("details"), entry.details);
    o.insert(QStringLiteral("ai"), entry.ai);
    o.insert(QStringLiteral("release"), entry.release);
    o.insert(QStringLiteral("origin"), entry.origin);
    o.insert(QStringLiteral("dump"), entry.dump);
    o.insert(QStringLiteral("category"), entry.category);
    o.insert(QStringLiteral("subcategory"), entry.subcategory);
    o.insert(QStringLiteral("root"), entry.root);
    o.insert(QStringLiteral("side"), entry.side);
    o.insert(QStringLiteral("plus"), entry.plus);
    o.insert(QStringLiteral("display_path"), libraryDisplayPath(entry));
    o.insert(QStringLiteral("thumbnail"), libraryThumbnail(entry));
    o.insert(QStringLiteral("available"), QFileInfo(entry.path).isFile());
    return o;
}

int sortColumnFor(const QString& sort)
{
    const QString key = sort.trimmed().toLower();
    if (key == QLatin1String("subcategory")) return 1;
    if (key == QLatin1String("year")) return 2;
    if (key == QLatin1String("kind")) return 3;
    if (key == QLatin1String("release")) return 4;
    if (key == QLatin1String("origin")) return 5;
    if (key == QLatin1String("dump")) return 6;
    if (key == QLatin1String("ai")) return 7;
    if (key == QLatin1String("side")) return 10;
    return 0;
}

QString sortKey(const LibraryEntry& entry, int column)
{
    switch (column) {
    case 1: return entry.subcategory;
    case 2: return entry.year;
    case 3: return kindName(entry.kind);
    case 4: return entry.release;
    case 5: return entry.origin;
    case 6: return entry.dump;
    case 7: return entry.ai ? QStringLiteral("1") : QStringLiteral("0");
    case 10: return entry.side;
    default: return entry.title;
    }
}

QString printerModeNameForExtra(int mode)
{
    switch (mode) {
    case Settings::PrinterDisabled: return QStringLiteral("disabled");
    case Settings::PrinterDigiblaster: return QStringLiteral("digiblaster");
    case Settings::PrinterHost: return QStringLiteral("dmp2000");
    case Settings::PrinterFile: return QStringLiteral("file");
    case Settings::PrinterAssembler: return QStringLiteral("assembler");
    }
    return QStringLiteral("disabled");
}

QString dmpPaperNameForExtra(int paper)
{
    switch (paper) {
    case Settings::Dmp2000FanFold11: return QStringLiteral("fanfold11");
    case Settings::Dmp2000FanFold12: return QStringLiteral("fanfold12");
    case Settings::Dmp2000A4: break;
    }
    return QStringLiteral("a4");
}

QString printedText(const PrinterWindow* printer)
{
    QString text;
    if (!printer)
        return text;
    for (const PrintedSheet& sheet : printer->sheets()) {
        for (const tuxape::Dmp2000::Printed& printed : sheet.text) {
            const char32_t character = printed.character;
            text += QString::fromUcs4(&character, 1);
        }
    }
    return text;
}

}  // namespace

QJsonObject McpServer::runExtraTool(const QString& name, const QJsonObject& raw, bool& found)
{
    Args args{raw};
    Emulator* emulator = window_->emulator_;
    DiscManager* discs = window_->discs_;

    // ---- Graphics Finder ----
    if (name == QLatin1String("graphics_view") || name == QLatin1String("graphics_set_view")) {
        found = true;
        GraphicsDialog* graphics = window_->graphicsInstance();
        QString error;
        if (!applyGraphicsView(graphics, args, error))
            return errorResult(error);
        graphics->refresh();
        QJsonObject meta = graphicsMeta(window_, graphics);
        if (name == QLatin1String("graphics_view")) {
            const QImage picture = graphics->picture();
            const QByteArray png = pngOf(picture);
            if (png.isEmpty())
                return errorResult(QStringLiteral("Cannot encode the graphics view as PNG"));
            meta.insert(QStringLiteral("image_width"), picture.width());
            meta.insert(QStringLiteral("image_height"), picture.height());
            meta.insert(QStringLiteral("mime"), QStringLiteral("image/png"));
            return imageResult(meta, png);
        }
        meta.insert(QStringLiteral("updated"), true);
        return textResult(meta);
    }
    if (name == QLatin1String("graphics_select")) {
        found = true;
        GraphicsDialog* graphics = window_->graphicsInstance();
        graphics->refresh();
        if (args.has("start")) {
            const int start = args.integer("start", -1);
            const int count = args.integer("count", 1);
            if (start < 0 || start >= graphics->tileCount())
                return errorResult(QStringLiteral("Start tile must be 0 to %1").arg(std::max(0, graphics->tileCount() - 1)));
            if (count < 1)
                return errorResult(QStringLiteral("Argument 'count' must be at least 1"));
            graphics->select(start, count);
        } else {
            graphics->clearSelection();
        }
        QJsonObject o = graphicsMeta(window_, graphics);
        o.insert(QStringLiteral("selected"), graphics->selectionCount() > 0);
        return textResult(o);
    }
    if (name == QLatin1String("graphics_selection")) {
        found = true;
        GraphicsDialog* graphics = window_->graphicsInstance();
        graphics->refresh();
        if (graphics->selectionCount() <= 0)
            return errorResult(QStringLiteral("No tiles are selected"));
        const bool merged = args.boolean("merged", false);
        const QImage picture = graphics->selectionPicture(merged);
        const QByteArray png = pngOf(picture);
        if (png.isEmpty())
            return errorResult(QStringLiteral("Cannot encode the selection as PNG"));
        const QByteArray bytes = graphics->selectionBytes();
        QJsonArray tiles;
        for (int n = 0; n < graphics->selectionCount(); ++n) {
            QJsonObject tile;
            tile.insert(QStringLiteral("tile"), graphics->selectionStart() + n);
            tile.insert(QStringLiteral("address"), static_cast<int>(graphics->tileAddress(graphics->selectionStart() + n)));
            tiles.append(tile);
        }
        QJsonObject meta = graphicsMeta(window_, graphics);
        meta.insert(QStringLiteral("merged"), merged);
        meta.insert(QStringLiteral("tiles"), tiles);
        meta.insert(QStringLiteral("bytes"), static_cast<int>(bytes.size()));
        meta.insert(QStringLiteral("bytes_hex"), hexBytes(bytes));
        meta.insert(QStringLiteral("text"), graphics->selectionText());
        meta.insert(QStringLiteral("image_width"), picture.width());
        meta.insert(QStringLiteral("image_height"), picture.height());
        meta.insert(QStringLiteral("mime"), QStringLiteral("image/png"));
        return imageResult(meta, png);
    }
    if (name == QLatin1String("graphics_mark_as_data")) {
        found = true;
        GraphicsDialog* graphics = window_->graphicsInstance();
        graphics->refresh();
        if (graphics->selectionCount() <= 0)
            return errorResult(QStringLiteral("No tiles are selected"));
        graphics->markSelectionAsData();
        QJsonObject o = graphicsMeta(window_, graphics);
        o.insert(QStringLiteral("marked"), true);
        return textResult(o);
    }
    if (name == QLatin1String("graphics_mark_data_clear")) {
        found = true;
        int from = 0, end = 0x10000;
        const bool hasRange = args.has("address") || args.has("length");
        if (hasRange) {
            if (!args.has("address") || !args.has("length"))
                return errorResult(QStringLiteral("Give both 'address' and 'length' to clear a range"));
            uint32_t address = 0;
            QString error;
            if (!requireUInt(args, "address", address, error) || address > 0xFFFF)
                return errorResult(error.isEmpty() ? QStringLiteral("Address must be 0 to 65535") : error);
            const int length = args.integer("length", 0);
            if (length < 1 || length > 65536 || address + static_cast<uint32_t>(length) > 0x10000)
                return errorResult(QStringLiteral("Length must be 1 to 65536 and fit in the 64K address space"));
            from = static_cast<int>(address);
            end = from + length;
        }
        int cleared = 0;
        if (DebuggerDialog* debugger = window_->debugger()) {
            auto areas = debugger->dataAreas();
            const size_t before = areas.size();
            std::erase_if(areas, [&](const DisassemblyView::DataArea& area) {
                return area.start < end && area.start + area.size > from;
            });
            cleared = static_cast<int>(before - areas.size());
            debugger->setDataAreas(areas);
        }
        QJsonObject o;
        o.insert(QStringLiteral("cleared"), cleared);
        o.insert(QStringLiteral("data_areas"), dataAreasJsonFromWindow(window_));
        return textResult(o);
    }

    // ---- Library ----
    if (name == QLatin1String("library_search")) {
        found = true;
        const QStringList folders = libraryFoldersOrDefault(window_->settings_.libraryFolders);
        const QList<LibraryEntry> entries = scanLibrary(folders);
        QSet<int> kinds;
        if (args.has("kinds")) {
            if (!args.value("kinds").isArray())
                return errorResult(QStringLiteral("Argument 'kinds' must be an array"));
            for (const QJsonValue& value : args.value("kinds").toArray()) {
                LibraryEntry::Kind kind;
                if (!kindFromName(value.toString(), kind))
                    return errorResult(QStringLiteral("Unknown kind '%1'").arg(value.toString()));
                kinds.insert(static_cast<int>(kind));
            }
        }
        const QString machine = args.str("machine", QStringLiteral("any")).trimmed().toLower();
        if (machine != QLatin1String("any") && machine != QLatin1String("cpc") && machine != QLatin1String("plus"))
            return errorResult(QStringLiteral("Argument 'machine' must be any, cpc or plus"));
        const QString category = args.str("category").trimmed();
        const QString subcategory = args.str("subcategory").trimmed();
        const QStringList words = args.str("query").split(QLatin1Char(' '), Qt::SkipEmptyParts);
        const int column = sortColumnFor(args.str("sort", QStringLiteral("title")));
        const bool descending = args.boolean("descending", false);
        const int limit = std::clamp(args.integer("limit", 200), 1, 1000);
        QList<LibraryEntry> matched;
        for (const LibraryEntry& entry : entries) {
            if (!kinds.isEmpty() && !kinds.contains(static_cast<int>(entry.kind)))
                continue;
            if (!category.isEmpty()) {
                if (category.compare(QStringLiteral("Unsorted"), Qt::CaseInsensitive) == 0) {
                    if (!entry.category.isEmpty())
                        continue;
                } else if (entry.category.compare(category, Qt::CaseInsensitive) != 0) {
                    continue;
                }
            }
            if (!subcategory.isEmpty() && entry.subcategory.compare(subcategory, Qt::CaseInsensitive) != 0)
                continue;
            if (machine == QLatin1String("cpc") && entry.plus)
                continue;
            if (machine == QLatin1String("plus") && !entry.plus)
                continue;
            const QString text = entry.title + ' ' + entry.subcategory + ' ' + entry.year + ' ' + entry.details + ' '
                                 + entry.release + ' ' + QFileInfo(entry.path).fileName() + ' ' + entry.member;
            const bool matches = std::all_of(words.begin(), words.end(), [&](const QString& word) {
                return text.contains(word, Qt::CaseInsensitive);
            });
            if (!matches)
                continue;
            matched.append(entry);
        }
        std::sort(matched.begin(), matched.end(), [&](const LibraryEntry& a, const LibraryEntry& b) {
            int order = sortKey(a, column).compare(sortKey(b, column), Qt::CaseInsensitive);
            if (order == 0 && column != 0)
                order = a.title.compare(b.title, Qt::CaseInsensitive);
            if (order == 0)
                order = a.path.compare(b.path, Qt::CaseInsensitive);
            if (order == 0)
                order = a.member.compare(b.member, Qt::CaseInsensitive);
            return descending ? order > 0 : order < 0;
        });
        QJsonArray results;
        for (int i = 0; i < matched.size() && i < limit; ++i)
            results.append(libraryEntryJson(matched[i]));
        QJsonObject o;
        o.insert(QStringLiteral("entries"), results);
        o.insert(QStringLiteral("count"), static_cast<int>(matched.size()));
        o.insert(QStringLiteral("returned"), static_cast<int>(results.size()));
        o.insert(QStringLiteral("truncated"), matched.size() > results.size());
        QJsonArray folderArray;
        for (const QString& folder : folders)
            folderArray.append(folder);
        o.insert(QStringLiteral("folders"), folderArray);
        return textResult(o);
    }
    if (name == QLatin1String("library_categories")) {
        found = true;
        const QStringList folders = libraryFoldersOrDefault(window_->settings_.libraryFolders);
        const QList<LibraryEntry> entries = scanLibrary(folders);
        QMap<QString, int> counts;
        for (const LibraryEntry& entry : entries)
            ++counts[entry.category];
        QJsonArray categories;
        for (const QString& category : libraryCategories()) {
            QJsonObject item;
            item.insert(QStringLiteral("name"), category);
            item.insert(QStringLiteral("title"), libraryCategoryTitle(category));
            item.insert(QStringLiteral("count"), counts.value(category, 0));
            categories.append(item);
        }
        QJsonObject unsorted;
        unsorted.insert(QStringLiteral("name"), QStringLiteral("Unsorted"));
        unsorted.insert(QStringLiteral("title"), QStringLiteral("Unsorted"));
        unsorted.insert(QStringLiteral("count"), counts.value(QString(), 0));
        categories.append(unsorted);
        QJsonObject o;
        o.insert(QStringLiteral("categories"), categories);
        o.insert(QStringLiteral("total"), static_cast<int>(entries.size()));
        QJsonArray folderArray;
        for (const QString& folder : folders)
            folderArray.append(folder);
        o.insert(QStringLiteral("folders"), folderArray);
        return textResult(o);
    }
    if (name == QLatin1String("library_set_folders")) {
        found = true;
        if (!args.value("folders").isArray())
            return errorResult(QStringLiteral("Argument 'folders' must be an array"));
        QStringList folders;
        for (const QJsonValue& value : args.value("folders").toArray()) {
            if (!value.isString())
                return errorResult(QStringLiteral("'folders' entries must be strings"));
            const QString folder = value.toString().trimmed();
            if (folder.isEmpty())
                return errorResult(QStringLiteral("Folder entries must not be empty"));
            const QString clean = QDir::cleanPath(folder);
            if (!folders.contains(clean))
                folders << clean;
        }
        window_->settings_.libraryFolders = folders;
        if (!window_->settings_.save())
            return errorResult(QStringLiteral("Cannot save the settings to %1")
                                   .arg(QDir::toNativeSeparators(Settings::file())));
        const QStringList resolved = libraryFoldersOrDefault(folders);
        const int count = static_cast<int>(scanLibrary(resolved).size());
        QJsonObject o;
        QJsonArray folderArray, resolvedArray;
        for (const QString& folder : folders)
            folderArray.append(folder);
        for (const QString& folder : resolved)
            resolvedArray.append(folder);
        o.insert(QStringLiteral("folders"), folderArray);
        o.insert(QStringLiteral("resolved_folders"), resolvedArray);
        o.insert(QStringLiteral("count"), count);
        o.insert(QStringLiteral("saved"), true);
        return textResult(o);
    }
    if (name == QLatin1String("library_insert")) {
        found = true;
        if (!args.has("title") && !args.has("path"))
            return errorResult(QStringLiteral("Give 'title' or 'path'"));
        const QString wantedPath = args.has("path") ? QDir::cleanPath(args.str("path")) : QString();
        const QString wantedTitle = args.str("title").trimmed();
        const QString wantedMember = args.str("member");
        bool filterKind = false;
        LibraryEntry::Kind kind = LibraryEntry::Disc;
        if (args.has("kind")) {
            if (!kindFromName(args.str("kind"), kind))
                return errorResult(QStringLiteral("Unknown kind '%1'").arg(args.str("kind")));
            filterKind = true;
        }
        const QStringList folders = libraryFoldersOrDefault(window_->settings_.libraryFolders);
        QList<LibraryEntry> candidates;
        for (const LibraryEntry& entry : scanLibrary(folders)) {
            if (filterKind && entry.kind != kind)
                continue;
            if (!wantedPath.isEmpty() && QDir::cleanPath(entry.path).compare(wantedPath, Qt::CaseInsensitive) != 0)
                continue;
            if (!wantedTitle.isEmpty() && entry.title.compare(wantedTitle, Qt::CaseInsensitive) != 0)
                continue;
            if (args.has("member") && entry.member.compare(wantedMember, Qt::CaseInsensitive) != 0)
                continue;
            candidates.append(entry);
        }
        if (candidates.isEmpty())
            return errorResult(QStringLiteral("No matching Library program found"));
        const LibraryEntry entry = candidates.first();
        int drive = 0;
        if (args.has("drive")) {
            QString error;
            Args driveArgs;
            driveArgs.o.insert(QStringLiteral("drive"), args.value("drive"));
            drive = driveArg(driveArgs, error);
            if (drive < 0)
                return errorResult(error);
        }
        if (drive >= discs->drives())
            return errorResult(QStringLiteral("Drive %1 is not enabled").arg(QChar('A' + drive)));
        QJsonObject result;
        result.insert(QStringLiteral("entry"), libraryEntryJson(entry));

        if (entry.kind == LibraryEntry::Disc) {
            const DiscManager::Info info = discs->info(drive);
            if (info.present && info.modified && !info.readOnly)
                return errorResult(QStringLiteral("The disc in drive %1: has unsaved changes; save or eject it first")
                                       .arg(QChar('A' + drive)));
            QString error;
            if (entry.member.isEmpty()) {
                error = discs->insert(drive, entry.path);
                if (error.isEmpty())
                    window_->lastProgram_ = entry.path;
            } else {
                const auto data = libraryData(entry);
                if (!data)
                    return errorResult(QStringLiteral("Cannot read %1").arg(libraryDisplayPath(entry)));
                error = discs->insertImage(drive, *data, libraryDisplayPath(entry));
            }
            if (!error.isEmpty())
                return errorResult(error);
            emit discs->changed();
            window_->updateDiscActions();
            result.insert(QStringLiteral("inserted"), true);
            result.insert(QStringLiteral("drive"), driveJson(*discs, drive));
            return textResult(result);
        }
        if (entry.kind == LibraryEntry::Tape) {
            QByteArray bytes;
            if (entry.member.isEmpty()) {
                const auto data = tuxape::readFile(entry.path.toStdString());
                if (!data)
                    return errorResult(QStringLiteral("Cannot read %1").arg(QDir::toNativeSeparators(entry.path)));
                bytes = QByteArray(reinterpret_cast<const char*>(data->data()), static_cast<qsizetype>(data->size()));
            } else {
                const auto data = libraryData(entry);
                if (!data)
                    return errorResult(QStringLiteral("Cannot read %1").arg(libraryDisplayPath(entry)));
                bytes = QByteArray(reinterpret_cast<const char*>(data->data()), static_cast<qsizetype>(data->size()));
            }
            if (!tuxape::Tape::parse({reinterpret_cast<const uint8_t*>(bytes.constData()), static_cast<size_t>(bytes.size())}))
                return errorResult(QStringLiteral("%1 is not a tape image").arg(libraryDisplayPath(entry)));
            if (entry.member.isEmpty()) {
                if (!window_->insertTapeFile(entry.path))
                    return errorResult(QStringLiteral("Cannot insert tape %1").arg(QDir::toNativeSeparators(entry.path)));
            } else {
                window_->insertTapeData({reinterpret_cast<const uint8_t*>(bytes.constData()), static_cast<size_t>(bytes.size())},
                                        libraryDisplayPath(entry));
            }
            result.insert(QStringLiteral("inserted"), true);
            result.insert(QStringLiteral("tape"), window_->tapePath_);
            return textResult(result);
        }
        if (entry.kind == LibraryEntry::Snapshot) {
            QByteArray bytes;
            if (entry.member.isEmpty()) {
                const auto data = tuxape::readFile(entry.path.toStdString());
                if (!data)
                    return errorResult(QStringLiteral("Cannot read %1").arg(QDir::toNativeSeparators(entry.path)));
                bytes = QByteArray(reinterpret_cast<const char*>(data->data()), static_cast<qsizetype>(data->size()));
            } else {
                const auto data = libraryData(entry);
                if (!data)
                    return errorResult(QStringLiteral("Cannot read %1").arg(libraryDisplayPath(entry)));
                bytes = QByteArray(reinterpret_cast<const char*>(data->data()), static_cast<qsizetype>(data->size()));
            }
            emulator->cancelAutoType();
            std::string loadError;
            const bool ok = emulator->withMachine([&](tuxape::Cpc& cpc) {
                return tuxape::loadSnapshot(cpc, {reinterpret_cast<const uint8_t*>(bytes.constData()),
                                                  static_cast<size_t>(bytes.size())}, &loadError);
            });
            if (!ok)
                return errorResult(QStringLiteral("Cannot load %1: %2").arg(libraryDisplayPath(entry),
                                                                           QString::fromStdString(loadError)));
            if (entry.member.isEmpty()) {
                window_->snapshotPath_ = entry.path;
                window_->snapshotFolder_ = QFileInfo(entry.path).absolutePath();
                if (window_->updateSnapshotAction_)
                    window_->updateSnapshotAction_->setEnabled(true);
            }
            result.insert(QStringLiteral("loaded"), true);
            result.insert(QStringLiteral("path"), entry.member.isEmpty() ? entry.path : libraryDisplayPath(entry));
            return textResult(result);
        }
        if (entry.kind == LibraryEntry::Cartridge) {
            QByteArray bytes;
            QString target = entry.path;
            if (entry.member.isEmpty()) {
                const auto data = tuxape::readFile(entry.path.toStdString());
                if (!data)
                    return errorResult(QStringLiteral("Cannot read %1").arg(QDir::toNativeSeparators(entry.path)));
                bytes = QByteArray(reinterpret_cast<const char*>(data->data()), static_cast<qsizetype>(data->size()));
            } else {
                const auto data = libraryData(entry);
                if (!data)
                    return errorResult(QStringLiteral("Cannot read %1").arg(libraryDisplayPath(entry)));
                bytes = QByteArray(reinterpret_cast<const char*>(data->data()), static_cast<qsizetype>(data->size()));
                const QString folder = QFileInfo(Settings::file()).absolutePath() + QStringLiteral("/Cartridge");
                const QString file = folder + '/' + QFileInfo(entry.member).fileName();
                QDir().mkpath(folder);
                if (!tuxape::writeFile(file.toStdString(), *data))
                    return errorResult(QStringLiteral("Cannot write %1").arg(QDir::toNativeSeparators(file)));
                target = file;
            }
            if (!tuxape::Cartridge::parseCpr({reinterpret_cast<const uint8_t*>(bytes.constData()), static_cast<size_t>(bytes.size())}))
                return errorResult(QStringLiteral("%1 is not a cartridge image").arg(libraryDisplayPath(entry)));
            const QString insertError = window_->insertCartridgeFileImpl(target, false);
            if (!insertError.isEmpty())
                return errorResult(insertError);
            result.insert(QStringLiteral("inserted"), true);
            result.insert(QStringLiteral("path"), target);
            return textResult(result);
        }
        // Session: TuxAPE's own or WinAPE's.
        QByteArray bytes;
        if (entry.member.isEmpty()) {
            const auto data = tuxape::readFile(entry.path.toStdString());
            if (!data)
                return errorResult(QStringLiteral("Cannot read %1").arg(QDir::toNativeSeparators(entry.path)));
            bytes = QByteArray(reinterpret_cast<const char*>(data->data()), static_cast<qsizetype>(data->size()));
        } else {
            const auto data = libraryData(entry);
            if (!data)
                return errorResult(QStringLiteral("Cannot read %1").arg(libraryDisplayPath(entry)));
            bytes = QByteArray(reinterpret_cast<const char*>(data->data()), static_cast<qsizetype>(data->size()));
        }
        if (emulator->playingSession())
            return errorResult(QStringLiteral("A session is already playing"));
        if (emulator->recordingSession())
            return errorResult(QStringLiteral("Stop the session recording first (session_record_stop)"));
        const std::span<const uint8_t> span{reinterpret_cast<const uint8_t*>(bytes.constData()), static_cast<size_t>(bytes.size())};
        const QString display = entry.member.isEmpty() ? entry.path : libraryDisplayPath(entry);
        if (tuxape::WinApeSession::isOne(span)) {
            const auto win = tuxape::WinApeSession::parse(span);
            if (!win)
                return errorResult(QStringLiteral("%1 is not a valid WinAPE session").arg(display));
            QStringList missing;
            const QString error = window_->playWinApeSessionImpl(*win, display, QFileInfo(entry.path).absolutePath(), &missing, false);
            if (!error.isEmpty())
                return errorResult(error);
            if (window_->playSessionAction_)
                window_->playSessionAction_->setChecked(true);
            if (window_->recordSessionAction_)
                window_->recordSessionAction_->setChecked(false);
            window_->updateDebugActions();
            QJsonArray missingArray;
            for (const QString& item : missing)
                missingArray.append(item);
            result.insert(QStringLiteral("playing"), true);
            result.insert(QStringLiteral("format"), QStringLiteral("winape"));
            result.insert(QStringLiteral("frames"), static_cast<int>(win->frames));
            result.insert(QStringLiteral("missing"), missingArray);
            return textResult(result);
        }
        const auto session = tuxape::Session::parse(span);
        if (!session)
            return errorResult(QStringLiteral("%1 is not a TuxAPE/MacAPE session file").arg(display));
        QString playError;
        if (!emulator->playSession(*session, &playError))
            return errorResult(QStringLiteral("Cannot play %1: %2").arg(display, playError));
        if (window_->playSessionAction_)
            window_->playSessionAction_->setChecked(true);
        if (window_->recordSessionAction_)
            window_->recordSessionAction_->setChecked(false);
        window_->updateDebugActions();
        const auto [at, total] = emulator->playbackPosition();
        result.insert(QStringLiteral("playing"), true);
        result.insert(QStringLiteral("format"), QStringLiteral("tuxape"));
        result.insert(QStringLiteral("position"), static_cast<int>(at));
        result.insert(QStringLiteral("frames"), static_cast<int>(total));
        return textResult(result);
    }

    // ---- recordings, screenshots and thumbnails ----
    if (name == QLatin1String("recording_start")) {
        found = true;
        const QString kind = args.str("kind").trimmed().toLower();
        if (kind != QLatin1String("wav") && kind != QLatin1String("ym") && kind != QLatin1String("avi"))
            return errorResult(QStringLiteral("Argument 'kind' must be wav, ym or avi"));
        if (emulator->recordingWav() || emulator->recordingYm() || emulator->recordingAvi())
            return errorResult(QStringLiteral("A recording is already running; stop it first (recording_stop)"));
        QString error;
        QString path = args.requireString("path", error);
        if (!error.isEmpty())
            return errorResult(error);
        path = path.trimmed();
        if (path.isEmpty())
            return errorResult(QStringLiteral("Argument 'path' must not be empty"));
        if (QFileInfo(path).suffix().isEmpty())
            path += (kind == QLatin1String("wav") ? QStringLiteral(".wav")
                     : kind == QLatin1String("ym") ? QStringLiteral(".ym")
                                                    : QStringLiteral(".avi"));
        bool ok = false;
        if (kind == QLatin1String("wav"))
            ok = emulator->startWavRecording(path);
        else if (kind == QLatin1String("ym"))
            ok = emulator->startYmRecording(path);
        else
            ok = emulator->startAviRecording(path);
        if (!ok)
            return errorResult(QStringLiteral("Cannot write %1").arg(QDir::toNativeSeparators(path)));
        recordingPaths_.insert(kind, path);
        if (window_->recordWavAction_)
            window_->recordWavAction_->setChecked(emulator->recordingWav());
        if (window_->recordYmAction_)
            window_->recordYmAction_->setChecked(emulator->recordingYm());
        if (window_->recordAviAction_)
            window_->recordAviAction_->setChecked(emulator->recordingAvi());
        QJsonObject o;
        o.insert(QStringLiteral("kind"), kind);
        o.insert(QStringLiteral("path"), path);
        o.insert(QStringLiteral("recording"), true);
        o.insert(QStringLiteral("wav"), emulator->recordingWav());
        o.insert(QStringLiteral("ym"), emulator->recordingYm());
        o.insert(QStringLiteral("avi"), emulator->recordingAvi());
        return textResult(o);
    }
    if (name == QLatin1String("recording_stop")) {
        found = true;
        QStringList wanted;
        if (args.has("kind")) {
            const QString kind = args.str("kind").trimmed().toLower();
            if (kind != QLatin1String("wav") && kind != QLatin1String("ym") && kind != QLatin1String("avi"))
                return errorResult(QStringLiteral("Argument 'kind' must be wav, ym or avi"));
            wanted << kind;
        } else {
            if (emulator->recordingWav()) wanted << QStringLiteral("wav");
            if (emulator->recordingYm()) wanted << QStringLiteral("ym");
            if (emulator->recordingAvi()) wanted << QStringLiteral("avi");
        }
        if (wanted.isEmpty())
            return errorResult(QStringLiteral("No recording is running"));
        QJsonArray stopped;
        QJsonObject paths;
        QString error;
        for (const QString& kind : wanted) {
            const bool active = kind == QLatin1String("wav") ? emulator->recordingWav()
                                 : kind == QLatin1String("ym") ? emulator->recordingYm()
                                                               : emulator->recordingAvi();
            if (!active) {
                error = QStringLiteral("No %1 recording is running").arg(kind);
                break;
            }
            const QString path = recordingPaths_.take(kind);
            if (kind == QLatin1String("wav")) {
                emulator->stopWavRecording();
            } else if (kind == QLatin1String("ym")) {
                if (!emulator->stopYmRecording()) {
                    error = QStringLiteral("The YM file could not be written");
                    break;
                }
            } else {
                emulator->stopAviRecording();
            }
            stopped.append(kind);
            paths.insert(kind, path);
        }
        if (window_->recordWavAction_)
            window_->recordWavAction_->setChecked(emulator->recordingWav());
        if (window_->recordYmAction_)
            window_->recordYmAction_->setChecked(emulator->recordingYm());
        if (window_->recordAviAction_)
            window_->recordAviAction_->setChecked(emulator->recordingAvi());
        if (!error.isEmpty())
            return errorResult(error);
        QJsonObject o;
        o.insert(QStringLiteral("stopped"), stopped);
        o.insert(QStringLiteral("paths"), paths);
        o.insert(QStringLiteral("wav"), emulator->recordingWav());
        o.insert(QStringLiteral("ym"), emulator->recordingYm());
        o.insert(QStringLiteral("avi"), emulator->recordingAvi());
        return textResult(o);
    }
    if (name == QLatin1String("screenshot_save")) {
        found = true;
        QString error;
        QString path = args.requireString("path", error);
        if (!error.isEmpty())
            return errorResult(error);
        path = path.trimmed();
        if (path.isEmpty())
            return errorResult(QStringLiteral("Argument 'path' must not be empty"));
        if (QFileInfo(path).suffix().isEmpty())
            path += QStringLiteral(".png");
        const bool halfSize = args.has("half_size") ? args.boolean("half_size") : window_->settings_.screenshotHalfSize;
        const bool halfHeight = args.has("half_height") ? args.boolean("half_height") : window_->settings_.screenshotHalfHeight;
        const bool onFlyback = args.has("on_flyback") ? args.boolean("on_flyback") : window_->settings_.screenshotOnFlyback;
        const QImage screen = window_->screen_->screenshot();
        const QImage picture = onFlyback ? screen : emulator->frameInProgress().scaled(screen.size());
        if (picture.isNull())
            return errorResult(QStringLiteral("No picture is available yet"));
        ScreenshotDialog dialog(picture);
        dialog.setHalfSize(halfSize);
        dialog.setHalfHeight(halfHeight);
        const QImage result = dialog.result();
        if (!ScreenshotDialog::save(result, path))
            return errorResult(QStringLiteral("Cannot write %1").arg(QDir::toNativeSeparators(path)));
        window_->settings_.screenshotHalfSize = halfSize;
        window_->settings_.screenshotHalfHeight = halfHeight;
        window_->settings_.screenshotFolder = QFileInfo(path).absolutePath();
        if (!window_->settings_.save())
            return errorResult(QStringLiteral("Cannot save the settings to %1")
                                   .arg(QDir::toNativeSeparators(Settings::file())));
        QJsonObject o;
        o.insert(QStringLiteral("path"), path);
        o.insert(QStringLiteral("width"), result.width());
        o.insert(QStringLiteral("height"), result.height());
        o.insert(QStringLiteral("bytes"), static_cast<int>(QFileInfo(path).size()));
        o.insert(QStringLiteral("half_size"), halfSize);
        o.insert(QStringLiteral("half_height"), halfHeight);
        o.insert(QStringLiteral("on_flyback"), onFlyback);
        return textResult(o);
    }
    if (name == QLatin1String("thumbnail_save")) {
        found = true;
        const QString mode = args.str("mode", QStringLiteral("replace")).trimmed().toLower();
        if (mode != QLatin1String("replace") && mode != QLatin1String("add"))
            return errorResult(QStringLiteral("Argument 'mode' must be replace or add"));
        const QImage picture = window_->screen_->shownPicture();
        if (picture.isNull())
            return errorResult(QStringLiteral("No picture is available yet"));
        const QString program = window_->programInMachine();
        if (program.isEmpty())
            return errorResult(QStringLiteral("There is no disc, tape or cartridge in the machine to give a thumbnail to"));
        const LibraryEntry entry = libraryEntryIn(program, libraryFoldersOrDefault(window_->settings_.libraryFolders));
        QJsonObject o;
        o.insert(QStringLiteral("title"), entry.title);
        o.insert(QStringLiteral("program"), program);
        o.insert(QStringLiteral("entry"), libraryEntryJson(entry));
        o.insert(QStringLiteral("mode"), mode);
        if (mode == QLatin1String("add")) {
            QString error;
            const QString file = addLibraryScreenshot(entry, picture, &error);
            if (!error.isEmpty() || file.isEmpty())
                return errorResult(error.isEmpty() ? QStringLiteral("Cannot write the screenshot") : error);
            o.insert(QStringLiteral("path"), file);
            o.insert(QStringLiteral("added"), true);
            return textResult(o);
        }
        const QString current = libraryThumbnail(entry);
        const QString error = setLibraryThumbnail(entry, picture);
        if (!error.isEmpty())
            return errorResult(error);
        o.insert(QStringLiteral("path"), libraryThumbnail(entry));
        o.insert(QStringLiteral("replaced"), !current.isEmpty());
        return textResult(o);
    }

    // ---- printer / DMP2000 ----
    const auto ensurePrinter = [&]() -> PrinterWindow* {
        if (!window_->printer_) {
            window_->printer_ = new PrinterWindow(emulator, window_);
            window_->placeWindow(window_->printer_, "Printer");
        }
        window_->printer_->setPaper(emulator->dmp2000Paper());
        window_->printer_->setImpression(window_->settings_.dmp2000Impression());
        return window_->printer_;
    };
    const auto feedPrinter = [&]() -> PrinterWindow* {
        PrinterWindow* printer = ensurePrinter();
        uint64_t now = 0;
        int printerNumber = 0;
        std::vector<tuxape::Dmp2000::Event> events = emulator->takeDmp2000Events(&now, &printerNumber);
        printer->feed(std::move(events), now);
        return printer;
    };
    const auto dmpStatus = [&]() -> QJsonObject {
        const Emulator::Dmp2000Lamps lamps = emulator->dmp2000Lamps();
        QJsonObject o;
        o.insert(QStringLiteral("present"), lamps.present);
        o.insert(QStringLiteral("online"), lamps.online);
        o.insert(QStringLiteral("paper_out"), lamps.paperOut);
        o.insert(QStringLiteral("printer_mode"), printerModeNameForExtra(window_->settings_.printerMode));
        o.insert(QStringLiteral("ds1"), window_->settings_.dmp2000Ds1);
        o.insert(QStringLiteral("ds2"), window_->settings_.dmp2000Ds2);
        o.insert(QStringLiteral("paper"), dmpPaperNameForExtra(window_->settings_.dmp2000Paper));
        o.insert(QStringLiteral("lever"), window_->settings_.dmp2000Lever);
        o.insert(QStringLiteral("impression"), window_->settings_.dmp2000Impression());
        const tuxape::Dmp2000::Paper paper = emulator->dmp2000Paper();
        QJsonObject sheetPaper;
        sheetPaper.insert(QStringLiteral("width_inches"), paper.width);
        sheetPaper.insert(QStringLiteral("length_inches"), paper.length);
        sheetPaper.insert(QStringLiteral("fan_fold"), paper.fanFold);
        o.insert(QStringLiteral("paper_size"), sheetPaper);
        int sheets = 0, struckSheets = 0, strikes = 0, characters = 0;
        QString text;
        if (window_->printer_) {
            PrinterWindow* printer = lamps.present ? feedPrinter() : window_->printer_;
            printer->setImpression(window_->settings_.dmp2000Impression());
            for (const PrintedSheet& sheet : printer->sheets()) {
                ++sheets;
                if (!sheet.strikes.empty())
                    ++struckSheets;
                strikes += static_cast<int>(sheet.strikes.size());
                characters += static_cast<int>(sheet.text.size());
            }
            text = printedText(printer);
        }
        o.insert(QStringLiteral("sheets"), sheets);
        o.insert(QStringLiteral("printed_sheets"), struckSheets);
        o.insert(QStringLiteral("strikes"), strikes);
        o.insert(QStringLiteral("characters"), characters);
        o.insert(QStringLiteral("text"), text);
        return o;
    };

    if (name == QLatin1String("printer_get_output")) {
        found = true;
        const QByteArray text = emulator->peekPrinterOutput();
        QJsonObject o;
        o.insert(QStringLiteral("mode"), printerModeNameForExtra(window_->settings_.printerMode));
        o.insert(QStringLiteral("text"), QString::fromLatin1(text));
        o.insert(QStringLiteral("base64"), QString::fromLatin1(text.toBase64()));
        o.insert(QStringLiteral("bytes"), static_cast<int>(text.size()));
        o.insert(QStringLiteral("pending"), !text.isEmpty());
        return textResult(o);
    }
    if (name == QLatin1String("printer_clear_output")) {
        found = true;
        const QByteArray cleared = emulator->clearPrinterOutput();
        QJsonObject o;
        o.insert(QStringLiteral("mode"), printerModeNameForExtra(window_->settings_.printerMode));
        o.insert(QStringLiteral("cleared"), static_cast<int>(cleared.size()));
        o.insert(QStringLiteral("text"), QString::fromLatin1(cleared));
        o.insert(QStringLiteral("bytes"), static_cast<int>(emulator->peekPrinterOutput().size()));
        return textResult(o);
    }
    if (name == QLatin1String("printer_set_mode")) {
        found = true;
        const QString modeText = args.str("mode").trimmed().toLower();
        int mode = 0;
        if (modeText == QLatin1String("disabled")) mode = Settings::PrinterDisabled;
        else if (modeText == QLatin1String("digiblaster")) mode = Settings::PrinterDigiblaster;
        else if (modeText == QLatin1String("dmp2000")) mode = Settings::PrinterHost;
        else if (modeText == QLatin1String("file")) mode = Settings::PrinterFile;
        else if (modeText == QLatin1String("assembler")) mode = Settings::PrinterAssembler;
        else return errorResult(QStringLiteral("Unknown printer mode '%1'").arg(modeText));
        QString file = window_->settings_.printerFile;
        if (mode == Settings::PrinterFile) {
            file = args.str("file").trimmed();
            if (file.isEmpty())
                return errorResult(QStringLiteral("Printer mode 'file' needs a non-empty 'file' path"));
        }
        if (mode == Settings::PrinterHost)
            emulator->setDmp2000(window_->settings_.dmp2000Switches(), window_->settings_.dmp2000PaperSize());
        if (!emulator->setPrinter(mode, file)) {
            return errorResult(mode == Settings::PrinterHost
                                   ? QStringLiteral("The DMP2000's typefaces were not found: DMP2000.ROM and DMP3160.ROM")
                                   : QStringLiteral("Cannot use the printer file %1").arg(QDir::toNativeSeparators(file)));
        }
        window_->settings_.printerMode = mode;
        if (mode == Settings::PrinterFile)
            window_->settings_.printerFile = file;
        const bool dmp = mode == Settings::PrinterHost && emulator->hasDmp2000();
        window_->updatePrinterWindow(dmp);
        if (window_->printer_)
            window_->printer_->setImpression(window_->settings_.dmp2000Impression());
        if (!window_->settings_.save())
            return errorResult(QStringLiteral("Cannot save the settings to %1")
                                   .arg(QDir::toNativeSeparators(Settings::file())));
        QJsonObject o;
        o.insert(QStringLiteral("mode"), modeText);
        o.insert(QStringLiteral("file"), mode == Settings::PrinterFile ? file : QString());
        o.insert(QStringLiteral("has_dmp2000"), emulator->hasDmp2000());
        QJsonArray changed;
        changed.append(QStringLiteral("printer_mode"));
        changed.append(QStringLiteral("printer_file"));
        o.insert(QStringLiteral("updated"), changed);
        return textResult(o);
    }
    if (name == QLatin1String("dmp2000_status")) {
        found = true;
        return textResult(dmpStatus());
    }
    if (name == QLatin1String("dmp2000_paper")) {
        found = true;
        Settings settings = window_->settings_;
        if (args.has("paper")) {
            const QString paper = args.str("paper").trimmed().toLower();
            if (paper == QLatin1String("a4")) settings.dmp2000Paper = Settings::Dmp2000A4;
            else if (paper == QLatin1String("fanfold11")) settings.dmp2000Paper = Settings::Dmp2000FanFold11;
            else if (paper == QLatin1String("fanfold12")) settings.dmp2000Paper = Settings::Dmp2000FanFold12;
            else return errorResult(QStringLiteral("Unknown paper '%1'").arg(paper));
        }
        if (args.has("lever"))
            settings.dmp2000Lever = std::clamp(args.integer("lever", settings.dmp2000Lever), 1, 5);
        if (args.has("ds1"))
            settings.dmp2000Ds1 = args.integer("ds1", settings.dmp2000Ds1) & 0xFF;
        if (args.has("ds2"))
            settings.dmp2000Ds2 = args.integer("ds2", settings.dmp2000Ds2) & 0x3FF;
        const Settings old = window_->settings_;
        emulator->setDmp2000(settings.dmp2000Switches(), settings.dmp2000PaperSize());
        if (settings.printerMode == Settings::PrinterHost && emulator->hasDmp2000()) {
            if (!emulator->setPrinter(Settings::PrinterHost, settings.printerFile)) {
                emulator->setDmp2000(old.dmp2000Switches(), old.dmp2000PaperSize());
                return errorResult(QStringLiteral("The DMP2000's typefaces were not found"));
            }
        }
        window_->settings_ = settings;
        if (!window_->settings_.save())
            return errorResult(QStringLiteral("Cannot save the settings to %1")
                                   .arg(QDir::toNativeSeparators(Settings::file())));
        if (window_->printer_) {
            window_->printer_->setPaper(emulator->dmp2000Paper());
            window_->printer_->setImpression(settings.dmp2000Impression());
        } else if (settings.printerMode == Settings::PrinterHost && emulator->hasDmp2000()) {
            ensurePrinter();
        }
        return textResult(dmpStatus());
    }
    if (name == QLatin1String("printer_export_pdf")) {
        found = true;
        QString error;
        QString path = args.requireString("path", error);
        if (!error.isEmpty())
            return errorResult(error);
        path = path.trimmed();
        if (path.isEmpty())
            return errorResult(QStringLiteral("Argument 'path' must not be empty"));
        if (QFileInfo(path).suffix().isEmpty())
            path += QStringLiteral(".pdf");
        if (!emulator->hasDmp2000())
            return errorResult(QStringLiteral("No DMP2000 printer is fitted"));
        const int dpi = std::clamp(args.integer("dots_per_inch", 600), 72, 1200);
        PrinterWindow* printer = feedPrinter();
        int pages = 0;
        for (const PrintedSheet& sheet : printer->sheets())
            if (!sheet.strikes.empty())
                ++pages;
        if (pages == 0)
            return errorResult(QStringLiteral("Nothing has been printed yet"));
        if (!printer->writePdf(path, dpi))
            return errorResult(QStringLiteral("Cannot write %1").arg(QDir::toNativeSeparators(path)));
        QJsonObject o;
        o.insert(QStringLiteral("path"), path);
        o.insert(QStringLiteral("bytes"), static_cast<int>(QFileInfo(path).size()));
        o.insert(QStringLiteral("pages"), pages);
        o.insert(QStringLiteral("dots_per_inch"), dpi);
        return textResult(o);
    }
    if (name == QLatin1String("dmp2000_button")) {
        found = true;
        const QString button = args.str("button").trimmed().toLower();
        const Emulator::Dmp2000Lamps lamps = emulator->dmp2000Lamps();
        if (!lamps.present)
            return errorResult(QStringLiteral("No DMP2000 printer is fitted"));
        if (button == QLatin1String("online")) {
            const bool online = args.has("online") ? args.boolean("online") : !lamps.online;
            emulator->setDmp2000Online(online);
        } else if (button == QLatin1String("line_feed")) {
            emulator->dmp2000LineFeed();
        } else if (button == QLatin1String("form_feed")) {
            emulator->dmp2000FormFeed();
        } else if (button == QLatin1String("load_paper")) {
            emulator->dmp2000LoadPaper();
        } else {
            return errorResult(QStringLiteral("Unknown button '%1'").arg(button));
        }
        feedPrinter();
        QJsonObject o = dmpStatus();
        o.insert(QStringLiteral("button"), button);
        return textResult(o);
    }
    return {};
}
