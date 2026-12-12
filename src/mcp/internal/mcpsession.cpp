/*
* Audacity: A Digital Audio Editor
*/
#include "mcpsession.h"

#include <algorithm>
#include <cmath>
#include <set>

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QUrl>

#include "framework/global/log.h"
#include "framework/global/settings.h"
#include "framework/global/translation.h"

#include "importexport/export/exportcommands.h"
#include "importexport/export/types/exportformatsettings.h"
#include "importexport/export/types/exporttypes.h"
#include "playback/iplayer.h"
#include "project/iaudacityproject.h"
#include "project/projectcommands.h"
#include "record/recordcommands.h"
#include "trackedit/itrackeditproject.h"
#include "trackedit/trackeditutils.h"

#include "au3/audioanalysis.h"
#include "au3/effectdescription.h"
#include "au3/noiseprofile.h"
#include "au3/originalguard.h"
#include "mcpinteractive.h"
#include "mcpjson.h"
#include "mcpui.h"
#include "recordingpanel.h"

using namespace au::mcp;
using namespace au::trackedit;
using namespace muse;
using namespace muse::rcommand;

static constexpr int WATCH_INTERVAL_MS = 150;
static constexpr int REPLY_LATEST_MS = 45000; // MCP clients give up after about a minute
static constexpr int ACTIVE_AFTER_CALL_MS = 2500; // what the user interface does late still belongs to the action
static constexpr int UI_SETTLE_MS = 400;
static const std::string SETTINGS_MODULE("mcp");
static const Uri PROGRESS_URI("muse://interactive/progress");

static QJsonObject makeError(const QString& text)
{
    return { { "error", text } };
}

static QJsonObject makeResult(const Ret& ret, const QString& fallback = "The action failed.")
{
    if (ret) {
        return { { "ok", true } };
    }
    if (ret.code() == int(Ret::Code::Cancel)) {
        return makeError("Cancelled.");
    }
    const QString text = QString::fromStdString(ret.text());
    return makeError(text.isEmpty() ? fallback : text);
}

static double ms(double seconds)
{
    return std::round(seconds * 1000.0) / 1000.0;
}

static bool matches(const QString& query, const QString& text)
{
    for (const QString& word : query.split(' ', Qt::SkipEmptyParts)) {
        if (!text.contains(word, Qt::CaseInsensitive)) {
            return false;
        }
    }
    return true;
}

McpSession::McpSession(const modularity::ContextPtr& ctx, const std::shared_ptr<McpInteractive>& interactive)
    : Contextable(ctx), m_interactive(interactive), m_guard(std::make_shared<OriginalGuard>(ctx)), m_ui(std::make_unique<McpUi>(ctx))
{
    m_watch.setInterval(WATCH_INTERVAL_MS);
    connect(&m_watch, &QTimer::timeout, this, &McpSession::watch);
}

McpSession::~McpSession()
{
    m_interactive->setHooks({});
    if (m_running && m_running->reply) {
        m_running->reply(makeError("The window was closed."));
    }
}

void McpSession::init()
{
    m_guard->init();
    projectHistory()->historyChanged().onReceive(this, [this](HistoryEvent) { onHistoryChanged(); });

    McpInteractive::Hooks hooks;
    hooks.isMcpActive = [this]() {
        //! NOTE While somebody records alone, they have to see the dialogs themselves
        return m_running || (isMcpActive() && !(m_recordingPanel && m_recordingPanel->isSpeakersTurn()));
    };
    hooks.onMessage = [this](const QString& message) {
        LOGI() << "message during an MCP action: " << message;
        if (m_running) {
            m_running->messages << message;
        }
    };
    hooks.autoAnswer = [this](const std::string& title, const IInteractive::ButtonDatas& buttons) -> std::optional<int> {
        return m_autoAnswer ? m_autoAnswer(title, buttons) : std::nullopt;
    };
    hooks.checkWrite = [this](const QString& path) { return checkWrite(path); };
    hooks.checkButton = [this](const std::string& title, int button) -> QString {
        if (button == int(IInteractive::Button::Yes)
            && title == muse::trc("appshell/autorecovery", "Are you sure you want to discard the selected projects?")) {
            return "Refused: the projects may contain recordings that exist nowhere else. Only the user can discard them.";
        }
        if ((button == int(IInteractive::Button::DontSave) || button == int(IInteractive::Button::Discard))
            && m_guard->hasAudioWithoutFile()) {
            return "Refused: the project contains audio that exists nowhere else (for example a recording). Save the project instead.";
        }
        return {};
    };
    m_interactive->setHooks(hooks);

    m_recordingPanel = std::make_unique<RecordingPanel>(iocContext(), [this]() { return m_running.has_value(); });
    m_recordingPanel->init();
}

int McpSession::windowId() const
{
    return static_cast<int>(iocContext()->id);
}

bool McpSession::isActiveWindow() const
{
    const QWindow* w = mainWindow()->qWindow();
    return w && w->isActive();
}

bool McpSession::hasProject() const
{
    return globalContext()->currentProject() != nullptr;
}

ITrackeditProjectPtr McpSession::trackeditProject() const
{
    return globalContext()->currentTrackeditProject();
}

// running an action

void McpSession::touch()
{
    m_lastActivity.start();
}

bool McpSession::isMcpActive() const
{
    return m_running || (m_lastActivity.isValid() && m_lastActivity.elapsed() < ACTIVE_AFTER_CALL_MS);
}

void McpSession::onHistoryChanged()
{
    if (m_running) {
        return; // finish() takes care
    }
    if (!isMcpActive()) {
        m_guard->userChangedProject();
        return;
    }
    if (!m_guardQueued) {
        m_guardQueued = true;
        QTimer::singleShot(0, this, [this]() {
            m_guardQueued = false;
            if (!m_running) {
                m_guard->end();
            }
        });
    }
}

QString McpSession::checkWrite(const QString& path) const
{
    if (m_host && m_host->sourceFiles().contains(path)) {
        return "Refused: this file was imported as source audio and is kept as the original. Choose another name.";
    }
    return {};
}

QJsonObject McpSession::openDialog() const
{
    if (m_interactive->hasRequest()) {
        return m_interactive->requestInfo();
    }
    const Uri uri = m_interactive->currentUri().val;
    if (m_interactive->isCurrentUriDialog().val && uri != PROGRESS_URI) {
        return {
            { "type", "window" },
            { "uri", QString::fromStdString(uri.toString()) },
            { "hint", "Use ui_inspect, ui_action and screenshot." }
        };
    }
    return {};
}

void McpSession::call(const QString& tool, const QJsonObject& args, const Reply& reply)
{
    m_recordingPanel->onClientCall();
    if (runPassive(tool, args, reply)) {
        return;
    }

    if (m_running) {
        if (tool == "ui_action") { // operates the dialog of the action that is going on
            touch();
            const QString error = m_ui->act(args);
            if (!error.isEmpty()) {
                reply(makeError(error));
                return;
            }
            QTimer::singleShot(UI_SETTLE_MS, this, [this, reply]() {
                if (!m_running && m_lastResult) {
                    waitForResult(reply);
                } else {
                    QJsonObject result { { "ok", true } };
                    if (const QJsonObject d = openDialog(); !d.isEmpty()) {
                        result["dialog"] = d;
                    }
                    reply(result);
                }
            });
            return;
        }
        QJsonObject result = makeError("'" + m_running->tool + "' is still going on. Use the 'dialog' tool with action 'wait' or 'get'.");
        if (const QJsonObject d = openDialog(); !d.isEmpty()) {
            result["dialog"] = d;
        }
        reply(result);
        return;
    }

    start(tool, args, reply);
}

