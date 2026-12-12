/*
* Audacity: A Digital Audio Editor
*/
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QProcess>
#include <QTimer>

#include <cstdio>
#include <iostream>
#include <string>
#include <thread>

#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

#include "mcpprotocol.h"

using namespace au::mcp;

namespace {
constexpr int START_TIMEOUT_MS = 90000;
constexpr int RETRY_MS = 400;

const QStringList PROTOCOL_VERSIONS { "2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05" };

class Bridge : public QObject
{
public:
    Bridge()
    {
        QFile f(TOOLS_RESOURCE);
        if (f.open(QIODevice::ReadOnly)) {
            m_tools = QJsonDocument::fromJson(f.readAll()).object();
        }

        connect(&m_socket, &QLocalSocket::connected, this, [this]() {
            m_connecting = false;
            for (const QByteArray& line : std::as_const(m_queue)) {
                m_socket.write(line);
            }
            m_queue.clear();
            m_socket.flush();
        });
        connect(&m_socket, &QLocalSocket::readyRead, this, [this]() {
            while (m_socket.canReadLine()) {
                const QJsonObject msg = QJsonDocument::fromJson(m_socket.readLine()).object();
                m_pending.remove(key(msg.value("id")));
                send(msg);
            }
        });
        connect(&m_socket, &QLocalSocket::disconnected, this, [this]() { failPending("Audacity was closed."); });
        connect(&m_socket, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError) {
            if (m_connecting) {
                QTimer::singleShot(RETRY_MS, this, [this]() { retry(); });
            }
        });
    }

    void onLine(const QByteArray& line)
    {
        QJsonParseError err;
        const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            sendError(QJsonValue::Null, -32700, "Parse error");
            return;
        }

        const QJsonObject msg = doc.object();
        const QString method = msg.value("method").toString();
        if (!msg.contains("id")) {
            return; // notifications need no answer
        }
        const QJsonValue id = msg.value("id");

        if (method == "initialize") {
            const QString wanted = msg.value("params").toObject().value("protocolVersion").toString();
            sendResult(id, QJsonObject {
                    { "protocolVersion", PROTOCOL_VERSIONS.contains(wanted) ? wanted : PROTOCOL_VERSIONS.first() },
                    { "capabilities", QJsonObject { { "tools", QJsonObject {} } } },
                    { "serverInfo", QJsonObject { { "name", "audacity" }, { "title", "Audacity" }, { "version", "1.0.0" } } },
                    { "instructions", QString::fromUtf8(INSTRUCTIONS) },
                });
        } else if (method == "ping") {
            sendResult(id, {});
        } else if (method == "tools/list") {
            sendResult(id, m_tools);
        } else if (method == "tools/call") {
            forward(msg);
        } else {
            sendError(id, -32601, "Method not found: " + method);
        }
    }

    void onEof()
    {
        QCoreApplication::exit(0);
    }

private:
    static QString key(const QJsonValue& id)
    {
        return QString::fromUtf8(QJsonDocument(QJsonArray { id }).toJson(QJsonDocument::Compact));
    }

    void forward(const QJsonObject& msg)
    {
        const QByteArray line = QJsonDocument(msg).toJson(QJsonDocument::Compact) + '\n';
        m_pending.insert(key(msg.value("id")), msg.value("id"));

        if (m_socket.state() == QLocalSocket::ConnectedState) {
            m_socket.write(line);
            m_socket.flush();
            return;
        }

        m_queue.append(line);
        if (!m_connecting) {
            m_connecting = true;
            m_started = false;
            m_waiting.start();
            m_socket.connectToServer(serverName());
        }
    }

    void retry()
    {
        if (!m_connecting) {
            return;
        }
        if (!m_started) {
            m_started = true;
            if (!startApplication()) {
                m_connecting = false;
                failPending("Audacity is not running and could not be started.");
                return;
            }
        }
        if (m_waiting.elapsed() > START_TIMEOUT_MS) {
            m_connecting = false;
            failPending("Audacity does not answer. Check that the MCP server is enabled in its settings (mcp/enabled).");
            return;
        }
        m_socket.abort();
        m_socket.connectToServer(serverName());
    }

    static bool startApplication()
    {
        const QDir dir(QCoreApplication::applicationDirPath());
#ifdef Q_OS_WIN
        const QStringList names { "Audacity4.exe", "Audacity.exe" };
#else
        const QStringList names { "audacity", "Audacity" };
#endif
        for (const QString& name : names) {
            if (dir.exists(name)) {
                //! NOTE The output of the bridge belongs to the protocol, the application must not write to it
                QProcess process;
                process.setProgram(dir.filePath(name));
                process.setWorkingDirectory(dir.path());
                process.setStandardInputFile(QProcess::nullDevice());
                process.setStandardOutputFile(QProcess::nullDevice());
                process.setStandardErrorFile(QProcess::nullDevice());
                return process.startDetached();
            }
        }
        return false;
    }

    void failPending(const QString& text)
    {
        m_queue.clear();
        const auto pending = m_pending;
        m_pending.clear();
        for (const QJsonValue& id : pending) {
            sendResult(id, QJsonObject {
                    { "content", QJsonArray { QJsonObject { { "type", "text" }, { "text", text } } } },
                    { "isError", true },
                });
        }
    }

    void sendResult(const QJsonValue& id, const QJsonObject& result)
    {
        send({ { "jsonrpc", "2.0" }, { "id", id }, { "result", result } });
    }

    void sendError(const QJsonValue& id, int code, const QString& text)
    {
        send({ { "jsonrpc", "2.0" }, { "id", id }, { "error", QJsonObject { { "code", code }, { "message", text } } } });
    }

    void send(const QJsonObject& msg)
    {
        const QByteArray line = QJsonDocument(msg).toJson(QJsonDocument::Compact) + '\n';
        std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
        std::fflush(stdout);
    }

    QLocalSocket m_socket;
    QJsonObject m_tools;
    QList<QByteArray> m_queue;
    QHash<QString, QJsonValue> m_pending;
    bool m_connecting = false;
    bool m_started = false;
    QElapsedTimer m_waiting;
};
}

int main(int argc, char** argv)
{
#ifdef Q_OS_WIN
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    for (const DWORD id : { STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE }) {
        SetHandleInformation(GetStdHandle(id), HANDLE_FLAG_INHERIT, 0);
    }
#endif
    QCoreApplication app(argc, argv);
    Bridge bridge;

    //! NOTE Standard input can only be read blocking on all platforms, hence the thread
    std::thread reader([&bridge]() {
        std::string line;
        while (std::getline(std::cin, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (!line.empty()) {
                QMetaObject::invokeMethod(&bridge, [&bridge, data = QByteArray::fromStdString(line)]() { bridge.onLine(data); },
                                          Qt::QueuedConnection);
            }
        }
        QMetaObject::invokeMethod(&bridge, [&bridge]() { bridge.onEof(); }, Qt::QueuedConnection);
    });

    const int code = app.exec();
    reader.detach();
    std::fflush(stdout);
    std::_Exit(code);
}
