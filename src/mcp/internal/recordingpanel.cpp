/*
* Audacity: A Digital Audio Editor
*/
#include "recordingpanel.h"

#include <algorithm>
#include <cmath>

#include <QEvent>
#include <QGuiApplication>
#include <QHash>
#include <QLocale>
#include <QPointer>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickView>
#include <QRegularExpression>
#include <QScreen>

#include "framework/global/log.h"
#include "framework/global/settings.h"

#include "playback/iplayer.h"
#include "project/iaudacityproject.h"
#include "record/recordcommands.h"
#include "trackedit/itrackeditproject.h"

#include "au3/audioanalysis.h"

using namespace au::mcp;
using namespace muse;

static constexpr int NEXT_LINE_MS = 1400;
static const Settings::Key GEOMETRY("mcp", "recordingPanel/geometry");
static constexpr int WAIT_DEFAULT_S = 45; // many MCP clients give up after a minute
static constexpr int WAIT_MAX_S = 1800;
static constexpr int CLIENT_SILENT_MS = 120000;
static constexpr double TOO_LOUD_DB = -0.5;
static constexpr double TOO_QUIET_DB = -32.0; // a whisper reaches about -20
static constexpr double SILENT_DB = -55.0;

static QString tr2(const char* en, const char* de)
{
    return QString::fromUtf8(RecordingPanel::german() ? de : en);
}

static QString asFileName(QString s)
{
    s = s.toLower();
    static const QHash<QChar, QString> REPLACE { { u'ä', "ae" }, { u'ö', "oe" }, { u'ü', "ue" }, { u'ß', "ss" } };
    for (auto it = REPLACE.begin(); it != REPLACE.end(); ++it) {
        s.replace(it.key(), it.value());
    }
    s.replace(QRegularExpression("[^a-z0-9_-]+"), "-");
    return s;
}

RecordingPanel::RecordingPanel(const modularity::ContextPtr& ctx, const std::function<bool()>& isClientBusy)
    : Contextable(ctx), m_isClientBusy(isClientBusy)
{
    m_tick.setInterval(250);
    connect(&m_tick, &QTimer::timeout, this, &RecordingPanel::ticked);

    m_saveGeometry.setSingleShot(true);
    m_saveGeometry.setInterval(500);
    connect(&m_saveGeometry, &QTimer::timeout, this, &RecordingPanel::saveGeometry);

    m_next.setSingleShot(true);
    m_next.setInterval(NEXT_LINE_MS);
    connect(&m_next, &QTimer::timeout, this, [this]() {
        if (m_state != State::Saved) {
            return;
        }
        for (int i = 1; i <= count(); ++i) {
            const int candidate = (m_index + i) % count();
            if (!m_items[candidate].done) {
                m_index = candidate;
                setState(State::Ready);
                return;
            }
        }
    });
}

RecordingPanel::~RecordingPanel()
{
    if (m_wait) {
        m_wait->reply({ { "error", "The window was closed." } });
    }
}

void RecordingPanel::init()
{
    recordController()->isRecordingChanged().onNotify(this, [this]() {
        //! NOTE Also when it was stopped in the main window or by the device
        if (!recordController()->isRecording() && (m_state == State::Recording || m_state == State::Stopping)) {
            m_state = State::Stopping;
            QTimer::singleShot(100, this, &RecordingPanel::completeTake);
        }
    });

    globalContext()->currentProjectChanged().onNotify(this, [this]() {
        if (!m_items.empty() && !globalContext()->currentProject()) {
            m_urgent = true;
            addEvent("project_closed");
            close();
        }
    });

    if (const auto input = record()->audioInput()) {
        input->recordSignalChanges().onReceive(this, [this](audio::audioch_t, const audio::MeterSignal& signal) {
            if (m_state == State::Recording) {
                const double level = std::clamp((static_cast<double>(signal.peak.pressure) + 60.0) / 60.0, 0.0, 1.0);
                m_level = std::max(level, m_level * 0.85);
                emit levelChanged();
            }
        });
    }
}

