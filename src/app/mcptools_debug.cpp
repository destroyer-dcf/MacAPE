#include "mcpserver.h"

#include <algorithm>
#include <set>

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

#include "debuggerdialog.h"
#include "emulator.h"
#include "mainwindow.h"
#include "mcputil.h"

#include "core/cpc.h"
#include "core/disasm.h"
#include "core/files.h"
#include "core/keyboard.h"

namespace {

using namespace mcputil;

QJsonObject registersState(Emulator* emulator)
{
    QJsonObject o;
    emulator->withMachine([&](tuxape::Cpc& cpc) {
        const auto& z80 = cpc.cpu();
        const auto pair = [&](int high, int low) { return static_cast<int>(z80.reg[high] << 8 | z80.reg[low]); };
        o.insert(QStringLiteral("AF"), pair(z80.A, z80.F));
        o.insert(QStringLiteral("BC"), pair(z80.B, z80.C));
        o.insert(QStringLiteral("DE"), pair(z80.D, z80.E));
        o.insert(QStringLiteral("HL"), pair(z80.H, z80.L));
        o.insert(QStringLiteral("IX"), static_cast<int>(z80.ix));
        o.insert(QStringLiteral("IY"), static_cast<int>(z80.iy));
        o.insert(QStringLiteral("SP"), static_cast<int>(z80.sp));
        o.insert(QStringLiteral("PC"), static_cast<int>(z80.pc));
        o.insert(QStringLiteral("I"), static_cast<int>(z80.i));
        o.insert(QStringLiteral("R"), static_cast<int>(z80.r));
        o.insert(QStringLiteral("IM"), static_cast<int>(z80.im));
        o.insert(QStringLiteral("IFF1"), z80.iff1);
        o.insert(QStringLiteral("IFF2"), z80.iff2);
        o.insert(QStringLiteral("F"), static_cast<int>(z80.reg[z80.F]));
        const auto alt = [&](QString name, uint16_t value) {
            o.insert(name, static_cast<int>(value));
            o.insert(name + QStringLiteral("_hex"),
                     QStringLiteral("#%1").arg(value, 4, 16, QLatin1Char('0')).toUpper());
        };
        alt(QStringLiteral("AF'"), z80.af2);
        alt(QStringLiteral("BC'"), z80.bc2);
        alt(QStringLiteral("DE'"), z80.de2);
        alt(QStringLiteral("HL'"), z80.hl2);
    });
    return o;
}

QJsonArray breakpointsJson(Emulator* emulator)
{
    QJsonArray list;
    for (const uint16_t address : emulator->breakpoints()) {
        const Emulator::BreakProps props = emulator->breakProps(address);
        QJsonObject o;
        o.insert(QStringLiteral("address"), static_cast<int>(address));
        o.insert(QStringLiteral("condition"), QString::fromStdString(props.condition));
        o.insert(QStringLiteral("pass_count"), props.passCount);
        o.insert(QStringLiteral("count"), props.count);
        list.append(o);
    }
    return list;
}

QJsonArray memoryBreaksJson(Emulator* emulator)
{
    QJsonArray list;
    const auto breaks = emulator->memoryBreaks();
    for (size_t i = 0; i < breaks.size(); ++i) {
        const Emulator::MemoryBreak& b = breaks[i];
        QJsonObject o;
        o.insert(QStringLiteral("index"), static_cast<int>(i));
        o.insert(QStringLiteral("address"), static_cast<int>(b.address));
        o.insert(QStringLiteral("size"), b.size);
        o.insert(QStringLiteral("write"), b.write);
        o.insert(QStringLiteral("condition"), QString::fromStdString(b.props.condition));
        o.insert(QStringLiteral("pass_count"), b.props.passCount);
        o.insert(QStringLiteral("count"), b.props.count);
        list.append(o);
    }
    return list;
}

QJsonArray ioBreaksJson(Emulator* emulator)
{
    QJsonArray list;
    const auto breaks = emulator->ioBreaks();
    for (size_t i = 0; i < breaks.size(); ++i) {
        const Emulator::IoBreak& b = breaks[i];
        QJsonObject o;
        o.insert(QStringLiteral("index"), static_cast<int>(i));
        o.insert(QStringLiteral("description"), QString::fromStdString(b.description));
        o.insert(QStringLiteral("filter"), QString::fromStdString(b.filter));
        o.insert(QStringLiteral("port"), static_cast<int>(b.port));
        o.insert(QStringLiteral("mask"), static_cast<int>(b.mask));
        o.insert(QStringLiteral("input"), b.input);
        o.insert(QStringLiteral("output"), b.output);
        o.insert(QStringLiteral("condition"), QString::fromStdString(b.props.condition));
        o.insert(QStringLiteral("pass_count"), b.props.passCount);
        o.insert(QStringLiteral("count"), b.props.count);
        list.append(o);
    }
    return list;
}

}  // namespace