void McpSession::start(const QString& tool, const QJsonObject& args, const Reply& reply)
{
    m_lastResult.reset();
    m_running.emplace();
    m_running->tool = tool;
    m_running->reply = reply;
    m_running->time.start();
    m_running->dialogsAtStart = m_interactive->stack().size();
    if (m_host) {
        m_running->lock = std::make_unique<McpSourceFiles::WriteLock>(m_host->sourceFiles());
    }
    m_watch.start();
    touch();

    m_guard->begin();
    runActive(tool, args);
}

void McpSession::finish(QJsonObject result)
{
    IF_ASSERT_FAILED(m_running) {
        return;
    }

    QStringList messages = m_running->messages;
    messages << m_guard->end();
    if (hasProject()) {
        deselectOriginals();
    }

    const Reply reply = m_running->reply;
    m_running.reset();
    m_watch.stop();
    touch();

    if (!messages.isEmpty()) {
        result["messages"] = QJsonArray::fromStringList(messages);
    }
    if (const QJsonObject d = openDialog(); !d.isEmpty()) {
        result["dialog"] = d;
    }

    if (reply) {
        reply(result);
    } else {
        m_lastResult = result;
    }
}

void McpSession::watch()
{
    if (!m_running || !m_running->reply) {
        return;
    }

    const bool dialog = m_interactive->hasRequest()
                        || (m_interactive->stack().size() > m_running->dialogsAtStart && !openDialog().isEmpty());
    m_running->dialogTicks = dialog ? m_running->dialogTicks + 1 : 0;

    QJsonObject result;
    if (m_running->dialogTicks >= 3) {
        result = { { "status", "waiting_for_dialog" }, { "dialog", openDialog() } };
    } else if (m_running->time.elapsed() > REPLY_LATEST_MS) {
        result = { { "status", "running" }, { "hint", "Use the 'dialog' tool with action 'wait' to get the result." } };
    } else {
        return;
    }

    const Reply reply = std::exchange(m_running->reply, {});
    reply(result);
}

void McpSession::pollUntil(const std::function<bool()>& condition, int timeoutMs, const std::function<void(bool)>& then)
{
    auto* timer = new QTimer(this);
    auto time = std::make_shared<QElapsedTimer>();
    time->start();
    connect(timer, &QTimer::timeout, this, [timer, time, condition, timeoutMs, then]() {
        const bool ok = condition();
        if (ok || time->elapsed() > timeoutMs) {
            timer->stop();
            timer->deleteLater();
            then(ok);
        }
    });
    timer->start(100);
}

void McpSession::waitForResult(const Reply& reply)
{
    pollUntil([this]() { return !m_running || m_interactive->hasRequest(); }, REPLY_LATEST_MS, [this, reply](bool ok) {
        if (m_interactive->hasRequest()) {
            reply({ { "status", "waiting_for_dialog" }, { "dialog", openDialog() } });
        } else if (!ok) {
            reply({ { "status", "running" } });
        } else if (m_lastResult) {
            const QJsonObject result = *m_lastResult;
            m_lastResult.reset();
            reply(result);
        } else {
            QJsonObject result { { "status", "idle" } };
            if (const QJsonObject d = openDialog(); !d.isEmpty()) {
                result["dialog"] = d;
            }
            reply(result);
        }
    });
}

// passive tools

bool McpSession::runPassive(const QString& tool, const QJsonObject& args, const Reply& reply)
{
    static const QStringList NEED_PROJECT { "get_project", "analyze_audio" };
    if (NEED_PROJECT.contains(tool) && !trackeditProject()) {
        reply(makeError("No project is open. Use 'project' or 'import_audio'."));
        return true;
    }

    if (tool == "analyze_audio" && m_running) {
        reply(makeError("'" + m_running->tool + "' is still going on. Use the 'dialog' tool with action 'wait'."));
    } else if (tool == "get_project") {
        reply(getProject(args));
    } else if (tool == "list_commands") {
        reply(listCommands(args));
    } else if (tool == "list_effects") {
        reply(listEffects(args));
    } else if (tool == "describe_effect") {
        reply(describeEffect(args));
    } else if (tool == "analyze_audio") {
        reply(analyze(args));
    } else if (tool == "ui_inspect") {
        reply(m_ui->inspect(args.value("query").toString(), std::clamp(args.value("limit").toInt(150), 1, 1000)));
    } else if (tool == "screenshot") {
        reply(takeScreenshot(args));
    } else if (tool == "recording_panel") {
        m_recordingPanel->call(args, reply);
    } else if (tool == "dialog") {
        dialog(args, reply);
    } else {
        return false;
    }
    return true;
}

QJsonObject McpSession::status() const
{
    QJsonObject s { { "window", windowId() } };
    if (const auto prj = globalContext()->currentProject()) {
        if (prj->isNewlyCreated()) {
            s["project"] = "New project";
            s["never_saved"] = true;
        } else {
            s["project"] = prj->displayName();
            s["path"] = QDir::toNativeSeparators(prj->path().toQString());
        }
        s["unsaved_changes"] = prj->hasUnsavedChanges();
        if (const auto te = trackeditProject()) {
            s["tracks"] = int(te->trackIdList().size());
            s["length"] = ms(te->totalTime().to_double());
        }
        s["playback"] = playbackController()->isPlaying() ? "playing" : playbackController()->isPaused() ? "paused" : "stopped";
        s["recording"] = recordController()->isRecording();
        if (const auto state = globalContext()->playbackState()) {
            s["position"] = ms(state->playbackPosition().to_double());
        }
    } else {
        s["project"] = QJsonValue::Null;
    }
    if (m_running && m_running->time.elapsed() > 5000) {
        s["running"] = m_running->tool;
    }
    if (const QJsonObject d = openDialog(); !d.isEmpty()) {
        s["dialog"] = d;
    }
    return s;
}

QJsonObject McpSession::selection() const
{
    QJsonObject s;
    QJsonArray tracks;
    for (const TrackId id : selectionController()->selectedTracks()) {
        tracks.append(static_cast<qint64>(id));
    }
    s["tracks"] = tracks;
    if (!selectionController()->timeSelectionIsEmpty()) {
        s["start"] = ms(selectionController()->dataSelectedStartTime().to_double());
        s["end"] = ms(selectionController()->dataSelectedEndTime().to_double());
    }
    QJsonArray clips;
    for (const ClipKey& key : selectionController()->selectedClips()) {
        clips.append(QJsonObject { { "track", static_cast<qint64>(key.trackId) }, { "clip", static_cast<qint64>(key.itemId) } });
    }
    if (!clips.isEmpty()) {
        s["clips"] = clips;
    }
    return s;
}

QJsonObject McpSession::getProject(const QJsonObject& args) const
{
    const bool withClips = args.value("include_clips").toBool(true);
    const auto prj = trackeditProject();

    QJsonArray tracks;
    for (const au::trackedit::Track& t : prj->trackList()) {
        QJsonObject o { { "id", static_cast<qint64>(t.id) }, { "title", t.title.toQString() } };
        if (t.type == TrackType::Label) {
            o["type"] = "label";
            if (withClips) {
                QJsonArray labels;
                for (const au::trackedit::Label& l : prj->labelList(t.id)) {
                    labels.append(QJsonObject { { "id", static_cast<qint64>(l.key.itemId) }, { "title", l.title.toQString() },
                                      { "start", ms(l.startTime) }, { "end", ms(l.endTime) } });
                }
                o["labels"] = labels;
            }
            tracks.append(o);
            continue;
        }

        o["type"] = t.type == TrackType::Stereo ? "stereo" : "mono";
        o["role"] = m_guard->role(t.id);
        o["sample_rate"] = static_cast<qint64>(t.rate);
        o["mute"] = trackPlaybackControl()->muted(t.id);
        o["solo"] = trackPlaybackControl()->solo(t.id);
        o["volume_db"] = std::round(trackPlaybackControl()->volume(t.id) * 10.0) / 10.0;
        o["pan"] = std::round(trackPlaybackControl()->pan(t.id) * 100.0);
        if (withClips) {
            QJsonArray clips;
            for (const au::trackedit::Clip& c : prj->clipList(t.id)) {
                QJsonObject clip { { "id", static_cast<qint64>(c.key.itemId) }, { "title", c.title.toQString() },
                    { "start", ms(c.startTime) }, { "end", ms(c.endTime) } };
                if (c.pitch != 0) {
                    clip["pitch_cents"] = c.pitch;
                }
                if (std::abs(c.speed - 1.0) > 1e-6) {
                    clip["stretch"] = c.speed;
                }
                clips.append(clip);
            }
            o["clips"] = clips;
        }
        tracks.append(o);
    }

    const TimeSignature ts = prj->timeSignature();
    QJsonObject result = status();
    result["tracks"] = tracks;
    result["selection"] = selection();
    result["tempo"] = ts.tempo;
    result["time_signature"] = QString("%1/%2").arg(ts.upper).arg(ts.lower);
    return result;
}

