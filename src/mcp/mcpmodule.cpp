/*
* Audacity: A Digital Audio Editor
*/
#include "mcpmodule.h"

#include "framework/global/iglobalconfiguration.h"
#include "framework/global/modularity/ioc.h"
#include "framework/global/settings.h"

#include "internal/mcpinteractive.h"
#include "internal/mcpserver.h"
#include "internal/mcpsession.h"

using namespace au::mcp;
using namespace muse;
using namespace muse::modularity;

static const std::string mname("mcp");
static const Settings::Key ENABLED(mname, "enabled");

McpModule::McpModule()
    : m_server(std::make_shared<McpServer>())
{
}

std::string McpModule::moduleName() const
{
    return mname;
}

void McpModule::registerResources()
{
    Q_INIT_RESOURCE(mcp);
}

void McpModule::onInit(const IApplication::RunMode& mode)
{
    if (mode == IApplication::RunMode::AudioPluginRegistration) {
        return;
    }

    settings()->setDefaultValue(ENABLED, Val(true));
    settings()->setDescription(ENABLED, "Let AI assistants on this computer operate Audacity (MCP)");
    settings()->setCanBeManuallyEdited(ENABLED, true);
    settings()->valueChanged(ENABLED).onReceive(this, [this](const Val& val) { m_server->setEnabled(val.toBool()); });

    m_server->init(globalIoc()->resolve<IGlobalConfiguration>(mname)->userAppDataPath().toQString());
    m_server->setEnabled(settings()->value(ENABLED).toBool());
}

void McpModule::onDeinit()
{
    m_server->setEnabled(false);
}

IContextSetup* McpModule::newContext(const ContextPtr& ctx) const
{
    return new McpContext(ctx, m_server);
}

void McpContext::resolveImports()
{
    //! NOTE Must happen before other modules use it
    const auto real = ioc()->resolve<IInteractive>(mname);
    if (!real) {
        return;
    }
    m_interactive = std::make_shared<McpInteractive>();
    m_interactive->setReal(real);
    ioc()->unregister<IInteractive>(mname);
    ioc()->registerExport<IInteractive>(mname, m_interactive);
}

void McpContext::onAllInited(const IApplication::RunMode& mode)
{
    if (mode == IApplication::RunMode::AudioPluginRegistration || !m_interactive) {
        return;
    }
    m_session = std::make_shared<McpSession>(iocContext(), m_interactive);
    m_session->init();
    m_server->addSession(m_session.get());
}

void McpContext::onDeinit()
{
    if (m_session) {
        m_server->removeSession(m_session.get());
        m_session.reset();
    }
}
