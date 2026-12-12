/*
* Audacity: A Digital Audio Editor
*/
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QTimer>

#include "framework/global/async/asyncable.h"
#include "framework/global/io/ifilesystem.h"
#include "framework/global/modularity/ioc.h"
#include "framework/rcommand/icommanddispatcher.h"
#include "framework/rcommand/icommandsregister.h"
#include "framework/rcommand/icommandsstate.h"
#include "framework/ui/imainwindow.h"

#include "context/iglobalcontext.h"
#include "effects/effects_base/ieffectexecutionscenario.h"
#include "effects/effects_base/ieffectsprovider.h"
#include "importexport/export/iexporter.h"
#include "importexport/export/iffmpegoptionsaccessor.h"
#include "playback/iplayback.h"
#include "playback/iplaybackcontroller.h"
#include "playback/itrackplaybackcontrol.h"
#include "project/iprojectfilescontroller.h"
#include "record/irecordcontroller.h"
#include "trackedit/iprojecthistory.h"
#include "trackedit/iselectioncontroller.h"
#include "trackedit/itrackeditinteraction.h"

#include "mcpsourcefiles.h"

namespace au::mcp {
class McpInteractive;
class McpSession;
class McpUi;
class OriginalGuard;
class RecordingPanel;

class IMcpHost
{
public:
    virtual ~IMcpHost() = default;

    virtual std::vector<McpSession*> sessions() const = 0;
    virtual void setDefaultSession(McpSession* session) = 0;
    virtual McpSourceFiles& sourceFiles() = 0;
};

//! Carries out the tools for one project window
class McpSession : public QObject, public muse::Contextable, public muse::async::Asyncable
{
    muse::GlobalInject<muse::rcommand::ICommandsRegister> commandsRegister;
    muse::GlobalInject<effects::IEffectsProvider> effectsProvider;
    muse::GlobalInject<importexport::IFFmpegOptionsAccessor> ffmpegOptionsAccessor;

    muse::ContextInject<muse::rcommand::ICommandDispatcher> commandDispatcher { this };
    muse::ContextInject<muse::rcommand::ICommandsState> commandsState { this };
    muse::ContextInject<muse::ui::IMainWindow> mainWindow { this };
    muse::ContextInject<context::IGlobalContext> globalContext { this };
    muse::ContextInject<effects::IEffectExecutionScenario> effectExecutionScenario { this };
    muse::ContextInject<importexport::IExporter> exporter { this };
    muse::ContextInject<playback::IPlayback> playback { this };
    muse::ContextInject<playback::IPlaybackController> playbackController { this };
    muse::ContextInject<playback::ITrackPlaybackControl> trackPlaybackControl { this };
    muse::ContextInject<project::IProjectFilesController> projectFilesController { this };
    muse::ContextInject<record::IRecordController> recordController { this };
    muse::ContextInject<trackedit::IProjectHistory> projectHistory { this };
    muse::ContextInject<trackedit::ISelectionController> selectionController { this };
    muse::ContextInject<trackedit::ITrackeditInteraction> trackeditInteraction { this };

public:
    using Reply = std::function<void(const QJsonObject&)>;

    McpSession(const muse::modularity::ContextPtr& ctx, const std::shared_ptr<McpInteractive>& interactive);
    ~McpSession() override;

    void init();
    void setHost(IMcpHost* host) { m_host = host; }

    int windowId() const;
    bool isActiveWindow() const;
    bool hasProject() const;

    //! Replies exactly once, also while the action is still going on
    void call(const QString& tool, const QJsonObject& args, const Reply& reply);

    QJsonObject status() const;

private:
    struct Running {
        QString tool;
        Reply reply; // empty after the reply was sent
        QElapsedTimer time;
        size_t dialogsAtStart = 0;
        int dialogTicks = 0;
        QStringList messages;
        std::unique_ptr<McpSourceFiles::WriteLock> lock;
    };

    void start(const QString& tool, const QJsonObject& args, const Reply& reply);
    void finish(QJsonObject result);
    void watch();
    void pollUntil(const std::function<bool()>& condition, int timeoutMs, const std::function<void(bool ok)>& then);

    void touch();
    bool isMcpActive() const;
    void onHistoryChanged();
    QString checkWrite(const QString& path) const;
    QJsonObject openDialog() const;
    void muteOriginals();
    void deselectOriginals();

    // tools that only look or that work while an action is going on
    bool runPassive(const QString& tool, const QJsonObject& args, const Reply& reply);
    QJsonObject getProject(const QJsonObject& args) const;
    QJsonObject listCommands(const QJsonObject& args) const;
    QJsonObject listEffects(const QJsonObject& args) const;
    QJsonObject describeEffect(const QJsonObject& args) const;
    QJsonObject analyze(const QJsonObject& args) const;
    QJsonObject takeScreenshot(const QJsonObject& args);
    void dialog(const QJsonObject& args, const Reply& reply);
    void waitForResult(const Reply& reply);

    // tools that change something
    void runActive(const QString& tool, const QJsonObject& args);
    void project(const QJsonObject& args);
    void openInWindow(const std::function<void(McpSession*)>& open, bool newWindowExpected);
    void importAudio(const QJsonObject& args);
    void doImport(const QStringList& files);
    QJsonObject exportAudio(const QJsonObject& args);
    QJsonObject select(const QJsonObject& args);
    QJsonObject track(const QJsonObject& args);
    void runCommand(const QJsonObject& args);
    QJsonObject applyEffect(const QJsonObject& args);
    void transport(const QJsonObject& args);
    QJsonObject history(const QJsonObject& args);
    QJsonObject settings(const QJsonObject& args);
    void uiAction(const QJsonObject& args);

    trackedit::ITrackeditProjectPtr trackeditProject() const;
    QJsonObject selection() const;
    std::optional<effects::EffectMeta> findEffect(const QString& name, QString& error) const;
    std::optional<muse::rcommand::CommandInfo> findCommand(const QString& name) const;
    //! Ids from the arguments, or all audio tracks except originals. Sets error if an id is wrong.
    trackedit::TrackIdList audioTracks(const QJsonValue& ids, QString& error) const;
    void dispatch(const muse::rcommand::Command& command, const muse::rcommand::Params& params = {});

    IMcpHost* m_host = nullptr;
    std::shared_ptr<McpInteractive> m_interactive;
    std::shared_ptr<OriginalGuard> m_guard;
    std::unique_ptr<McpUi> m_ui;
    std::unique_ptr<RecordingPanel> m_recordingPanel;

    std::optional<Running> m_running;
    std::optional<QJsonObject> m_lastResult; // of an action whose call was answered before it had finished
    QTimer m_watch;
    QElapsedTimer m_lastActivity;
    std::function<std::optional<int>(const std::string&, const muse::IInteractive::ButtonDatas&)> m_autoAnswer;
    bool m_guardQueued = false;
};
}
