/*
* Audacity: A Digital Audio Editor
*/
#pragma once

#include <functional>
#include <memory>
#include <optional>

#include <QJsonObject>
#include <QObject>
#include <QStringList>

#include "framework/interactive/iinteractive.h"

namespace au::mcp {
//! Stands between the application and its dialogs.
//! Questions and file dialogs raised by MCP actions are kept as requests that the MCP client can answer.
//! If it does not, and for everything the user does, the regular dialogs are shown.
class McpInteractive : public QObject, public muse::IInteractive
{
public:
    struct Hooks {
        std::function<bool()> isMcpActive;
        std::function<void(const QString& message)> onMessage;
        //! Button that shall be chosen without asking
        std::function<std::optional<int>(const std::string& title, const ButtonDatas& buttons)> autoAnswer;
        //! Returns the reason if a file must not be written
        std::function<QString(const QString& path)> checkWrite;
        //! Returns the reason if the button must not be used
        std::function<QString(const std::string& title, int button)> checkButton;
    };

    void setReal(const std::shared_ptr<IInteractive>& real) { m_real = real; }
    std::shared_ptr<IInteractive> real() const { return m_real; }
    void setHooks(const Hooks& hooks) { m_hooks = hooks; }

    // requests
    bool hasRequest() const { return m_request != nullptr; }
    QJsonObject requestInfo() const;
    //! Returns an error text, or nothing if the answer was accepted
    QString answer(const QString& button, const QStringList& paths, bool cancel);

    // IInteractive
    ButtonData buttonData(Button b) const override { return m_real->buttonData(b); }

    muse::async::Promise<Result> question(const std::string& contentTitle, const Text& text, const ButtonDatas& buttons, int defBtn,
                                          const Options& options, const std::string& dialogTitle) override;
    muse::async::Promise<Result> info(const std::string& contentTitle, const Text& text, const ButtonDatas& buttons, int defBtn,
                                      const Options& options, const std::string& dialogTitle) override;
    muse::async::Promise<Result> warning(const std::string& contentTitle, const Text& text, const ButtonDatas& buttons, int defBtn,
                                         const Options& options, const std::string& dialogTitle) override;
    muse::async::Promise<Result> error(const std::string& contentTitle, const Text& text, const ButtonDatas& buttons, int defBtn,
                                       const Options& options, const std::string& dialogTitle) override;

    void showProgress(const std::string& title, muse::Progress progress) override { m_real->showProgress(title, progress); }

    muse::async::Promise<muse::io::path_t> selectOpeningFile(const std::string& title, const muse::io::path_t& dir,
                                                             const std::vector<std::string>& filter) override;
    muse::async::Promise<muse::io::paths_t> selectOpeningFiles(const std::string& title, const muse::io::path_t& dir,
                                                               const std::vector<std::string>& filter) override;
    muse::async::Promise<muse::io::path_t> selectSavingFile(const std::string& title, const muse::io::path_t& path,
                                                            const std::vector<std::string>& filter, bool confirmOverwrite) override;
    muse::async::Promise<muse::io::path_t> selectDirectory(const std::string& title, const muse::io::path_t& dir) override;
    muse::async::Promise<muse::io::paths_t> selectMultipleDirectories(const std::string& title, const muse::io::path_t& dir,
                                                                      const muse::io::paths_t& selectedDirectories) override;

    muse::async::Promise<muse::Color> selectColor(const muse::Color& color, const std::string& title, bool allowAlpha) override
    { return m_real->selectColor(color, title, allowAlpha); }
    bool isSelectColorOpened() const override { return m_real->isSelectColorOpened(); }

    muse::async::Promise<muse::Val> open(const muse::UriQuery& uri) override { return m_real->open(uri); }
    muse::RetVal<bool> isOpened(const muse::UriQuery& uri) const override { return m_real->isOpened(uri); }
    muse::RetVal<bool> isOpened(const muse::Uri& uri) const override { return m_real->isOpened(uri); }
    muse::async::Channel<muse::Uri> opened() const override { return m_real->opened(); }
    void raise(const muse::UriQuery& uri) override { m_real->raise(uri); }
    muse::async::Promise<muse::Ret> close(const muse::UriQuery& uri) override { return m_real->close(uri); }
    muse::async::Promise<muse::Ret> close(const muse::Uri& uri) override { return m_real->close(uri); }
    muse::async::Promise<muse::Ret> closeAllDialogs() override { return m_real->closeAllDialogs(); }