bool RecordingPanel::german()
{
    return QLocale().language() == QLocale::German || QLocale::system().language() == QLocale::German;
}

const RecordingPanel::Item& RecordingPanel::item() const
{
    static const Item EMPTY;
    return m_index >= 0 && m_index < count() ? m_items[m_index] : EMPTY;
}

QString RecordingPanel::state() const
{
    switch (m_state) {
    case State::Ready: return "ready";
    case State::Starting: return "starting";
    case State::Recording: return "recording";
    case State::Stopping: return "stopping";
    case State::Saved: return "saved";
    case State::Client: return "claude";
    case State::Rest: return "rest";
    }
    return {};
}

int RecordingPanel::doneCount() const
{
    return static_cast<int>(std::count_if(m_items.begin(), m_items.end(), [](const Item& i) { return i.done; }));
}

QString RecordingPanel::fileName() const
{
    return m_items.empty() ? QString() : item().file + "_take" + QString::number(item().take);
}

bool RecordingPanel::clientSilent() const
{
    return m_state == State::Client && !m_isClientBusy()
           && (!m_lastClientCall.isValid() || m_lastClientCall.elapsed() > CLIENT_SILENT_MS);
}

int RecordingPanel::seconds() const
{
    return m_state == State::Recording && m_recordingTime.isValid() ? static_cast<int>(m_recordingTime.elapsed() / 1000) : 0;
}

void RecordingPanel::setState(State state)
{
    m_state = state;
    m_level = 0.0;
    emit changed();
    emit ticked();
    emit levelChanged();
}

void RecordingPanel::setNotice(const QString& notice)
{
    m_notice = notice;
    emit changed();
}

// speaker

void RecordingPanel::start()
{
    if (m_state != State::Ready || m_items.empty()) {
        return;
    }
    const auto prj = globalContext()->currentTrackeditProject();
    if (!prj) {
        setNotice(tr2("No project is open.", "Es ist kein Projekt offen."));
        return;
    }
    if (m_isClientBusy()) {
        setNotice(tr2("One moment, Claude is still working.", "Moment, Claude arbeitet noch. Gleich noch einmal drücken."));
        return;
    }
    if (recordController()->isRecording()) {
        setNotice(tr2("A recording is already going on.", "Es läuft schon eine Aufnahme."));
        return;
    }

    playbackController()->stop();
    m_tracksBefore.clear();
    for (const auto& t : prj->trackList()) {
        m_tracksBefore.push_back(t.id);
        if (t.type != trackedit::TrackType::Label) { // otherwise the earlier takes would be played along
            trackPlaybackControl()->setSolo(t.id, false);
            trackPlaybackControl()->setMuted(t.id, true);
        }
    }
    playback()->player()->seek(0.0);

    m_keep = true;
    m_notice.clear();
    setState(State::Starting);

    const auto started = [this]() {
        if (m_state != State::Starting) {
            return;
        }
        if (!recordController()->isRecording()) {
            m_state = State::Ready;
            setNotice(tr2("The recording did not start. Check the microphone in the audio settings.",
                          "Die Aufnahme ist nicht gestartet. Prüfe das Mikrofon in den Audioeinstellungen."));
            return;
        }
        m_recordingTime.start();
        m_tick.start();
        setState(State::Recording);
    };
    commandDispatcher()->dispatch(record::RECORD_ON_NEW_TRACK_COMMAND)
    .onResolve(this, [started](const rcommand::Response&) { started(); })
    .onReject(this, [started](int, const std::string&) { started(); });
}

void RecordingPanel::requestStop(bool keep)
{
    if (m_state != State::Recording) {
        return;
    }
    m_keep = keep;
    setState(State::Stopping);
    commandDispatcher()->dispatch(record::RECORD_STOP_COMMAND)
    .onResolve(this, [this](const rcommand::Response&) {
        if (!recordController()->isRecording()) {
            QTimer::singleShot(100, this, &RecordingPanel::completeTake);
        }
    })
    .onReject(this, [this](int, const std::string& text) {
        LOGE() << "recording could not be stopped: " << text;
        if (recordController()->isRecording()) {
            setState(State::Recording);
        }
    });
}

