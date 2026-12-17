// The hands seam: what this machine can do to other programs.
//
// The eyes (screen.h) read the desktop; this reads nothing and acts on
// it -- launch a program, close a window, press a button. Each
// capability is answered by the backends (appman_os2.cpp today,
// appman_none.cpp everywhere else, X11/XTEST some future day) and each
// gates its own tool at registration, because a model offered hands the
// machine does not have is worse than a model offered no hands.
//
// What lives here is bounded by measurement, and the measurements are
// unkind ones (TESTING.md keeps the journal):
//
//   * Hardware-level key injection is out -- the box lacks the tool
//     DLL that would provide it, and nothing else on OS/2 writes the
//     real input stream from user mode.
//   * Dispatching WM_CHAR to a foreign toolkit control is out: it
//     works, and intermittently kills the target inside its own MLE
//     code (instrumented: the pump dies inside WinDispatchMsg, no
//     crash report, the same bytes surviving minutes earlier). Only
//     the device path is legal input, and that path is not reachable.
//   * Pointer-carrying control messages are out: PM marshals pointers
//     for system messages only, so an off-process MLM_EXPORT asks a
//     foreign process to memcpy into an address from another world.
//
// What remains, proven safe on live targets: start sessions, post
// WM_CLOSE, post WM_COMMAND to owners, and WinSetWindowText on
// controls that accept it. Cooperative apps (the atui family) may
// later add a private door for text -- in-process insertion is the one
// path proven harmless.
//
// Handles are the same opaque strings the windows tool prints, so
// "which window" is one vocabulary.
//
// C++98, standard library only.
#ifndef ATUI_PLATFORM_APPMAN_H
#define ATUI_PLATFORM_APPMAN_H

#include <string>

namespace atui {
namespace platform {

// --- Capabilities. Each gates one tool at registration. ---

// Whether programs can be started here at all (OS/2: DosStartSession).
bool appLaunchAvailable();

// Whether windows can be acted on here (OS/2: a PM session answers
// WinPostMsg). A yes is an invitation to try; the calls still answer
// with errors.
bool appPostAvailable();

// Whether a button can be pressed here. Separately asked because there
// is a desktop where the rest of the hands exist and this one does not:
// X11 has no message-level press, and the device door (XTEST) writes to
// the pointer the person in front of the machine is using.
bool appClickAvailable();

// Whether the escape hatch -- one message, value-only parameters -- has
// a meaning here. X11 says no: its value-only door is a ClientMessage,
// and posting a WM_* number into one would be this tool's name over a
// different act.
bool appSendMsgAvailable();

// --- The acts. ---

// Starts `program` (an absolute path the caller checked exists). On
// success `how` says what the machine did -- foreground or background
// -- because on a machine whose sessions do not all own the display
// the difference is visible to the user and invisible to this call.
// On failure `error` carries the API's number, which is how the
// 457-from-a-background-anchor story got found the first time.
bool appLaunch( const std::string &program,
                std::string &how,
                unsigned long &pid,
                std::string &error );

// Posts WM_CLOSE at the window -- the polite door, and the one that
// lets the target save its work. `handle` is the opaque string form.
bool appCloseWindow( const std::string &handle, std::string &error );

// Presses a control's button for it: WM_COMMAND with the control's
// own id (QWS_ID) and a notification of 0x0100 (the value standard
// PM buttons announce as BN_CLICKED). Only controls that answer by
// command id do anything; this does nothing to windows that drive
// themselves by mouse messages.
bool appClickWindow( const std::string &handle, std::string &error );

// Replaces a window's text through the marshaled system door
// (WinSetWindowText). SPIN controls mostly refuse it; plain edits and
// titles accept it. Honest failure beats forged keys.
bool appSetWindowText( const std::string &handle,
                       const std::string &text,
                       std::string &error );

// The expert door: one posted message, value-only parameters. The
// description of the tool that wraps it carries the MLE landmine in
// writing; the machine will not stop this call from stepping on it.
bool appPostMessage( const std::string &handle,
                     unsigned long msg,
                     unsigned long mp1,
                     unsigned long mp2,
                     std::string &error );

// The most text a read returns, including the terminator the APIs ask
// for. Windows whose text is longer answer with the first part of it and
// the truncated flag set: cutting is a fact the caller has to be told,
// because "the title is 511 bytes" and "the title is longer than I was
// willing to carry" are different findings.
enum { kMaxWindowText = 512 };

// The name of the polite close request as this desktop calls it, in the
// words its own documentation uses: WM_CLOSE on Win32 and PM,
// WM_DELETE_WINDOW on X11.  The tools print this rather than one fixed
// name, because the name is the thing a reader would look up, and a
// Windows word in a Linux image sends them to the wrong manual.
const char *appCloseDoorName();

// What the text act's subject is called on this desktop, for the one line
// the tools print when they succeed: "text" where a window answers for its
// controls, "name" where the only text there is, is the window's own.
const char *appTextNoun();

// What a text act can reach on this desktop, which is not the same
// everywhere: the message doors carry a window's text wherever windows
// are sent messages, and on X11 nothing on the wire knows what a widget
// says.
enum WindowTextReach {
    kTextReachWindowsAndControls = 0,
    kTextReachWindowNamesOnly    = 1
};

WindowTextReach windowTextReach();

// ...and the clause the text acts build their description from, for the
// usual reason: a sentence that is true on one backend and false on
// another is a defect in the sentence, not in the backend.
const char *windowTextReachClause( WindowTextReach reach );

// The same for the write, because what a write can reach is the mirror of
// what a read can, and the door's name differs too.
const char *windowTextWriteClause( WindowTextReach reach );

// Reads a window's own text -- the title of a window, the label on a
// button, the contents of an edit control -- through the marshaled
// WM_GETTEXT door. Unlike the acts above this asks the target something
// and nothing it does is permanent, which is why the tool that wraps it
// asks nothing of a person.
//
// The cost of asking is that the target has to answer, and the two
// machines answer that differently: see appQueryTextBounded().
bool appQueryWindowText( const std::string &handle,
                         std::string &text,
                         bool &truncated,
                         std::string &error );

// Whether the text query above can be made to give up. Windows sends
// with a timeout; PM's WinQueryWindowText has none and inherits the
// wedge of a wedged window, exactly as appSetWindowText already does.
// The tool description is built from this answer rather than promising
// something true on one backend and false on the other.
bool appQueryTextBounded();

// The clause for the tool text, as a function and not a sentence in the
// tool: the same reason screen.h's windowStateClause exists.
const char *appQueryTextClause( bool bounded );

// Sleep, because acting and looking need breaths between them. The
// tools that watch for a window to appear would otherwise spin.
void appSleepMs( int ms );

// --- Pure parts, testable without a desktop. ---

// Parses a window handle string: "0x80000207" (the form the windows
// tool prints) or plain decimal. A handle of zero is not a window:
// rejected, like everything that is not a number.
bool parseWindowHandle( const std::string &text, unsigned long &out );

// Parses a message/parameter word for the escape-hatch tool: the same
// rules as parseWindowHandle except zero is allowed.
bool parseMessageWord( const std::string &text, unsigned long &out );

} // namespace atui::platform
} // namespace atui

#endif // ATUI_PLATFORM_APPMAN_H
