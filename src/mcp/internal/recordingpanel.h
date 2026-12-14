/*
* Audacity: A Digital Audio Editor
*/
#pragma once

#include <functional>
#include <memory>
#include <vector>

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QTimer>

#include "framework/global/async/asyncable.h"
#include "framework/global/modularity/ioc.h"
#include "framework/rcommand/icommanddispatcher.h"
#include "framework/ui/imainwindow.h"

#include "context/iglobalcontext.h"
#include "playback/iplayback.h"
#include "playback/iplaybackcontroller.h"
#include "playback/itrackplaybackcontrol.h"
#include "record/irecord.h"
#include "record/irecordcontroller.h"
#include "trackedit/itrackeditinteraction.h"

class QQuickView;

namespace au::mcp {
//! A window that leads a speaker through a list of lines. The client hands over the list and is told about the takes.
//! Recording is started and stopped by the speaker only, without a detour through the client.
class RecordingPanel : public QObject, public muse::Contextable, public muse::async::Asyncable
{
    Q_OBJECT

    Q_PROPERTY(bool german READ german CONSTANT)
    Q_PROPERTY(QString title READ title NOTIFY changed)
    //! ready, starting, recording, stopping, saved, claude (the client works), rest (the client has finished)
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(int index READ index NOTIFY changed)
    Q_PROPERTY(int count READ count NOTIFY changed)
    Q_PROPERTY(int doneCount READ doneCount NOTIFY changed)
    Q_PROPERTY(QString number READ number NOTIFY changed)
    Q_PROPERTY(QString figure READ figure NOTIFY changed)
    Q_PROPERTY(QString voice READ voice NOTIFY changed)
    Q_PROPERTY(QString sentence READ sentence NOTIFY changed)
    Q_PROPERTY(QString text READ text NOTIFY changed)
    Q_PROPERTY(QString fileName READ fileName NOTIFY changed)
    Q_PROPERTY(QString notice READ notice NOTIFY changed)
    Q_PROPERTY(bool allDone READ allDone NOTIFY changed)
    Q_PROPERTY(bool stopped READ stopped NOTIFY changed)
    Q_PROPERTY(QString workText READ workText NOTIFY changed)
    Q_PROPERTY(int workDone READ workDone NOTIFY changed)
    Q_PROPERTY(int workTotal READ workTotal NOTIFY changed)
    Q_PROPERTY(bool clientSilent READ clientSilent NOTIFY ticked)
    Q_PROPERTY(int seconds READ seconds NOTIFY ticked)
    Q_PROPERTY(double level READ level NOTIFY levelChanged)

    muse::ContextInject<context::IGlobalContext> globalContext { this };
    muse::ContextInject<muse::rcommand::ICommandDispatcher> commandDispatcher { this };
    muse::ContextInject<muse::ui::IMainWindow> mainWindow { this };
    muse::ContextInject<playback::IPlayback> playback { this };
    muse::ContextInject<playback::IPlaybackController> playbackController { this };
    muse::ContextInject<playback::ITrackPlaybackControl> trackPlaybackControl { this };
    muse::ContextInject<record::IRecord> record { this };
    muse::ContextInject<record::IRecordController> recordController { this };
    muse::ContextInject<trackedit::ITrackeditInteraction> trackeditInteraction { this };

public:
    using Reply = std::function<void(const QJsonObject&)>;

    RecordingPanel(const muse::modularity::ContextPtr& ctx, const std::function<bool()>& isClientBusy);
    ~RecordingPanel() override;

    void init();

    void call(const QJsonObject& args, const Reply& reply);
    //! Any call shows that the client is alive
    void onClientCall();
    bool isSpeakersTurn() const { return !m_items.empty() && m_state != State::Client; }

    // speaker
    Q_INVOKABLE void start();
    Q_INVOKABLE void finish();
    Q_INVOKABLE void reset();
    Q_INVOKABLE void go(int step);
    Q_INVOKABLE void pause();
    Q_INVOKABLE void stopSession();
    Q_INVOKABLE void resume();
    Q_INVOKABLE void startMove();

    static bool german();
    QString title() const { return m_title; }
    QString state() const;
    int index() const { return m_index; }
    int count() const { return static_cast<int>(m_items.size()); }
    int doneCount() const;
    QString number() const { return item().number; }
    QString figure() const { return item().figure; }
    QString voice() const { return item().voice; }
    QString sentence() const { return item().sentence; }
    QString text() const { return item().text; }
    QString fileName() const;
    QString notice() const { return m_notice; }
    bool allDone() const { return count() > 0 && doneCount() == count(); }
    bool stopped() const { return m_stopped; }
    QString workText() const { return m_workText; }
    int workDone() const { return m_workDone; }
    int workTotal() const { return m_workTotal; }
    bool clientSilent() const;
    int seconds() const;
    double level() const { return m_level; }

signals:
    void changed();
    void ticked();
    void levelChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum class State {
        Ready,
        Starting,
        Recording,
        Stopping,
        Saved,
        Client,
        Rest
    };

    struct Item {
        QString number;
        QString figure;
        QString voice;
        QString sentence;
        QString text;
        QString file; // without take number
        int take = 1;
        bool done = false;
        int64_t track = -1; // of the valid take
    };

    struct Wait {
        Reply reply;
        bool anyEvent = false;
        QTimer timer;
    };

    const Item& item() const;
    QString open(const QJsonObject& args);
    void close();
    void updateOnTop();
    void saveGeometry();
    void show();
    void setState(State state);
    void setNotice(const QString& notice);

    void requestStop(bool keep);
    void completeTake();
    void discard(Item& item, int64_t track);
    void giveToClient(const QString& event);
    void addEvent(const QString& event, const QJsonObject& data = {});
    void deliver(bool timeout);
    QJsonObject summary() const;
    QJsonObject describe(const Item& item) const;

    const std::function<bool()> m_isClientBusy;
    std::unique_ptr<QQuickView> m_view;

    QString m_title;
    std::vector<Item> m_items;
    int m_index = 0;
    State m_state = State::Ready;
    QString m_notice;
    bool m_stopped = false;
    bool m_keep = true;
    std::vector<int64_t> m_tracksBefore;

    QString m_workText;
    int m_workDone = 0;
    int m_workTotal = 0;

    QJsonArray m_takes;  // all of them
    QJsonArray m_events; // not yet delivered
    bool m_urgent = false; // an event that the client has to react to
    std::unique_ptr<Wait> m_wait;

    QTimer m_tick;
    QTimer m_saveGeometry;
    QTimer m_next; // moves on to the next line
    QElapsedTimer m_recordingTime;
    QElapsedTimer m_lastClientCall;
    double m_level = 0.0;
};
}