void RecordingPanel::finish()
{
    requestStop(true);
}

void RecordingPanel::completeTake()
{
    if (m_state != State::Stopping) {
        return; // both the command and the notification lead here
    }

    const auto prj = globalContext()->currentTrackeditProject();
    int64_t track = -1;
    if (prj) {
        for (const auto& t : prj->trackList()) {
            if (t.type != trackedit::TrackType::Label
                && std::find(m_tracksBefore.begin(), m_tracksBefore.end(), t.id) == m_tracksBefore.end()) {
                track = t.id;
                break;
            }
        }
    }
    if (track < 0 || m_items.empty()) {
        m_state = State::Ready;
        setNotice(tr2("Nothing was recorded.", "Es wurde nichts aufgenommen."));
        return;
    }

    Item& item = m_items[m_index];
    trackPlaybackControl()->setMuted(track, true);

    if (!m_keep) {
        discard(item, track);
        setState(State::Ready);
        return;
    }

    trackeditInteraction()->changeTrackTitle(track, String::fromQString(fileName()));
    item.track = track;
    item.done = true;

    AnalysisOptions options;
    options.buckets = 1;
    const QJsonObject analysis = analyzeTrack(globalContext()->currentProject()->au3ProjectPtr(), track, options);
    const double peak = analysis.value("peak_db").toDouble(-100.0);

    QString warning;
    m_notice.clear();
    if (analysis.value("clipped_samples").toInteger() > 0 || peak > TOO_LOUD_DB) {
        warning = "too_loud";
        m_notice = tr2("Too loud, probably distorted. RESET to repeat, → to keep it.", "Zu laut, vermutlich übersteuert. RESET: neuer Versuch, →: behalten.");
    } else if (peak < SILENT_DB) {
        warning = "no_sound";
        m_notice = tr2("No sound arrived. Is the microphone on?", "Es kam kein Ton an. Ist das Mikrofon an?");
    } else if (peak < TOO_QUIET_DB) {
        warning = "too_quiet";
        m_notice = tr2("Very quiet. RESET to repeat, → to keep it.", "Sehr leise. RESET: neuer Versuch, →: behalten.");
    }

    QJsonObject take = describe(item);
    take["take"] = item.take;
    take["track"] = static_cast<qint64>(track);
    take["name"] = fileName();
    take["status"] = "recorded";
    take["length"] = analysis.value("end");
    take["peak_db"] = peak;
    if (!warning.isEmpty()) {
        take["warning"] = warning;
    }
    m_takes.append(take);

    setState(State::Saved);
    addEvent("take_recorded", take);

    if (warning.isEmpty()) {
        if (allDone()) {
            giveToClient("all_recorded");
        } else {
            m_next.start();
        }
    }
}

void RecordingPanel::discard(Item& item, int64_t track)
{
    const QString name = item.file + "_take" + QString::number(item.take);
    const auto prj = globalContext()->currentTrackeditProject();
    if (prj && prj->track(track)) { // recordings are never deleted
        trackeditInteraction()->changeTrackTitle(track, String::fromQString(tr2("DISCARDED_", "VERWORFEN_") + name));
        trackPlaybackControl()->setMuted(track, true);
    }

    QJsonObject take = describe(item);
    take["take"] = item.take;
    take["track"] = static_cast<qint64>(track);
    take["name"] = name;
    take["status"] = "discarded";
    for (qsizetype i = m_takes.size() - 1; i >= 0; --i) {
        if (m_takes.at(i).toObject().value("track").toInteger() == track) {
            m_takes.removeAt(i);
        }
    }
    m_takes.append(take);

    item.done = false;
    item.track = -1;
    ++item.take;
    addEvent("take_discarded", take);
}

