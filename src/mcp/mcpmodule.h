/*
* Audacity: A Digital Audio Editor
*/
#pragma once

#include <memory>

#include "framework/global/async/asyncable.h"
#include "framework/global/modularity/imodulesetup.h"

namespace au::mcp {
class McpInteractive;
class McpServer;
class McpSession;

//! Lets MCP clients such as AI assistants operate the application
class McpModule : public muse::modularity::IModuleSetup, public muse::async::Asyncable
{
public:
    McpModule();

    std::string moduleName() const override;
    void registerResources() override;
    void onInit(const muse::IApplication::RunMode& mode) override;
    void onDeinit() override;

    muse::modularity::IContextSetup* newContext(const muse::modularity::ContextPtr& ctx) const override;

private:
    std::shared_ptr<McpServer> m_server;
};

class McpContext : public muse::modularity::IContextSetup
{
public:
    McpContext(const muse::modularity::ContextPtr& ctx, const std::shared_ptr<McpServer>& server)
        : muse::modularity::IContextSetup(ctx), m_server(server) {}

    void resolveImports() override;
    void onAllInited(const muse::IApplication::RunMode& mode) override;
    void onDeinit() override;

private:
    std::shared_ptr<McpServer> m_server;
    std::shared_ptr<McpInteractive> m_interactive;
    std::shared_ptr<McpSession> m_session;
};
}
