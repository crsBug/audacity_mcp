/*
* Audacity: A Digital Audio Editor
*/
#include "mcpinteractive.h"

#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QTextDocumentFragment>
#include <QTimer>

using namespace au::mcp;
using namespace muse;

static constexpr int ANSWER_TIMEOUT_MS = 180000;

static QString plain(const std::string& text)
{
    const QString s = QString::fromStdString(text);
    return Qt::mightBeRichText(s) ? QTextDocumentFragment::fromHtml(s).toPlainText() : s;
}

// requests

bool McpInteractive::canAsk() const
{
    return !m_request && m_hooks.isMcpActive && m_hooks.isMcpActive();
}

std::shared_ptr<McpInteractive::Request> McpInteractive::makeRequest(const std::string& title, const Text& text,
                                                                     const ButtonDatas& buttons, int defBtn) const
{
    auto r = std::make_shared<Request>();
    r->kind = Kind::Question;
    r->title = plain(title);
    r->text = plain(text.text);
    r->buttons = buttons;
    r->defBtn = defBtn;
    return r;
}

std::shared_ptr<McpInteractive::Request> McpInteractive::makeRequest(Kind kind, const std::string& title, const io::path_t& path,
                                                                     const std::vector<std::string>& filter) const
{
    auto r = std::make_shared<Request>();
    r->kind = kind;
    r->title = plain(title);
    r->path = path.toQString();
    for (const std::string& f : filter) {
        r->filter << QString::fromStdString(f);
    }
    return r;
}

void McpInteractive::start(const std::shared_ptr<Request>& request, const std::function<void(const Answer&)>& finish)
{
    request->finish = finish;
    m_request = request;
    QTimer::singleShot(ANSWER_TIMEOUT_MS, this, [this, weak = std::weak_ptr<Request>(request)]() {
        if (m_request && m_request == weak.lock()) {
            finishRequest({});
        }
    });
}

void McpInteractive::finishRequest(const Answer& answer)
{
    const auto request = m_request;
    m_request.reset();
    if (request && request->finish) {
        request->finish(answer);
    }
}

McpInteractive::Answer McpInteractive::wait(const std::shared_ptr<Request>& request)
{
    Answer result;
    QEventLoop loop;
    bool done = false;
    start(request, [&](const Answer& a) {
        result = a;
        done = true;
        loop.quit();
    });
    loop.exec();
    if (!done) { // the application quits
        m_request.reset();
        result.outcome = Outcome::Cancelled;
    }
    return result;
}

QJsonObject McpInteractive::requestInfo() const
{
    if (!m_request) {
        return {};
    }
    const Request& r = *m_request;
    QJsonObject info;
    if (!r.title.isEmpty()) {
        info["title"] = r.title;
    }

    if (r.kind == Kind::Question) {
        info["type"] = "question";
        info["text"] = r.text;
        QJsonArray buttons;
        for (const ButtonData& b : r.buttons) {
            QJsonObject o { { "id", b.btn }, { "text", plain(b.text).remove('&') } };
            if (b.btn == r.defBtn) {
                o["default"] = true;
            }
            buttons.append(o);
        }
        info["buttons"] = buttons;
        return info;
    }

    switch (r.kind) {
    case Kind::OpenFile: info["type"] = "open_file";
        break;
    case Kind::OpenFiles: info["type"] = "open_files";
        break;
    case Kind::SaveFile: info["type"] = "save_file";
        break;
    case Kind::Directory: info["type"] = "folder";
        break;
    case Kind::Directories: info["type"] = "folders";
        break;
    case Kind::Question: break;
    }
    info["suggested_path"] = r.path;
    if (!r.filter.isEmpty()) {
        info["filter"] = QJsonArray::fromStringList(r.filter);
    }
    return info;
}

QString McpInteractive::answer(const QString& button, const QStringList& paths, bool cancel)
{
    if (!m_request) {
        return "There is no open question.";
    }
    const Request& r = *m_request;

    Answer a;
    if (r.kind == Kind::Question) {
        const QString wanted = button.trimmed();
        for (const ButtonData& b : r.buttons) {
            const bool match = cancel ? (b.btn == int(Button::Cancel) || b.role == RejectRole)
                               : (QString::number(b.btn) == wanted
                                  || plain(b.text).remove('&').compare(wanted, Qt::CaseInsensitive) == 0);
            if (match) {
                const QString refused = m_hooks.checkButton ? m_hooks.checkButton(r.title.toStdString(), b.btn) : QString();
                if (!refused.isEmpty()) {
                    return refused;
                }
                a.outcome = Outcome::Answered;
                a.result = Result(b.btn);
                finishRequest(a);
                return {};
            }
        }
        return cancel ? "This question has no cancel button." : "There is no such button.";
    }

    if (cancel) {
        a.outcome = Outcome::Cancelled;
        finishRequest(a);
        return {};
    }

    if (paths.isEmpty()) {
        return "A path is required, or cancel=true.";
    }
    for (const QString& p : paths) {
        const QFileInfo info(p);
        if (!info.isAbsolute()) {
            return "Not an absolute path: " + p;
        }
        if (r.kind == Kind::SaveFile) {
            const QString refused = m_hooks.checkWrite ? m_hooks.checkWrite(p) : QString();
            if (!refused.isEmpty()) {
                return refused;
            }
            if (!info.dir().exists()) {
                return "The folder does not exist: " + info.path();
            }
        } else if (!info.exists()) {
            return "Not found: " + p;
        }
        a.paths.push_back(io::path_t(QDir::fromNativeSeparators(p)));
    }
    a.outcome = Outcome::Answered;
    finishRequest(a);
    return {};
}