void RecordingPanel::reset()
{
    m_next.stop();
    if (m_state == State::Recording) {
        requestStop(false);
        return;
    }
    if (m_state != State::Saved && !(m_state == State::Ready && item().done)) {
        return;
    }
    if (m_isClientBusy()) {
        setNotice(tr2("One moment, Claude is still working.", "Moment, Claude arbeitet noch. Gleich noch einmal drücken."));
        return;
    }
    Item& current = m_items[m_index];
    if (current.track >= 0) {
        discard(current, current.track);
    } else { // recorded in an earlier session
        current.done = false;
        ++current.take;
    }
    m_notice.clear();
    setState(State::Ready);
}

void RecordingPanel::go(int step)
{
    if (m_items.empty() || (m_state != State::Ready && m_state != State::Saved)) {
        return;
    }
    m_next.stop();
    m_notice.clear();
    m_index = ((m_index + step) % count() + count()) % count();
    setState(item().done ? State::Saved : State::Ready);
}

void RecordingPanel::pause()
{
    if (m_state == State::Ready || m_state == State::Saved) {
        m_stopped = false;
        giveToClient(allDone() ? "all_recorded" : "paused");
    }
}

void RecordingPanel::stopSession()
{
    if (m_state == State::Ready || m_state == State::Saved || m_state == State::Rest) {
        m_stopped = true;
        giveToClient("stopped");
    }
}

void RecordingPanel::resume()
{
    if (m_state != State::Rest && !clientSilent()) {
        return;
    }
    if (m_isClientBusy()) {
        return;
    }
    m_stopped = false;
    m_notice.clear();
    for (int i = 0; i < count() && item().done; ++i) {
        m_index = (m_index + 1) % count();
    }
    setState(item().done ? State::Saved : State::Ready);
    addEvent("resumed");
}

// client

void RecordingPanel::giveToClient(const QString& event)
{
    m_next.stop();
    m_notice.clear();
    m_workText.clear();
    m_workDone = 0;
    m_workTotal = 0;
    m_lastClientCall.start();
    m_tick.start();
    setState(State::Client);
    m_urgent = true;
    addEvent(event);
}

void RecordingPanel::onClientCall()
{
    m_lastClientCall.start();
}

void RecordingPanel::addEvent(const QString& event, const QJsonObject& data)
{
    QJsonObject e { { "event", event } };
    if (!data.isEmpty()) {
        e["take"] = data;
    }
    m_events.append(e);
    if (m_wait && (m_urgent || m_wait->anyEvent)) {
        deliver(false);
    }
}

void RecordingPanel::deliver(bool timeout)
{
    const std::unique_ptr<Wait> wait = std::move(m_wait);
    QJsonObject result = summary();
    if (timeout) {
        result["hint"] = "The speaker is still recording. Call 'wait' again.";
    }
    result["events"] = m_events;
    m_events = {};
    m_urgent = false;
    onClientCall();
    wait->timer.stop();
    wait->reply(result);
}

QJsonObject RecordingPanel::describe(const Item& item) const
{
    QJsonObject o { { "number", item.number }, { "figure", item.figure }, { "sentence", item.sentence }, { "text", item.text },
        { "file", item.file } };
    return o;
}

QJsonObject RecordingPanel::summary() const
{
    if (m_items.empty()) {
        return { { "state", "closed" } };
    }
    QJsonArray open;
    for (const Item& i : m_items) {
        if (!i.done) {
            open.append(i.file);
        }
    }
    return { { "state", state() }, { "recorded", doneCount() }, { "total", count() }, { "open", open } };
}

