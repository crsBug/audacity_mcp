/*
* Audacity: A Digital Audio Editor
*/
#include "mcpui.h"

#include <algorithm>
#include <cmath>
#include <functional>

#include <QCoreApplication>
#include <QGuiApplication>
#include <QJsonArray>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMetaEnum>
#include <QMetaProperty>
#include <QMouseEvent>
#include <QPainter>
#include <QQuickItem>
#include <QQuickWindow>
#include <QWheelEvent>

using namespace au::mcp;
using namespace muse::ui;

static constexpr double MAX_IMAGE_EDGE = 1560.0; // MCP clients reduce larger pictures, which would spoil the positions

static QObject* accessibleOf(QObject* control)
{
    return control ? control->property("accessible").value<QObject*>() : nullptr;
}

static QString roleName(QObject* accessible)
{
    if (!accessible) {
        return {};
    }
    const int index = accessible->metaObject()->indexOfProperty("role");
    if (index < 0) {
        return {};
    }
    const QMetaProperty property = accessible->metaObject()->property(index);
    const char* key = property.enumerator().valueToKey(property.read(accessible).toInt());
    return key ? QString::fromLatin1(key).toLower() : QString();
}

QList<QWindow*> McpUi::windows() const
{
    QWindow* main = mainWindow()->qWindow();
    if (!main) {
        return {};
    }

    const auto level = [](QWindow* w) {
        int n = 0;
        for (QWindow* p = w->transientParent(); p && n < 20; p = p->transientParent()) {
            ++n;
        }
        return n;
    };

    QList<QWindow*> result;
    for (QWindow* w : QGuiApplication::topLevelWindows()) {
        if (w == main || !w->isVisible() || !qobject_cast<QQuickWindow*>(w)) {
            continue;
        }
        QWindow* root = w;
        for (int i = 0; root->transientParent() && i < 20; ++i) {
            root = root->transientParent();
        }
        //! NOTE A window without parent can belong to any project window; other main windows have the same class
        if (root == main || (root == w && w->metaObject() != main->metaObject())) {
            result << w;
        }
    }
    std::stable_sort(result.begin(), result.end(), [&level](QWindow* a, QWindow* b) { return level(a) < level(b); });
    result.prepend(main);

    //! NOTE Effect dialogs consist of several windows that are embedded in the dialog
    QList<QWindow*> withChildren;
    const std::function<void(QWindow*)> add = [&](QWindow* w) {
        withChildren << w;
        for (QWindow* child : w->findChildren<QWindow*>(Qt::FindDirectChildrenOnly)) {
            if (child->parent() == w && child->isVisible() && qobject_cast<QQuickWindow*>(child)) {
                add(child);
            }
        }
    };
    for (QWindow* w : std::as_const(result)) {
        add(w);
    }
    return withChildren;
}

double McpUi::scale() const
{
    const QWindow* main = mainWindow()->qWindow();
    const double edge = main ? std::max(main->width(), main->height()) : 0.0;
    return edge > MAX_IMAGE_EDGE ? MAX_IMAGE_EDGE / edge : 1.0;
}

QPointF McpUi::toImage(QWindow* window, const QPointF& pos) const
{
    const QPointF global = window->mapToGlobal(pos);
    return mainWindow()->qWindow()->mapFromGlobal(global) * scale();
}

QString McpUi::refFor(QObject* control)
{
    const auto it = m_refNames.constFind(control);
    if (it != m_refNames.constEnd() && m_refs.value(*it) == control) {
        return *it;
    }
    const QString name = "e" + QString::number(++m_lastRef);
    m_refNames[control] = name;
    m_refs[name] = control;
    return name;
}