QJsonObject McpServer::runDebugTool(const QString& name, const QJsonObject& raw, bool& found)
{
    Args args{raw};
    Emulator* emulator = window_->emulator_;

    if (name == QLatin1String("registers_get")) {
        found = true;
        QJsonObject o = registersState(emulator);
        o.insert(QStringLiteral("paused"), emulator->isPaused());
        return textResult(o);
    }
    if (name == QLatin1String("register_set")) {
        found = true;
        if (!emulator->isPaused())
            return errorResult(QStringLiteral("Pause the machine before changing registers"));
        QString error;
        const QString rawName = args.requireString("name", error);
        if (!error.isEmpty())
            return errorResult(error);
        QString regName = rawName.trimmed().toUpper();
        if (regName == QLatin1String("AF2")) regName = QStringLiteral("AF'");
        if (regName == QLatin1String("BC2")) regName = QStringLiteral("BC'");
        if (regName == QLatin1String("DE2")) regName = QStringLiteral("DE'");
        if (regName == QLatin1String("HL2")) regName = QStringLiteral("HL'");
        uint32_t value = 0;
        bool ok = false;
        if (args.has("value")) {
            const QJsonValue v = args.value("value");
            if (v.isBool()) {
                value = v.toBool() ? 1 : 0;
                ok = true;
            } else {
                ok = parseUInt(v, value, 16);
            }
        }
        if (!ok)
            return errorResult(QStringLiteral("Argument 'value' is not a valid number"));
        const QStringList sixteenBit = {QStringLiteral("AF"), QStringLiteral("BC"), QStringLiteral("DE"),
                                        QStringLiteral("HL"), QStringLiteral("AF'"), QStringLiteral("BC'"),
                                        QStringLiteral("DE'"), QStringLiteral("HL'"), QStringLiteral("IX"),
                                        QStringLiteral("IY"), QStringLiteral("SP"), QStringLiteral("PC")};
        const QStringList eightBit = {QStringLiteral("I"), QStringLiteral("R"), QStringLiteral("F"),
                                      QStringLiteral("FLAGS")};
        const QStringList boolean = {QStringLiteral("IFF"), QStringLiteral("INTS"), QStringLiteral("INTERRUPTS")};
        if (sixteenBit.contains(regName) && value > 0xFFFF)
            return errorResult(QStringLiteral("Register %1 must be 0 to 65535").arg(regName));
        if (eightBit.contains(regName) && value > 0xFF)
            return errorResult(QStringLiteral("Register %1 must be 0 to 255").arg(regName));
        if (regName == QLatin1String("IM") && value > 2)
            return errorResult(QStringLiteral("Register IM must be 0, 1 or 2"));
        if (boolean.contains(regName) && value > 1)
            return errorResult(QStringLiteral("Register %1 must be true/false or 0/1").arg(regName));
        bool known = false;
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            auto& z80 = cpc.cpu();
            const auto pair = [&](int high, int low) {
                z80.reg[high] = static_cast<uint8_t>(value >> 8);
                z80.reg[low] = static_cast<uint8_t>(value);
            };
            const uint16_t word = static_cast<uint16_t>(value);
            if (regName == QLatin1String("AF")) { pair(z80.A, z80.F); known = true; }
            else if (regName == QLatin1String("BC")) { pair(z80.B, z80.C); known = true; }
            else if (regName == QLatin1String("DE")) { pair(z80.D, z80.E); known = true; }
            else if (regName == QLatin1String("HL")) { pair(z80.H, z80.L); known = true; }
            else if (regName == QLatin1String("AF'")) { z80.af2 = word; known = true; }
            else if (regName == QLatin1String("BC'")) { z80.bc2 = word; known = true; }
            else if (regName == QLatin1String("DE'")) { z80.de2 = word; known = true; }
            else if (regName == QLatin1String("HL'")) { z80.hl2 = word; known = true; }
            else if (regName == QLatin1String("IX")) { z80.ix = word; known = true; }
            else if (regName == QLatin1String("IY")) { z80.iy = word; known = true; }
            else if (regName == QLatin1String("SP")) { z80.sp = word; known = true; }
            else if (regName == QLatin1String("PC")) { z80.pc = word; known = true; }
            else if (regName == QLatin1String("I")) { z80.i = static_cast<uint8_t>(value); known = true; }
            else if (regName == QLatin1String("R")) { z80.r = static_cast<uint8_t>(value); known = true; }
            else if (regName == QLatin1String("IM") && value <= 2) { z80.im = static_cast<uint8_t>(value); known = true; }
            else if ((regName == QLatin1String("F") || regName == QLatin1String("FLAGS")) && value <= 0xFF) {
                z80.reg[z80.F] = static_cast<uint8_t>(value);
                known = true;
            } else if (regName == QLatin1String("IFF") || regName == QLatin1String("INTS") ||
                       regName == QLatin1String("INTERRUPTS")) {
                z80.iff1 = z80.iff2 = value != 0;
                known = true;
            }
        });
        if (!known)
            return errorResult(QStringLiteral("Unknown register '%1'").arg(rawName));
        if (window_->debugger_ && window_->debugger_->isVisible())
            window_->debugger_->refresh();
        return textResult(registersState(emulator));
    }
    if (name == QLatin1String("memory_read")) {
        found = true;
        uint32_t address = 0;
        QString error;
        if (!requireUInt(args, "address", address, error) || address > 0xFFFF)
            return errorResult(error.isEmpty() ? QStringLiteral("Address must be 0 to 65535") : error);
        if (!args.has("length"))
            return errorResult(QStringLiteral("Missing required argument 'length'"));
        const int length = args.integer("length", 0);
        if (length < 1 || length > 0x10000 || address + static_cast<uint32_t>(length) > 0x10000)
            return errorResult(QStringLiteral("Length must be 1 to 65536 and fit in the 64K address space"));
        const bool ram = args.boolean("ram", false);
        QByteArray bytes(static_cast<qsizetype>(length), '\0');
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            for (int i = 0; i < length; ++i) {
                const uint16_t a = static_cast<uint16_t>(address + static_cast<uint32_t>(i));
                bytes[i] = static_cast<char>(ram ? cpc.memory().readRam(a) : cpc.memory().read(a));
            }
        });
        QString ascii;
        ascii.reserve(length);
        for (const char c : bytes) {
            const unsigned char u = static_cast<unsigned char>(c);
            ascii.append(u >= 32 && u < 127 ? QChar(u) : QLatin1Char('.'));
        }
        QJsonObject o;
        o.insert(QStringLiteral("address"), static_cast<int>(address));
        o.insert(QStringLiteral("length"), length);
        o.insert(QStringLiteral("ram"), ram);
        o.insert(QStringLiteral("hex"), QString::fromLatin1(bytes.toHex()));
        o.insert(QStringLiteral("ascii"), ascii);
        return textResult(o);
    }
    if (name == QLatin1String("memory_write")) {
        found = true;
        uint32_t address = 0;
        QString error;
        if (!requireUInt(args, "address", address, error) || address > 0xFFFF)
            return errorResult(error.isEmpty() ? QStringLiteral("Address must be 0 to 65535") : error);
        QByteArray bytes;
        if (!bytesFromArgs(args, bytes, error))
            return errorResult(error);
        if (address + static_cast<uint32_t>(bytes.size()) > 0x10000)
            return errorResult(QStringLiteral("Data does not fit in the 64K address space from %1").arg(address));
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            for (qsizetype i = 0; i < bytes.size(); ++i)
                cpc.memory().write(static_cast<uint16_t>(address + static_cast<uint32_t>(i)),
                                   static_cast<uint8_t>(bytes[i]));
        });
        QJsonObject o;
        o.insert(QStringLiteral("address"), static_cast<int>(address));
        o.insert(QStringLiteral("length"), static_cast<int>(bytes.size()));
        o.insert(QStringLiteral("hex"), QString::fromLatin1(bytes.toHex()));
        return textResult(o);
    }
    if (name == QLatin1String("memory_disassemble")) {
        found = true;
        uint32_t address = 0;
        QString error;
        if (!requireUInt(args, "address", address, error) || address > 0xFFFF)
            return errorResult(error.isEmpty() ? QStringLiteral("Address must be 0 to 65535") : error);
        const int count = std::clamp(args.integer("count", 16), 1, 256);
        QJsonArray list;
        emulator->withMachine([&](tuxape::Cpc& cpc) {
            uint16_t at = static_cast<uint16_t>(address);
            for (int i = 0; i < count; ++i) {
                const tuxape::Instruction ins = tuxape::disassemble(
                    at, [&](uint16_t a) { return cpc.memory().read(a); });
                QByteArray bytes;
                for (int n = 0; n < ins.length; ++n)
                    bytes.append(static_cast<char>(cpc.memory().read(static_cast<uint16_t>(at + n))));
                QJsonObject o;
                o.insert(QStringLiteral("address"), static_cast<int>(at));
                o.insert(QStringLiteral("length"), ins.length);
                o.insert(QStringLiteral("hex"), QString::fromLatin1(bytes.toHex()));
                o.insert(QStringLiteral("text"), QString::fromStdString(ins.text));
                list.append(o);
                if (at + ins.length > 0x10000)
                    break;
                at = static_cast<uint16_t>(at + ins.length);
            }
        });
        QJsonObject o;
        o.insert(QStringLiteral("address"), static_cast<int>(address));
        o.insert(QStringLiteral("instructions"), list);
        return textResult(o);
    }
    if (name == QLatin1String("symbols_list")) {
        found = true;
        const QString filter = args.str("filter").toLower();
        QJsonArray list;
        for (const tuxape::AsmSymbol& symbol : emulator->symbols()) {
            const QString symbolName = QString::fromStdString(symbol.name);
            if (!filter.isEmpty() && !symbolName.toLower().contains(filter))
                continue;
            QJsonObject o;
            o.insert(QStringLiteral("name"), symbolName);
            o.insert(QStringLiteral("value"), symbol.value);
            o.insert(QStringLiteral("value_hex"),
                     QStringLiteral("0x%1").arg(static_cast<uint32_t>(symbol.value), 4, 16, QLatin1Char('0')).toUpper());
            o.insert(QStringLiteral("used"), symbol.used);
            o.insert(QStringLiteral("file"), QString::fromStdString(symbol.file));
            o.insert(QStringLiteral("line"), symbol.line);
            o.insert(QStringLiteral("loaded"), emulator->symbolLoaded(symbol.name));
            list.append(o);
        }
        QJsonObject o;
        o.insert(QStringLiteral("symbols"), list);
        o.insert(QStringLiteral("count"), static_cast<int>(emulator->symbols().size()));
        o.insert(QStringLiteral("has_loaded"), emulator->hasLoadedSymbols());
        return textResult(o);
    }
    if (name == QLatin1String("symbols_load")) {
        found = true;
        QString error;
        const QString path = args.requireString("path", error);
        if (!error.isEmpty())
            return errorResult(error);
        if (!emulator->loadSymbolFile(path))
            return errorResult(QStringLiteral("Cannot read symbols from %1").arg(path));
        QJsonObject o;
        o.insert(QStringLiteral("path"), path);
        o.insert(QStringLiteral("count"), static_cast<int>(emulator->symbols().size()));
        o.insert(QStringLiteral("has_loaded"), emulator->hasLoadedSymbols());
        return textResult(o);
    }
    if (name == QLatin1String("symbols_clear_loaded")) {
        found = true;
        emulator->clearLoadedSymbols();
        QJsonObject o;
        o.insert(QStringLiteral("count"), static_cast<int>(emulator->symbols().size()));
        o.insert(QStringLiteral("has_loaded"), emulator->hasLoadedSymbols());
        return textResult(o);
    }
    if (name == QLatin1String("breakpoint_list")) {
        found = true;
        QJsonObject o;
        o.insert(QStringLiteral("breakpoints"), breakpointsJson(emulator));
        o.insert(QStringLiteral("enabled"), emulator->breakpointsEnabled());
        return textResult(o);
    }
    if (name == QLatin1String("breakpoint_set")) {
        found = true;
        uint32_t address = 0;
        QString error;
        if (!requireUInt(args, "address", address, error) || address > 0xFFFF)
            return errorResult(error.isEmpty() ? QStringLiteral("Address must be 0 to 65535") : error);
        const QString condition = args.str("condition");
        const int passCount = args.integer("pass_count", 0);
        if (passCount < 0)
            return errorResult(QStringLiteral("Argument 'pass_count' must be 0 or more"));
        if (!condition.isEmpty() && !emulator->conditionValid(condition.toStdString()))
            return errorResult(QStringLiteral("Invalid breakpoint condition: %1").arg(condition));
        std::set<uint16_t> addresses = emulator->breakpoints();
        addresses.insert(static_cast<uint16_t>(address));
        emulator->setBreakpoints(addresses);
        emulator->setBreakProps(static_cast<uint16_t>(address), condition.toStdString(), passCount);
        QJsonObject o;
        o.insert(QStringLiteral("address"), static_cast<int>(address));
        o.insert(QStringLiteral("breakpoints"), breakpointsJson(emulator));
        return textResult(o);
    }
    if (name == QLatin1String("breakpoint_clear")) {
        found = true;
        std::set<uint16_t> addresses = emulator->breakpoints();
        if (args.has("address")) {
            uint32_t address = 0;
            QString error;
            if (!requireUInt(args, "address", address, error) || address > 0xFFFF)
                return errorResult(error.isEmpty() ? QStringLiteral("Address must be 0 to 65535") : error);
            addresses.erase(static_cast<uint16_t>(address));
        } else {
            addresses.clear();
        }
        emulator->setBreakpoints(addresses);
        QJsonObject o;
        o.insert(QStringLiteral("breakpoints"), breakpointsJson(emulator));
        return textResult(o);
    }
    if (name == QLatin1String("breakpoint_memory_list")) {
        found = true;
        QJsonObject o;
        o.insert(QStringLiteral("breakpoints"), memoryBreaksJson(emulator));
        return textResult(o);
    }
    if (name == QLatin1String("breakpoint_memory_add")) {
        found = true;
        uint32_t address = 0;
        QString error;
        if (!requireUInt(args, "address", address, error) || address > 0xFFFF)
            return errorResult(error.isEmpty() ? QStringLiteral("Address must be 0 to 65535") : error);
        const int size = args.integer("size", 1);
        if (size < 1 || address + static_cast<uint32_t>(size) > 0x10000)
            return errorResult(QStringLiteral("Size must be at least 1 and fit in the 64K address space"));
        const QString condition = args.str("condition");
        if (!condition.isEmpty() && !emulator->conditionValid(condition.toStdString()))
            return errorResult(QStringLiteral("Invalid breakpoint condition: %1").arg(condition));
        Emulator::MemoryBreak point;
        point.address = static_cast<uint16_t>(address);
        point.size = size;
        point.write = args.boolean("write", false);
        const int passCount = args.integer("pass_count", 0);
        if (passCount < 0)
            return errorResult(QStringLiteral("Argument 'pass_count' must be 0 or more"));
        point.props.condition = condition.toStdString();
        point.props.passCount = passCount;
        auto breaks = emulator->memoryBreaks();
        breaks.push_back(point);
        emulator->setMemoryBreaks(breaks);
        QJsonObject o;
        o.insert(QStringLiteral("index"), static_cast<int>(breaks.size() - 1));
        o.insert(QStringLiteral("breakpoints"), memoryBreaksJson(emulator));
        return textResult(o);
    }
    if (name == QLatin1String("breakpoint_memory_remove")) {
        found = true;
        auto breaks = emulator->memoryBreaks();
        if (args.has("index")) {
            const int index = args.integer("index", -1);
            if (index < 0 || index >= static_cast<int>(breaks.size()))
                return errorResult(QStringLiteral("No memory breakpoint at index %1").arg(index));
            breaks.erase(breaks.begin() + index);
        } else if (args.has("address")) {
            uint32_t address = 0;
            QString error;
            if (!requireUInt(args, "address", address, error) || address > 0xFFFF)
                return errorResult(error.isEmpty() ? QStringLiteral("Address must be 0 to 65535") : error);
            const bool hasWrite = args.has("write");
            const bool write = args.boolean("write", false);
            const size_t before = breaks.size();
            std::erase_if(breaks, [&](const Emulator::MemoryBreak& b) {
                return b.address == address && (!hasWrite || b.write == write);
            });
            if (breaks.size() == before)
                return errorResult(QStringLiteral("No memory breakpoint at that address"));
        } else {
            return errorResult(QStringLiteral("Give 'index' or 'address'"));
        }
        emulator->setMemoryBreaks(breaks);
        QJsonObject o;
        o.insert(QStringLiteral("breakpoints"), memoryBreaksJson(emulator));
        return textResult(o);
    }
    if (name == QLatin1String("breakpoint_io_list")) {
        found = true;
        QJsonObject o;
        o.insert(QStringLiteral("breakpoints"), ioBreaksJson(emulator));
        return textResult(o);
    }
    if (name == QLatin1String("breakpoint_io_add")) {
        found = true;
        uint32_t port = 0, mask = 0xFFFF;
        QString error;
        if (!requireUInt(args, "port", port, error) || port > 0xFFFF)
            return errorResult(error.isEmpty() ? QStringLiteral("Port must be 0 to 65535") : error);
        if (args.has("mask")) {
            if (!requireUInt(args, "mask", mask, error) || mask > 0xFFFF)
                return errorResult(error.isEmpty() ? QStringLiteral("Mask must be 0 to 65535") : error);
        }
        const QString condition = args.str("condition");
        if (!condition.isEmpty() && !emulator->conditionValid(condition.toStdString()))
            return errorResult(QStringLiteral("Invalid breakpoint condition: %1").arg(condition));
        const QString filter = args.str("filter");
        if (!filter.isEmpty() && !emulator->conditionValid(filter.toStdString()))
            return errorResult(QStringLiteral("Invalid I/O breakpoint filter: %1").arg(filter));
        const int passCount = args.integer("pass_count", 0);
        if (passCount < 0)
            return errorResult(QStringLiteral("Argument 'pass_count' must be 0 or more"));
        Emulator::IoBreak point;
        point.description = args.str("description").toStdString();
        point.filter = filter.toStdString();
        point.port = static_cast<uint16_t>(port);
        point.mask = static_cast<uint16_t>(mask);
        point.input = args.boolean("input", true);
        point.output = args.boolean("output", true);
        point.props.condition = condition.toStdString();
        point.props.passCount = passCount;
        auto breaks = emulator->ioBreaks();
        breaks.push_back(point);
        emulator->setIoBreaks(breaks);
        QJsonObject o;
        o.insert(QStringLiteral("index"), static_cast<int>(breaks.size() - 1));
        o.insert(QStringLiteral("breakpoints"), ioBreaksJson(emulator));
        return textResult(o);
    }
    if (name == QLatin1String("breakpoint_io_remove")) {
        found = true;
        auto breaks = emulator->ioBreaks();
        if (args.has("index")) {
            const int index = args.integer("index", -1);
            if (index < 0 || index >= static_cast<int>(breaks.size()))
                return errorResult(QStringLiteral("No I/O breakpoint at index %1").arg(index));
            breaks.erase(breaks.begin() + index);
        } else if (args.has("port")) {
            uint32_t port = 0;
            QString error;
            if (!requireUInt(args, "port", port, error) || port > 0xFFFF)
                return errorResult(error.isEmpty() ? QStringLiteral("Port must be 0 to 65535") : error);
            const size_t before = breaks.size();
            std::erase_if(breaks, [&](const Emulator::IoBreak& b) { return b.port == port; });
            if (breaks.size() == before)
                return errorResult(QStringLiteral("No I/O breakpoint at that port"));
        } else {
            return errorResult(QStringLiteral("Give 'index' or 'port'"));
        }
        emulator->setIoBreaks(breaks);
        QJsonObject o;
        o.insert(QStringLiteral("breakpoints"), ioBreaksJson(emulator));
        return textResult(o);
    }
    if (name == QLatin1String("breakpoints_set_enabled")) {
        found = true;
        QString error;
        bool enabled = false;
        if (!requireBool(args, "enabled", enabled, error))
            return errorResult(error);
        emulator->setBreakpointsEnabled(enabled);
        QJsonObject o;
        o.insert(QStringLiteral("enabled"), emulator->breakpointsEnabled());
        return textResult(o);
    }
    if (name == QLatin1String("debugger_set_break_instructions")) {
        found = true;
        QString error;
        bool enabled = false;
        if (!requireBool(args, "enabled", enabled, error))
            return errorResult(error);
        emulator->setBreakInstructions(enabled);
        QJsonObject o;
        o.insert(QStringLiteral("enabled"), emulator->breakInstructions());
        return textResult(o);
    }
    if (name == QLatin1String("debug_run_until_stopped")) {
        found = true;
        const int timeout = std::clamp(args.integer("timeout_ms", 5000), 1, 60000);
        const bool wasPaused = emulator->isPaused();
        if (wasPaused)
            window_->setPaused(false);
        const bool stopped = waitFor([&] { return emulator->isPaused(); }, timeout);
        if (!stopped)
            window_->setPaused(true);
        window_->updateDebugActions();
        QJsonObject o = registersState(emulator);
        o.insert(QStringLiteral("stopped"), stopped);
        o.insert(QStringLiteral("timeout"), !stopped);
        o.insert(QStringLiteral("was_paused"), wasPaused);
        o.insert(QStringLiteral("paused"), emulator->isPaused());
        return textResult(o);
    }
    if (name == QLatin1String("debug_step")) {
        found = true;
        if (!emulator->isPaused())
            return errorResult(QStringLiteral("The machine must be paused before stepping"));
        if (args.boolean("over", false))
            emulator->stepOver();
        else
            emulator->stepInto();
        window_->updateDebugActions();
        QJsonObject o = registersState(emulator);
        o.insert(QStringLiteral("paused"), emulator->isPaused());
        return textResult(o);
    }
    return {};
}