QString RecordingPanel::open(const QJsonObject& args)
{
    if (m_state == State::Starting || m_state == State::Recording || m_state == State::Stopping) {
        return "The speaker is recording.";
    }
    if (!globalContext()->currentTrackeditProject()) {
        return "No project is open. Create and save one first.";
    }

    std::vector<Item> items;
    for (const QJsonValue& v : args.value("items").toArray()) {
        const QJsonObject o = v.toObject();
        Item i;
        i.number = o.value("number").toVariant().toString();
        i.figure = o.value("figure").toString();
        i.voice = o.value("voice").toString();
        i.sentence = o.value("sentence").toVariant().toString();
        i.text = o.value("text").toString();
        i.file = asFileName(o.value("file").toString());
        if (i.file.isEmpty()) {
            i.file = asFileName(QStringList { i.number, i.figure, i.sentence }.join('_'));
        }
        i.take = std::max(1, o.value("take").toInt(1));
        i.done = o.value("done").toBool();
        if (i.text.isEmpty()) {
            return QString("Item %1 has no text.").arg(items.size() + 1);
        }
        for (const Item& other : items) {
            if (other.file == i.file) {
                return "Two items have the same file name: " + i.file;
            }
        }
        items.push_back(i);
    }
    if (items.empty()) {
        return "The list is empty.";
    }

    m_next.stop();
    m_items = std::move(items);
    m_title = args.value("title").toString();
    m_index = 0;
    while (m_index < count() - 1 && item().done) {
        ++m_index;
    }
    m_stopped = false;
    m_notice.clear();
    m_takes = {};
    m_events = {};
    m_urgent = false;
    setState(item().done ? State::Saved : State::Ready);
    show();
    return {};
}

void RecordingPanel::show()
{
    QRect restore;
    if (!m_view) {
        m_view = std::make_unique<QQuickView>();
        m_view->setFlags(Qt::Window | Qt::WindowStaysOnTopHint);
        m_view->setResizeMode(QQuickView::SizeRootObjectToView);
        m_view->setMinimumSize(QSize(520, 460));
        m_view->resize(760, 620);
        m_view->setColor(QColor("#22252b"));
        //! NOTE Where the speaker put it last time, if that screen is still there
        const QStringList saved = QString::fromStdString(settings()->value(GEOMETRY).toString()).split(',');
        QRect geometry;
        if (saved.size() == 4) {
            geometry = QRect(saved[0].toInt(), saved[1].toInt(), saved[2].toInt(), saved[3].toInt());
        }
        QScreen* screen = geometry.isValid() ? QGuiApplication::screenAt(geometry.center()) : nullptr;
        if (screen) {
            //! NOTE Set again once the window exists, screens may have different scaling
            restore = geometry.intersected(screen->availableGeometry());
            m_view->setScreen(screen);
            m_view->setGeometry(restore);
        } else if (const QWindow* main = mainWindow()->qWindow()) {
            m_view->setScreen(main->screen());
            m_view->setPosition(main->geometry().center() - QPoint(m_view->width() / 2, m_view->height() / 2));
        }
        m_view->installEventFilter(this);
        connect(qGuiApp, &QGuiApplication::focusWindowChanged, this, &RecordingPanel::updateOnTop);
        m_view->setInitialProperties({ { "panel", QVariant::fromValue<QObject*>(this) } });
        m_view->setSource(QUrl("qrc:/mcp/RecordingPanel.qml"));
        for (const QQmlError& e : m_view->errors()) {
            LOGE() << e.toString();
        }
    }
    m_view->setTitle(m_title.isEmpty() ? tr2("Recording", "Aufnahme") : m_title);
    m_view->show();
    if (restore.isValid()) {
        m_view->setGeometry(restore);
    }
    m_view->raise();
    m_view->requestActivate();
}

void RecordingPanel::startMove()
{
    if (m_view) {
        m_view->startSystemMove();
    }
}

void RecordingPanel::saveGeometry()
{
    if (m_view && m_view->isVisible() && m_view->windowState() == Qt::WindowNoState) {
        const QRect g = m_view->geometry();
        settings()->setSharedValue(GEOMETRY, Val(QString("%1,%2,%3,%4").arg(g.x()).arg(g.y()).arg(g.width()).arg(g.height()).toStdString()));
    }
}