    muse::ValCh<muse::Uri> currentUri() const override { return m_real->currentUri(); }
    muse::RetVal<bool> isCurrentUriDialog() const override { return m_real->isCurrentUriDialog(); }
    muse::async::Notification currentUriAboutToBeChanged() const override { return m_real->currentUriAboutToBeChanged(); }
    std::vector<muse::Uri> stack() const override { return m_real->stack(); }
    QWindow* topWindow() const override { return m_real->topWindow(); }
    bool topWindowIsWidget() const override { return m_real->topWindowIsWidget(); }

#ifdef MUSE_MODULE_INTERACTIVE_SYNC_SUPPORTED
    Result questionSync(const std::string& contentTitle, const Text& text, const ButtonDatas& buttons, int defBtn, const Options& options,
                        const std::string& dialogTitle) override;
    Result infoSync(const std::string& contentTitle, const Text& text, const ButtonDatas& buttons, int defBtn, const Options& options,
                    const std::string& dialogTitle) override;
    Result warningSync(const std::string& contentTitle, const Text& text, const ButtonDatas& buttons, int defBtn, const Options& options,
                       const std::string& dialogTitle) override;
    Result errorSync(const std::string& contentTitle, const Text& text, const ButtonDatas& buttons, int defBtn, const Options& options,
                     const std::string& dialogTitle) override;
    muse::io::path_t selectOpeningFileSync(const std::string& title, const muse::io::path_t& dir, const std::vector<std::string>& filter,
                                           const int options) override;
    muse::io::paths_t selectOpeningFilesSync(const std::string& title, const muse::io::path_t& dir, const std::vector<std::string>& filter,
                                             const int options) override;
    muse::io::path_t selectSavingFileSync(const std::string& title, const muse::io::path_t& path, const std::vector<std::string>& filter,
                                          bool confirmOverwrite) override;
    muse::io::path_t selectDirectorySync(const std::string& title, const muse::io::path_t& dir) override;
    muse::io::paths_t selectMultipleDirectoriesSync(const std::string& title, const muse::io::path_t& dir,
                                                    const muse::io::paths_t& selectedDirectories) override;
    muse::RetVal<muse::Val> openSync(const muse::UriQuery& uri) override;
    muse::Ret closeAllDialogsSync() override;
#endif

private:
    enum class Kind {
        Question,
        OpenFile,
        OpenFiles,
        SaveFile,
        Directory,
        Directories
    };

    enum class Outcome {
        Answered,
        Cancelled,
        Expired     // nobody answered, the user has to
    };

    struct Answer {
        Outcome outcome = Outcome::Expired;
        Result result;
        muse::io::paths_t paths;
    };

    struct Request {
        Kind kind = Kind::Question;
        QString title;
        QString text;
        ButtonDatas buttons;
        int defBtn = 0;
        QString path;
        QStringList filter;
        std::function<void(const Answer&)> finish;
    };

    using ShowDialog = std::function<muse::async::Promise<Result>()>;
    muse::async::Promise<Result> message(const std::string& title, const Text& text, const ButtonDatas& buttons, int defBtn,
                                         bool isQuestion, const ShowDialog& show);
    //! An answer that needs no request, e.g. for pure information
    std::optional<Result> immediateAnswer(const std::string& title, const Text& text, const ButtonDatas& buttons, bool isQuestion);

    std::shared_ptr<Request> makeRequest(const std::string& title, const Text& text, const ButtonDatas& buttons, int defBtn) const;
    std::shared_ptr<Request> makeRequest(Kind kind, const std::string& title, const muse::io::path_t& path,
                                         const std::vector<std::string>& filter) const;

    bool canAsk() const;
    void start(const std::shared_ptr<Request>& request, const std::function<void(const Answer&)>& finish);
    void finishRequest(const Answer& answer);
    Answer wait(const std::shared_ptr<Request>& request);

    template<typename T>
    muse::async::Promise<T> askPaths(const std::shared_ptr<Request>& request, const std::function<muse::async::Promise<T>()>& show);

    std::shared_ptr<IInteractive> m_real;
    Hooks m_hooks;
    std::shared_ptr<Request> m_request;
};
}
