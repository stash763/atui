// window_wait: wait for a window to appear or disappear, with a deadline.
//
// The other half of reading the desktop. `windows` answers what is on the screen
// now, and almost everything worth knowing about a GUI is about a moment a second
// later: the window a launched program is still building, the one a close was
// supposed to take away. Until this tool existed the only way to wait was
// `app_wait` -- a blind sleep, which either wastes the time or loses the race, and
// a model that loses it starts inventing windows to explain the empty desktop it
// photographed.
//
// Read-only, and asks nothing: it polls the same listing `windows` answers with,
// changes nothing, and gives up on a deadline it states. The deadline is what
// keeps it off the "needs a person" list -- a wait that can only end one way is
// not a question.
//
// It does block while it waits, and on the targets with no thread that means the
// screen stops redrawing for the length of the wait: the same trade `run_command`
// and `app_wait` make, bounded by the same ceiling, and documented in the tool's
// own text so the model is not surprised by it either.
//
// C++98.
#ifndef ATUI_TOOLS_WINDOW_WAIT_TOOL_H
#define ATUI_TOOLS_WINDOW_WAIT_TOOL_H

#include <string>

#include "tools/tool.h"

namespace atui {
namespace tools {

// What one poll decided.
enum WindowWaitOutcome {
    kWindowWaitAppeared = 0,   // matched, and a match is what was wanted
    kWindowWaitVanished = 1,   // no match, and no match is what was wanted
    kWindowWaitRetry    = 2,   // not the answer yet, and time left
    kWindowWaitTimeout  = 3    // not the answer yet, and the deadline passed
};

// --- Pure parts, testable without a desktop. ---

// One poll's decision, from the two facts it has: whether anything matched, and
// whether there is time left. It takes no clock of its own so that the one target
// with a test suite can hold still and check all four corners of it -- the images
// this runs on ship none, and a decision buried in a loop is a decision nobody
// else ever sees.
WindowWaitOutcome windowWaitStep( int matches, bool expectAppear, bool timeLeft );

// What the model reads back. `listed` is how many windows the last poll saw and
// `cutOff` whether that listing stopped short of the whole desktop at the cap,
// both of which belong in the answer for one reason: "nothing matches" is a weaker
// statement about a list that is not the desktop, and a wait that reports a
// failure it cannot distinguish from "the window was never there" is a wait that
// teaches the model to guess.
std::string windowWaitResult( WindowWaitOutcome outcome,
                              const std::string &query,
                              bool expectAppear,
                              const std::string &handle,
                              int matches,
                              int listed,
                              long waitedMs,
                              bool cutOff );

// The timeout a call asked for, in the range this tool will wait: default when no
// number was given, capped at the ceiling `app_wait` has too, so one number is the
// most any tool takes from the model without a person.
long windowWaitTimeoutMs( long requested );

class WindowWaitTool : public Tool {
public:
    const char *name() const;
    const char *description() const;
    const char *parametersSchema() const;
    std::string execute( const std::string &argumentsJson );
};

// Shared instance used by registerDefaults().
extern WindowWaitTool g_windowWaitTool;

} // namespace atui::tools
} // namespace atui

#endif // ATUI_TOOLS_WINDOW_WAIT_TOOL_H
