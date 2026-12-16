// run_command: execute a shell command and return its output + exit code.
//
// The command is run through the system shell (`/bin/sh -c` on POSIX), with stderr
// merged into stdout, and the combined output is captured (capped, to bound memory
// and transcript size). Requires user approval before it runs.
//
// Two things about the child are settings rather than accidents of `popen`: it does
// not inherit the credential-shaped environment variables (see core/childenv.h),
// and where the platform can stop a process it will not be allowed to run forever.
//
// C++14.
#ifndef ATUI_TOOLS_RUN_COMMAND_TOOL_H
#define ATUI_TOOLS_RUN_COMMAND_TOOL_H

#include <string>

#include "tools/tool.h"

namespace atui {
namespace tools {

// How long a command may run before atui stops it and everything it started.
// `[tools] command_timeout`, `ATUI_COMMAND_TIMEOUT`; 0 means no limit, which is a
// thing a person may want on a machine where a build legitimately takes an hour,
// and a thing they should have to type. A `long` rather than an `int` because on
// MS-DOS an `int` is 16 bits and cannot hold a limit longer than nine hours.
const long kMinCommandTimeout = 0;   // 0 is "no limit", the only way to say so
const long kMaxCommandTimeout = 24 * 60 * 60;

long &commandTimeoutSeconds();
long clampCommandTimeout( long seconds );

// Extra environment variable names to hand a command anyway, comma separated:
// `[tools] pass_env`, `ATUI_PASS_ENV`. For the build step that really does need
// `NPM_TOKEN` from the environment, as opposed to the ones that merely could.
std::string &passEnvNames();

// Whether this build can actually enforce the timeout -- which needs a handle on
// the running command, whatever the platform calls it: a pid and a process group
// and poll() on POSIX, a process handle and a job object on Windows. Where it
// cannot (OS/2, MS-DOS: `_popen` hands back nothing), the timeout is reported in
// the result of a command that ran too long rather than enforced, and the tool
// description says so to the model as well.
bool commandTimeoutIsEnforced();

// What a stopped command's children came to, as the words the model reads: the
// clause that says everything it started died, or the clause that says what it
// started may still be running. Which one is true differs by machine -- no job
// object on NT 4.0, Windows 98 or any BC5 build, and a job that will not nest on
// some that have one -- so this is a function of a boolean rather than a sentence,
// which is what lets the one target with a test suite assert both cases.
const char *killClause( bool treeKilled );

// Has a command used this terminal since the last time someone asked? Takes the
// flag, so it is the UI's own way of noticing once.
//
// A command's output is piped, but a program that wants a password does not queue
// for it: `sudo` writes its prompt to the controlling terminal, which is the very
// screen atui is drawing on (measured on the host: `Password:` left sitting on the
// input row after `sudo ls` ran, and it stays -- the row's own view has no reason
// to draw it again).  On OS/2 that screen is VIO, where the damage is a row the
// driver never saw change and therefore never sends again.  Only this file knows a
// command has run, and the mark is made when the child has finished -- a repaint
// before it has written everything is a repaint of the wrong moment.
bool takeTerminalTouched();

class RunCommandTool : public Tool {
public:
    const char *name() const;
    const char *description() const;
    const char *parametersSchema() const;
    std::string execute( const std::string &argumentsJson );
    bool requiresApproval() const { return true; }
    // The command line itself: containment decides the paths it names, and the
    // permission agent describes the rest.
    PermissionSubject permissionSubject(
        const std::string &argumentsJson ) const;
    std::string approvalSummary( const std::string &argumentsJson ) const;
    // The transcript record is the command itself, so it reads like a shell
    // history line ("$ make test") and multi-line commands stay readable.
    std::string callPreview( const std::string &argumentsJson ) const;
};

// Shared instance used by registerDefaults().
extern RunCommandTool g_runCommandTool;

} // namespace atui::tools
} // namespace atui

#endif // ATUI_TOOLS_RUN_COMMAND_TOOL_H
