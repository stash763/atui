// The parts of the desktop seam that hold no desktop: the text a window
// listing becomes, the way a query finds a window, and where a shot goes
// when nobody said. See screen.h.
#include "platform/screen.h"

#include "tui/ascii_fold.h"
#include "core/strutil.h"      // clearAll, eraseFrom, eraseAt: Borland has no clear()

#include <stddef.h>   // size_t, without leaning on <string> for it
#include <cstdio>
#include <cstring>

namespace atui {
namespace platform {

namespace {

// ASCII-lower, for matching a title the way a person types one.
std::string lowerAscii( const std::string &s )
{
    std::string out( s );
    for( size_t i = 0; i < out.size(); ++i )
    {
        if( out[ i ] >= 'A' && out[ i ] <= 'Z' )
            out[ i ] = (char)( out[ i ] - 'A' + 'a' );
    }
    return out;
}

bool endsWithBmp( const std::string &s )
{
    if( s.size() < 4 )
        return false;
    std::string tail = lowerAscii( s.substr( s.size() - 4 ) );
    return tail == ".bmp" || tail == ".png" || tail == ".jpg";
}

// The quote character, backslash-escaped: a title in the listing should
// survive being read back by a model as exactly one window name.
std::string quoted( const std::string &s )
{
    std::string out( "\"" );
    for( size_t i = 0; i < s.size(); ++i )
    {
        if( s[ i ] == '"' )
            out += "\\\"";
        else if( s[ i ] == '\n' || s[ i ] == '\r' )
            out += ' ';
        else
            out += s[ i ];
    }
    out += '"';
    return out;
}

void formatOne( const WindowInfo &win, const char *indent,
                std::string &out )
{
    char geom[ 64 ];
    std::snprintf( geom, sizeof geom, "%ix%i %ix%i",
                   win.x, win.y, win.w, win.h );

    out += indent;
    out += win.handle;
    out += ' ';
    out += geom;
    out += ' ';
    out += win.title.empty() ? "\"\"" : quoted( atui::tui::foldToAscii( win.title ) ).c_str();
    out += "  class:";
    out += win.cls.empty() ? "-" : atui::tui::foldToAscii( win.cls ).c_str();
    if( win.active )
        out += "  ACTIVE";
    if( win.iconic )
        out += "  iconic";
    out += '\n';
}

// One pushed result of the deep search, with its parent kept parallel.  A
// helper rather than two loops because the two vectors have to stay the same
// length or the answer lies about which window a child belongs to.
//
// It lives in this file's one anonymous namespace rather than a second one:
// measured by the sweep, Borland C++ answers a second `namespace {` in the
// same translation unit with "Multiple declaration for
// 'atui::platform::<unnamedNS>'" and then cannot see the helpers the rest of
// the file just called.
void pushFound( const WindowInfo *win, const WindowInfo *parent,
                std::vector< const WindowInfo * > &out,
                std::vector< const WindowInfo * > *parents )
{
    out.push_back( win );
    if( parents )
        parents->push_back( parent );
}

} // anonymous namespace

std::string formatWindows( const std::vector<WindowInfo> &list )
{
    std::string out;
    for( size_t i = 0; i < list.size(); ++i )
    {
        formatOne( list[ i ], "", out );
        for( size_t c = 0; c < list[ i ].children.size(); ++c )
            formatOne( list[ i ].children[ c ], "  ", out );
    }
    return out;
}

std::string listingShortfallNote( bool cutOff )
{
    if( !cutOff )
        return std::string();

    // Named with numbers on purpose.  "Truncated" tells a model something was
    // left out and leaves it guessing whether the window it wants is in the part
    // it cannot see; the cap tells it that everything past the sixty-fourth window
    // is out, which is a question it can then ask another way.
    return "\nThis listing stopped at its cap -- "
           + core::toString( (long)kMaxListedWindows ) + " windows, "
           + core::toString( (long)kMaxListedChildren )
           + " children of one window -- rather than at the end of the desktop, so "
             "a window missing here is not a window that is not open.\n";
}

const char *windowStateClause( bool stateKnown )
{
    // The false arm is the one that has to keep saying itself: a list of windows
    // with no marker on any of them reads as "none of these has the keyboard"
    // unless the answer says the desktop was never asked.
    return stateKnown
        ? "ACTIVE marks the focused window and iconic the minimized ones. "
        : "no ACTIVE or iconic marker, because this desktop does not tell a "
          "program which window has the keyboard -- a window missing those flags "
          "is not a window that is unfocused.";
}

const char *windowCaptureClause( WindowCaptureKind kind )
{
    return kind == kCaptureIsWindowOwnPixels
        ? "target=\"window\" with window=<handle or title text> asks that window "
          "for its own pixels, so it comes back whole even where another window "
          "covers it"
        : "target=\"window\" with window=<handle or title text> takes the "
          "rectangle that window occupies as the screen shows it, so whatever is "
          "drawn on top of it is in the picture and nothing of a window hidden "
          "behind another can be recovered from under it";
}

void findWindows( const std::vector<WindowInfo> &list,
                  const std::string &query,
                  std::vector< const WindowInfo * > &out )
{
    core::clearAll( out );
    if( query.empty() )
        return;

    // Handle first, exact (either spelling: 0x... and bare digits).
    for( size_t i = 0; i < list.size(); ++i )
    {
        if( list[ i ].handle == query )
        {
            out.push_back( &list[ i ] );
            return;
        }
    }

    const std::string q = lowerAscii( query );
    for( size_t i = 0; i < list.size(); ++i )
    {
        if( !list[ i ].title.empty()
            && lowerAscii( list[ i ].title ).find( q ) != std::string::npos )
            out.push_back( &list[ i ] );
    }
    if( !out.empty() )
        return;

    for( size_t i = 0; i < list.size(); ++i )
    {
        if( !list[ i ].cls.empty()
            && lowerAscii( list[ i ].cls ).find( q ) != std::string::npos )
            out.push_back( &list[ i ] );
    }
}

void findWindowsDeep( const std::vector<WindowInfo> &list,
                      const std::string &query,
                      std::vector< const WindowInfo * > &out,
                      std::vector< const WindowInfo * > *parents )
{
    findWindows( list, query, out );
    if( parents )
    {
        core::clearAll( *parents );
        // Kept parallel even when nothing was found below: a top-level match
        // has no parent, and "no parent" has to be a entry in the vector
        // rather than a shorter vector, or every caller has to know which
        // kind of empty it is looking at.
        for( size_t i = 0; i < out.size(); ++i )
            parents->push_back( 0 );
    }
    if( !out.empty() )
        return;
    if( query.empty() )
        return;

    // Nothing at the top.  One level down, same rules and the same order --
    // handle, then title, then class -- so the deep search is the narrow one
    // looking harder, not a different question.
    for( size_t i = 0; i < list.size(); ++i )
    {
        for( size_t j = 0; j < list[ i ].children.size(); ++j )
        {
            if( list[ i ].children[ j ].handle == query )
                pushFound( &list[ i ].children[ j ], &list[ i ], out, parents );
        }
        if( !out.empty() )
            return;
    }

    const std::string q = lowerAscii( query );
    for( int pass = 0; pass < 2; ++pass )
    {
        for( size_t i = 0; i < list.size(); ++i )
        {
            for( size_t j = 0; j < list[ i ].children.size(); ++j )
            {
                const WindowInfo &kid = list[ i ].children[ j ];
                // A copy rather than a const reference bound to a conditional:
                // these strings are short, and the reference form is the kind of
                // thing an older compiler reads as converting an int to a string.
                const std::string field = ( pass == 0 ) ? kid.title : kid.cls;
                if( !field.empty()
                    && lowerAscii( field ).find( q ) != std::string::npos )
                    pushFound( &kid, &list[ i ], out, parents );
            }
        }
        if( !out.empty() )
            return;
    }
}

std::string defaultShotPath()
{
    for( int n = 1; n <= 999; ++n )
    {
        char name[ 32 ];
        std::snprintf( name, sizeof name, "atui_shot_%d.bmp", n );
        if( std::FILE *probe = std::fopen( name, "rb" ) )
        {
            std::fclose( probe );
            continue;   // taken; try the next number
        }
        return std::string( name );
    }
    return std::string();  // nine hundred and ninety-nine shots deep: stop
}

// Give a requested path the extension it needs to be the file it will be.
std::string ensureImagePath( const std::string &path )
{
    if( path.empty() || endsWithBmp( path ) )
        return path;
    return path + ".bmp";
}

} // namespace atui::platform
} // namespace atui
