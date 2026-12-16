// A callable tool exposed to the model via the OpenAI "tools" interface.
//
// A tool is: a name the model can call, a natural-language description and a
// JSON-Schema describing its arguments (both sent to the model so it knows how
// to invoke it), and a synchronous execute() that turns the JSON arguments the
// model produced into a plain-text result string returned to the model.
//
// C++14. No networking dependency: tools are pure local functions.
#ifndef ATUI_TOOLS_TOOL_H
#define ATUI_TOOLS_TOOL_H

#include <string>

namespace atui {
namespace tools {

// What the permission policy can look at in one call.
//
// A file tool names a single path, which containment answers exactly. A shell
// tool hands over a command line, which is a much weaker thing to reason about -
// sh is not confined by a working directory. A tool that reports psUnknown is
// always asked about, because the policy cannot say what it would do.
// A desktop act (psDesktop) is neither: its effect is on the desktop -- a picture
// of the display, a click in someone else's window, a text field in a program this
// project has never heard of. No path contains any of that, and it is its own kind
// precisely so it cannot borrow a rule: "inside the project" says nothing about
// clicking a button, and a desktop act must not be able to talk its way into the
// file rule.
//
// Starting a program (psDesktopLaunch) is the family's one member that containment
// means anything about -- the program this project asked for is the program the
// project authorized -- and it is a different kind for that reason. A *path* is
// what it differs on, so the split is where the distinction has to live: an
// in-tree file for a screenshot to write says nothing about whose screen the
// picture is of, and reading someone's display is not made local by the directory
// it lands in.
enum PermissionSubjectKind {
    psUnknown = 0, psPath = 1, psCommand = 2,
    psDesktop = 3, psDesktopLaunch = 4
};

struct PermissionSubject {
    PermissionSubjectKind kind;
    std::string value;      // the path, the command line, or what is acted on

    PermissionSubject() : kind( psUnknown ) {}
    PermissionSubject( PermissionSubjectKind k, const std::string &v )
        : kind( k ), value( v ) {}
};

class Tool {
public:
    virtual ~Tool() {}

    // Identifier the model calls; must match [a-zA-Z0-9_-].
    virtual const char *name() const = 0;

    // Tells the model what the tool does and when to use it.
    virtual const char *description() const = 0;

    // JSON Schema (an object) for the arguments, emitted verbatim into the
    // request's "tools" array. e.g. {"type":"object","properties":{},"required":[]}
    virtual const char *parametersSchema() const = 0;

    // Run the tool with the raw JSON arguments string the model emitted and
    // return a text result. Must not throw for robustness.
    virtual std::string execute( const std::string &argumentsJson ) = 0;

    // Whether running this tool must be approved by the user first. Tools that
    // touch the file system or run commands return true; the chat loop then
    // consults the process-wide Approver before executing. Defaults to false.
    virtual bool requiresApproval() const { return false; }

    // What the permission policy should examine for this call: the path a file
    // tool touches, or the command line a shell tool would run. It does not
    // replace requiresApproval(), it says what this particular call would affect,
    // which is what decides whether anybody has to be asked about it. The default
    // (psUnknown) means "cannot be checked", and the policy then always asks.
    virtual PermissionSubject permissionSubject(
        const std::string &argumentsJson ) const
    {
        ( void ) argumentsJson;
        return PermissionSubject();
    }

    // A short, human-readable one-line preview of what this specific call will
    // do, shown in the confirmation prompt. `argumentsJson` is the raw
    // arguments. Defaults to just the tool name.
    virtual std::string approvalSummary( const std::string &argumentsJson ) const
    {
        ( void ) argumentsJson;
        return std::string( name() );
    }

    // How this call should read in the transcript, where it stays as the record
    // of what was actually done (unlike approvalSummary, which is prose for a
    // dialog that disappears). May span several lines: the transcript indents
    // them. Defaults to the tool name.
    virtual std::string callPreview( const std::string &argumentsJson ) const
    {
        ( void ) argumentsJson;
        return std::string( name() );
    }
};

} // namespace atui::tools
} // namespace atui

#endif // ATUI_TOOLS_TOOL_H