static const char* typeName(DataType type)
{
    switch (type) {
    case DataType::Bool: return "boolean";
    case DataType::Int:
    case DataType::Int64: return "integer";
    case DataType::Float:
    case DataType::Double: return "number";
    case DataType::String:
    case DataType::Enum: return "string";
    case DataType::List: return "array";
    case DataType::Map: return "object";
    case DataType::Undefined: break;
    }
    return "any";
}

static QString shortName(const Command& command)
{
    return QString::fromStdString(command.path());
}

//! Commands that the user can trigger as well; others are internal and expect special conditions
static bool isPublic(const CommandInfo& info)
{
    return info.availabilities.testFlag(Availability::MCP) || info.availabilities.testFlag(Availability::Shortcut);
}

QJsonObject McpSession::listCommands(const QJsonObject& args) const
{
    const QString query = args.value("query").toString();
    const int limit = std::clamp(args.value("limit").toInt(40), 1, 500);

    std::map<QString, int> modules;
    QJsonArray commands;
    int total = 0;
    int effects = 0; // there are hundreds, listed by list_effects
    for (const CommandInfo& info : commandsRegister()->commandInfoList()) {
        if (!isPublic(info)) {
            continue;
        }
        const QString name = shortName(info.command);
        if (query.isEmpty()) {
            ++modules[name.section('/', 0, 0)];
            continue;
        }
        const QString title = info.title.qTranslatedWithoutMnemonic();
        const QString description = info.description.qTranslated();
        if (!matches(query, name + ' ' + title + ' ' + description + ' '
                     + info.title.raw().str.toQString() + ' ' + info.description.str.toQString())) {
            continue;
        }
        if (name.startsWith("effects/open/") || name.startsWith("effects/apply/")) {
            ++effects;
            continue;
        }
        if (++total > limit) {
            continue;
        }

        QJsonObject o { { "command", name }, { "title", title } };
        if (!description.isEmpty() && description != title) {
            o["description"] = description;
        }
        const CommandState state = commandsState()->commandState(info.command);
        if (!state.enabled) {
            o["enabled"] = false;
        }
        if (state.checked) {
            o["checked"] = true;
        }
        QJsonObject params;
        for (const auto& [key, arg] : info.inputSchema.args) {
            QJsonObject p { { "type", typeName(arg.dataType) } };
            const QString text = arg.description.qTranslated();
            if (!text.isEmpty()) {
                p["description"] = text;
            }
            if (arg.presence == Presence::Required) {
                p["required"] = true;
            }
            if (arg.allowedValues) {
                p["choices"] = toJson(Val(*arg.allowedValues));
            }
            if (arg.min) {
                p["min"] = toJson(*arg.min);
            }
            if (arg.max) {
                p["max"] = toJson(*arg.max);
            }
            params[QString::fromStdString(key)] = p;
        }
        if (!params.isEmpty()) {
            o["params"] = params;
        }
        commands.append(o);
    }

    if (query.isEmpty()) {
        QJsonObject counts;
        for (const auto& [name, count] : modules) {
            counts[name] = count;
        }
        return { { "modules", counts }, { "hint", "Pass a query to see commands." } };
    }
    QJsonObject result { { "commands", commands } };
    if (total > limit) {
        result["not_shown"] = total - limit;
    }
    if (effects > 0) {
        result["hint"] = QString("%1 effects match as well, see list_effects.").arg(effects);
    }
    return result;
}

static QString effectTypeName(au::effects::EffectType type)
{
    switch (type) {
    case au::effects::EffectType::Analyzer: return "analyzer";
    case au::effects::EffectType::Generator: return "generator";
    case au::effects::EffectType::Processor: return "processor";
    case au::effects::EffectType::Tool: return "tool";
    default: return "unknown";
    }
}

QJsonObject McpSession::listEffects(const QJsonObject& args) const
{
    const QString query = args.value("query").toString();
    const QString type = args.value("type").toString();
    QJsonArray list;
    for (const effects::EffectMeta& e : effectsProvider()->effectMetaList()) {
        if (!e.isActivated || !e.isLoadable() || (!type.isEmpty() && effectTypeName(e.type) != type)) {
            continue;
        }
        const QString text = QStringList { e.title.toQString(), e.description.toQString(), e.category.toQString(), e.vendor.toQString() }
        .join(' ');
        if (!matches(query, text)) {
            continue;
        }
        QJsonObject o { { "id", e.id.toQString() }, { "title", e.title.toQString() }, { "type", effectTypeName(e.type) } };
        if (!e.description.isEmpty() && e.description.toLower() != e.title.toLower()) {
            o["description"] = e.description.toQString();
        }
        if (!e.category.isEmpty()) {
            o["category"] = e.category.toQString();
        }
        list.append(o);
    }
    return { { "effects", list } };
}

std::optional<au::effects::EffectMeta> McpSession::findEffect(const QString& name, QString& error) const
{
    std::vector<effects::EffectMeta> partial;
    for (const effects::EffectMeta& e : effectsProvider()->effectMetaList()) {
        if (e.id.toQString() == name || e.title.toQString().compare(name, Qt::CaseInsensitive) == 0) {
            return e;
        }
        if (!name.isEmpty() && e.title.toQString().contains(name, Qt::CaseInsensitive)) {
            partial.push_back(e);
        }
    }
    if (partial.size() == 1) {
        return partial.front();
    }
    error = partial.empty() ? "There is no effect '" + name + "'. Use list_effects." : "Several effects match '" + name + "'. Use the id.";
    return std::nullopt;
}

QJsonObject McpSession::describeEffect(const QJsonObject& args) const
{
    QString error;
    const auto meta = findEffect(args.value("effect").toString(), error);
    if (!meta) {
        return makeError(error);
    }
    effects::Effect* effect = effectsProvider()->effect(meta->id);
    if (!effect) {
        return makeError("The effect cannot be loaded.");
    }
    QJsonObject result {
        { "id", meta->id.toQString() },
        { "title", meta->title.toQString() },
        { "type", effectTypeName(meta->type) },
        { "params", describeParameters(*effect, meta->id.toStdString()) },
    };
    if (needsNoiseProfile(*effect)) {
        result["note"] = "Pass 'noise_profile' to apply_effect once: a range that contains nothing but noise "
                         "(see 'silences' of analyze_audio). Noise Gain is the reduction in dB.";
        result["has_noise_profile"] = hasNoiseProfile(*effect);
    }
    const QString dialogCommand = "effects/open/" + QString::fromUtf8(QUrl::toPercentEncoding(meta->id.toQString()));
    if (findCommand(dialogCommand)) {
        result["dialog_command"] = dialogCommand;
        if (result["params"].toArray().isEmpty()) {
            result["hint"] = "No parameters can be set directly. Open the dialog with run_command and 'dialog_command', "
                             "then use ui_inspect, ui_action and screenshot.";
        }
    }
    return result;
}

