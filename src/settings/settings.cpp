// Implementation of the application settings glue. See settings.h.
#include "settings.h"

#include "ini.h"
#include "core/hostenv.h"
#include "core/journal.h"
#include "core/paths.h"
#include "core/promptfile.h"
#include "core/strutil.h"
#include "net/provider.h"
#include "tools/permissions.h"
#include "tools/run_command_tool.h"
#include "tui/theme.h"

#include <cstddef>
#include <cstdlib>
#include <string>

namespace atui {
namespace settings {

namespace {

const char *envOrNone( const char *name )
{
    const char *v = std::getenv( name );
    return ( v && v[0] ) ? v : 0;
}

// One [provider:<id>] section -> settings. Keys that are absent fall back to
// environment/default values; a provider with no stored model list still offers
// its selected model.
net::ProviderSettings readProvider( const IniFile &ini,
                                    const std::string &section,
                                    const std::string &defaultName )
{
    net::ProviderSettings p = net::defaultProviderSettings();
    p.name  = ini.getString( section.c_str(), "name", defaultName );
    p.baseUrl = ini.getString( section.c_str(), "base_url", p.baseUrl );
    p.apiKey  = ini.getString( section.c_str(), "api_key",  p.apiKey );
    p.model   = ini.getString( section.c_str(), "model",    p.model );
    p.temperature = ini.getDouble( section.c_str(), "temperature",
                                   p.temperature );
    p.thinkingResend = ini.getBool( section.c_str(), "thinking_resend",
                                    p.thinkingResend );
    p.models = net::parseModelList(
        ini.getString( section.c_str(), "models", std::string() ) );
    if( p.models.empty() ) p.models.push_back( p.model );
    return p;
}

} // anonymous namespace

std::string configPath()
{
    std::string path;
    const char *p = envOrNone( "ATUI_CONFIG" );
    if( p ) path = std::string( p );
    else
    {
        const char *xdg = envOrNone( "XDG_CONFIG_HOME" );
        const char *home = envOrNone( "HOME" );
        if( xdg ) path = std::string( xdg ) + "/atui/config.ini";
        else if( home ) path = std::string( home ) + "/.atui.ini";
        else path = "atui.ini";
    }
    // Absolute, because --root moves the working directory and a settings file
    // found by relative lookup would then mean a different file - or none.
    return core::absolutePath( path );
}

bool loadAll()
{
    IniFile ini( configPath() );
    bool had = ini.load();

    // Providers: one [provider:<id>] section each. Keys absent from a section
    // keep their env-seeded values (see readProvider).
    std::vector<net::ProviderSettings> list;
    std::vector<std::string> ids = ini.sectionsWith( "provider:" );
    for( std::size_t i = 0; i < ids.size(); ++i )
        list.push_back( readProvider( ini, "provider:" + ids[i], ids[i] ) );

    // Legacy single [provider] section (before multiple providers): read as
    // the provider named "default" when no new-style section exists.
    if( list.empty() && ini.has( "provider", "base_url" ) )
        list.push_back( readProvider( ini, "provider", "default" ) );

    std::string active = ini.getString( "app", "provider", std::string() );
    if( list.empty() )
        active = net::providerSettings().name;   // keep the env-seeded store
    net::replaceProviders( list, active );

    net::requestMinutes() = net::clampRequestMinutes(
        ini.getInt( "app", "request_minutes", net::requestMinutes() ) );

    // Color theme (only override when the file actually specifies one).
    std::string theme = ini.getString( "ui", "theme", std::string() );
    if( theme == "classic" )   tui::setTheme( tui::ThemeClassic );
    else if( theme == "dark" ) tui::setTheme( tui::ThemeDark );

    // Permissions: what atui may do without asking. A name it does not know is
    // left alone rather than guessed at, so a typo keeps the safe default.
    std::string mode = ini.getString( "permissions", "mode", std::string() );
    if( !mode.empty() )
        tools::permissionModeFromName( mode, tools::permissionMode() );
    std::string net = ini.getString( "permissions", "network", std::string() );
    if( !net.empty() )
        tools::networkPolicyFromName( net, tools::networkPolicy() );
    tools::judgeModelOverride() =
        ini.getString( "permissions", "judge_model",
                       tools::judgeModelOverride() );
    tools::judgeSeconds() = tools::clampJudgeSeconds(
        ini.getInt( "permissions", "judge_seconds", tools::judgeSeconds() ) );
    tools::logDecisions() = ini.getBool( "permissions", "log",
                                         tools::logDecisions() );
    // The one switch here that turns an ask into a run. `getBool` leaves the
    // default alone for a value it does not recognise, so a typo in this line
    // cannot unlock a desktop by accident.
    tools::desktopActsAllowed() = ini.getBool( "permissions", "desktop_acts",
                                               tools::desktopActsAllowed() );
    // The audit trail lives beside the config file it is configured in. Decisions
    // are written as they are made, so this is just where to put them.
    tools::decisionLogPath() =
        configPath().substr( 0, configPath().find_last_of( "/\\" ) + 1 ) +
        "permissions.log";

    // Undo journal: the copy of a file from before atui changed it. Off means off
    // - the policy stops treating a missing net as a reason to ask, because
    // switching it off is itself the decision.
    core::journal::enabled() = ini.getBool( "undo", "enabled",
                                            core::journal::enabled() );
    core::journal::directory() =
        ini.getString( "undo", "dir", core::journal::directory() );
    core::journal::maxBytes() = core::journal::clampMaxBytes(
        ini.getLong( "undo", "max_bytes", core::journal::maxBytes() ) );
    core::journal::maxFileBytes() = core::journal::clampMaxFileBytes(
        ini.getLong( "undo", "max_file", core::journal::maxFileBytes() ) );

    // Tools. A command atui runs gets no credential-shaped variables unless the
    // name is listed here, and no more than `command_timeout` seconds to run in
    // (0 removes the limit).
    tools::commandTimeoutSeconds() = tools::clampCommandTimeout(
        ini.getLong( "tools", "command_timeout",
                     tools::commandTimeoutSeconds() ) );
    tools::passEnvNames() =
        ini.getString( "tools", "pass_env", tools::passEnvNames() );

    thinkingExpandAll() = ini.getBool( "ui", "thinking_expand",
                                       thinkingExpandAll() );
    wheelLines() = clampWheelLines( ini.getInt( "ui", "wheel_lines",
                                                wheelLines() ) );
    promptLines() = clampPromptLines( ini.getInt( "ui", "prompt_lines",
                                                  promptLines() ) );

    // Agent prompts. The instruction lines themselves live in their
    // own file (see core/promptfile.h); the config file keeps the
    // three things that point at it. The file is read at load so the
    // singleton is warm before the first request; it is read again
    // whenever the dialog asks, because between those moments an
    // editor may have rewritten it.
    core::AgentPrompts &prompts = core::agentPrompts();
    prompts.hostBrief = ini.getBool( "prompts", "host_brief",
                                     prompts.hostBrief );
    promptsFileOverride() = ini.getString( "prompts", "file",
                                           std::string() );
    core::promptsEditorOverride() = ini.getString( "prompts", "editor",
                                                   std::string() );
    if( !promptsFileOverride().empty() )
    {
        std::string err;
        core::loadPromptsFile( promptsFilePath(), err );
    }
    return had;
}

std::string &promptsFileOverride()
{
    static std::string path;
    return path;
}

std::string promptsFilePath()
{
    if( !promptsFileOverride().empty() )
        return promptsFileOverride();
    // Next to the config file, which is the only "here" atui has.
    // The separator keeps the config file's own style: backslashes
    // where the config path uses them, forward ones elsewhere -- the
    // OS/2 kernel and every other one accept either, and matching
    // the neighbor reads better in error messages.
    const std::string cfg = configPath();
    std::string::size_type sep = cfg.find_last_of( "\\/" );
    if( sep == std::string::npos )
        return "atui_prompts.txt";        // relative config: same dir
    const char ch = cfg[ sep ];
    return cfg.substr( 0, sep + 1 ) + "atui_prompts.txt";
}

bool &thinkingExpandAll()
{
    static bool expandAll = false; // collapsed by default
    return expandAll;
}

int &wheelLines()
{
    static int lines = kDefaultWheelLines;
    return lines;
}

int clampWheelLines( int lines )
{
    if( lines < kMinWheelLines ) return kMinWheelLines;
    if( lines > kMaxWheelLines ) return kMaxWheelLines;
    return lines;
}

int &promptLines()
{
    static int lines = kDefaultPromptLines;
    return lines;
}

int clampPromptLines( int lines )
{
    if( lines < kMinPromptLines ) return kMinPromptLines;
    if( lines > kMaxPromptLines ) return kMaxPromptLines;
    return lines;
}

bool saveAll()
{
    IniFile ini( configPath() );
    ini.load();   // preserve any unrelated keys already in the file

    // Rewrite every provider from the store, and drop the sections belonging
    // to providers that no longer exist (plus the legacy [provider] section).
    ini.eraseSectionsWith( "provider:" );
    ini.eraseSection( "provider" );
    const std::vector<net::ProviderSettings> &list = net::providers();
    for( std::size_t i = 0; i < list.size(); ++i )
    {
        const net::ProviderSettings &p = list[i];
        const std::string section = "provider:" + p.name;
        ini.setString( section.c_str(), "name",  p.name );
        ini.setString( section.c_str(), "base_url", p.baseUrl );
        ini.setString( section.c_str(), "api_key",  p.apiKey );
        ini.setString( section.c_str(), "model",    p.model );
        ini.setString( section.c_str(), "models",
                       net::formatModelList( p.models ) );
        ini.setDouble( section.c_str(), "temperature", p.temperature );
        ini.setBool( section.c_str(), "thinking_resend", p.thinkingResend );
    }

    ini.setString( "app", "provider", net::providerSettings().name );
    ini.setInt( "app", "request_minutes", net::requestMinutes() );

    ini.setString( "permissions", "mode",
                   tools::permissionModeName( tools::permissionMode() ) );
    ini.setString( "permissions", "network",
                   tools::networkPolicyName( tools::networkPolicy() ) );
    ini.setString( "permissions", "judge_model",
                   tools::judgeModelOverride() );
    ini.setInt( "permissions", "judge_seconds", tools::judgeSeconds() );
    ini.setBool( "permissions", "log", tools::logDecisions() );
    // Written even when false, because a switch nobody can find is a switch that
    // gets invented wrong: the line, with its default, is how anyone discovers
    // what this file can say.
    ini.setBool( "permissions", "desktop_acts", tools::desktopActsAllowed() );

    ini.setBool( "undo", "enabled", core::journal::enabled() );
    ini.setString( "undo", "dir", core::journal::directory() );
    ini.setLong( "undo", "max_bytes", core::journal::maxBytes() );
    ini.setLong( "undo", "max_file", core::journal::maxFileBytes() );

    // Tools: what a command atui runs may see and how long it may take. Written
    // out even when default so the two knobs are discoverable in the file.
    ini.setLong( "tools", "command_timeout", tools::commandTimeoutSeconds() );
    ini.setString( "tools", "pass_env", tools::passEnvNames() );

    ini.setString( "ui", "theme", tui::themeName( tui::currentTheme() ) );
    ini.setBool( "ui", "thinking_expand", thinkingExpandAll() );
    ini.setInt( "ui", "wheel_lines", wheelLines() );
    ini.setInt( "ui", "prompt_lines", promptLines() );

    // Agent prompts: only the pointers live in the config file --
    // the instructions themselves are the file, and this save never
    // touches it. That is the point: an editor and a settings save
    // must never race for the same bytes.
    ini.eraseSection( "prompts" );
    const core::AgentPrompts &prompts = core::agentPrompts();
    if( !prompts.hostBrief )
        ini.setBool( "prompts", "host_brief", false );
    if( !promptsFileOverride().empty() )
        ini.setString( "prompts", "file", promptsFileOverride() );
    if( !core::promptsEditorOverride().empty() )
        ini.setString( "prompts", "editor",
                       core::promptsEditorOverride() );

    return ini.save();
}

} // namespace atui::settings
} // namespace atui
