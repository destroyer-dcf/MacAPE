#include "mcpserver.h"

#include <utility>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>

#include "discmanager.h"
#include "emulator.h"
#include "mainwindow.h"
#include "mcputil.h"
#include "tapedialog.h"

#include "core/cpc.h"
#include "core/disc.h"
#include "core/discfiles.h"
#include "core/files.h"
#include "core/session.h"
#include "core/snapshot.h"
#include "core/tape.h"
#include "core/winape_session.h"

namespace {

using namespace mcputil;

const tuxape::DiscFile* findDiscFile(const std::vector<tuxape::DiscFile>& files, const QString& name, int user)
{
    for (const tuxape::DiscFile& file : files) {
        if (file.user == user && QString::fromStdString(file.name).compare(name.trimmed(), Qt::CaseInsensitive) == 0)
            return &file;
    }
    return nullptr;
}

QJsonObject discFileJson(const tuxape::DiscFile& file)
{
    QJsonObject o;
    o.insert(QStringLiteral("name"), QString::fromStdString(file.name));
    o.insert(QStringLiteral("user"), file.user);
    o.insert(QStringLiteral("size"), file.size);
    o.insert(QStringLiteral("read_only"), file.readOnly);
    o.insert(QStringLiteral("system"), file.system);
    return o;
}

}  // namespace