TrackIdList McpSession::audioTracks(const QJsonValue& ids, QString& error) const
{
    TrackIdList result;
    const auto prj = trackeditProject();
    if (ids.isArray() && !ids.toArray().isEmpty()) {
        for (const QJsonValue& v : ids.toArray()) {
            const TrackId id = v.toInteger(INVALID_TRACK);
            const auto t = prj->track(id);
            if (!t || t->type == TrackType::Label) {
                error = QString("There is no audio track with id %1.").arg(id);
                return {};
            }
            result.push_back(id);
        }
        return result;
    }
    for (const au::trackedit::Track& t : prj->trackList()) {
        if (t.type != TrackType::Label && !m_guard->isOriginal(t.id)) {
            result.push_back(t.id);
        }
    }
    return result;
}

QJsonObject McpSession::analyze(const QJsonObject& args) const
{
    QString error;
    const TrackIdList tracks = audioTracks(args.value("tracks"), error);
    if (!error.isEmpty()) {
        return makeError(error);
    }
    if (recordController()->isRecording()) {
        return makeError("Stop the recording first.");
    }

    AnalysisOptions options;
    options.start = args.value("start").toDouble(-1);
    options.end = args.value("end").toDouble(-1);
    options.buckets = args.value("buckets").toInt(40);
    options.silenceDb = args.value("silence_db").toDouble(-50);
    options.silenceMin = args.value("silence_min").toDouble(0.5);

    QJsonArray results;
    for (const TrackId id : tracks) {
        results.append(analyzeTrack(globalContext()->currentProject()->au3ProjectPtr(), id, options));
    }
    return { { "tracks", results } };
}

QJsonObject McpSession::takeScreenshot(const QJsonObject& args)
{
    QString error;
    const QImage image = m_ui->screenshot(args.value("ref").toString(), error);
    if (!error.isEmpty()) {
        return makeError(error);
    }

    constexpr qsizetype MAX_BYTES = 700 * 1024; // clients limit the size of a result
    QByteArray data;
    QString type = "image/png";
    {
        QBuffer buffer(&data);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
    }
    for (int quality = 88; data.size() > MAX_BYTES && quality > 30; quality -= 15) {
        data.clear();
        QBuffer buffer(&data);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "JPG", quality);
        type = "image/jpeg";
    }
    return {
        { "width", image.width() },
        { "height", image.height() },
        { "_image", QString::fromLatin1(data.toBase64()) },
        { "_image_type", type }
    };
}

void McpSession::dialog(const QJsonObject& args, const Reply& reply)
{
    const QString action = args.value("action").toString();
    if (action == "get") {
        const QJsonObject d = openDialog();
        reply(d.isEmpty() ? QJsonObject { { "status", m_running ? "running" : "no dialog" } } : d);
        return;
    }
    if (action == "wait") {
        waitForResult(reply);
        return;
    }
    if (action != "answer") {
        reply(makeError("Unknown action."));
        return;
    }

    QStringList paths;
    for (const QJsonValue& v : args.value("paths").toArray()) {
        paths << v.toString();
    }
    if (args.contains("path")) {
        paths << args.value("path").toString();
    }
    touch();
    const QString error = m_interactive->answer(args.value("button").toString(), paths, args.value("cancel").toBool());
    if (!error.isEmpty()) {
        QJsonObject result = makeError(error);
        if (const QJsonObject d = openDialog(); !d.isEmpty()) {
            result["dialog"] = d;
        }
        reply(result);
        return;
    }
    QTimer::singleShot(UI_SETTLE_MS, this, [this, reply]() { waitForResult(reply); });
}

// active tools

void McpSession::runActive(const QString& tool, const QJsonObject& args)
{
    static const QStringList NEED_PROJECT { "export_audio", "select", "track", "apply_effect", "transport", "history" };
    if (NEED_PROJECT.contains(tool) && !trackeditProject()) {
        finish(makeError("No project is open. Use 'project' or 'import_audio'."));
        return;
    }
    static const QStringList NOT_WHILE_RECORDING { "import_audio", "export_audio", "track", "apply_effect", "history" };
    if (NOT_WHILE_RECORDING.contains(tool) && recordController()->isRecording()) {
        finish(makeError("Stop the recording first."));
        return;
    }

    if (tool == "project") {
        project(args);
    } else if (tool == "import_audio") {
        importAudio(args);
    } else if (tool == "export_audio") {
        finish(exportAudio(args));
    } else if (tool == "select") {
        finish(select(args));
    } else if (tool == "track") {
        finish(track(args));
    } else if (tool == "run_command") {
        runCommand(args);
    } else if (tool == "apply_effect") {
        finish(applyEffect(args));
    } else if (tool == "transport") {
        transport(args);
    } else if (tool == "history") {
        finish(history(args));
    } else if (tool == "settings") {
        finish(settings(args));
    } else if (tool == "ui_action") {
        uiAction(args);
    } else {
        finish(makeError("Unknown tool: " + tool));
    }
}

void McpSession::dispatch(const Command& command, const Params& params)
{
    const QPointer<McpSession> self(this);
    commandDispatcher()->dispatch(command, params)
    .onResolve(this, [self](const Response& response) {
        if (!self || !self->m_running) {
            return;
        }
        QJsonObject result = makeResult(response.ret, "The command failed or is not possible now.");
        if (!response.result.empty()) {
            QJsonObject values;
            for (const auto& [key, value] : response.result) {
                values[QString::fromStdString(key)] = toJson(value);
            }
            result["result"] = values;
        }
        self->finish(result);
    })
    .onReject(this, [self](int, const std::string& text) {
        if (self && self->m_running) {
            self->finish(makeError(QString::fromStdString(text)));
        }
    });
}

void McpSession::openInWindow(const std::function<void(McpSession*)>& open, bool newWindowExpected)
{
    std::set<int> before;
    McpSession* empty = nullptr;
    for (McpSession* s : m_host->sessions()) {
        before.insert(s->windowId());
        if (!s->hasProject() && !s->m_running && !empty) {
            empty = s;
        }
    }

    McpSession* target = hasProject() ? (empty ? empty : this) : this;
    const bool newWindow = newWindowExpected && target->hasProject();
    open(target);

    const int targetId = target->windowId();
    const auto opened = [this, before, targetId, newWindow]() -> McpSession* {
        for (McpSession* s : m_host->sessions()) {
            const bool candidate = newWindow ? !before.count(s->windowId()) : s->windowId() == targetId;
            if (candidate && s->trackeditProject()) {
                return s;
            }
        }
        return nullptr;
    };

    pollUntil([this, opened]() { return opened() || !m_running->messages.isEmpty(); }, 30000, [this, opened](bool) {
        McpSession* s = opened();
        if (!s) {
            finish(makeError("The project was not opened."));
            return;
        }
        m_host->setDefaultSession(s);
        //! NOTE The page with the tracks is loaded after the project
        QTimer::singleShot(600, this, [this, id = s->windowId()]() {
            QJsonObject result { { "ok", true } };
            for (const McpSession* s : m_host->sessions()) {
                if (s->windowId() == id) {
                    result["opened"] = s->status();
                }
            }
            finish(result);
        });
    });
}