QJsonObject McpUi::inspect(const QString& query, int limit)
{
    const QList<QWindow*> shown = windows();
    if (shown.isEmpty()) {
        return { { "error", "The window is not open." } };
    }

    QJsonArray groups;
    int count = 0;
    int skipped = 0;

    std::vector<INavigationSection*> sections(navigation()->sections().begin(), navigation()->sections().end());
    std::sort(sections.begin(), sections.end(), [](auto* a, auto* b) { return a->index().order() < b->index().order(); });

    const INavigationControl* active = navigation()->activeControl();

    for (const INavigationSection* section : sections) {
        std::vector<INavigationPanel*> panels(section->panels().begin(), section->panels().end());
        std::sort(panels.begin(), panels.end(), [](auto* a, auto* b) { return a->index().order() < b->index().order(); });

        for (const INavigationPanel* panel : panels) {
            std::vector<INavigationControl*> controls(panel->controls().begin(), panel->controls().end());
            std::sort(controls.begin(), controls.end(), [](auto* a, auto* b) {
                return std::make_pair(a->index().row, a->index().column) < std::make_pair(b->index().row, b->index().column);
            });

            QJsonArray items;
            for (INavigationControl* control : controls) {
                auto* object = dynamic_cast<QObject*>(control);
                QQuickItem* item = control->visualItem();
                if (!object || !item || !item->isVisible() || !item->window() || !shown.contains(item->window())
                    || item->width() <= 0 || item->height() <= 0) {
                    continue;
                }

                QObject* accessible = accessibleOf(object);
                const QString label = accessible ? accessible->property("name").toString() : QString();
                if (!control->enabled() && label.size() == 1) {
                    continue; // single digits of time displays
                }
                if (!query.isEmpty()) {
                    const QString text = QStringList { label, control->name(), panel->name(), section->name() }.join('\n');
                    if (!text.contains(query, Qt::CaseInsensitive)) {
                        continue;
                    }
                }
                if (count >= limit) {
                    ++skipped;
                    continue;
                }
                ++count;

                const QPointF center = toImage(item->window(), item->mapToScene(QPointF(item->width() / 2, item->height() / 2)));
                QJsonObject o {
                    { "ref", refFor(object) },
                    { "name", label.isEmpty() ? control->name() : label },
                    { "pos", QJsonArray { std::round(center.x()), std::round(center.y()) } },
                };
                const QString role = roleName(accessible);
                if (!role.isEmpty() && role != "norole") {
                    o["role"] = role;
                }
                if (!control->enabled()) {
                    o["enabled"] = false;
                }
                if (control == active) {
                    o["focused"] = true;
                }
                if (accessible) {
                    for (const char* state : { "checked", "selected", "expanded" }) {
                        if (accessible->property(state).toBool()) {
                            o[QLatin1String(state)] = true;
                        }
                    }
                    const QVariant value = accessible->property("value");
                    if (value.isValid() && !value.isNull()) {
                        o["value"] = QJsonValue::fromVariant(value);
                    }
                    const QString text = accessible->property("text").toString();
                    if (!text.isEmpty()) {
                        o["text"] = text.left(300);
                    }
                }
                items.append(o);
            }
            if (!items.isEmpty()) {
                groups.append(QJsonObject { { "section", section->name() }, { "panel", panel->name() }, { "controls", items } });
            }
        }
    }

    QJsonArray windowList;
    for (QWindow* w : shown) {
        if (w->parent()) {
            continue;
        }
        const QPointF a = toImage(w, QPointF(0, 0));
        windowList.append(QJsonObject {
                { "title", w->title() },
                { "rect", QJsonArray { std::round(a.x()), std::round(a.y()), std::round(w->width() * scale()),
                                       std::round(w->height() * scale()) } },
            });
    }

    QJsonObject result { { "windows", windowList }, { "groups", groups } };
    if (skipped) {
        result["not_shown"] = skipped;
        result["hint"] = "Use 'query' to narrow the list or raise 'limit'.";
    }
    return result;
}

static const char* BLOCKED = "A dialog is open and has to be answered first. See ui_inspect or screenshot.";

//! Events that are sent directly would reach windows behind a modal dialog
static bool isBlocked(const QWindow* window)
{
    const QWindow* modal = QGuiApplication::modalWindow();
    if (!modal) {
        return false;
    }
    for (int i = 0; window && i < 20; ++i, window = window->parent() ? window->parent() : window->transientParent()) {
        if (window == modal) {
            return false;
        }
    }
    return true;
}

