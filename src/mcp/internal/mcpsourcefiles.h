/*
* Audacity: A Digital Audio Editor
*/
#pragma once

#include <vector>

#include <QString>
#include <QStringList>

namespace au::mcp {
//! Audio files that were imported over MCP. They are the originals on disk and must never be overwritten.
class McpSourceFiles
{
public:
    void load(const QString& dataFile);
    void add(const QString& path);
    bool contains(const QString& path) const;

    //! Prevents writing to the files as long as it exists (where the system supports it)
    class WriteLock
    {
    public:
        explicit WriteLock(const McpSourceFiles& files);
        ~WriteLock();
        WriteLock(const WriteLock&) = delete;
        WriteLock& operator=(const WriteLock&) = delete;

    private:
        std::vector<void*> m_handles;
    };

private:
    static QString normalized(const QString& path);

    QString m_dataFile;
    QStringList m_paths; // oldest first
};
}