void McpSession::project(const QJsonObject& args)
{
    const QString action = args.value("action").toString();
    const QString path = QDir::fromNativeSeparators(args.value("path").toString());

    if (action == "new") {
        openInWindow([](McpSession* s) { s->commandDispatcher()->dispatch(project::PROJECT_NEW_COMMAND); }, true);
        return;
    }

    if (action == "open") {
        if (!QFileInfo(path).isFile()) {
            finish(makeError("File not found: " + path));
            return;
        }
        for (McpSession* s : m_host->sessions()) {
            const auto prj = s->globalContext()->currentProject();
            if (prj && QFileInfo(prj->path().toQString()) == QFileInfo(path)) {
                m_host->setDefaultSession(s);
                finish({ { "ok", true }, { "opened", s->status() }, { "note", "It was already open." } });
                return;
            }
        }
        openInWindow([path](McpSession* s) {
            s->projectFilesController()->openProject(project::ProjectFile(io::path_t(path)));
        }, true);
        return;
    }

    const auto prj = globalContext()->currentProject();
    if (!prj) {
        finish(makeError("No project is open."));
        return;
    }

    if (action == "save" || action == "save_as") {
        if (recordController()->isRecording()) {
            finish(makeError("Stop the recording first."));
            return;
        }
        QString target = path;
        if (target.isEmpty()) {
            if (action == "save_as" || prj->isNewlyCreated()) {
                finish(makeError("The project was never saved, so a path is required."));
                return;
            }
            target = prj->path().toQString();
        }
        if (QFileInfo(target).suffix().isEmpty()) {
            target += ".aup4";
        }
        const QFileInfo info(target);
        if (!info.isAbsolute() || !info.dir().exists()) {
            finish(makeError("The folder does not exist: " + info.path()));
            return;
        }
        const bool sameFile = QFileInfo(prj->path().toQString()) == info;
        if (!sameFile && info.exists()) {
            finish(makeError("The file exists already. Choose another name: " + target));
            return;
        }
        const bool ok = projectFilesController()->saveProjectLocally(
            io::path_t(target), sameFile ? project::SaveMode::Save : project::SaveMode::SaveAs);
        finish(ok ? QJsonObject { { "ok", true }, { "path", QDir::toNativeSeparators(target) } } : makeError("The project could not be saved."));
        return;
    }

    if (action == "close") {
        if (recordController()->isRecording()) {
            finish(makeError("Stop the recording first."));
            return;
        }
        if (args.value("discard").toBool() && prj->hasUnsavedChanges()) {
            if (m_guard->hasAudioWithoutFile()) {
                finish(makeError("Refused: the project contains audio that exists nowhere else (for example a recording). "
                                 "Save the project first."));
                return;
            }
            m_autoAnswer = [](const std::string&, const IInteractive::ButtonDatas& buttons) -> std::optional<int> {
                for (const auto& b : buttons) {
                    if (b.btn == int(IInteractive::Button::DontSave)) {
                        return b.btn;
                    }
                }
                return std::nullopt;
            };
        }
        const QPointer<McpSession> self(this);
        const bool closed = projectFilesController()->closeOpenedProject();
        if (!self) {
            return;
        }
        m_autoAnswer = nullptr;
        finish(closed ? QJsonObject { { "ok", true } } : makeError("The project was not closed."));
        return;
    }

    finish(makeError("Unknown action."));
}

void McpSession::importAudio(const QJsonObject& args)
{
    QStringList files;
    for (const QJsonValue& v : args.value("files").toArray()) {
        const QFileInfo info(QDir::fromNativeSeparators(v.toString()));
        if (!info.isAbsolute() || !info.isFile()) {
            finish(makeError("File not found (an absolute path is required): " + v.toString()));
            return;
        }
        files << info.absoluteFilePath();
    }
    if (files.isEmpty()) {
        finish(makeError("No files given."));
        return;
    }

    if (trackeditProject()) {
        doImport(files);
        return;
    }

    commandDispatcher()->dispatch(project::PROJECT_NEW_COMMAND);
    pollUntil([this]() { return trackeditProject() != nullptr; }, 20000, [this, files](bool ok) {
        if (!ok) {
            finish(makeError("A new project could not be created."));
            return;
        }
        QTimer::singleShot(800, this, [this, files]() {
            m_guard->begin();
            doImport(files);
        });
    });
}

void McpSession::doImport(const QStringList& files)
{
    //! NOTE For short files Audacity asks whether to fit the tempo, which would change the audio
    m_autoAnswer = [this](const std::string& title, const IInteractive::ButtonDatas& buttons) -> std::optional<int> {
        if (title == muse::trc("import", "Loop Tempo Detected") && !buttons.empty()) {
            m_running->messages << "Audacity detected a loop tempo. The audio was imported unchanged.";
            return buttons.back().btn; // "Do nothing"
        }
        return std::nullopt;
    };

    io::paths_t paths;
    for (const QString& f : files) {
        paths.push_back(io::path_t(f));
    }
    const auto prj = globalContext()->currentProject();
    const Ret ret = prj->import(paths);
    m_autoAnswer = nullptr;

    const TrackIdList added = m_guard->newTracks();
    m_guard->setFileBacked(added);
    if (added.empty()) {
        finish(makeResult(ret ? make_ret(Ret::Code::UnknownError) : ret,
                          "The file could not be imported. M4A, AAC and similar formats need FFmpeg (settings, key ffmpeg/library_path)."));
        return;
    }
    for (const QString& f : files) {
        m_host->sourceFiles().add(f);
    }

    QJsonArray tracks;
    for (const TrackId id : added) {
        const auto t = trackeditProject()->track(id);
        double end = 0;
        for (const au::trackedit::Clip& c : trackeditProject()->clipList(id)) {
            end = std::max(end, c.endTime);
        }
        tracks.append(QJsonObject { { "id", static_cast<qint64>(id) }, { "title", t ? t->title.toQString() : QString() },
                          { "channels", t && t->type == TrackType::Stereo ? 2 : 1 },
                          { "sample_rate", t ? static_cast<qint64>(t->rate) : 0 }, { "end", ms(end) } });
    }
    QJsonObject result { { "ok", true }, { "tracks", tracks } };
    if (!ret) {
        result["warning"] = "Not all files could be imported.";
    }
    finish(result);
}

void McpSession::muteOriginals()
{
    for (const TrackId id : m_guard->originals()) {
        if (trackPlaybackControl()->solo(id)) {
            trackPlaybackControl()->setSolo(id, false);
        }
        if (!trackPlaybackControl()->muted(id)) {
            trackPlaybackControl()->setMuted(id, true);
        }
    }
}

void McpSession::deselectOriginals()
{
    const std::vector<TrackId> originals = m_guard->originals();
    if (originals.empty()) {
        return;
    }
    const auto isOriginal = [&originals](TrackId id) { return std::find(originals.begin(), originals.end(), id) != originals.end(); };

    ClipKeyList clips = selectionController()->selectedClips();
    if (std::erase_if(clips, [&](const ClipKey& k) { return isOriginal(k.trackId); }) > 0) {
        clips.empty() ? selectionController()->resetSelectedClips() : selectionController()->setSelectedClips(clips);
    }
    TrackIdList tracks = selectionController()->selectedTracks();
    if (std::erase_if(tracks, isOriginal) > 0) {
        tracks.empty() ? selectionController()->resetSelectedTracks() : selectionController()->setSelectedTracks(tracks);
    }
}