QString McpUi::resolve(const QString& ref, double x, double y, bool hasPos, Target& target) const
{
    if (!ref.isEmpty()) {
        QObject* object = m_refs.value(ref);
        auto* control = dynamic_cast<INavigationControl*>(object);
        QQuickItem* item = control ? control->visualItem() : nullptr;
        if (!item || !item->window() || !item->isVisible()) {
            return "The control " + ref + " no longer exists. Call ui_inspect again.";
        }
        if (isBlocked(item->window())) {
            return BLOCKED;
        }
        target.control = object;
        target.window = item->window();
        target.pos = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
        return {};
    }

    if (!hasPos) {
        return "A ref or x and y are required.";
    }

    const QList<QWindow*> shown = windows();
    if (shown.isEmpty()) {
        return "The window is not open.";
    }
    const QPointF global = shown.front()->mapToGlobal(QPointF(x, y) / scale());
    for (auto it = shown.rbegin(); it != shown.rend(); ++it) {
        const QPointF local = (*it)->mapFromGlobal(global);
        if (QRectF(QPointF(0, 0), QSizeF((*it)->size())).contains(local)) {
            if (isBlocked(*it)) {
                return BLOCKED;
            }
            target.window = *it;
            target.pos = local;
            return {};
        }
    }
    return "The position is outside of the window.";
}

static Qt::KeyboardModifiers parseModifiers(const QString& text)
{
    Qt::KeyboardModifiers m;
    for (const QString& part : text.split('+', Qt::SkipEmptyParts)) {
        const QString p = part.trimmed().toLower();
        if (p == "ctrl" || p == "cmd") {
            m |= Qt::ControlModifier;
        } else if (p == "shift") {
            m |= Qt::ShiftModifier;
        } else if (p == "alt") {
            m |= Qt::AltModifier;
        }
    }
    return m;
}

static void sendMouse(const QPointer<QWindow>& window, QEvent::Type type, const QPointF& pos, Qt::MouseButton button,
                      Qt::MouseButtons buttons, Qt::KeyboardModifiers modifiers)
{
    if (!window) {
        return; // closed by the previous event
    }
    QMouseEvent event(type, pos, window->mapToGlobal(pos), button, buttons, modifiers);
    QCoreApplication::sendEvent(window, &event);
}

static void sendKey(const QPointer<QWindow>& window, int key, Qt::KeyboardModifiers modifiers, const QString& text)
{
    for (const QEvent::Type type : { QEvent::KeyPress, QEvent::KeyRelease }) {
        if (window) {
            QKeyEvent event(type, key, modifiers, text);
            QCoreApplication::sendEvent(window, &event);
        }
    }
}

static void click(const QPointer<QWindow>& window, const QPointF& pos, Qt::MouseButton button, Qt::KeyboardModifiers modifiers)
{
    sendMouse(window, QEvent::MouseMove, pos, Qt::NoButton, Qt::NoButton, modifiers);
    sendMouse(window, QEvent::MouseButtonPress, pos, button, button, modifiers);
    sendMouse(window, QEvent::MouseButtonRelease, pos, button, Qt::NoButton, modifiers);
}

