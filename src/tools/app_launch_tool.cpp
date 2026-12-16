// Implementation of the app_launch tool. See app_launch_tool.h.
//
// The existence check before the session call is not fussiness: on a
// machine where paths are case-temperamental, "program not found" is
// a better first answer than a session error code with a number in it.
#include "tools/app_launch_tool.h"

#include "core/strutil.h"
#include "platform/appman.h"
#include "tools/json_args.h"

#include <cstdio>

namespace atui {
namespace tools {

const char *AppLaunchTool::name() const
{
    return "app_launch";
}

// The example program is the platform's own, because this sentence is not prose
// for a reader who already knows where they are: it is the text the model is told
// about the machine it is on, and an OS/2 path in a Windows session teaches it to
// answer for OS/2 -- which is what this did, reported on 2026-12-15 as "the Windows
// version reports to the LLM that it is running on OS/2".  The brief in
// core/hostenv.cpp said "Windows" in the same request and lost, because a path is a
// concrete fact and a name is not.  Same rule as core::promptsEditor() naming
// e.exe on OS/2 and notepad.exe on Windows, and stated in the source rather than
// left to the reader, because the next example added here will be added by someone
// who has only ever used one of these systems.
//
// Four backslashes to reach the model with one: the literal holds two, and
// tool_registry.cpp escapes the description again on the way into the JSON.
//
// Spliced as a macro rather than written twice, for a reason that has already
// cost this repository a release: `ca4503e` split a tool description into
// per-platform strings and lost a `}` from the JSON schema while doing it, so every
// build on every platform sent an invalid request until a server said 500 (the story
// is on the test that now checks it).  One text with one marked-out word cannot lose
// a brace, and cannot drift.
#if defined( __OS2__ )
#  define ATUI_APP_LAUNCH_EXAMPLE " (e.g. \"C:\\\\OS2\\\\E.EXE\"). "
#elif defined( _WIN32 )
#  define ATUI_APP_LAUNCH_EXAMPLE " (e.g. \"C:\\\\WINDOWS\\\\NOTEPAD.EXE\"). "
#else
// No example rather than a foreign one.  Unreachable in practice -- the tool is
// registered only where appLaunchAvailable() says yes, which is the two platforms
// above (tool_registry.cpp) -- but a description has to be a whole sentence on
// every compiler, including one this repository has not met yet.
#  define ATUI_APP_LAUNCH_EXAMPLE ". "
#endif

const char *AppLaunchTool::description() const
{
    // Spliced as a literal, so there is one text and two platforms rather than two
    // texts to keep in step.
    return "Start another program by full path" ATUI_APP_LAUNCH_EXAMPLE
           "The answer says whether it started in the foreground or the "
           "background and its pid when the machine could learn one: a "
           "background start from a session that does not own the display "
           "runs without ever showing a window, so treat that answer as a "
           "warning, not a style note. Program arguments are not passed "
           "yet. Check the path exists first -- run_command can list the "
           "directory; this tool checks too, but its file-not-found is a last "
           "resort.";
}

const char *AppLaunchTool::parametersSchema() const
{
    return "{\"type\":\"object\",\"properties\":{"
           "\"program\":{\"type\":\"string\",\"description\":"
           "\"absolute path of the program to start\"}"
           "},\"required\":[\"program\"]}";
}

std::string AppLaunchTool::execute( const std::string &argumentsJson )
{
    if( !looksJsonObject( argumentsJson ) )
        return "app_launch: arguments must be a JSON object";

    if( !atui::platform::appLaunchAvailable() )
        return "app_launch: starting programs is not available on this "
               "platform";

    std::string program;
    if( !jsonStringArg( argumentsJson, "program", program )
        || program.empty() )
        return "app_launch: \"program\" (absolute path) is required";

    std::FILE *probe = std::fopen( program.c_str(), "rb" );
    if( probe == 0 )
        return "app_launch: no readable program at \"" + program + "\"";
    std::fclose( probe );

    std::string how, error;
    unsigned long pid = 0;
    if( !atui::platform::appLaunch( program, how, pid, error ) )
        return "app_launch: " + error;

    std::string out = "app_launch: started \"" + program + "\" (" + how;
    if( pid != 0 )
        out += ", pid " + atui::core::toString( (long)pid );
    out += ")";
    return out;
}

PermissionSubject AppLaunchTool::permissionSubject(
    const std::string &argumentsJson ) const
{
    std::string program;
    jsonStringArg( argumentsJson, "program", program );
    // psDesktopLaunch, not psCommand: what this call starts is a program with a
    // window, and the two rules are not the same rule. Containment still decides
    // the ordinary case -- launching this project's own build is as unremarkable
    // here as writing into it, and that was the answer before this kind existed
    // -- but "outside the project" was never the reason a person should see this
    // prompt, and the desktop switch that lets a scripted GUI check launch an
    // installed program could not speak to a command subject. The always-allow
    // gesture the shell trained survives: it keys on the tool name and these
    // arguments, so it still means this program, not every program.
    return PermissionSubject( psDesktopLaunch, program );
}

std::string AppLaunchTool::approvalSummary( const std::string &argumentsJson ) const
{
    std::string program;
    jsonStringArg( argumentsJson, "program", program );
    return std::string( "launch " ) + program;
}

std::string AppLaunchTool::callPreview( const std::string &argumentsJson ) const
{
    return approvalSummary( argumentsJson );
}

AppLaunchTool g_appLaunchTool;

} // namespace atui::tools
} // namespace atui
