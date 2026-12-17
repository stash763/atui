// Implementation of the window_wait tool. See window_wait_tool.h.
#include "tools/window_wait_tool.h"

#include "core/strutil.h"           // toString, for the numbers in the answer
#include "platform/appman.h"        // appSleepMs, between polls
#include "platform/screen.h"
#include "tools/json_args.h"

#include <chrono>

namespace atui {
namespace tools {

namespace {

// The most this tool waits, and the most any other tool of atui's takes from a
// model without a person in the loop: `app_wait` caps a sleep here too, and one
// number for "how long may a tool hold the keyboard" is one number to remember.
// It is not a short wait either -- measured on this box, a launch that had not
// built its window in 15 s had not failed, it was starting something else.
const long kDefaultWaitMs = 5000;
const long kMaxWaitMs     = 15000;

// How often to look. Reading the list costs a round of system calls -- on Windows
// an EnumWindows plus a GetWindowText per window, and this polls with a cap of
// kMaxListedWindows in front of it -- so a tenth of a second is comfortably
// faster than a human notices a window arriving and slow enough that waiting for
// the full timeout does not spin a 386.
const int kPollMs = 200;

} // anonymous namespace

long windowWaitTimeoutMs( long requested )
{
    if( requested <= 0 ) return kDefaultWaitMs;
    return requested > kMaxWaitMs ? kMaxWaitMs : requested;
}

WindowWaitOutcome windowWaitStep( int matches, bool expectAppear, bool timeLeft )
{
    const bool matched = ( matches > 0 );
    if( matched == expectAppear )
        return expectAppear ? kWindowWaitAppeared : kWindowWaitVanished;
    return timeLeft ? kWindowWaitRetry : kWindowWaitTimeout;
}

std::string windowWaitResult( WindowWaitOutcome outcome,
                              const std::string &query,
                              bool expectAppear,
                              const std::string &handle,
                              int matches,
                              int listed,
                              long waitedMs,
                              bool cutOff )
{
    const std::string quoted = query.empty()
        ? std::string( "(nothing named)" )
        : "'" + query + "'";
    const std::string waited = atui::core::toString( waitedMs ) + " ms";
    // How much the last poll saw. The number is the difference between "no window
    // in the desktop matches" and "nothing on this machine is open", and a wait
    // that ends without it leaves the model to decide which it was.
    const std::string saw = "the listing held " + atui::core::toString( (long)listed )
                          + " window(s)";

    switch( outcome )
    {
    case kWindowWaitAppeared:
    {
        std::string out = "window_wait: " + quoted + " is open: " + handle
                        + " (after " + waited + ")";
        if( matches > 1 )
        {
            out += "; " + atui::core::toString( (long)matches )
                 + " windows match, this one first -- the windows tool lists them";
        }
        out += "\n";
        return out;
    }

    case kWindowWaitVanished:
        // "gone" is not on the list of words this answer uses. A wait for an
        // absence cannot tell a window that closed from a window that was never
        // open, and the way to be useful about that is to say it in the answer
        // rather than to let the reading of it be a guess.
        return "window_wait: no window matches " + quoted + " after " + waited
             + "; " + saw + " -- it is gone, or it was never open\n";

    case kWindowWaitTimeout:
        if( expectAppear )
        {
            // The shortfall note belongs here above all: a window the cap left out
            // of the listing is indistinguishable, from in here, from a window
            // that never appeared.
            return "window_wait: no window matches " + quoted + " after "
                 + waited + "; " + saw + "\n"
                 + atui::platform::listingShortfallNote( cutOff );
        }
        return "window_wait: " + quoted + " still matches "
             + atui::core::toString( (long)matches ) + " window(s), " + handle
             + " first, after " + waited + " -- it did not close\n";

    case kWindowWaitRetry:
        break;
    }

    // A poll that has to wait again has nothing to say, and saying so would put a
    // result in front of a model for a call that has not finished. The loop never
    // prints this; it is here so that a caller that asks gets an answer rather
    // than an empty string.
    return std::string();
}

const char *WindowWaitTool::name() const
{
    return "window_wait";
}

const char *WindowWaitTool::description() const
{
    static const std::string text =
        std::string( "Wait until a window matching a query appears, or until it "
                     "is gone, and return when one of those is true rather than "
                     "after a guess at how long to sleep. Pass the same query the "
                     "windows tool takes -- a handle, or text matched "
                     "case-insensitively against titles then classes, top-level "
                     "windows only unless children=true -- and "
                     "expect=\"appear\" (the default) or "
                     "\"disappear\". timeout_ms defaults to 5000 and is capped at "
                     "15000. Use this wherever the next step depends on a window: "
                     "after launching a program, to see its window rather than an "
                     "empty desktop; after asking a window to close, to confirm the "
                     "close took. Two "
                     "limits worth knowing: an absence cannot be told from a "
                     "window that was never open, so look first when what matters "
                     "is that it closed; and the listing this polls is capped, so "
                     "a timeout says how many windows it was looking through. "
                     "When a launch sits out its whole deadline on a desktop that "
                     "works, pass children=true: a window manager that reparents "
                     "can leave the frame unnamed while the program's own name "
                     "sits on its child, and any toolkit that makes a shell "
                     "window does exactly that." );
    return text.c_str();
}

const char *WindowWaitTool::parametersSchema() const
{
    return "{\"type\":\"object\",\"properties\":{"
           "\"window\":{\"type\":\"string\",\"description\":"
           "\"handle or title text to wait for, matched as the windows tool matches\"},"
           "\"expect\":{\"type\":\"string\",\"description\":"
           "\"appear (default) or disappear\"},"
           "\"children\":{\"type\":\"boolean\",\"description\":"
           "\"search inside listed windows too: for programs whose name is on a "
           "child of the frame that gets listed\"},"
           "\"timeout_ms\":{\"type\":\"integer\",\"description\":"
           "\"how long to wait, default 5000, capped at 15000\"}"
           "},\"required\":[\"window\"]}";
}

std::string WindowWaitTool::execute( const std::string &argumentsJson )
{
    if( !looksJsonObject( argumentsJson ) )
        return "window_wait: arguments must be a JSON object";

    if( !atui::platform::windowsAvailable() )
        return "window_wait: window listing is not available on this platform";

    std::string query;
    if( !jsonStringArg( argumentsJson, "window", query ) || query.empty() )
        return "window_wait: \"window\" is required (a handle or title text; "
               "the windows tool lists them)";

    std::string expect;
    jsonStringArg( argumentsJson, "expect", expect );
    bool expectAppear = true;
    if( expect.empty() || expect == "appear" || expect == "appeared" )
        expectAppear = true;
    else if( expect == "disappear" || expect == "disappeared" || expect == "gone" )
        expectAppear = false;
    else
        return "window_wait: \"expect\" must be \"appear\" or \"disappear\"";

    // Read the way every number-shaped argument in this tree is read, because a
    // model writes {"timeout_ms":8000} and a schema that only takes the quoted
    // form answers "not a number" to a call that supplied the number.
    long requested = 0;
    std::string word;
    if( jsonArgText( argumentsJson, "timeout_ms", word ) )
    {
        unsigned long parsed = 0;
        if( !atui::platform::parseMessageWord( word, parsed ) )
            return "window_wait: \"timeout_ms\" is not a number";
        requested = (long) parsed;
    }
    const long timeoutMs = windowWaitTimeoutMs( requested );

    // Whether to look one level down.  Off by default, like the listing: the
    // narrow search is the one where "which window" has one answer, and asking
    // for the deep one is cheap once a program's name turns out to live on a
    // child of its frame.
    bool children = false;
    jsonBoolArg( argumentsJson, "children", children );

    const std::chrono::steady_clock::time_point start    =
        std::chrono::steady_clock::now();
    const std::chrono::steady_clock::time_point deadline =
        start + std::chrono::milliseconds( timeoutMs );

    std::vector< atui::platform::WindowInfo > list;
    for( ;; )
    {
        // core::clearAll rather than vector::clear: measured by the sweep, one of
        // the libraries this tree meets has no clear() on a vector at all, and the
        // helper is what every other empty-a-container site in this program uses.
        atui::core::clearAll( list );
        bool cutOff = false;
        if( !atui::platform::listWindows( list, children, &cutOff ) )
        {
            // Not retried. A seam that cannot read the list at all is not a window
            // that has not appeared yet, and sitting on the difference for fifteen
            // seconds would report the wrong thing in the wrong words.
            return "window_wait: could not read the window list";
        }

        std::vector< const atui::platform::WindowInfo * > found;
        std::vector< const atui::platform::WindowInfo * > parents;
        if( children )
            atui::platform::findWindowsDeep( list, query, found, &parents );
        else
            atui::platform::findWindows( list, query, found );

        std::string handle;
        if( !found.empty() )
        {
            handle = found[ 0 ]->handle;
            // Named where it was found.  Under a reparenting window manager the
            // window that carries a program's name is usually a child of the
            // frame that gets listed, so an answer that gives the handle and
            // nothing else leaves the model to work out which program it just
            // waited for.
            if( children && !parents.empty() && parents[ 0 ] )
                handle += " (child of " + parents[ 0 ]->handle + ")";
        }

        const bool timeLeft = std::chrono::steady_clock::now() < deadline;
        const WindowWaitOutcome outcome =
            windowWaitStep( (int)found.size(), expectAppear, timeLeft );
        if( outcome != kWindowWaitRetry )
        {
            const atui::core::Int64 waited =
                std::chrono::duration_cast< std::chrono::milliseconds >(
                    std::chrono::steady_clock::now() - start ).count();
            return windowWaitResult( outcome, query, expectAppear, handle,
                                     (int)found.size(), (int)list.size(),
                                     (long)waited, cutOff );
        }

        atui::platform::appSleepMs( kPollMs );
    }
}

WindowWaitTool g_windowWaitTool;

} // namespace atui::tools
} // namespace atui