// messages and questions

std::optional<IInteractive::Result> McpInteractive::immediateAnswer(const std::string& title, const Text& text,
                                                                    const ButtonDatas& buttons, bool isQuestion)
{
    if (!m_hooks.isMcpActive || !m_hooks.isMcpActive()) {
        return std::nullopt;
    }
    if (m_hooks.autoAnswer) {
        if (const auto button = m_hooks.autoAnswer(title, buttons)) {
            return Result(*button);
        }
    }
    if (!isQuestion && buttons.size() <= 1) {
        QStringList parts { plain(title), plain(text.text), plain(text.detailedText) };
        parts.removeAll(QString());
        parts.removeDuplicates();
        m_hooks.onMessage(parts.join(QStringLiteral(" - ")));
        return Result(buttons.empty() ? int(Button::Ok) : buttons.front().btn);
    }
    return std::nullopt;
}

async::Promise<IInteractive::Result> McpInteractive::message(const std::string& title, const Text& text, const ButtonDatas& buttons,
                                                             int defBtn, bool isQuestion, const ShowDialog& show)
{
    if (const auto result = immediateAnswer(title, text, buttons, isQuestion)) {
        return async::make_promise<Result>([r = *result](auto resolve) { return resolve(r); });
    }
    if (!canAsk()) {
        return show();
    }

    const auto request = makeRequest(title, text, buttons, defBtn);
    return async::make_promise<Result>([this, request, show](auto resolve, auto reject) {
        start(request, [resolve, reject, show](const Answer& a) {
            if (a.outcome != Outcome::Expired) {
                (void)resolve(a.result);
                return;
            }
            show().onResolve(nullptr, [resolve](const Result& r) { (void)resolve(r); })
            .onReject(nullptr, [reject](int code, const std::string& msg) { (void)reject(code, msg); });
        });
        return async::Promise<Result>::dummy_result();
    }, async::PromiseType::AsyncByBody);
}

#define AU_MCP_MESSAGE(name, isQuestion) \
    async::Promise<IInteractive::Result> McpInteractive::name(const std::string& contentTitle, const Text& text, \
                                                              const ButtonDatas& buttons, int defBtn, const Options& options, \
                                                              const std::string& dialogTitle) \
    { \
        return message(contentTitle.empty() ? dialogTitle : contentTitle, text, buttons, defBtn, isQuestion, \
                       [real = m_real, contentTitle, text, buttons, defBtn, options, dialogTitle]() { \
            return real->name(contentTitle, text, buttons, defBtn, options, dialogTitle); \
        }); \
    }

AU_MCP_MESSAGE(question, true)
AU_MCP_MESSAGE(info, false)
AU_MCP_MESSAGE(warning, false)
AU_MCP_MESSAGE(error, false)

// files

template<typename T>
async::Promise<T> McpInteractive::askPaths(const std::shared_ptr<Request>& request, const std::function<async::Promise<T>()>& show)
{
    if (!canAsk()) {
        return show();
    }
    return async::make_promise<T>([this, request, show](auto resolve, auto reject) {
        start(request, [resolve, reject, show](const Answer& a) {
            if (a.outcome == Outcome::Expired) {
                show().onResolve(nullptr, [resolve](const T& v) { (void)resolve(v); })
                .onReject(nullptr, [reject](int code, const std::string& msg) { (void)reject(code, msg); });
            } else if (a.outcome == Outcome::Cancelled) {
                const Ret ret = make_ret(Ret::Code::Cancel);
                (void)reject(ret.code(), ret.text());
            } else if constexpr (std::is_same_v<T, io::paths_t>) {
                (void)resolve(a.paths);
            } else {
                (void)resolve(a.paths.front());
            }
        });
        return async::Promise<T>::dummy_result();
    }, async::PromiseType::AsyncByBody);
}

async::Promise<io::path_t> McpInteractive::selectOpeningFile(const std::string& title, const io::path_t& dir,
                                                             const std::vector<std::string>& filter)
{
    return askPaths<io::path_t>(makeRequest(Kind::OpenFile, title, dir, filter),
                                [real = m_real, title, dir, filter]() { return real->selectOpeningFile(title, dir, filter); });
}