QString McpUi::act(const QJsonObject& args)
{
    const QString action = args.value("action").toString();
    const QString ref = args.value("ref").toString();
    const bool hasPos = args.contains("x") && args.contains("y");
    const QString text = args.value("text").toString();
    const Qt::KeyboardModifiers modifiers = parseModifiers(args.value("modifiers").toString());

    Target target;
    const bool keyboard = action == "type" || action == "key";
    if (!keyboard || !ref.isEmpty() || hasPos) {
        const QString error = resolve(ref, args.value("x").toDouble(), args.value("y").toDouble(), hasPos, target);
        if (!error.isEmpty()) {
            return error;
        }
        if (auto* control = dynamic_cast<INavigationControl*>(target.control.data()); control && !control->enabled()) {
            return "The control is disabled.";
        }
    }

    if (action == "click" || action == "right_click") {
        click(target.window, target.pos, action == "click" ? Qt::LeftButton : Qt::RightButton, modifiers);
        return {};
    }
    if (action == "double_click") {
        click(target.window, target.pos, Qt::LeftButton, modifiers);
        sendMouse(target.window, QEvent::MouseButtonPress, target.pos, Qt::LeftButton, Qt::LeftButton, modifiers);
        sendMouse(target.window, QEvent::MouseButtonDblClick, target.pos, Qt::LeftButton, Qt::LeftButton, modifiers);
        sendMouse(target.window, QEvent::MouseButtonRelease, target.pos, Qt::LeftButton, Qt::NoButton, modifiers);
        return {};
    }
    if (action == "hover") {
        sendMouse(target.window, QEvent::MouseMove, target.pos, Qt::NoButton, Qt::NoButton, modifiers);
        return {};
    }
    if (action == "activate") {
        auto* control = dynamic_cast<INavigationControl*>(target.control.data());
        if (!control) {
            return "'activate' needs a ref.";
        }
        control->requestActive(false);
        control->trigger();
        return {};
    }
    if (action == "scroll") {
        const int delta = static_cast<int>(args.value("amount").toDouble(-1) * 120);
        const bool horizontal = modifiers.testFlag(Qt::AltModifier);
        QWheelEvent event(target.pos, target.window->mapToGlobal(target.pos), QPoint(), horizontal ? QPoint(delta, 0) : QPoint(0, delta),
                          Qt::NoButton, modifiers, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(target.window, &event);
        return {};
    }
    if (action == "drag") {
        if (!args.contains("to_x") || !args.contains("to_y")) {
            return "'drag' needs to_x and to_y.";
        }
        const QPointF global = mainWindow()->qWindow()->mapToGlobal(
            QPointF(args.value("to_x").toDouble(), args.value("to_y").toDouble()) / scale());
        const QPointF to = target.window->mapFromGlobal(global);
        const QPointF from = target.pos;
        constexpr int STEPS = 12;
        sendMouse(target.window, QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton, modifiers);
        sendMouse(target.window, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, modifiers);
        for (int i = 1; i <= STEPS; ++i) {
            sendMouse(target.window, QEvent::MouseMove, from + (to - from) * i / STEPS, Qt::NoButton, Qt::LeftButton, modifiers);
            QCoreApplication::processEvents(QEventLoop::ExcludeSocketNotifiers, 15);
        }
        sendMouse(target.window, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, modifiers);
        return {};
    }

    if (!keyboard) {
        return "Unknown action.";
    }

    // keyboard
    if (target.window) {
        click(target.window, target.pos, Qt::LeftButton, Qt::NoModifier);
    } else {
        const QList<QWindow*> shown = windows();
        if (shown.isEmpty()) {
            return "The window is not open.";
        }
        target.window = shown.back();
        for (QWindow* w : shown) {
            if (w == QGuiApplication::focusWindow()) {
                target.window = w;
            }
        }
    }

    if (action == "key") {
        const QKeySequence sequence = QKeySequence::fromString(text, QKeySequence::PortableText);
        if (sequence.isEmpty() || sequence[0].key() == Qt::Key_unknown) {
            return "Unknown key: " + text;
        }
        const QKeyCombination combination = sequence[0];
        QString typed;
        if (combination.keyboardModifiers() == Qt::NoModifier && combination.key() < 0x1000000) {
            typed = QChar(static_cast<ushort>(combination.key())).toLower();
        }
        sendKey(target.window, combination.key(), combination.keyboardModifiers(), typed);
        return {};
    }

    if (args.value("replace").toBool()) {
        sendKey(target.window, Qt::Key_A, Qt::ControlModifier, {});
    }
    for (const QChar c : text) {
        const bool newLine = c == '\n';
        sendKey(target.window, newLine ? int(Qt::Key_Return) : int(c.toUpper().unicode()), Qt::NoModifier,
                newLine ? QStringLiteral("\r") : QString(c));
    }
    return {};
}

QImage McpUi::screenshot(const QString& ref, QString& error)
{
    const QList<QWindow*> shown = windows();
    if (shown.isEmpty()) {
        error = "The window is not open.";
        return {};
    }

    const double s = scale();
    QImage image((QSizeF(shown.front()->size()) * s).toSize(), QImage::Format_RGB32);
    image.fill(Qt::black);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        for (QWindow* w : shown) {
            const QImage grabbed = qobject_cast<QQuickWindow*>(w)->grabWindow();
            painter.drawImage(QRectF(toImage(w, QPointF(0, 0)), QSizeF(w->size()) * s), grabbed, QRectF(grabbed.rect()));
        }
    }

    if (!ref.isEmpty()) {
        Target target;
        error = resolve(ref, 0, 0, false, target);
        if (!error.isEmpty()) {
            return {};
        }
        const QQuickItem* item = dynamic_cast<INavigationControl*>(target.control.data())->visualItem();
        const QPointF topLeft = toImage(item->window(), item->mapToScene(QPointF(0, 0)));
        const QRectF rect(topLeft, QSizeF(item->width(), item->height()) * s);
        return image.copy(rect.adjusted(-4, -4, 4, 4).toAlignedRect().intersected(image.rect()));
    }
    return image;
}
