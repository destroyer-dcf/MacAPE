#pragma once

#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>

#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QTimer>

#include "core/disc.h"

namespace mcputil {

struct Args {
    QJsonObject o;

    bool has(const char* key) const
    {
        const QJsonValue v = o.value(QLatin1String(key));
        return !v.isUndefined() && !v.isNull();
    }
    QJsonValue value(const char* key) const { return o.value(QLatin1String(key)); }
    QString str(const char* key, const QString& fallback = QString()) const
    {
        const QJsonValue v = value(key);
        return v.isString() ? v.toString() : fallback;
    }
    bool boolean(const char* key, bool fallback = false) const
    {
        const QJsonValue v = value(key);
        return v.isBool() ? v.toBool() : fallback;
    }
    int integer(const char* key, int fallback = 0) const
    {
        const QJsonValue v = value(key);
        if (v.isDouble())
            return v.toInt(fallback);
        if (v.isString()) {
            bool ok = false;
            const int n = v.toString().toInt(&ok);
            if (ok)
                return n;
        }
        return fallback;
    }
    QString requireString(const char* key, QString& error) const
    {
        if (!has(key)) {
            error = QStringLiteral("Missing required argument '%1'").arg(QLatin1String(key));
            return {};
        }
        const QJsonValue v = value(key);
        if (!v.isString()) {
            error = QStringLiteral("Argument '%1' must be a string").arg(QLatin1String(key));
            return {};
        }
        return v.toString();
    }
};

inline QJsonObject textResult(const QJsonObject& data, bool isError = false)
{
    QJsonArray content;
    QJsonObject part;
    part.insert(QStringLiteral("type"), QStringLiteral("text"));
    part.insert(QStringLiteral("text"), QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact)));
    content.append(part);
    QJsonObject result;
    result.insert(QStringLiteral("content"), content);
    result.insert(QStringLiteral("isError"), isError);
    return result;
}

inline QJsonObject errorResult(const QString& message)
{
    QJsonObject data;
    data.insert(QStringLiteral("error"), message);
    return textResult(data, true);
}

inline QJsonObject jsonObject(const QJsonObject& data)
{
    return data;
}

inline bool parseUInt(const QJsonValue& v, uint32_t& out, int defaultBase = 10)
{
    if (v.isDouble()) {
        const double d = v.toDouble();
        if (d < 0 || d > 4294967295.0 || d != static_cast<double>(static_cast<uint32_t>(d)))
            return false;
        out = static_cast<uint32_t>(d);
        return true;
    }
    if (!v.isString())
        return false;
    QString s = v.toString().trimmed();
    if (s.isEmpty())
        return false;
    int base = defaultBase;
    bool digits = true;
    if (s.startsWith(QLatin1Char('#')) || s.startsWith(QLatin1Char('$'))) {
        s.remove(0, 1);
        base = 16;
    } else if (s.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        s.remove(0, 2);
        base = 16;
    } else if (s.startsWith(QLatin1String("0b"), Qt::CaseInsensitive)) {
        s.remove(0, 2);
        base = 2;
    } else if (s.endsWith(QLatin1Char('h'), Qt::CaseInsensitive)) {
        s.chop(1);
        base = 16;
    }
    if (s.isEmpty())
        return false;
    bool ok = false;
    const qulonglong value = s.toULongLong(&ok, base);
    for (const QChar c : s) {
        const bool okDigit = base == 16 ? (c.isDigit() || (c.toLower() >= QLatin1Char('a') && c.toLower() <= QLatin1Char('f')))
                              : base == 2  ? (c == QLatin1Char('0') || c == QLatin1Char('1'))
                                           : c.isDigit();
        if (!okDigit) {
            digits = false;
            break;
        }
    }
    if (!ok || !digits || value > 0xFFFFFFFFull)
        return false;
    out = static_cast<uint32_t>(value);
    return true;
}

inline bool requireBool(const Args& args, const char* key, bool& out, QString& error)
{
    if (!args.has(key)) {
        error = QStringLiteral("Missing required argument '%1'").arg(QLatin1String(key));
        return false;
    }
    const QJsonValue v = args.value(key);
    if (!v.isBool()) {
        error = QStringLiteral("Argument '%1' must be a boolean").arg(QLatin1String(key));
        return false;
    }
    out = v.toBool();
    return true;
}