QJsonObject McpServer::runMediaTool(const QString& name, const QJsonObject& raw, bool& found)
{
    Args args{raw};
    Emulator* emulator = window_->emulator_;
    DiscManager* discs = window_->discs_;

    const auto tapeState = [&] {
        QJsonObject o;
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            const tuxape::TapeDeck& deck = cpc.tape();
            o.insert(QStringLiteral("loaded"), deck.loaded());
            o.insert(QStringLiteral("playing"), deck.playing());
            o.insert(QStringLiteral("recording"), deck.recording());
            o.insert(QStringLiteral("motor"), deck.motor());
            o.insert(QStringLiteral("at_end"), deck.atEnd());
            o.insert(QStringLiteral("block"), static_cast<int>(deck.block()));
            o.insert(QStringLiteral("block_count"), static_cast<int>(deck.loaded() ? deck.tape().blocks().size() : 0));
            o.insert(QStringLiteral("pulse_count"), static_cast<int>(deck.loaded() ? deck.tape().pulses().size() : 0));
        });
        o.insert(QStringLiteral("path"), window_->tapePath_);
        o.insert(QStringLiteral("recording_path"), window_->tapeRecording_);
        return o;
    };

    const auto driveFor = [&](int& drive) -> QString {
        QString error;
        drive = driveArg(args, error);
        if (drive < 0)
            return error;
        if (drive >= discs->drives())
            return QStringLiteral("Drive %1 is not enabled. Only drives A: and B: exist unless Four Drives is on.")
                .arg(QChar('A' + drive));
        return {};
    };

    const auto discChanged = [&] {
        emit discs->changed();
        window_->updateDiscActions();
    };

    // ---- discs ----
    if (name == QLatin1String("disc_list")) {
        found = true;
        QJsonArray list;
        for (int d = 0; d < discs->drives(); ++d)
            list.append(driveJson(*discs, d));
        QJsonObject o;
        o.insert(QStringLiteral("drives"), list);
        o.insert(QStringLiteral("four_drives"), discs->fourDrives());
        return textResult(o);
    }
    if (name == QLatin1String("disc_insert")) {
        found = true;
        int drive = -1;
        if (const QString error = driveFor(drive); !error.isEmpty())
            return errorResult(error);
        QString error;
        const QString path = args.requireString("path", error);
        if (!error.isEmpty())
            return errorResult(error);
        if (path.trimmed().isEmpty())
            return errorResult(QStringLiteral("Argument 'path' must not be empty"));
        const QString opened = discs->insert(drive, path);
        if (!opened.isEmpty())
            return errorResult(opened);
        window_->lastProgram_ = path;
        discChanged();
        QJsonObject o = driveJson(*discs, drive);
        o.insert(QStringLiteral("drives"), QJsonArray{driveJson(*discs, 0), driveJson(*discs, 1)});
        return textResult(o);
    }
    if (name == QLatin1String("disc_eject")) {
        found = true;
        int drive = -1;
        if (const QString error = driveFor(drive); !error.isEmpty())
            return errorResult(error);
        if (!discs->info(drive).present)
            return errorResult(QStringLiteral("There is no disc in drive %1").arg(QChar('A' + drive)));
        discs->remove(drive);
        window_->updateDiscActions();
        QJsonObject o = driveJson(*discs, drive);
        return textResult(o);
    }
    if (name == QLatin1String("disc_save")) {
        found = true;
        int drive = -1;
        if (const QString error = driveFor(drive); !error.isEmpty())
            return errorResult(error);
        const DiscManager::Info before = discs->info(drive);
        if (!before.present)
            return errorResult(QStringLiteral("There is no disc in drive %1").arg(QChar('A' + drive)));
        if (before.readOnly)
            return errorResult(QStringLiteral("The disc in drive %1 comes from a read-only file and cannot be saved")
                                   .arg(QChar('A' + drive)));
        const QString error = discs->save(drive);
        if (!error.isEmpty())
            return errorResult(error);
        QJsonObject o = driveJson(*discs, drive);
        o.insert(QStringLiteral("saved"), true);
        return textResult(o);
    }
    if (name == QLatin1String("disc_new_blank")) {
        found = true;
        int drive = -1;
        if (const QString error = driveFor(drive); !error.isEmpty())
            return errorResult(error);
        QString path;
        QString error;
        path = args.requireString("path", error);
        if (!error.isEmpty())
            return errorResult(error);
        if (path.trimmed().isEmpty())
            return errorResult(QStringLiteral("Argument 'path' must not be empty"));
        if (QFileInfo(path).suffix().isEmpty())
            path += QStringLiteral(".dsk");
        QString formatError;
        const tuxape::DiscFormat* format = findFormat(args.str("format"), formatError);
        if (!format)
            return errorResult(formatError);
        const QString created = discs->createBlank(drive, path, *format);
        if (!created.isEmpty())
            return errorResult(created);
        window_->lastProgram_ = path;
        discChanged();
        QJsonObject o = driveJson(*discs, drive);
        o.insert(QStringLiteral("format"), QString::fromLatin1(format->name));
        return textResult(o);
    }
    if (name == QLatin1String("disc_format")) {
        found = true;
        int drive = -1;
        if (const QString error = driveFor(drive); !error.isEmpty())
            return errorResult(error);
        const DiscManager::Info info = discs->info(drive);
        if (!info.present)
            return errorResult(QStringLiteral("There is no disc in drive %1").arg(QChar('A' + drive)));
        QString formatError;
        const tuxape::DiscFormat* format = findFormat(args.str("format"), formatError);
        if (!format)
            return errorResult(formatError);
        bool writable = false;
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            const tuxape::Disc* disc = cpc.fdc().drive(drive).disc.get();
            writable = disc && !disc->writeProtected;
        });
        if (!writable)
            return errorResult(QStringLiteral("The disc in drive %1 is write-protected").arg(QChar('A' + drive)));
        discs->format(drive, *format, args.boolean("clear_unused", true));
        QJsonObject o = driveJson(*discs, drive);
        o.insert(QStringLiteral("format"), QString::fromLatin1(format->name));
        return textResult(o);
    }
    if (name == QLatin1String("disc_flip")) {
        found = true;
        int drive = -1;
        if (const QString error = driveFor(drive); !error.isEmpty())
            return errorResult(error);
        discs->flip(drive);
        window_->updateDiscActions();
        return textResult(driveJson(*discs, drive));
    }
    if (name == QLatin1String("disc_swap")) {
        found = true;
        discs->swap();
        window_->updateDiscActions();
        QJsonArray list;
        for (int d = 0; d < discs->drives(); ++d)
            list.append(driveJson(*discs, d));
        QJsonObject o;
        o.insert(QStringLiteral("drives"), list);
        return textResult(o);
    }
    if (name == QLatin1String("disc_files_list")) {
        found = true;
        int drive = -1;
        if (const QString error = driveFor(drive); !error.isEmpty())
            return errorResult(error);
        if (!discs->info(drive).present)
            return errorResult(QStringLiteral("There is no disc in drive %1").arg(QChar('A' + drive)));
        QString error;
        QJsonObject o;
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            tuxape::Disc* disc = cpc.fdc().drive(drive).disc.get();
            if (!disc) {
                error = QStringLiteral("There is no disc in drive %1").arg(QChar('A' + drive));
                return;
            }
            tuxape::DiscFiles files(*disc);
            if (!files.valid()) {
                error = QStringLiteral("The disc in drive %1 is not in a CP/M format MacAPE can read")
                            .arg(QChar('A' + drive));
                return;
            }
            QJsonArray list;
            for (const tuxape::DiscFile& file : files.list())
                list.append(discFileJson(file));
            o.insert(QStringLiteral("files"), list);
            o.insert(QStringLiteral("free_bytes"), files.freeBytes());
            o.insert(QStringLiteral("format"), QString::fromLatin1(files.format()->name));
        });
        if (!error.isEmpty())
            return errorResult(error);
        o.insert(QStringLiteral("drive"), QString::fromLatin1(QByteArray(1, static_cast<char>('A' + drive))));
        return textResult(o);
    }
    if (name == QLatin1String("disc_file_read")) {
        found = true;
        int drive = -1;
        if (const QString error = driveFor(drive); !error.isEmpty())
            return errorResult(error);
        QString error;
        const QString fileName = args.requireString("name", error);
        if (!error.isEmpty())
            return errorResult(error);
        const int user = args.integer("user", 0);
        if (user < 0 || user > 15)
            return errorResult(QStringLiteral("Argument 'user' must be 0 to 15"));
        QJsonObject o;
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            tuxape::Disc* disc = cpc.fdc().drive(drive).disc.get();
            if (!disc) {
                error = QStringLiteral("There is no disc in drive %1").arg(QChar('A' + drive));
                return;
            }
            tuxape::DiscFiles files(*disc);
            if (!files.valid()) {
                error = QStringLiteral("The disc in drive %1 is not in a CP/M format MacAPE can read")
                            .arg(QChar('A' + drive));
                return;
            }
            const std::vector<tuxape::DiscFile> list = files.list();
            const tuxape::DiscFile* file = findDiscFile(list, fileName, user);
            if (!file) {
                error = QStringLiteral("File not found: %1").arg(fileName);
                return;
            }
            const auto bytes = files.read(*file);
            if (!bytes) {
                error = QStringLiteral("Cannot read %1").arg(fileName);
                return;
            }
            size_t length = bytes->size();
            const bool raw = args.boolean("raw", false);
            const int recordBytes = static_cast<int>(length);
            // CP/M pads the last record with 0x1A; leave that out unless
            // the caller wants the whole records.
            if (!raw)
                while (length > 0 && (*bytes)[length - 1] == 0x1A)
                    --length;
            const QByteArray data(reinterpret_cast<const char*>(bytes->data()), static_cast<qsizetype>(length));
            o.insert(QStringLiteral("name"), QString::fromStdString(file->name));
            o.insert(QStringLiteral("user"), file->user);
            o.insert(QStringLiteral("size"), file->size);
            o.insert(QStringLiteral("length"), static_cast<int>(length));
            o.insert(QStringLiteral("record_bytes"), recordBytes);
            o.insert(QStringLiteral("raw"), raw);
            o.insert(QStringLiteral("base64"), QString::fromLatin1(data.toBase64()));
            bool printable = true;
            for (const char c : data) {
                const unsigned char u = static_cast<unsigned char>(c);
                if (u != 9 && u != 10 && u != 13 && (u < 32 || u == 127)) {
                    printable = false;
                    break;
                }
            }
            if (printable)
                o.insert(QStringLiteral("text"), QString::fromLatin1(data));
        });
        if (!error.isEmpty())
            return errorResult(error);
        return textResult(o);
    }
    if (name == QLatin1String("disc_file_write")) {
        found = true;
        int drive = -1;
        if (const QString error = driveFor(drive); !error.isEmpty())
            return errorResult(error);
        QString error;
        const QString fileName = args.requireString("name", error);
        if (!error.isEmpty())
            return errorResult(error);
        QByteArray data;
        if (!bytesFromArgs(args, data, error))
            return errorResult(error);
        const int user = args.integer("user", 0);
        if (user < 0 || user > 15)
            return errorResult(QStringLiteral("Argument 'user' must be 0 to 15"));
        bool written = false;
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            tuxape::Disc* disc = cpc.fdc().drive(drive).disc.get();
            if (!disc) {
                error = QStringLiteral("There is no disc in drive %1").arg(QChar('A' + drive));
                return;
            }
            if (disc->writeProtected) {
                error = QStringLiteral("The disc in drive %1 is write-protected").arg(QChar('A' + drive));
                return;
            }
            tuxape::DiscFiles files(*disc);
            if (!files.valid()) {
                error = QStringLiteral("The disc in drive %1 is not in a CP/M format MacAPE can read")
                            .arg(QChar('A' + drive));
                return;
            }
            const auto nameOpt = tuxape::DiscFiles::directoryName(fileName.toStdString());
            if (!nameOpt) {
                error = QStringLiteral("Invalid CP/M file name: %1").arg(fileName);
                return;
            }
            written = files.write(*nameOpt, {reinterpret_cast<const uint8_t*>(data.constData()),
                                             static_cast<size_t>(data.size())},
                                  user);
            if (!written) {
                error = QStringLiteral("Cannot write %1: bad name, no room or invalid user").arg(fileName);
                return;
            }
            disc->modified = true;
        });
        if (!error.isEmpty())
            return errorResult(error);
        if (written)
            discChanged();
        QJsonObject o;
        o.insert(QStringLiteral("name"), fileName.toUpper());
        o.insert(QStringLiteral("bytes"), static_cast<int>(data.size()));
        o.insert(QStringLiteral("written"), true);
        o.insert(QStringLiteral("drive"), driveJson(*discs, drive));
        return textResult(o);
    }
    if (name == QLatin1String("disc_file_remove") || name == QLatin1String("disc_file_rename") ||
        name == QLatin1String("disc_file_set_attributes")) {
        found = true;
        int drive = -1;
        if (const QString error = driveFor(drive); !error.isEmpty())
            return errorResult(error);
        QString error;
        const QString fileName = args.requireString("name", error);
        if (!error.isEmpty())
            return errorResult(error);
        const int user = args.integer("user", 0);
        if (user < 0 || user > 15)
            return errorResult(QStringLiteral("Argument 'user' must be 0 to 15"));
        bool changed = false;
        QString resultName = fileName;
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            tuxape::Disc* disc = cpc.fdc().drive(drive).disc.get();
            if (!disc) {
                error = QStringLiteral("There is no disc in drive %1").arg(QChar('A' + drive));
                return;
            }
            if (disc->writeProtected) {
                error = QStringLiteral("The disc in drive %1 is write-protected").arg(QChar('A' + drive));
                return;
            }
            tuxape::DiscFiles files(*disc);
            if (!files.valid()) {
                error = QStringLiteral("The disc in drive %1 is not in a CP/M format MacAPE can read")
                            .arg(QChar('A' + drive));
                return;
            }
            const std::vector<tuxape::DiscFile> list = files.list();
            const tuxape::DiscFile* file = findDiscFile(list, fileName, user);
            if (!file) {
                error = QStringLiteral("File not found: %1").arg(fileName);
                return;
            }
            const tuxape::DiscFile entry = *file;
            if (name == QLatin1String("disc_file_remove")) {
                changed = files.remove(entry);
                if (!changed)
                    error = QStringLiteral("Cannot remove %1").arg(fileName);
            } else if (name == QLatin1String("disc_file_rename")) {
                const QString newName = args.str("new_name");
                const auto valid = tuxape::DiscFiles::directoryName(newName.toStdString());
                if (!valid) {
                    error = QStringLiteral("Invalid CP/M file name: %1").arg(newName);
                    return;
                }
                changed = files.rename(entry, *valid);
                resultName = QString::fromStdString(*valid);
                if (!changed)
                    error = QStringLiteral("Cannot rename %1").arg(fileName);
            } else {
                const bool readOnly = args.has("read_only") ? args.boolean("read_only") : entry.readOnly;
                const bool system = args.has("system") ? args.boolean("system") : entry.system;
                changed = files.setAttributes(entry, readOnly, system);
                if (!changed)
                    error = QStringLiteral("Cannot change attributes of %1").arg(fileName);
            }
            if (changed)
                disc->modified = true;
        });
        if (!error.isEmpty())
            return errorResult(error);
        if (changed)
            discChanged();
        QJsonObject o;
        o.insert(QStringLiteral("changed"), changed);
        o.insert(QStringLiteral("name"), resultName);
        o.insert(QStringLiteral("drive"), driveJson(*discs, drive));
        return textResult(o);
    }

    // ---- tape ----
    if (name == QLatin1String("tape_status")) {
        found = true;
        return textResult(tapeState());
    }
    if (name == QLatin1String("tape_insert")) {
        found = true;
        if (!window_->tapeRecording_.isEmpty())
            return errorResult(QStringLiteral("Stop the tape recording first"));
        QString error;
        const QString path = args.requireString("path", error);
        if (!error.isEmpty())
            return errorResult(error);
        if (path.trimmed().isEmpty())
            return errorResult(QStringLiteral("Argument 'path' must not be empty"));
        const auto bytes = tuxape::readFile(path.toStdString());
        if (!bytes)
            return errorResult(QStringLiteral("Cannot read %1").arg(path));
        auto tape = tuxape::Tape::parse(*bytes);
        if (!tape)
            return errorResult(QStringLiteral("%1 is not a tape image").arg(path));
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            cpc.tape().insert(std::move(*tape));
            cpc.tape().play(cpc.microseconds());
        });
        window_->tapePath_ = path;
        window_->lastProgram_ = path;
        if (window_->tapeDialog_)
            window_->tapeDialog_->setTape(window_->tapePath_);
        window_->updateTapeActions();
        return textResult(tapeState());
    }
    if (name == QLatin1String("tape_eject")) {
        found = true;
        if (!window_->tapeRecording_.isEmpty())
            return errorResult(QStringLiteral("Stop the tape recording first"));
        emulator->withMachine([](tuxape::Cpc& cpc) { cpc.tape().eject(); });
        window_->tapePath_.clear();
        if (window_->tapeDialog_)
            window_->tapeDialog_->setTape(QString());
        window_->updateTapeActions();
        return textResult(tapeState());
    }
    if (name == QLatin1String("tape_control")) {
        found = true;
        const QString action = args.str("action").toLower();
        if (action != QLatin1String("play") && action != QLatin1String("stop") &&
            action != QLatin1String("rewind") && action != QLatin1String("seek_block"))
            return errorResult(QStringLiteral("Action must be play, stop, rewind or seek_block"));
        if (!window_->tapeRecording_.isEmpty() && action != QLatin1String("stop"))
            return errorResult(QStringLiteral("Stop the tape recording first"));
        if (!window_->tapeRecording_.isEmpty())
            return errorResult(QStringLiteral("Use tape_record_stop to finish the recording"));
        bool loaded = false;
        bool recording = false;
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            loaded = cpc.tape().loaded();
            recording = cpc.tape().recording();
        });
        if (action != QLatin1String("stop") && !loaded)
            return errorResult(QStringLiteral("No tape is loaded"));
        if (recording)
            return errorResult(QStringLiteral("The tape is recording"));
        if (action == QLatin1String("seek_block")) {
            if (!args.has("block"))
                return errorResult(QStringLiteral("seek_block needs 'block'"));
            const int block = args.integer("block", 0);
            if (block < 0)
                return errorResult(QStringLiteral("Argument 'block' must be 0 or more"));
            const size_t count = emulator->withMachine([](tuxape::Cpc& cpc) {
                return cpc.tape().tape().blocks().size();
            });
            if (static_cast<size_t>(block) > count)
                return errorResult(QStringLiteral("Block %1 is out of range; the tape has %2 blocks (0 to %2)")
                                       .arg(block).arg(count));
            emulator->withMachine([&](tuxape::Cpc& cpc) {
                cpc.tape().seekBlock(static_cast<size_t>(block), cpc.microseconds());
            });
        } else {
            emulator->withMachine([&](tuxape::Cpc& cpc) {
                if (action == QLatin1String("play"))
                    cpc.tape().play(cpc.microseconds());
                else if (action == QLatin1String("stop"))
                    cpc.tape().stop(cpc.microseconds());
                else
                    cpc.tape().rewind(cpc.microseconds());
            });
        }
        window_->updateTapeActions();
        return textResult(tapeState());
    }
    if (name == QLatin1String("tape_blocks")) {
        found = true;
        QJsonObject o;
        QJsonArray blocks;
        bool loaded = false;
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            loaded = cpc.tape().loaded();
            if (!loaded)
                return;
            const tuxape::Tape& tape = cpc.tape().tape();
            const auto& list = tape.blocks();
            for (size_t i = 0; i < list.size(); ++i) {
                QJsonObject b;
                b.insert(QStringLiteral("index"), static_cast<int>(i));
                b.insert(QStringLiteral("id"), static_cast<int>(list[i].id));
                b.insert(QStringLiteral("name"), QString::fromStdString(list[i].name));
                b.insert(QStringLiteral("first_pulse"), static_cast<int>(list[i].firstPulse));
                const size_t next = i + 1 < list.size() ? list[i + 1].firstPulse : tape.pulses().size();
                b.insert(QStringLiteral("pulses"), static_cast<int>(next - list[i].firstPulse));
                blocks.append(b);
            }
            o.insert(QStringLiteral("pulse_count"), static_cast<int>(tape.pulses().size()));
        });
        o.insert(QStringLiteral("loaded"), loaded);
        o.insert(QStringLiteral("blocks"), blocks);
        o.insert(QStringLiteral("path"), window_->tapePath_);
        return textResult(o);
    }
    if (name == QLatin1String("tape_record_start")) {
        found = true;
        if (!window_->tapeRecording_.isEmpty())
            return errorResult(QStringLiteral("Tape recording is already running"));
        QString error;
        const QString path = args.requireString("path", error);
        if (!error.isEmpty())
            return errorResult(error);
        if (path.trimmed().isEmpty())
            return errorResult(QStringLiteral("Argument 'path' must not be empty"));
        emulator->withMachine([](tuxape::Cpc& cpc) { cpc.tape().record(cpc.microseconds()); });
        window_->tapeRecording_ = path;
        if (window_->tapeDialog_)
            window_->tapeDialog_->setRecording(window_->tapeRecording_);
        window_->updateTapeActions();
        return textResult(tapeState());
    }
    if (name == QLatin1String("tape_record_stop")) {
        found = true;
        if (window_->tapeRecording_.isEmpty())
            return errorResult(QStringLiteral("No tape recording is running"));
        const QString path = std::exchange(window_->tapeRecording_, QString());
        const std::vector<uint32_t> recorded = emulator->withMachine([](tuxape::Cpc& cpc) {
            cpc.tape().stop(cpc.microseconds());
            return cpc.tape().takeRecording();
        });
        if (window_->tapeDialog_)
            window_->tapeDialog_->setRecording(QString());
        window_->updateTapeActions();
        const std::vector<uint8_t> file = tuxape::Tape::cdtFromRecording(recorded);
        if (file.empty())
            return errorResult(QStringLiteral("Nothing was written to the tape; no file was made"));
        if (!tuxape::writeFile(path.toStdString(), file))
            return errorResult(QStringLiteral("Cannot write %1").arg(path));
        bool inserted = false;
        if (args.boolean("insert", false)) {
            if (auto tape = tuxape::Tape::parse(file)) {
                emulator->withMachine([&](tuxape::Cpc& cpc) {
                    cpc.tape().insert(std::move(*tape));
                    cpc.tape().play(cpc.microseconds());
                });
                window_->tapePath_ = path;
                if (window_->tapeDialog_)
                    window_->tapeDialog_->setTape(window_->tapePath_);
                window_->updateTapeActions();
                inserted = true;
            }
        }
        QJsonObject o = tapeState();
        o.insert(QStringLiteral("path"), path);
        o.insert(QStringLiteral("bytes"), static_cast<int>(file.size()));
        o.insert(QStringLiteral("inserted"), inserted);
        return textResult(o);
    }

    // ---- snapshots ----
    if (name == QLatin1String("snapshot_save")) {
        found = true;
        QString error;
        const QString path = args.requireString("path", error);
        if (!error.isEmpty())
            return errorResult(error);
        if (path.trimmed().isEmpty())
            return errorResult(QStringLiteral("Argument 'path' must not be empty"));
        const std::vector<uint8_t> bytes = window_->snapshotBytes();
        if (!tuxape::writeFile(path.toStdString(), bytes))
            return errorResult(QStringLiteral("Cannot write %1").arg(path));
        window_->snapshotPath_ = path;
        window_->snapshotFolder_ = QFileInfo(path).absolutePath();
        if (window_->updateSnapshotAction_)
            window_->updateSnapshotAction_->setEnabled(true);
        QJsonObject o;
        o.insert(QStringLiteral("path"), path);
        o.insert(QStringLiteral("bytes"), static_cast<int>(bytes.size()));
        return textResult(o);
    }
    if (name == QLatin1String("snapshot_load")) {
        found = true;
        QString error;
        const QString path = args.requireString("path", error);
        if (!error.isEmpty())
            return errorResult(error);
        const auto bytes = tuxape::readFile(path.toStdString());
        if (!bytes)
            return errorResult(QStringLiteral("Cannot read %1").arg(path));
        emulator->cancelAutoType();
        std::string loadError;
        const bool ok = emulator->withMachine([&](tuxape::Cpc& cpc) {
            return tuxape::loadSnapshot(cpc, *bytes, &loadError);
        });
        if (!ok)
            return errorResult(QStringLiteral("Cannot load %1: %2").arg(path, QString::fromStdString(loadError)));
        window_->snapshotPath_ = path;
        window_->snapshotFolder_ = QFileInfo(path).absolutePath();
        if (window_->updateSnapshotAction_)
            window_->updateSnapshotAction_->setEnabled(true);
        QJsonObject o;
        o.insert(QStringLiteral("path"), path);
        o.insert(QStringLiteral("bytes"), static_cast<int>(bytes->size()));
        o.insert(QStringLiteral("loaded"), true);
        return textResult(o);
    }
    if (name == QLatin1String("snapshot_quick_save")) {
        found = true;
        const QString path = window_->quickStatePath();
        const std::vector<uint8_t> bytes = window_->snapshotBytes();
        QDir().mkpath(QFileInfo(path).absolutePath());
        if (!tuxape::writeFile(path.toStdString(), bytes))
            return errorResult(QStringLiteral("Cannot write %1").arg(path));
        QJsonObject o;
        o.insert(QStringLiteral("path"), path);
        o.insert(QStringLiteral("bytes"), static_cast<int>(bytes.size()));
        return textResult(o);
    }
    if (name == QLatin1String("snapshot_quick_load")) {
        found = true;
        const QString path = window_->quickStatePath();
        const auto bytes = tuxape::readFile(path.toStdString());
        if (!bytes)
            return errorResult(QStringLiteral("No saved state at %1").arg(path));
        emulator->cancelAutoType();
        std::string loadError;
        const bool ok = emulator->withMachine([&](tuxape::Cpc& cpc) {
            return tuxape::loadSnapshot(cpc, *bytes, &loadError);
        });
        if (!ok)
            return errorResult(QStringLiteral("Cannot load %1: %2").arg(path, QString::fromStdString(loadError)));
        QJsonObject o;
        o.insert(QStringLiteral("path"), path);
        o.insert(QStringLiteral("loaded"), true);
        return textResult(o);
    }

    // ---- sessions ----
    if (name == QLatin1String("session_record_start")) {
        found = true;
        if (emulator->recordingSession())
            return errorResult(QStringLiteral("Session recording is already running"));
        QString error;
        const QString path = args.requireString("path", error);
        if (!error.isEmpty())
            return errorResult(error);
        if (path.trimmed().isEmpty())
            return errorResult(QStringLiteral("Argument 'path' must not be empty"));
        emulator->startSessionRecording(args.boolean("from_cold_reset", false));
        sessionFile_ = path;
        window_->sessionPath_ = path;
        if (window_->recordSessionAction_)
            window_->recordSessionAction_->setChecked(true);
        if (window_->playSessionAction_)
            window_->playSessionAction_->setChecked(false);
        QJsonObject o;
        o.insert(QStringLiteral("recording"), true);
        o.insert(QStringLiteral("path"), path);
        o.insert(QStringLiteral("from_cold_reset"), args.boolean("from_cold_reset", false));
        return textResult(o);
    }
    if (name == QLatin1String("session_record_stop")) {
        found = true;
        if (!emulator->recordingSession())
            return errorResult(QStringLiteral("No session recording is running"));
        const QString path = sessionFile_.isEmpty() ? window_->sessionPath_ : sessionFile_;
        const tuxape::Session session = emulator->stopSessionRecording();
        if (window_->recordSessionAction_)
            window_->recordSessionAction_->setChecked(false);
        sessionFile_.clear();
        if (path.isEmpty())
            return errorResult(QStringLiteral("No session output path was given"));
        const std::vector<uint8_t> bytes = session.serialise();
        if (!tuxape::writeFile(path.toStdString(), bytes))
            return errorResult(QStringLiteral("Cannot write %1").arg(path));
        QJsonObject o;
        o.insert(QStringLiteral("path"), path);
        o.insert(QStringLiteral("bytes"), static_cast<int>(bytes.size()));
        o.insert(QStringLiteral("recording"), false);
        return textResult(o);
    }
    if (name == QLatin1String("session_play")) {
        found = true;
        if (emulator->playingSession())
            return errorResult(QStringLiteral("A session is already playing"));
        if (emulator->recordingSession())
            return errorResult(QStringLiteral("Stop the session recording first (session_record_stop)"));
        QString error;
        const QString path = args.requireString("path", error);
        if (!error.isEmpty())
            return errorResult(error);
        const auto bytes = tuxape::readFile(path.toStdString());
        if (!bytes)
            return errorResult(QStringLiteral("Cannot read %1").arg(path));
        const std::span<const uint8_t> data{bytes->data(), bytes->size()};
        if (tuxape::WinApeSession::isOne(data)) {
            const auto win = tuxape::WinApeSession::parse(data);
            if (!win)
                return errorResult(QStringLiteral("%1 is not a valid WinAPE session file").arg(path));
            QStringList missing;
            const QString playError = window_->playWinApeSessionImpl(*win, path, QFileInfo(path).absolutePath(),
                                                                     &missing, false);
            if (!playError.isEmpty())
                return errorResult(playError);
            if (window_->playSessionAction_)
                window_->playSessionAction_->setChecked(true);
            if (window_->recordSessionAction_)
                window_->recordSessionAction_->setChecked(false);
            window_->updateDebugActions();
            QJsonArray missingArray;
            for (const QString& item : missing)
                missingArray.append(item);
            const auto [at, total] = emulator->playbackPosition();
            QJsonObject o;
            o.insert(QStringLiteral("path"), path);
            o.insert(QStringLiteral("playing"), true);
            o.insert(QStringLiteral("format"), QStringLiteral("winape"));
            o.insert(QStringLiteral("position"), static_cast<int>(at));
            o.insert(QStringLiteral("frames"), static_cast<int>(total));
            o.insert(QStringLiteral("missing"), missingArray);
            return textResult(o);
        }
        const auto session = tuxape::Session::parse(data);
        if (!session)
            return errorResult(QStringLiteral("%1 is not a TuxAPE/MacAPE session file").arg(path));
        QString playError;
        const bool ok = emulator->playSession(*session, &playError);
        if (!ok)
            return errorResult(QStringLiteral("Cannot play %1: %2").arg(path, playError));
        if (window_->playSessionAction_)
            window_->playSessionAction_->setChecked(true);
        if (window_->recordSessionAction_)
            window_->recordSessionAction_->setChecked(false);
        const auto [at, total] = emulator->playbackPosition();
        QJsonObject o;
        o.insert(QStringLiteral("path"), path);
        o.insert(QStringLiteral("playing"), true);
        o.insert(QStringLiteral("format"), QStringLiteral("tuxape"));
        o.insert(QStringLiteral("position"), static_cast<int>(at));
        o.insert(QStringLiteral("frames"), static_cast<int>(total));
        return textResult(o);
    }
    if (name == QLatin1String("session_stop")) {
        found = true;
        emulator->stopPlayback();
        if (window_->playSessionAction_)
            window_->playSessionAction_->setChecked(false);
        QJsonObject o;
        o.insert(QStringLiteral("playing"), emulator->playingSession());
        return textResult(o);
    }
    if (name == QLatin1String("session_status")) {
        found = true;
        QJsonObject o;
        o.insert(QStringLiteral("recording"), emulator->recordingSession());
        o.insert(QStringLiteral("playing"), emulator->playingSession());
        o.insert(QStringLiteral("path"), sessionFile_.isEmpty() ? window_->sessionPath_ : sessionFile_);
        if (emulator->playingSession()) {
            const auto [at, total] = emulator->playbackPosition();
            o.insert(QStringLiteral("position"), static_cast<int>(at));
            o.insert(QStringLiteral("frames"), static_cast<int>(total));
        }
        return textResult(o);
    }
    return {};
}
