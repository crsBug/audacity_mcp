/*
* Audacity: A Digital Audio Editor
*/
#include "mcpserver.h"

#include <algorithm>

#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>

#include "framework/global/log.h"

#include "mcpprotocol.h"

using namespace au::mcp;

static constexpr qint64 MAX_MESSAGE = 16 * 1024 * 1024;

McpServer::~McpServer()
{
    setEnabled(false);
}

void McpServer::init(const QString& dataPath)
{
    m_sourceFiles.load(dataPath + "/mcp/source_files.json");
}

void McpServer::setEnabled(bool enabled)
{
    if (!enabled) {
        m_server.reset();
        return;
    }
    if (m_server) {
        return;
    }

    //! NOTE On Windows several processes could listen on the same name, and calls would go to any of them
    {
        QLocalSocket probe;
        probe.connectToServer(serverName());
        if (probe.waitForConnected(300)) {
            LOGW() << "MCP server: another instance is already running";
            return;
        }
    }
    QLocalServer::removeServer(serverName()); // leftover of a crash, not needed on Windows

    m_server = std::make_unique<QLocalServer>();
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    connect(m_server.get(), &QLocalServer::newConnection, this, &McpServer::onConnection);
    if (!m_server->listen(serverName())) {
        LOGE() << "MCP server could not be started: " << m_server->errorString();
        m_server.reset();
        return;
    }
    LOGI() << "MCP server is ready";
}

void McpServer::addSession(McpSession* session)
{
    m_sessions.push_back(session);
    session->setHost(this);
}

void McpServer::removeSession(McpSession* session)
{
    session->setHost(nullptr);
    std::erase(m_sessions, session);
    if (m_default == session) {
        m_default = nullptr;
    }
}

void McpServer::setDefaultSession(McpSession* session)
{
    m_default = session;
}

void McpServer::onConnection()
{
    while (QLocalSocket* socket = m_server->nextPendingConnection()) {
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
        const auto read = [this, socket]() {
            while (socket->canReadLine()) {
                //! NOTE Queued, because an action can run its own event loop (dialogs), during which
                //! further messages have to be received
                QMetaObject::invokeMethod(this, [this, s = QPointer<QLocalSocket>(socket), line = socket->readLine()]() {
                    onMessage(s, line);
                }, Qt::QueuedConnection);
            }
            if (socket->bytesAvailable() > MAX_MESSAGE) {
                socket->abort();
            }
        };
        connect(socket, &QLocalSocket::readyRead, this, read);
        read();
    }
}

void McpServer::onMessage(const QPointer<QLocalSocket>& socket, const QByteArray& line)
{
    const QJsonObject message = QJsonDocument::fromJson(line).object();
    if (!message.contains("id") || message.value("method").toString() != "tools/call") {
        return; // the bridge answers everything else itself
    }

    const QJsonValue id = message.value("id");
    const QJsonObject params = message.value("params").toObject();
    const QString tool = params.value("name").toString();
    LOGI() << "MCP call: " << tool;

    callTool(tool, params.value("arguments").toObject(), [socket, id](const QJsonObject& r) {
        if (!socket) {
            return;
        }
        QJsonObject result = r;
        QJsonArray content;
        if (result.contains("_image")) {
            content.append(QJsonObject { { "type", "image" }, { "data", result.take("_image") }, { "mimeType", result.take("_image_type") } });
        }
        content.append(QJsonObject { { "type", "text" },
                           { "text", QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact)) } });

        const QJsonObject response {
            { "jsonrpc", "2.0" },
            { "id", id },
            { "result", QJsonObject { { "content", content }, { "isError", result.contains("error") } } },
        };
        socket->write(QJsonDocument(response).toJson(QJsonDocument::Compact) + '\n');
        socket->flush();
    });
}

McpSession* McpServer::targetSession(const QJsonObject& args, QString& error)
{
    if (args.contains("window")) {
        for (McpSession* s : m_sessions) {
            if (s->windowId() == args.value("window").toInt(-1)) {
                m_default = s;
                return s;
            }
        }
        error = "There is no such window. Use 'status'.";
        return nullptr;
    }
    if (m_default) {
        return m_default;
    }
    for (McpSession* s : m_sessions) {
        if (s->isActiveWindow()) {
            m_default = s;
            return s;
        }
    }
    if (!m_sessions.empty()) {
        m_default = m_sessions.front();
        return m_default;
    }
    error = "Audacity is still starting. Try again in a moment.";
    return nullptr;
}

QJsonObject McpServer::status() const
{
    QJsonArray windows;
    for (const McpSession* s : m_sessions) {
        QJsonObject o = s->status();
        if (m_default == s) {
            o["default"] = true;
        }
        windows.append(o);
    }
    return { { "version", application()->fullVersion().toString().toQString() }, { "windows", windows } };
}

void McpServer::callTool(const QString& tool, const QJsonObject& args, const McpSession::Reply& reply)
{
    QString error;
    McpSession* session = targetSession(args, error);
    if (!session) {
        reply({ { "error", error } });
        return;
    }
    if (tool == "status") {
        reply(status());
        return;
    }
    session->call(tool, args, reply);
}