inline bool requireUInt(const Args& args, const char* key, uint32_t& out, QString& error, int base = 10)
{
    if (!args.has(key)) {
        error = QStringLiteral("Missing required argument '%1'").arg(QLatin1String(key));
        return false;
    }
    if (!parseUInt(args.value(key), out, base)) {
        error = QStringLiteral("Argument '%1' is not a valid unsigned number").arg(QLatin1String(key));
        return false;
    }
    return true;
}

inline int driveArg(const Args& args, QString& error)
{
    if (!args.has("drive")) {
        error = QStringLiteral("Missing required argument 'drive'");
        return -1;
    }
    const QJsonValue v = args.value("drive");
    if (v.isDouble()) {
        const int d = v.toInt(-1);
        if (d >= 0 && d <= 3)
            return d;
        error = QStringLiteral("Drive index must be 0 to 3");
        return -1;
    }
    if (v.isString()) {
        QString s = v.toString().trimmed().toUpper();
        if (s.endsWith(QLatin1Char(':')))
            s.chop(1);
        if (s.size() == 1 && s[0] >= QLatin1Char('A') && s[0] <= QLatin1Char('D'))
            return s[0].unicode() - QChar('A').unicode();
        bool ok = false;
        const int d = s.toInt(&ok);
        if (ok && d >= 0 && d <= 3)
            return d;
    }
    error = QStringLiteral("Drive must be A to D or 0 to 3");
    return -1;
}

inline QString hexBytes(const QByteArray& bytes)
{
    return QString::fromLatin1(bytes.toHex());
}

inline bool bytesFromArgs(const Args& args, QByteArray& out, QString& error)
{
    if (args.has("base64")) {
        const QString b64 = args.str("base64");
        out = QByteArray::fromBase64(b64.toLatin1());
        if (out.isEmpty() && !b64.trimmed().isEmpty()) {
            error = QStringLiteral("Invalid base64 data");
            return false;
        }
        return true;
    }
    if (args.has("hex")) {
        QString hex = args.str("hex");
        hex.remove(QRegularExpression(QStringLiteral("\\s+")));
        if (hex.size() % 2 != 0) {
            error = QStringLiteral("Hex data must have an even number of digits");
            return false;
        }
        out = QByteArray::fromHex(hex.toLatin1());
        if (out.size() * 2 != hex.size()) {
            error = QStringLiteral("Invalid hex data");
            return false;
        }
        return true;
    }
    if (args.has("bytes")) {
        const QJsonValue v = args.value("bytes");
        if (!v.isArray()) {
            error = QStringLiteral("'bytes' must be an array of 0-255");
            return false;
        }
        const QJsonArray array = v.toArray();
        out.clear();
        for (const QJsonValue& item : array) {
            if (!item.isDouble() || item.toDouble() < 0 || item.toDouble() > 255) {
                error = QStringLiteral("'bytes' must be an array of 0-255");
                return false;
            }
            out.append(static_cast<char>(item.toInt()));
        }
        return true;
    }
    if (args.has("text")) {
        const QJsonValue v = args.value("text");
        if (!v.isString()) {
            error = QStringLiteral("'text' must be a string");
            return false;
        }
        out = v.toString().toLatin1();
        return true;
    }
    error = QStringLiteral("Give the data as 'text', 'hex', 'base64' or 'bytes'");
    return false;
}

inline bool waitFor(const std::function<bool()>& predicate, int timeoutMs)
{
    if (predicate())
        return true;
    QEventLoop loop;
    QTimer poll;
    QTimer deadline;
    poll.setInterval(15);
    deadline.setSingleShot(true);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (predicate())
            loop.quit();
    });
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    poll.start();
    deadline.start(timeoutMs);
    loop.exec();
    return predicate();
}

inline const tuxape::DiscFormat* findFormat(const QString& name, QString& error)
{
    const auto formats = tuxape::discFormats();
    QString wanted = name.trimmed();
    if (wanted.isEmpty())
        return &tuxape::defaultDiscFormat();
    for (const tuxape::DiscFormat& format : formats) {
        if (QString::fromLatin1(format.name).compare(wanted, Qt::CaseInsensitive) == 0)
            return &format;
    }
    error = QStringLiteral("Unknown disc format '%1'. Known formats: %2")
                .arg(name, [] {
                    QStringList names;
                    for (const tuxape::DiscFormat& format : tuxape::discFormats())
                        names << QString::fromLatin1(format.name);
                    return names.join(QStringLiteral(", "));
                }());
    return nullptr;
}

