// Pure parts of the hands seam. See platform/appman.h.
//
// The parsers here are the whole reason the tools can trust their
// arguments: a handle the model invented must fail here rather than
// become WinPostMsg's problem, and every rule this file states is
// tested in the selftest -- no desktop, no PM, no excuses.
#include "platform/appman.h"

namespace atui {
namespace platform {

namespace {

// The shared grammar: optional surrounding spaces, an optional 0x
// prefix (hex digits only with it, decimal without), at least one
// digit, nothing else. `allowZero` tells whether "0" is a value:
// a window handle of zero is no window, a message number of zero is
// just a strange message.
bool parseNumber( const std::string &text, unsigned long &out,
                  bool allowZero )
{
    std::string s;
    for ( std::string::size_type i = 0; i != text.size(); ++i )
        if ( text[ i ] != ' ' && text[ i ] != '\t' )
            s += text[ i ];

    if ( s.empty() )
        return false;

    bool hex = false;
    std::string::size_type i = 0;
    if ( s.size() > 2 && s[ 0 ] == '0'
         && ( s[ 1 ] == 'x' || s[ 1 ] == 'X' ) )
    {
        hex = true;
        i = 2;
    }

    unsigned long v = 0;
    const unsigned long base = hex ? 16UL : 10UL;
    for ( ; i != s.size(); ++i )
    {
        const char c = s[ i ];
        unsigned long d = 0;
        if ( c >= '0' && c <= '9' )
            d = (unsigned long)( c - '0' );
        else if ( hex && c >= 'a' && c <= 'f' )
            d = (unsigned long)( c - 'a' ) + 10UL;
        else if ( hex && c >= 'A' && c <= 'F' )
            d = (unsigned long)( c - 'A' ) + 10UL;
        else
            return false;
        // Growth past 32 bits is refused, not wrapped: a truncated
        // handle would silently name somebody else's window.
        if ( v > ( 0xFFFFFFFFUL - d ) / base )
            return false;
        v = v * base + d;
    }

    if ( !allowZero && v == 0 )
        return false;
    out = v;
    return true;
}

} // anonymous namespace

bool parseWindowHandle( const std::string &text, unsigned long &out )
{
    return parseNumber( text, out, false );
}

bool parseMessageWord( const std::string &text, unsigned long &out )
{
    return parseNumber( text, out, true );
}

const char *appQueryTextClause( bool bounded )
{
    // Both arms have to say themselves. The bounded one is the promise
    // worth making; the unbounded one is the trap a model would otherwise
    // walk into -- a read that never returns looks like a tool that is
    // slow, and the chat turn dies with no explanation.
    return bounded
        ? "the wait is capped, so a busy or hung window is refused rather "
          "than waited on"
        : "the query has no timeout, so a window that is not taking messages "
          "holds this call too -- the same risk setting its text takes";
}

const char *windowTextReachClause( WindowTextReach reach )
{
    // Both arms have to say themselves, and the names-only arm has to say
    // what it cannot do: on X11 a window inside somebody else's program
    // answers with no text because there is no protocol for asking, and an
    // answer that reads like a refusal sends the model off to retry the
    // question in a different shape.  The door is named inside the clause
    // for the same reason: WM_GETTEXT is a Windows door, and a Linux image
    // that mentions it sends the reader to a manual with no answer in it.
    return reach == kTextReachWindowNamesOnly
        ? "the window's name: the title the window manager shows, read from "
          "the server's own record of the window rather than from the program "
          "that drew in it.  What a widget inside a program displays lives "
          "inside that program, and nothing on this desktop's wire asks for "
          "it, so a window with no name answers with none"
        : "whatever the window itself answers, asked through its own message "
          "door (WM_GETTEXT): its title, a control's label, the contents of "
          "an edit field, including controls inside another program";
}

const char *windowTextWriteClause( WindowTextReach reach )
{
    return reach == kTextReachWindowNamesOnly
        ? "Replace a window's name: this is the same text the listing reads, "
          "written through to the window manager (WM_NAME and _NET_WM_NAME), "
          "so the windows tool shows it and a person at the screen sees it in "
          "the title bar.  What is inside a control is not on this desktop's "
          "wire and cannot be written here"
        : "Replace a window's text through the system's marshaled WM_SETTEXT "
          "door: titles accept it, and plain edit controls usually do.";
}

} // namespace atui::platform
} // namespace atui
