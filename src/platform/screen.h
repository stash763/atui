// The desktop seam: what this machine can show and what runs on it.
//
// Two capabilities, asked for and answered as strings and plain structs
// because both cross a boundary that way already: a model's tool call comes
// in as JSON and its result leaves as text. captureAvailable()/
// windowsAvailable() decide which tools get registered at all -- a model
// that cannot see the screen should never be told it can -- and the
// backends (screen_x11.cpp, screen_mac.cpp, screen_os2.cpp, and
// screen_none.cpp as the answer for platforms with no graphical session)
// are each compiled away to nothing where they do not apply.
//
// Window identities are opaque strings: X11 answers with hex window ids,
// OS/2 will answer with hex HWNDs, and nothing above this header should
// care, because the only contract is round-trip -- list them, hand one
// back, get that window.
//
// C++98, standard library only.
#ifndef ATUI_PLATFORM_SCREEN_H
#define ATUI_PLATFORM_SCREEN_H

#include <string>
#include <vector>

namespace atui {
namespace platform {

struct WindowInfo {
    std::string handle;    // opaque id ("0x1a00003" on X11)
    std::string title;     // as the window names itself, raw encoding
    std::string cls;       // resource class (WM_CLASS), empty when none
    int x, y, w, h;        // screen pixels, top-left origin
    bool active;           // what the desktop considers focused
    bool iconic;           // minimized: it exists, nothing of it shows
    std::vector<WindowInfo> children;  // one level, when asked for

    WindowInfo() : x( 0 ), y( 0 ), w( 0 ), h( 0 ),
                   active( false ), iconic( false ) {}
};

struct CaptureResult {
    bool ok;
    std::string error;     // why not, when ok == false
    std::string path;      // the file written, when ok == true
    int width, height;     // pixels, when ok == true

