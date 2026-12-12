/*
* Audacity: A Digital Audio Editor
*/
#pragma once

#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QPointer>
#include <QWindow>

#include "framework/global/modularity/ioc.h"
#include "framework/ui/imainwindow.h"
#include "framework/ui/inavigationcontroller.h"

namespace au::mcp {
//! Looks at and operates the user interface of one project window.
//! Positions are pixels of the screenshot, which shows the main window and everything above it.
class McpUi : public muse::Contextable
{
    muse::ContextInject<muse::ui::INavigationController> navigation { this };
    muse::ContextInject<muse::ui::IMainWindow> mainWindow { this };

public:
    McpUi(const muse::modularity::ContextPtr& ctx)
        : muse::Contextable(ctx) {}

    QJsonObject inspect(const QString& query, int limit);
    //! Returns an error text or nothing
    QString act(const QJsonObject& args);
    QImage screenshot(const QString& ref, QString& error);

private:
    struct Target {
        QPointer<QWindow> window;
        QPointF pos; // in the window
        QPointer<QObject> control;
    };

    double scale() const;
    QList<QWindow*> windows() const; // bottom to top
    QPointF toImage(QWindow* window, const QPointF& pos) const;
    QString resolve(const QString& ref, double x, double y, bool hasPos, Target& target) const;
    QString refFor(QObject* control);

    QHash<QString, QPointer<QObject> > m_refs;
    QHash<QObject*, QString> m_refNames;
    int m_lastRef = 0;
};
}
