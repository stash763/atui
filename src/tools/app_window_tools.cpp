// Implementation of the five window acts. See app_window_tools.h.
//
// All five share the same posture, inherited from the measurements in
// TESTING.md: handle strings are parsed and checked before anything is
// posted, everything is posted (never sent -- a wedged target must not
// be able to wedge the chat client), and the descriptions repeat the
// landmines in writing because the machine cannot step around them
// for the model. The one exception is app_get_text, which has to wait
// for an answer to read one, and what that costs is written into the
// seam and into its text. Notably absent: any app that types characters.
// WM_CHAR into a foreign toolkit control intermittently kills the target
// inside its own code; that door stays locked until a cooperative one
// exists.
#include "tools/app_window_tools.h"

#include "core/strutil.h"      // toString, for the cap in the description
#include "platform/appman.h"
#include "tools/json_args.h"

namespace atui {
namespace tools {

// Two phrases that cannot be shared between the families, and are marked out
// rather than written twice.
//
// Both were true, and both were measured, on OS/2: PM's buttons announce a press
// as WM_COMMAND with 0x0100, and a SPINBUTTON keeps its own text against
// WM_SETTEXT.  Neither name belongs in a Windows image.  There is no Presentation
// Manager for a Windows model to look up, and Windows' spin control is a different
// control with a different class, so "SPIN-family" is not a shorter way of saying
// anything there -- it is vocabulary from another machine, the same class of
// defect as the `C:\OS2\E.EXE` example that core/hostenv.cpp lost an argument
// over (`app_launch_tool.cpp` records it).  Text is what a model has.
//
// Spliced as macros for the reason ca4503e wrote into app_launch_tool.cpp: a
// description split into per-platform strings lost a `}` from a JSON schema and
// broke every build on every platform.  One text with one marked-out phrase
// cannot lose a brace and cannot drift.
#if defined( __OS2__ )
#  define ATUI_CLICK_ANNOUNCERS "standard PM buttons"
#  define ATUI_SETTEXT_REFUSERS " SPIN-family controls keep their own text and refuse."
// The one death this door is closed over was measured on PM, so it is named on
// PM.  Elsewhere the tool is still absent -- nothing offers typing -- but the
// reason belongs to the machine where the dying was seen.
#  define ATUI_TYPING_NOTE "typing characters into a foreign window by message is not offered because it kills targets"
#else
// No claim about spin controls here, deliberately.  What the PM sentence said was
// measured on PM; Windows' up-down controls were never measured with this tool on
// this host (no Windows box in the build, and no Windows compiler on this one), so
// the Windows text says nothing about them rather than carrying the foreign claim
// forward or inventing a local one.  What it offers instead is the one thing that
// is true by construction here, from the code below: a successful call reports
// that the door answered, not that anything displayed.
#  define ATUI_CLICK_ANNOUNCERS "standard dialog buttons"
#  define ATUI_SETTEXT_REFUSERS ""
#  define ATUI_TYPING_NOTE "typing characters into a foreign window is not offered: no typing tool exists here"
#endif

namespace {

// Every window act starts by naming the window.  Handles print as hex text and
// models quote it, but a bare decimal number is just as much a handle to them,
// and "handle is required" is a false answer to a call that named one.
bool handleArg( const std::string &argumentsJson, std::string &out )
{
    return jsonArgText( argumentsJson, "handle", out );
}

// What the policy gets to look at for a window act: the window, which is not a
// path and so is not something containment can place. Naming the kind is what
// turns the approval line from "what this tool would do cannot be checked" -- true,
// and useless next to a window handle -- into the reason a person can weigh, and
// it is what `[permissions] desktop_acts` speaks to.
PermissionSubject windowActSubject( const std::string &argumentsJson )
{
    std::string handle;
    handleArg( argumentsJson, handle );   // same leniency as the call: see handleArg
    return PermissionSubject( psDesktop, handle );
}

} // anonymous namespace

// ---------------------------------------------------------------- close

const char *AppCloseTool::name() const
{
    return "app_close";
}

const char *AppCloseTool::description() const
{
    // The door is named from the seam: WM_CLOSE on Win32 and PM,
    // WM_DELETE_WINDOW on X11.  The name is what a reader would look up, so
    // one fixed Windows word in a Linux image is a wrong pointer to a manual
    // rather than a detail.
    static const std::string text =
        std::string( "Ask a window to close by sending it " )
        + atui::platform::appCloseDoorName()
        + " -- the polite door: the target gets its normal close path and "
          "can save its work or refuse. Pass the handle exactly as the "
          "windows tool printed it. Confirm with the windows tool "
          "afterwards: a refused or ignored close leaves the window listed.";
    return text.c_str();
}

const char *AppCloseTool::parametersSchema() const
{
    return "{\"type\":\"object\",\"properties\":{"
           "\"handle\":{\"type\":\"string\",\"description\":"
           "\"window handle as printed by the windows tool\"}"
           "},\"required\":[\"handle\"]}";
}

std::string AppCloseTool::execute( const std::string &argumentsJson )
{
    if( !looksJsonObject( argumentsJson ) )
        return "app_close: arguments must be a JSON object";

    std::string handle;
    if( !handleArg( argumentsJson, handle ) )
        return "app_close: \"handle\" is required (list windows first)";

    std::string error;
    if( !atui::platform::appCloseWindow( handle, error ) )
        return "app_close: " + error;
    return "app_close: " + handle + " was sent "
           + atui::platform::appCloseDoorName()
           + " (confirm with the windows tool)";
}

std::string AppCloseTool::approvalSummary( const std::string &argumentsJson ) const
{
    std::string handle;
    handleArg( argumentsJson, handle );   // same leniency as the call: see handleArg
    return std::string( "close window " ) + handle;
}

std::string AppCloseTool::callPreview( const std::string &argumentsJson ) const
{
    return approvalSummary( argumentsJson );
}

PermissionSubject AppCloseTool::permissionSubject(
    const std::string &argumentsJson ) const
{
    return windowActSubject( argumentsJson );
}

// ---------------------------------------------------------------- click

const char *AppClickTool::name() const
{
    return "app_click";
}

const char *AppClickTool::description() const
{
    return "Press a control's activation for it: posts WM_COMMAND with "
           "the control's own id (as the windows tool prints in child "
           "mode) to its owner, which is how " ATUI_CLICK_ANNOUNCERS
           " announce a click. Only controls that answer by command id "
           "react; windows that drive themselves by mouse messages will "
           "sit still, and nothing is injected into their input stream.";
}

const char *AppClickTool::parametersSchema() const
{
    return "{\"type\":\"object\",\"properties\":{"
           "\"handle\":{\"type\":\"string\",\"description\":"
           "\"the control's window handle\"}"
           "},\"required\":[\"handle\"]}";
}

std::string AppClickTool::execute( const std::string &argumentsJson )
{
    if( !looksJsonObject( argumentsJson ) )
        return "app_click: arguments must be a JSON object";

    std::string handle;
    if( !handleArg( argumentsJson, handle ) )
        return "app_click: \"handle\" is required (list windows with "
               "children=true first)";

    std::string error;
    if( !atui::platform::appClickWindow( handle, error ) )
        return "app_click: " + error;
    return "app_click: WM_COMMAND posted to " + handle
           + "'s owner (verify the effect with the screenshot tool)";
}

std::string AppClickTool::approvalSummary( const std::string &argumentsJson ) const
{
    std::string handle;
    handleArg( argumentsJson, handle );   // same leniency as the call: see handleArg
    return std::string( "click control " ) + handle;
}

std::string AppClickTool::callPreview( const std::string &argumentsJson ) const
{
    return approvalSummary( argumentsJson );
}

PermissionSubject AppClickTool::permissionSubject(
    const std::string &argumentsJson ) const
{
    return windowActSubject( argumentsJson );
}

// ------------------------------------------------------------- get_text

const char *AppGetTextTool::name() const
{
    return "app_get_text";
}

const char *AppGetTextTool::description() const
{
    // The cap is stated from the constant rather than written again: a
    // description that promises 4096 bytes while the seam carries 511 is the
    // kind of lie only the model finds.
    static const std::string text =
        std::string( "Read what a window says about itself: " )
        + atui::platform::windowTextReachClause(
              atui::platform::windowTextReach() )
        + ( ". This is the assertion half of driving another program: what "
            "does this window say now, in text, without photographing it. "
            "Three limits. A window that holds no text, or keeps it to "
            "itself, answers with an empty string: that is an answer about "
            "the message rather than proof the control is blank, so it is a "
            "reason to look at the screen. Text longer than " )
        + atui::core::toString( (long)atui::platform::kMaxWindowText - 1 )
        + ( " bytes is cut, and the answer says so. And the answer has to be "
            "fetched from where the text lives, so the call waits for it: " )
        + atui::platform::appQueryTextClause(
              atui::platform::appQueryTextBounded() )
        + ".";
    return text.c_str();
}

const char *AppGetTextTool::parametersSchema() const
{
    return "{\"type\":\"object\",\"properties\":{"
           "\"handle\":{\"type\":\"string\",\"description\":"
           "\"the window or control handle; a control's handle comes from the "
           "windows tool with children=true\"}"
           "},\"required\":[\"handle\"]}";
}

std::string AppGetTextTool::execute( const std::string &argumentsJson )
{
    if( !looksJsonObject( argumentsJson ) )
        return "app_get_text: arguments must be a JSON object";

    std::string handle;
    if( !handleArg( argumentsJson, handle ) )
        return "app_get_text: \"handle\" is required";

    std::string text, error;
    bool truncated = false;
    if( !atui::platform::appQueryWindowText( handle, text, truncated, error ) )
        return "app_get_text: " + error;

    std::string out = "app_get_text: " + handle + " says ";
    // Quoted either way, and the empty case says which kind of empty it is:
    // the difference between "" and nothing at all is the whole of what a
    // model can do with this answer, so the shape has to survive the trip.
    out += text.empty() ? std::string( "(nothing)" )
                        : "\"" + text + "\"";
    if( truncated )
        out += " [cut at " + atui::core::toString(
                   (long)atui::platform::kMaxWindowText - 1 ) + " bytes]";
    return out;
}

std::string AppGetTextTool::callPreview( const std::string &argumentsJson ) const
{
    std::string handle;
    handleArg( argumentsJson, handle );   // same leniency as the call: see handleArg
    return std::string( "read the text of " ) + handle;
}

// ------------------------------------------------------------ set_text

const char *AppSetTextTool::name() const
{
    return "app_set_text";
}

const char *AppSetTextTool::description() const
{
    // Built from the seam's write clause, which is the mirror of the read's:
    // where a desktop can put text at a window it can take it back, and where
    // it can only reach the window's name this says so instead of describing
    // a door that does not exist there.
    static const std::string text =
        std::string( atui::platform::windowTextWriteClause(
                         atui::platform::windowTextReach() ) )
        + ATUI_SETTEXT_REFUSERS
        + " A call that succeeds means the door answered, not that the "
          "program shows the text: read it back, or look at the screen. "
          "This is the only text-replacement door there is: "
          ATUI_TYPING_NOTE ".";
    return text.c_str();
}

const char *AppSetTextTool::parametersSchema() const
{
    return "{\"type\":\"object\",\"properties\":{"
           "\"handle\":{\"type\":\"string\",\"description\":"
           "\"the window or control handle\"},"
           "\"text\":{\"type\":\"string\",\"description\":"
           "\"the new text\"}"
           "},\"required\":[\"handle\",\"text\"]}";
}

std::string AppSetTextTool::execute( const std::string &argumentsJson )
{
    if( !looksJsonObject( argumentsJson ) )
        return "app_set_text: arguments must be a JSON object";

    std::string handle, text;
    if( !handleArg( argumentsJson, handle ) )
        return "app_set_text: \"handle\" is required";
    if( !jsonStringArg( argumentsJson, "text", text ) )
        return "app_set_text: \"text\" is required";

    std::string error;
    if( !atui::platform::appSetWindowText( handle, text, error ) )
        return "app_set_text: " + error;
    // "text" on the desktops whose windows answer for their controls, "name"
    // on the one where only the name is on the wire: the line a model keeps
    // should not overstate what was written.
    return std::string( "app_set_text: " ) + atui::platform::appTextNoun()
           + " set on " + handle;
}

std::string AppSetTextTool::approvalSummary( const std::string &argumentsJson ) const
{
    std::string handle;
    handleArg( argumentsJson, handle );   // same leniency as the call: see handleArg
    return std::string( "set text of " ) + handle;
}

std::string AppSetTextTool::callPreview( const std::string &argumentsJson ) const
{
    return approvalSummary( argumentsJson );
}

PermissionSubject AppSetTextTool::permissionSubject(
    const std::string &argumentsJson ) const
{
    return windowActSubject( argumentsJson );
}

// ------------------------------------------------------------ send_msg

const char *AppSendMsgTool::name() const
{
    return "app_send_msg";
}

const char *AppSendMsgTool::description() const
{
    return "Expert door: post one message with value-only parameters "
           "(each \"0x..\" hex or decimal) to a window. For messages an "
           "app was written to answer -- its own commands, WM_CLOSE "
           "shapes, dialogs' conventions. WARNING, measured on live "
           "targets: WM_CHAR, WM_KEYUP and control messages that carry "
           "pointers can wedge or kill the target -- do not post them. "
           "If a normal tool covers the act, use the normal tool.";
}

const char *AppSendMsgTool::parametersSchema() const
{
    return "{\"type\":\"object\",\"properties\":{"
           "\"handle\":{\"type\":\"string\",\"description\":"
           "\"target window handle\"},"
           "\"message\":{\"type\":\"string\",\"description\":"
           "\"message number, 0x hex or decimal\"},"
           "\"wparam\":{\"type\":\"string\",\"description\":"
           "\"first value parameter (default 0)\"},"
           "\"lparam\":{\"type\":\"string\",\"description\":"
           "\"second value parameter (default 0)\"}"
           "},\"required\":[\"handle\",\"message\"]}";
}

std::string AppSendMsgTool::execute( const std::string &argumentsJson )
{
    if( !looksJsonObject( argumentsJson ) )
        return "app_send_msg: arguments must be a JSON object";

    std::string handle, msgText;
    if( !handleArg( argumentsJson, handle ) )
        return "app_send_msg: \"handle\" is required";
    if( !jsonArgText( argumentsJson, "message", msgText ) )
        return "app_send_msg: \"message\" is required (0x hex or decimal)";

    unsigned long msg = 0;
    if( !atui::platform::parseMessageWord( msgText, msg ) )
        return "app_send_msg: \"message\" is not a number";

    // Both parameters take either spelling of a number, and they stay declared as
    // strings because a hex form exists for them.  Refusing 0 for arriving without
    // quotes is not a promise anybody wants to keep, and it is not this tool's.
    unsigned long mp1 = 0, mp2 = 0;
    std::string word;
    if( jsonArgText( argumentsJson, "wparam", word )
        && !atui::platform::parseMessageWord( word, mp1 ) )
        return "app_send_msg: \"wparam\" is not a number";
    if( jsonArgText( argumentsJson, "lparam", word )
        && !atui::platform::parseMessageWord( word, mp2 ) )
        return "app_send_msg: \"lparam\" is not a number";

    std::string error;
    if( !atui::platform::appPostMessage( handle, msg, mp1, mp2, error ) )
        return "app_send_msg: " + error;
    return "app_send_msg: message posted to " + handle
           + " (verify with the screenshot tool)";
}

std::string AppSendMsgTool::approvalSummary( const std::string &argumentsJson ) const
{
    // Read with the same leniency the call itself uses: a prompt that prints
    // "post message  to " because the numbers arrived unquoted is a prompt
    // telling a person nothing about what they are agreeing to.
    std::string handle, msgText;
    jsonArgText( argumentsJson, "handle", handle );
    jsonArgText( argumentsJson, "message", msgText );
    return std::string( "post message " ) + msgText + " to " + handle;
}

std::string AppSendMsgTool::callPreview( const std::string &argumentsJson ) const
{
    return approvalSummary( argumentsJson );
}

PermissionSubject AppSendMsgTool::permissionSubject(
    const std::string &argumentsJson ) const
{
    return windowActSubject( argumentsJson );
}

AppCloseTool g_appCloseTool;
AppClickTool g_appClickTool;
AppGetTextTool g_appGetTextTool;
AppSetTextTool g_appSetTextTool;
AppSendMsgTool g_appSendMsgTool;

} // namespace atui::tools
} // namespace atui