QJsonObject McpSession::exportAudio(const QJsonObject& args)
{
    using namespace au::importexport;

    const QFileInfo target(QDir::fromNativeSeparators(args.value("path").toString()));
    const std::string extension = target.suffix().toLower().toStdString();
    if (!target.isAbsolute() || extension.empty()) {
        return makeError("An absolute path with a file extension is required.");
    }
    if (const QString refused = checkWrite(target.filePath()); !refused.isEmpty()) {
        return makeError(refused);
    }
    if (target.exists() && !args.value("overwrite").toBool()) {
        return makeError("The file exists already. Pass overwrite=true or choose another name.");
    }
    if (!QDir().mkpath(target.path())) {
        return makeError("The folder cannot be created: " + target.path());
    }

    std::optional<std::string> format;
    QStringList available;
    for (const std::string& f : exporter()->formatsList()) {
        for (const std::string& e : exporter()->formatExtensions(f)) {
            available << QString::fromStdString(e);
            if (!format && e == extension) {
                format = f;
            }
        }
    }
    if (!format) {
        available.removeDuplicates();
        available.removeAll(QString());
        return makeError("This format is not available. Possible extensions: " + available.join(", "));
    }

    playbackController()->stop();
    muteOriginals();

    QString error;
    const bool partial = args.contains("tracks") || args.contains("start") || args.contains("end");
    if (partial) {
        const QJsonObject selected = select({ { "tracks", args.value("tracks") }, { "start", args.value("start").toDouble(0) },
                                                { "end", args.value("end").toDouble(trackeditProject()->totalTime().to_double()) } });
        if (selected.contains("error")) {
            return selected;
        }
    }

    std::optional<ExportFormatSettings> formatSettings;
    if (extension == "wav") {
        const QString encoding = args.value("wav_encoding").toString("int16");
        formatSettings = WavSettings { encoding == "float32" ? WavEncoding::Float32
                                       : encoding == "int24" ? WavEncoding::Pcm24 : WavEncoding::Pcm16 };
    } else if (extension == "mp3") {
        if (args.contains("mp3_kbps")) {
            const int kbps = args.value("mp3_kbps").toInt();
            const auto& table = Mp3BitRateContract::table;
            if (std::none_of(table.begin(), table.end(), [kbps](const auto& e) { return static_cast<int>(e.eval) == kbps; })) {
                return makeError("This bitrate is not possible for mp3. Use e.g. 128, 192, 256 or 320.");
            }
            formatSettings = Mp3CbrSettings { static_cast<Mp3BitRate>(kbps) };
        } else {
            formatSettings = Mp3PresetSettings {};
        }
    } else if (extension == "flac") {
        formatSettings = FlacSettings {};
    } else if (extension == "ogg") {
        formatSettings = OggSettings {};
    }

    // what is heard decides about channels and sample rate
    bool hasStereo = false;
    std::set<int> rates;
    const TrackIdList selected = selectionController()->selectedTracks();
    for (const auto& t : trackeditProject()->trackList()) {
        if (t.type == TrackType::Label || trackPlaybackControl()->muted(t.id)
            || (partial && std::find(selected.begin(), selected.end(), t.id) == selected.end())) {
            continue;
        }
        rates.insert(static_cast<int>(t.rate));
        hasStereo |= t.type == TrackType::Stereo || std::abs(trackPlaybackControl()->pan(t.id)) > 1e-4;
    }
    if (rates.empty()) {
        return makeError("There is nothing to export: all tracks are muted.");
    }
    const int commonRate = rates.size() == 1 && (*rates.begin() == 44100 || *rates.begin() == 48000) ? *rates.begin() : 0;

    const int sampleRate = args.contains("sample_rate") ? args.value("sample_rate").toInt()
                           : commonRate ? commonRate : exporter()->projectSampleRate();

    const QString channels = args.value("channels").toString("auto");
    const bool stereo = channels == "stereo" || (channels == "auto" && hasStereo);

    IExporter::Options options {
        { IExporter::OptionKey::Format, Val(*format) },
        { IExporter::OptionKey::ProcessType,
          Val(static_cast<int>(partial ? ExportProcessType::SELECTED_AUDIO : ExportProcessType::FULL_PROJECT_AUDIO)) },
        { IExporter::OptionKey::ExportSampleRate, Val(sampleRate) },
        { IExporter::OptionKey::ExportChannelsType,
          Val(static_cast<int>(stereo ? ExportChannelsPref::ExportChannels::STEREO : ExportChannelsPref::ExportChannels::MONO)) },
    };
    if (formatSettings) {
        const RetVal<ExportParameters> parameters = exporter()->exportParameters(*formatSettings, sampleRate);
        if (!parameters.ret) {
            return makeResult(parameters.ret, "These export settings are not possible.");
        }
        ValList list;
        for (const auto& [id, value] : parameters.val) {
            list.push_back(Val(ValMap { { "id", Val(id) }, { "value", std::visit([](const auto& v) { return Val(v); }, value) } }));
        }
        options[IExporter::OptionKey::Parameters] = Val(list);
    }

    //! NOTE An existing file is only replaced when the export has succeeded
    const QString work = target.exists() ? target.dir().filePath(target.completeBaseName() + ".mcp-export." + target.suffix())
                         : target.filePath();
    const Ret ret = exporter()->exportData(io::path_t(work), options, std::make_shared<Progress>());
    if (!ret || QFileInfo(work).size() == 0) {
        if (QFile::exists(work)) {
            QFile::remove(work);
        }
        return makeResult(ret ? make_ret(Ret::Code::UnknownError) : ret, "The export failed.");
    }
    if (work != target.filePath()) {
        if (!QFile::remove(target.filePath()) || !QFile::rename(work, target.filePath())) {
            return makeError("The existing file could not be replaced. The export is here: " + QDir::toNativeSeparators(work));
        }
    }

    return {
        { "ok", true },
        { "path", QDir::toNativeSeparators(target.filePath()) },
        { "bytes", QFileInfo(target.filePath()).size() },
        { "format", QString::fromStdString(*format) },
        { "sample_rate", sampleRate },
        { "channels", stereo ? 2 : 1 }
    };
}

QJsonObject McpSession::select(const QJsonObject& args)
{
    const auto sc = selectionController();
    if (args.value("none").toBool()) {
        sc->resetSelectedClips();
        sc->resetSelectedLabels();
        sc->resetDataSelection();
        sc->resetTimeSelection();
        sc->resetSelectedTracks();
        return { { "ok", true }, { "selection", selection() } };
    }

    if (args.contains("clips")) {
        ClipKeyList keys;
        TrackIdList tracks;
        for (const QJsonValue& v : args.value("clips").toArray()) {
            const ClipKey key(v.toObject().value("track").toInteger(-1), v.toObject().value("clip").toInteger(-1));
            if (!trackeditProject()->track(key.trackId) || !trackeditProject()->clip(key).isValid()) {
                return makeError(QString("There is no clip %1 on track %2.").arg(key.itemId).arg(key.trackId));
            }
            if (m_guard->isOriginal(key.trackId)) {
                return makeError("Track " + QString::number(key.trackId) + " is a protected original.");
            }
            keys.push_back(key);
            if (std::find(tracks.begin(), tracks.end(), key.trackId) == tracks.end()) {
                tracks.push_back(key.trackId);
            }
        }
        sc->resetTimeSelection();
        sc->setSelectedTracks(tracks);
        sc->setSelectedClips(keys);
        return { { "ok", true }, { "selection", selection() } };
    }

    QString error;
    TrackIdList tracks;
    for (const QJsonValue& v : args.value("tracks").toArray()) { // label tracks can be selected, too
        const TrackId id = v.toInteger(INVALID_TRACK);
        if (!trackeditProject()->track(id)) {
            return makeError(QString("There is no track with id %1.").arg(id));
        }
        if (m_guard->isOriginal(id)) {
            return makeError(QString("Track %1 is a protected original. Use track/restore_original for an editable copy.").arg(id));
        }
        tracks.push_back(id);
    }
    if (tracks.empty()) {
        tracks = audioTracks({}, error);
    }
    if (tracks.empty()) {
        return makeError("There is no audio track.");
    }

    double from = args.value("start").toDouble(-1);
    double to = args.value("end").toDouble(-1);
    if (from < 0 || to < 0) {
        double first = std::numeric_limits<double>::max();
        double last = 0;
        for (const TrackId id : tracks) {
            for (const au::trackedit::Clip& c : trackeditProject()->clipList(id)) {
                first = std::min(first, c.startTime);
                last = std::max(last, c.endTime);
            }
        }
        from = from < 0 ? std::min(first, last) : from;
        to = to < 0 ? last : to;
    }
    if (to < from) {
        return makeError("The end is before the start.");
    }

    sc->resetSelectedClips();
    sc->resetSelectedLabels();
    sc->setSelectedTracks(tracks);
    sc->setDataSelectedStartTime(from, true);
    sc->setDataSelectedEndTime(to, true);
    return { { "ok", true }, { "selection", selection() } };
}

