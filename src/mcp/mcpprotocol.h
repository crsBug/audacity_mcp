/*
* Audacity: A Digital Audio Editor
*/
#pragma once

#include <QByteArray>
#include <QCryptographicHash>
#include <QDir>
#include <QString>

//! Shared by the application and the audacity-mcp bridge program.
namespace au::mcp {
inline constexpr const char* TOOLS_RESOURCE = ":/mcp/tools.json";

inline constexpr const char* INSTRUCTIONS
    ="Controls the Audacity audio editor. Start with 'status' or 'get_project'. Times are in seconds. "
     "Before this server changes recorded or imported audio for the first time, Audacity keeps a muted copy named "
     "'Original – ...' in the project; it is protected and is not part of selections and exports. "
     "Typical flow: import_audio, analyze_audio, apply_effect or select + run_command, analyze_audio, export_audio. "
     "Use list_commands and list_effects to find functions. For anything without a tool use ui_inspect, ui_action and screenshot. "
     "If a result has status 'waiting_for_dialog', continue with the 'dialog' tool. Undo with 'history'.";

//! Local pipe or socket; the operating system lets only the same user connect
inline QString serverName()
{
    const QByteArray user = QDir::homePath().toUtf8();
    return QStringLiteral("audacity-mcp-") + QString::fromLatin1(QCryptographicHash::hash(user, QCryptographicHash::Sha256).toHex().left(16));
}
}