inline QString modelName(tuxape::CpcModel model)
{
    switch (model) {
    case tuxape::CpcModel::Cpc464: return QStringLiteral("CPC 464");
    case tuxape::CpcModel::Cpc664: return QStringLiteral("CPC 664");
    case tuxape::CpcModel::Cpc6128: return QStringLiteral("CPC 6128");
    case tuxape::CpcModel::Plus464: return QStringLiteral("464 Plus");
    case tuxape::CpcModel::Plus6128: return QStringLiteral("6128 Plus");
    }
    return QStringLiteral("CPC");
}

inline QJsonObject driveJson(const DiscManager& discs, int drive)
{
    const DiscManager::Info info = discs.info(drive);
    QJsonObject o;
    o.insert(QStringLiteral("drive"), QString::fromLatin1(QByteArray(1, static_cast<char>('A' + drive))));
    o.insert(QStringLiteral("index"), drive);
    o.insert(QStringLiteral("present"), info.present);
    o.insert(QStringLiteral("modified"), info.modified);
    o.insert(QStringLiteral("read_only"), info.readOnly);
    o.insert(QStringLiteral("path"), info.path);
    o.insert(QStringLiteral("description"), info.description);
    return o;
}

// Checks tool arguments against the small JSON schema a tool declares:
// types, required keys, enums, numeric bounds and no unknown keys. Keys
// without a type, such as addresses, take whatever the handler parses.
inline bool validateSchema(const QJsonObject& schema, const QJsonValue& value, const QString& path, QString& error)
{
    const auto fail = [&](const QString& what) {
        error = path.isEmpty() ? what : QStringLiteral("argument '%1': %2").arg(path, what);
        return false;
    };
    if (schema.contains(QStringLiteral("enum"))) {
        bool found = false;
        for (const QJsonValue& option : schema.value(QStringLiteral("enum")).toArray())
            if (option == value) {
                found = true;
                break;
            }
        if (!found)
            return fail(QStringLiteral("is not one of the allowed values"));
    }
    const QString type = schema.value(QStringLiteral("type")).toString();
    if (!type.isEmpty()) {
        const bool ok = type == QLatin1String("object") ? value.isObject()
                        : type == QLatin1String("array") ? value.isArray()
                        : type == QLatin1String("string") ? value.isString()
                        : type == QLatin1String("boolean") ? value.isBool()
                        : type == QLatin1String("number") ? value.isDouble()
                        : type == QLatin1String("integer")
                            ? value.isDouble() && std::floor(value.toDouble()) == value.toDouble()
                            : type == QLatin1String("null") ? value.isNull()
                            : true;
        if (!ok)
            return fail(QStringLiteral("must be of type %1").arg(type));
    }
    if (value.isDouble()) {
        const double number = value.toDouble();
        if (schema.contains(QStringLiteral("minimum")) && number < schema.value(QStringLiteral("minimum")).toDouble())
            return fail(QStringLiteral("must be at least %1").arg(schema.value(QStringLiteral("minimum")).toDouble()));
        if (schema.contains(QStringLiteral("maximum")) && number > schema.value(QStringLiteral("maximum")).toDouble())
            return fail(QStringLiteral("must be at most %1").arg(schema.value(QStringLiteral("maximum")).toDouble()));
    }
    if (value.isObject() && (type.isEmpty() || type == QLatin1String("object"))) {
        const QJsonObject object = value.toObject();
        const QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
        for (const QJsonValue& required : schema.value(QStringLiteral("required")).toArray()) {
            const QString key = required.toString();
            if (!object.contains(key) || object.value(key).isNull() || object.value(key).isUndefined())
                return fail(QStringLiteral("missing required argument '%1'").arg(key));
        }
        const bool closed = schema.value(QStringLiteral("additionalProperties")) == QJsonValue(false);
        for (auto it = object.begin(); it != object.end(); ++it) {
            const QString key = it.key();
            if (!properties.contains(key)) {
                if (closed)
                    return fail(QStringLiteral("unknown argument '%1'").arg(key));
                continue;
            }
            const QString child = path.isEmpty() ? key : path + QStringLiteral(".") + key;
            if (!validateSchema(properties.value(key).toObject(), it.value(), child, error))
                return false;
        }
    }
    if (value.isArray()) {
        const QJsonObject items = schema.value(QStringLiteral("items")).toObject();
        if (!items.isEmpty()) {
            const QJsonArray array = value.toArray();
            for (qsizetype i = 0; i < array.size(); ++i)
                if (!validateSchema(items, array.at(i), path + QStringLiteral("[%1]").arg(i), error))
                    return false;
        }
    }
    return true;
}

}  // namespace mcputil