QJsonObject McpSession::track(const QJsonObject& args)
{
    const QString action = args.value("action").toString();
    const QJsonValue value = args.value("value");

    TrackIdList ids;
    for (const QJsonValue& v : args.value("tracks").toArray()) {
        const TrackId id = v.toInteger(INVALID_TRACK);
        const auto t = trackeditProject()->track(id);
        if (!t) {
            return makeError(QString("There is no track with id %1.").arg(id));
        }
        const bool labelOk = action == "rename" || action == "delete" || action == "duplicate";
        if (t->type == TrackType::Label && !labelOk) {
            return makeError(QString("Track %1 is a label track.").arg(id));
        }
        if (m_guard->isOriginal(id) && (action == "rename" || action == "delete")) {
            return makeError(QString("Track %1 is a protected original. Only the user can remove it.").arg(id));
        }
        ids.push_back(id);
    }
    if (ids.empty()) {
        return makeError("No tracks given.");
    }

    if (action == "rename") {
        if (value.toString().isEmpty()) {
            return makeError("'value' must be the new name.");
        }
        for (const TrackId id : ids) {
            trackeditInteraction()->changeTrackTitle(id, String::fromQString(value.toString()));
        }
    } else if (action == "delete") {
        if (!trackeditInteraction()->deleteTracks(ids)) {
            return makeError("The tracks could not be deleted.");
        }
    } else if (action == "duplicate") {
        if (!trackeditInteraction()->duplicateTracks(ids)) {
            return makeError("The tracks could not be duplicated.");
        }
    } else if (action == "mute" || action == "unmute") {
        for (const TrackId id : ids) {
            trackPlaybackControl()->setMuted(id, action == "mute");
        }
    } else if (action == "solo" || action == "unsolo") {
        for (const TrackId id : ids) {
            trackPlaybackControl()->setSolo(id, action == "solo");
        }
    } else if (action == "volume" || action == "pan") {
        bool ok = value.isDouble();
        double number = value.toDouble();
        if (value.isString()) {
            number = value.toString().toDouble(&ok);
        }
        if (!ok) {
            return makeError("'value' must be a number.");
        }
        for (const TrackId id : ids) {
            if (action == "volume") {
                trackPlaybackControl()->setVolume(id, float(std::clamp(number, -60.0, 12.0)), true);
            } else {
                trackPlaybackControl()->setPan(id, float(std::clamp(number, -100.0, 100.0) / 100.0), true);
            }
            if (const auto t = trackeditProject()->track(id)) {
                trackeditProject()->notifyAboutTrackChanged(*t);
            }
        }
    } else if (action == "restore_original") {
        QJsonArray added;
        for (const TrackId id : ids) {
            const TrackId newId = m_guard->restoreOriginal(id);
            if (newId == INVALID_TRACK) {
                return makeError(QString("Track %1 has no original; it was not edited.").arg(id));
            }
            added.append(static_cast<qint64>(newId));
        }
        return { { "ok", true }, { "new_tracks", added } };
    } else {
        return makeError("Unknown action.");
    }

    QJsonObject result { { "ok", true } };
    if (action == "duplicate") {
        QJsonArray added;
        for (const TrackId id : m_guard->newTracks()) {
            added.append(static_cast<qint64>(id));
        }
        result["new_tracks"] = added;
    }
    return result;
}

std::optional<CommandInfo> McpSession::findCommand(const QString& name) const
{
    QString wanted = name.trimmed();
    if (wanted.startsWith("command://")) {
        wanted = wanted.mid(10);
    }
    for (const CommandInfo& info : commandsRegister()->commandInfoList()) {
        if (shortName(info.command) == wanted) {
            return info;
        }
    }
    return std::nullopt;
}

void McpSession::runCommand(const QJsonObject& args)
{
    const QString name = args.value("command").toString();
    const auto info = findCommand(name);
    if (!info || !isPublic(*info)) {
        finish(makeError("There is no command '" + name + "'. Use list_commands."));
        return;
    }
    if (shortName(info->command).startsWith("importexport/export/settings/")) {
        finish(makeError("Use export_audio instead."));
        return;
    }
    if (!commandsState()->commandState(info->command).enabled) {
        finish(makeError("The command is not available now. Often a selection or an open project is missing, "
                         "or playback or recording has to be stopped first."));
        return;
    }

    Params params;
    const QJsonObject given = args.value("params").toObject();
    const bool isEffect = shortName(info->command).startsWith("effects/");
    for (auto it = given.begin(); it != given.end(); ++it) {
        const std::string key = it.key().toStdString();
        if (!isEffect && !info->inputSchema.args.empty() && !info->inputSchema.args.count(key)) {
            finish(makeError("The command has no parameter '" + it.key() + "'."));
            return;
        }
        params.set(key, toVal(it.value()));
    }
    for (const auto& [key, arg] : info->inputSchema.args) {
        if (arg.presence == Presence::Required && !params.contains(key)) {
            finish(makeError("The parameter '" + QString::fromStdString(key) + "' is missing."));
            return;
        }
    }

    if (hasProject()) {
        deselectOriginals();
    }
    dispatch(info->command, params);
}

QJsonObject McpSession::applyEffect(const QJsonObject& args)
{
    QString error;
    const auto meta = findEffect(args.value("effect").toString(), error);
    if (!meta) {
        return makeError(error);
    }
    effects::Effect* effect = effectsProvider()->effect(meta->id);
    if (!effect) {
        return makeError("The effect cannot be loaded.");
    }

    const QJsonObject params = args.value("params").toObject();
    if (!params.isEmpty()) {
        QStringList names;
        for (const QJsonValue& p : describeParameters(*effect, meta->id.toStdString())) {
            names << p.toObject().value("name").toString();
        }
        for (const QString& key : params.keys()) {
            if (!names.contains(key)) {
                return makeError("The effect has no parameter '" + key + "'. Parameters: " + names.join(", "));
            }
        }
    }

    playbackController()->stop();

    const bool generator = meta->type == effects::EffectType::Generator;
    if (generator && !args.contains("tracks")) {
        select({ { "none", true } }); // makes a new track
        if (args.contains("start") && args.contains("end")) {
            selectionController()->setDataSelectedStartTime(args.value("start").toDouble(), true);
            selectionController()->setDataSelectedEndTime(args.value("end").toDouble(), true);
        } else if (args.contains("start")) {
            playback()->player()->seek(args.value("start").toDouble());
        }
    } else {
        QJsonObject range = args;
        range.remove("clips");
        const QJsonObject selected = select(range);
        if (selected.contains("error")) {
            return selected;
        }
    }

    if (needsNoiseProfile(*effect)) {
        const QJsonObject profile = args.value("noise_profile").toObject();
        if (!profile.isEmpty()) {
            const double from = profile.value("start").toDouble(-1);
            const double to = profile.value("end").toDouble(-1);
            if (from < 0 || to - from < 0.1) {
                return makeError("'noise_profile' needs a start and an end that are at least 0.1 seconds apart.");
            }
            const QString failed = captureNoiseProfile(*effect, meta->id.toStdString(),
                                                       globalContext()->currentProject()->au3ProjectPtr(), from, to);
            if (!failed.isEmpty()) {
                return makeError(failed);
            }
        } else if (!hasNoiseProfile(*effect)) {
            return makeError("'noise_profile' is required: {start, end} of a range that contains nothing but noise. "
                             "See 'silences' of analyze_audio.");
        }
    }

    const Ret ret = effectExecutionScenario()->performEffect(meta->id, serializeParameters(params));
    QJsonObject result = makeResult(ret, "The effect could not be applied.");
    if (ret) {
        result["effect"] = meta->title.toQString();
        if (generator) {
            m_guard->setFileBacked(m_guard->newTracks()); // can be generated again
        }
        QJsonArray added;
        for (const TrackId id : m_guard->newTracks()) {
            added.append(static_cast<qint64>(id));
        }
        if (!added.isEmpty()) {
            result["new_tracks"] = added;
        }
        result["length"] = ms(trackeditProject()->totalTime().to_double());
    }
    return result;
}

