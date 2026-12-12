/*
* Audacity: A Digital Audio Editor
*/
#include "mcpsourcefiles.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

using namespace au::mcp;

static constexpr int MAX_FILES = 2000;
[[maybe_unused]] static constexpr int MAX_LOCKS = 200;

QString McpSourceFiles::normalized(const QString& path)
{
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath(); // resolves links
    return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
}

void McpSourceFiles::load(const QString& dataFile)
{
    m_dataFile = dataFile;
    QFile f(dataFile);
    if (f.open(QIODevice::ReadOnly)) {
        for (const QJsonValue& v : QJsonDocument::fromJson(f.readAll()).array()) {
            m_paths << v.toString();
        }
    }
}

void McpSourceFiles::add(const QString& path)
{
    const QString p = normalized(path);
    m_paths.removeAll(p);
    m_paths << p;
    while (m_paths.size() > MAX_FILES) {
        m_paths.removeFirst();
    }

    QDir().mkpath(QFileInfo(m_dataFile).path());
    QSaveFile f(m_dataFile);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(QJsonArray::fromStringList(m_paths)).toJson());
        f.commit();
    }
}

bool McpSourceFiles::contains(const QString& path) const
{
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    return m_paths.contains(normalized(path), Qt::CaseInsensitive);
#else
    return m_paths.contains(normalized(path));
#endif
}

McpSourceFiles::WriteLock::WriteLock(const McpSourceFiles& files)
{
#ifdef Q_OS_WIN
    int count = 0;
    for (qsizetype i = files.m_paths.size() - 1; i >= 0 && count < MAX_LOCKS; --i, ++count) {
        const std::wstring native = QDir::toNativeSeparators(files.m_paths.at(i)).toStdWString();
        HANDLE h = CreateFileW(native.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            m_handles.push_back(h);
        }
    }
#else
    (void)files;
#endif
}

McpSourceFiles::WriteLock::~WriteLock()
{
#ifdef Q_OS_WIN
    for (void* h : m_handles) {
        CloseHandle(h);
    }
#endif
}
