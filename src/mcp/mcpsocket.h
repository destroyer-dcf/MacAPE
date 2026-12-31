#pragma once

#include <QByteArray>
#include <QDir>
#include <QString>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

// Where MacAPE's local MCP socket lives. The variable lets
// tests and a second profile choose their own; otherwise a socket of the
// user's own in the temporary folder (mode 0600), never a network port.
inline QString macapeMcpSocketPath()
{
    const QByteArray custom = qgetenv("MACAPE_MCP_SOCKET");
    if (!custom.isEmpty())
        return QString::fromLocal8Bit(custom);
#ifdef Q_OS_UNIX
    return QDir::tempPath() + QStringLiteral("/macape-%1.sock").arg(static_cast<qulonglong>(::getuid()));
#else
    return QDir::tempPath() + QStringLiteral("/macape.sock");
#endif
}