void McpSession::transport(const QJsonObject& args)
{
    const QString action = args.value("action").toString();
    const auto player = playback()->player();

    if (action == "stop") {
        if (recordController()->isRecording()) {
            dispatch(record::RECORD_STOP_COMMAND);
            return;
        }
        playbackController()->stop();
    } else if (recordController()->isRecording()) {
        finish(makeError("A recording is going on. Use 'stop' first."));
        return;
    } else if (action == "play") {
        if (!playbackController()->isPlayAllowed()) {
            finish(makeError("There is nothing to play."));
            return;
        }
        if (playbackController()->isPaused() && !args.contains("position")) {
            player->resume();
        } else if (args.contains("position")) {
            playbackController()->stop();
            player->play(secs_t(args.value("position").toDouble()));
        } else {
            player->play();
        }
    } else if (action == "pause") {
        player->pause();
    } else if (action == "seek") {
        player->seek(args.value("position").toDouble(), true);
    } else if (action == "record") {
        if (!recordController()->isRecordAllowed()) {
            finish(makeError("Recording is not possible now. Is a recording device selected?"));
            return;
        }
        //! NOTE Not into an existing track, whose audio has to stay as it is
        dispatch(record::RECORD_ON_NEW_TRACK_COMMAND);
        return;
    } else {
        finish(makeError("Unknown action."));
        return;
    }

    QTimer::singleShot(150, this, [this]() {
        const QJsonObject s = status();
        finish({ { "ok", true }, { "playback", s["playback"] }, { "recording", s["recording"] }, { "position", s["position"] } });
    });
}

QJsonObject McpSession::history(const QJsonObject& args)
{
    const QString action = args.value("action").toString();
    if (action == "undo") {
        if (!projectHistory()->undoAvailable()) {
            return makeError("There is nothing to undo.");
        }
        playbackController()->stop();
        trackeditInteraction()->undo();
    } else if (action == "redo") {
        if (!projectHistory()->redoAvailable()) {
            return makeError("There is nothing to redo.");
        }
        playbackController()->stop();
        trackeditInteraction()->redo();
    } else if (action == "goto") {
        const int index = args.value("index").toInt(-1);
        if (index < 0 || index >= int(projectHistory()->undoRedoActionCount())) {
            return makeError("There is no such state.");
        }
        playbackController()->stop();
        trackeditInteraction()->undoRedoToIndex(static_cast<size_t>(index));
    } else if (action != "list") {
        return makeError("Unknown action.");
    }

    const int current = static_cast<int>(projectHistory()->currentStateIndex());
    const int count = static_cast<int>(projectHistory()->undoRedoActionCount());
    QJsonArray states;
    for (int i = std::max(0, count - 100); i < count; ++i) {
        QJsonObject o { { "index", i }, { "action", projectHistory()->lastActionNameAtIdx(i).qTranslated() } };
        if (i == current) {
            o["current"] = true;
        }
        states.append(o);
    }
    return { { "ok", true }, { "states", states } };
}

QJsonObject McpSession::settings(const QJsonObject& args)
{
    const QString action = args.value("action").toString();
    const auto keyName = [](const Settings::Key& key) {
        return QString::fromStdString(key.moduleName + "/" + key.key);
    };
    const auto describe = [&keyName](const Settings::Item& item) {
        QJsonObject o { { "key", keyName(item.key) }, { "value", toJson(item.value) } };
        if (!(item.value == item.defaultValue)) {
            o["default"] = toJson(item.defaultValue);
        }
        if (!item.description.empty()) {
            o["description"] = QString::fromStdString(item.description);
        }
        if (!item.minValue.isNull()) {
            o["min"] = toJson(item.minValue);
        }
        if (!item.maxValue.isNull()) {
            o["max"] = toJson(item.maxValue);
        }
        return o;
    };

    const Settings::Items& items = muse::settings()->items();

    //! NOTE Not in the list of settings, but needed for M4A and other formats
    static const QString FFMPEG_KEY("ffmpeg/library_path");
    const auto describeFFmpeg = [this]() {
        const QString path = QString::fromStdString(ffmpegOptionsAccessor()->ffmpegLibraryPath());
        return QJsonObject { { "key", FFMPEG_KEY }, { "value", path },
            { "description", path.isEmpty() ? "FFmpeg was not found. Set the folder that contains the FFmpeg libraries (avformat)."
              : "FFmpeg is available." } };
    };
    if (args.value("key").toString() == FFMPEG_KEY && action == "set") {
        const QString path = QDir::fromNativeSeparators(args.value("value").toString());
        if (!QFileInfo::exists(path)) {
            return makeError("Not found: " + path);
        }
        ffmpegOptionsAccessor()->setFFmpegLibraryPath(io::path_t(path));
        const QJsonObject setting = describeFFmpeg();
        if (setting["value"].toString().isEmpty()) {
            return makeError("There is no suitable FFmpeg library in this folder.");
        }
        return { { "ok", true }, { "setting", setting } };
    }

    if (action == "search") {
        const QString query = args.value("query").toString();
        QJsonArray found;
        int total = 0;
        if (matches(query, FFMPEG_KEY)) {
            found.append(describeFFmpeg());
            ++total;
        }
        for (const auto& [key, item] : items) {
            if (matches(query, keyName(key) + ' ' + QString::fromStdString(item.description)) && ++total <= 80) {
                found.append(describe(item));
            }
        }
        QJsonObject result { { "settings", found } };
        if (total > found.size()) {
            result["not_shown"] = total - found.size();
        }
        return result;
    }

    const QString name = args.value("key").toString();
    const auto it = std::find_if(items.begin(), items.end(), [&](const auto& p) { return keyName(p.first) == name; });
    if (it == items.end()) {
        return makeError("There is no setting '" + name + "'. Use action 'search'.");
    }
    const Settings::Item item = it->second;
    if (item.key.moduleName == SETTINGS_MODULE) {
        return makeError("The settings of this connection can only be changed by the user.");
    }

    if (action == "reset") {
        muse::settings()->setSharedValue(item.key, item.defaultValue);
    } else if (action == "set") {
        const QJsonValue value = args.value("value");
        const QString text = value.toVariant().toString();
        const Val::Type type = item.value.isNull() ? item.defaultValue.type() : item.value.type();
        Val val;
        bool ok = !value.isUndefined() && !value.isNull();
        switch (type) {
        case Val::Type::Bool:
            ok = ok && (value.isBool() || text == "true" || text == "false" || text == "1" || text == "0");
            val = Val(text == "true" || text == "1");
            break;
        case Val::Type::Int:
        case Val::Type::Int64:
            val = Val(text.toInt(&ok));
            break;
        case Val::Type::Double:
            val = Val(text.toDouble(&ok));
            break;
        case Val::Type::List:
        case Val::Type::Map:
            return makeError("This setting cannot be changed here. Use the preferences dialog.");
        default:
            val = Val(text.toStdString());
            val.setType(type == Val::Type::Color ? type : Val::Type::String);
        }
        if (!ok) {
            return makeError("The value does not fit the type of the setting, which is now " + QString::fromStdString(item.value.toString())
                             + ".");
        }
        if ((!item.minValue.isNull() && val.toDouble() < item.minValue.toDouble())
            || (!item.maxValue.isNull() && val.toDouble() > item.maxValue.toDouble())) {
            return makeError("The value is outside of the permitted range.");
        }
        muse::settings()->setSharedValue(item.key, val);
    } else {
        return makeError("Unknown action.");
    }

    QJsonObject result { { "ok", true } };
    result["setting"] = describe(muse::settings()->items().at(item.key));
    return result;
}

void McpSession::uiAction(const QJsonObject& args)
{
    const QPointer<McpSession> self(this);
    const QString error = m_ui->act(args);
    if (!self || !m_running) {
        return;
    }
    if (!error.isEmpty()) {
        finish(makeError(error));
        return;
    }
    QTimer::singleShot(UI_SETTLE_MS, this, [this]() {
        if (m_running) {
            finish({ { "ok", true } });
        }
    });
}