async::Promise<io::paths_t> McpInteractive::selectOpeningFiles(const std::string& title, const io::path_t& dir,
                                                               const std::vector<std::string>& filter)
{
    return askPaths<io::paths_t>(makeRequest(Kind::OpenFiles, title, dir, filter),
                                 [real = m_real, title, dir, filter]() { return real->selectOpeningFiles(title, dir, filter); });
}

async::Promise<io::path_t> McpInteractive::selectSavingFile(const std::string& title, const io::path_t& path,
                                                            const std::vector<std::string>& filter, bool confirmOverwrite)
{
    return askPaths<io::path_t>(makeRequest(Kind::SaveFile, title, path, filter), [real = m_real, title, path, filter, confirmOverwrite]() {
        return real->selectSavingFile(title, path, filter, confirmOverwrite);
    });
}

async::Promise<io::path_t> McpInteractive::selectDirectory(const std::string& title, const io::path_t& dir)
{
    return askPaths<io::path_t>(makeRequest(Kind::Directory, title, dir, {}),
                                [real = m_real, title, dir]() { return real->selectDirectory(title, dir); });
}

async::Promise<io::paths_t> McpInteractive::selectMultipleDirectories(const std::string& title, const io::path_t& dir,
                                                                      const io::paths_t& selected)
{
    return askPaths<io::paths_t>(makeRequest(Kind::Directories, title, dir, {}), [real = m_real, title, dir, selected]() {
        return real->selectMultipleDirectories(title, dir, selected);
    });
}

#ifdef MUSE_MODULE_INTERACTIVE_SYNC_SUPPORTED
#ifdef Q_CC_MSVC
#pragma warning(disable: 4996) // passes on the deprecated functions
#else
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

#define AU_MCP_MESSAGE_SYNC(name, isQuestion) \
    IInteractive::Result McpInteractive::name(const std::string& contentTitle, const Text& text, const ButtonDatas& buttons, \
                                              int defBtn, const Options& options, const std::string& dialogTitle) \
    { \
        const std::string title = contentTitle.empty() ? dialogTitle : contentTitle; \
        if (const auto result = immediateAnswer(title, text, buttons, isQuestion)) { \
            return *result; \
        } \
        if (canAsk()) { \
            const Answer a = wait(makeRequest(title, text, buttons, defBtn)); \
            if (a.outcome != Outcome::Expired) { \
                return a.result; \
            } \
        } \
        return m_real->name(contentTitle, text, buttons, defBtn, options, dialogTitle); \
    }

AU_MCP_MESSAGE_SYNC(questionSync, true)
AU_MCP_MESSAGE_SYNC(infoSync, false)
AU_MCP_MESSAGE_SYNC(warningSync, false)
AU_MCP_MESSAGE_SYNC(errorSync, false)

#define AU_MCP_ASK_PATHS_SYNC(request, value) \
    if (canAsk()) { \
        const Answer a = wait(request); \
        if (a.outcome == Outcome::Cancelled) { \
            return {}; \
        } \
        if (a.outcome == Outcome::Answered) { \
            return value; \
        } \
    }

io::path_t McpInteractive::selectOpeningFileSync(const std::string& title, const io::path_t& dir, const std::vector<std::string>& filter,
                                                 const int options)
{
    AU_MCP_ASK_PATHS_SYNC(makeRequest(Kind::OpenFile, title, dir, filter), a.paths.front())
    return m_real->selectOpeningFileSync(title, dir, filter, options);
}

io::paths_t McpInteractive::selectOpeningFilesSync(const std::string& title, const io::path_t& dir, const std::vector<std::string>& filter,
                                                   const int options)
{
    AU_MCP_ASK_PATHS_SYNC(makeRequest(Kind::OpenFiles, title, dir, filter), a.paths)
    return m_real->selectOpeningFilesSync(title, dir, filter, options);
}

io::path_t McpInteractive::selectSavingFileSync(const std::string& title, const io::path_t& path, const std::vector<std::string>& filter,
                                                bool confirmOverwrite)
{
    AU_MCP_ASK_PATHS_SYNC(makeRequest(Kind::SaveFile, title, path, filter), a.paths.front())
    return m_real->selectSavingFileSync(title, path, filter, confirmOverwrite);
}

io::path_t McpInteractive::selectDirectorySync(const std::string& title, const io::path_t& dir)
{
    AU_MCP_ASK_PATHS_SYNC(makeRequest(Kind::Directory, title, dir, {}), a.paths.front())
    return m_real->selectDirectorySync(title, dir);
}

io::paths_t McpInteractive::selectMultipleDirectoriesSync(const std::string& title, const io::path_t& dir, const io::paths_t& selected)
{
    AU_MCP_ASK_PATHS_SYNC(makeRequest(Kind::Directories, title, dir, {}), a.paths)
    return m_real->selectMultipleDirectoriesSync(title, dir, selected);
}

RetVal<Val> McpInteractive::openSync(const UriQuery& uri)
{
    return m_real->openSync(uri);
}

Ret McpInteractive::closeAllDialogsSync()
{
    return m_real->closeAllDialogsSync();
}
#endif
