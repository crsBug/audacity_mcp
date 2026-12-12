/*
* Audacity: A Digital Audio Editor
*/
#pragma once

#include <memory>
#include <vector>

#include <QJsonObject>
#include <QLocalServer>
#include <QObject>
#include <QPointer>

#include "framework/global/iapplication.h"
#include "framework/global/modularity/ioc.h"

#include "mcpsession.h"

class QLocalSocket;

namespace au::mcp {
//! Accepts the audacity-mcp bridge on a local pipe and hands tool calls to the project windows.
//! Messages are JSON-RPC, one per line.
class McpServer : public QObject, public IMcpHost
{
    muse::GlobalInject<muse::IApplication> application;

public:
    ~McpServer() override;

    void init(const QString& dataPath);
    void setEnabled(bool enabled);

    void addSession(McpSession* session);
    void removeSession(McpSession* session);

    // IMcpHost
    std::vector<McpSession*> sessions() const override { return m_sessions; }
    void setDefaultSession(McpSession* session) override;
    McpSourceFiles& sourceFiles() override { return m_sourceFiles; }

private:
    void onConnection();
    void onMessage(const QPointer<QLocalSocket>& socket, const QByteArray& line);
    void callTool(const QString& tool, const QJsonObject& args, const McpSession::Reply& reply);
    McpSession* targetSession(const QJsonObject& args, QString& error);
    QJsonObject status() const;

    std::unique_ptr<QLocalServer> m_server;
    std::vector<McpSession*> m_sessions;
    QPointer<McpSession> m_default;
    McpSourceFiles m_sourceFiles;
};
}