void RecordingPanel::updateOnTop()
{
    //! NOTE Dialogs may block the panel and must not be hidden behind it
    const bool onTop = !QGuiApplication::modalWindow();
    if (m_view && m_view->flags().testFlag(Qt::WindowStaysOnTopHint) != onTop) {
        const QRect geometry = m_view->geometry(); // Qt does not keep it exactly
        m_view->setFlag(Qt::WindowStaysOnTopHint, onTop);
        m_view->setGeometry(geometry);
    }
}

void RecordingPanel::close()
{
    m_next.stop();
    m_tick.stop();
    m_items.clear();
    m_index = 0;
    m_state = State::Ready;
    if (m_view) {
        m_view->hide();
    }
    emit changed();
}

bool RecordingPanel::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::WindowBlocked || event->type() == QEvent::WindowUnblocked) {
        QTimer::singleShot(0, this, &RecordingPanel::updateOnTop);
    }
    if ((event->type() == QEvent::Move || event->type() == QEvent::Resize) && watched == m_view.get()) {
        m_saveGeometry.start();
    }
    if (event->type() == QEvent::Close && watched == m_view.get()) {
        if (!m_items.empty() && !m_stopped) {
            stopSession(); // does nothing during a recording
            event->ignore();
            return true;
        }
        if (m_state == State::Client && !clientSilent()) { // the client closes the window when it has finished
            event->ignore();
            return true;
        }
        QTimer::singleShot(0, this, &RecordingPanel::close);
    }
    return QObject::eventFilter(watched, event);
}

void RecordingPanel::call(const QJsonObject& args, const Reply& reply)
{
    const QString action = args.value("action").toString();

    if (action == "open") {
        const QString error = open(args);
        if (!error.isEmpty()) {
            reply({ { "error", error } });
            return;
        }
        QJsonObject result = summary();
        result["hint"] = "Call 'wait' now. The speaker starts and stops the recordings in the panel.";
        reply(result);
        return;
    }

    if (action == "status") {
        QJsonObject result = summary();
        result["takes"] = m_takes;
        reply(result);
        return;
    }

    if (m_items.empty()) {
        reply({ { "error", "The panel is not open." } });
        return;
    }

    if (action == "wait") {
        if (m_wait) {
            deliver(true);
        }
        m_wait = std::make_unique<Wait>();
        m_wait->reply = reply;
        m_wait->anyEvent = args.value("until").toString() == "take";
        if (m_urgent || (m_wait->anyEvent && !m_events.isEmpty())) {
            deliver(false);
            return;
        }
        m_wait->timer.setSingleShot(true);
        connect(&m_wait->timer, &QTimer::timeout, this, [this]() { deliver(true); });
        m_wait->timer.start(std::clamp(args.value("timeout").toInt(WAIT_DEFAULT_S), 1, WAIT_MAX_S) * 1000);
        return;
    }

    if (action == "progress") {
        if (m_state != State::Client && m_state != State::Rest) {
            reply({ { "error", "The speaker is recording or ready to record. Do the work in a pause." } });
            return;
        }
        m_workText = args.value("text").toString();
        m_workDone = args.value("step").toInt();
        m_workTotal = args.value("steps").toInt();
        setState(State::Client);
        reply({ { "ok", true } });
        return;
    }

    if (action == "ready") {
        if (m_state == State::Client) {
            m_workText = args.value("text").toString();
            m_workDone = 0;
            m_workTotal = 0;
            setState(State::Rest);
        }
        reply(summary());
        return;
    }

    if (action == "close") {
        if (m_state == State::Starting || m_state == State::Recording || m_state == State::Stopping) {
            reply({ { "error", "The speaker is recording." } });
            return;
        }
        QJsonObject result = summary();
        result["takes"] = m_takes;
        close();
        result["state"] = "closed";
        reply(result);
        return;
    }

    reply({ { "error", "Unknown action." } });
}