    CaptureResult() : ok( false ), width( 0 ), height( 0 ) {}
};

// Whether pixels can be grabbed here at all: an X connection can be opened,
// the platform helper exists. A yes here is an invitation to try, not a
// promise -- the capture functions still answer with errors.
bool captureAvailable();

// Whether windows can be listed. Same rules as captureAvailable().
bool windowsAvailable();

// Whether this seam can tell which window the desktop is handing the keyboard
// to, and which windows are minimized.  It is a separate question from
// windowsAvailable() because a desktop can name its windows and still not say
// which one is active: PM's global focus query is Warp 4, and this port's floor
// is lower, so screen_os2.cpp leaves both flags false for every window it lists.
// The answer belongs to the seam rather than to the tool's imagination, because
// `windows` prints those two flags in its own description, and promising ACTIVE
// on a build where no window can ever have one teaches a model that nothing is
// focused.
bool windowStateKnown();

// What one of the two captures is made of.  The two answers are equally honest
// and they are not interchangeable:
//
//   * kCaptureIsWindowOwnPixels reads the window itself (X11's XGetImage on the
//     window), so a window buried behind others comes back whole.  Measured
//     against XQuartz, where reading the root at the window's rectangle instead
//     answers black.
//   * kCaptureIsScreenUnderWindow grabs the framebuffer over the window's
//     rectangle (Windows' BitBlt from the screen DC, OS/2's GpiBitBlt from
//     HWND_DESKTOP), so whatever is drawn on top is in the picture and a covered
//     window is not recovered from under it.  The window's own route on Windows
//     is PrintWindow, which this code does not call.
//
// A tool description that does not know which of these it is offering has a fifty
// percent chance of lying, and the model cannot tell which half it got.
enum WindowCaptureKind {
    kCaptureIsScreenUnderWindow = 0,
    kCaptureIsWindowOwnPixels   = 1
};

WindowCaptureKind windowCaptureKind();

// Grabs to `path` (".bmp" appended when the name has no extension).
// captureWindow takes the handle string from a WindowInfo; what it gives back is
// what windowCaptureKind() says it is.  Both kinds clamp to what shows: a
// minimized or off-screen window is refused with a reason rather than answered
// with a blank file.
CaptureResult captureScreen( const std::string &path );
CaptureResult captureWindow( const std::string &handle,
                             const std::string &path );

// How much of a listing a backend returns: a listing that grows with the desktop
// is an answer that can take a minute and a megabyte, and the tool's job is to
// tell a model what is on the screen rather than to audit a window manager.  A
// backend that stops returns *fewer than or exactly* this many entries, and says
// it stopped via listWindows' cut flag; the caps live here because the number is
// a promise the listing tools describe, and a promise duplicated in four files is
// a promise that drifts apart from itself.
const int kMaxListedWindows  = 64;   // top-level entries
const int kMaxListedChildren = 32;   // per window, when children=true

// Top-level windows, in stacking-unrelated order backends find natural.
// `children` fills the one child level: asking once is much cheaper than asking
// twice, so the choice belongs to the caller.  `cutOff`, when given, is set true
// when the desktop had more in it than the cap let through -- which is the only
// way anyone downstream can know that a window absent from the list is not a
// window that is not running.  Backends that enumerate everything set it false.
bool listWindows( std::vector<WindowInfo> &out, bool children,
                  bool *cutOff = 0 );

// --- Pure parts, shared by the tools and testable without a desktop. ---

// The line a listing owes its reader when it stopped short of the whole desktop,
// or an empty string when nothing was left out.  It exists for one case: a model
// that reads a window list, does not find the window it wants, and concludes the
// program is not running.  With a cap in the middle of the seam that conclusion
// is wrong, and a silently short list is what teaches the model to draw it.
std::string listingShortfallNote( bool cutOff );

// The two clauses a tool's description is built out of, as functions of the
// seam's answers rather than as sentences, for the reason killClause() in
// tools/run_command_tool.h states: the targets where an answer is false ship no
// self-test suite, and a clause chosen at run time is a clause the one target
// with tests can assert both ways.  `windows` used to promise ACTIVE and iconic
// markers on OS/2 PM, where no window can ever carry one; `screenshot` used to
// promise a covered window's contents on Windows and OS/2, where the capture is
// the screen underneath it.
const char *windowStateClause( bool stateKnown );
const char *windowCaptureClause( WindowCaptureKind kind );

// The windows listing as the model sees it: one line per window, children
// indented. Titles are folded for the transcript here, where they become
// text a seven-bit screen will show.
std::string formatWindows( const std::vector<WindowInfo> &list );

// Finds windows by query: an exact handle first, else a case-insensitive
// substring of the title, else of the class. Empty query matches nothing:
// the callers list explicitly, they do not guess. Top-level windows only
// -- children ride along in the listing but are not searchable, which
// keeps "what did the user point at" a question with one answerable
// meaning.
void findWindows( const std::vector<WindowInfo> &list,
                  const std::string &query,
                  std::vector< const WindowInfo * > &out );

// The same search, one level deeper: top levels first, and their children
// only if nothing at the top matched.  `parents` is parallel to `out` and
// says which window each child belongs to (it may be null when the caller
// does not care).
//
// This exists because a window manager that reparents hides a program's own
// identity one level down: measured with marco on 2026-12-17, xclock's
// top-level line is an unnamed, unclassed frame and the "xclock"/XClock name
// is on its child, so a top-level-only search cannot find the program that is
// sitting there running.  XToolkit is not exotic -- any client whose toolkit
// makes a shell window lands in the same shape -- and on the other backends
// this reaches controls, which is what a named button means over there.
//
// It is a separate function rather than a flag on the one above because the
// default has to stay the narrow search: "which window did they mean" is a
// question with one answerable meaning at the top level, and a search that
// quietly widens is how the wrong window gets a close sent to it.
void findWindowsDeep( const std::vector<WindowInfo> &list,
                      const std::string &query,
                      std::vector< const WindowInfo * > &out,
                      std::vector< const WindowInfo * > *parents );

// "atui_shot_1.bmp" in the working directory, bumping past existing files.
std::string defaultShotPath();

// A requested path with an image extension appended when it has none, so a
// model that said "path":"result" gets result.bmp and not a header-less
// mystery.
std::string ensureImagePath( const std::string &path );

} // namespace atui::platform
} // namespace atui

#endif // ATUI_PLATFORM_SCREEN_H
