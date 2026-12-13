// Text shaping for showing a tool call in the UI.
//
// Model-produced argument strings can contain anything: newlines, tabs, control
// bytes, or megabytes of pasted text. Before a call is rendered in the
// transcript it goes through one of these, so a preview is safe to print and
// bounded in size. Header-only, C++14.
#ifndef ATUI_TOOLS_PREVIEW_H
#define ATUI_TOOLS_PREVIEW_H

#include "core/strutil.h"    // eraseFrom: Borland's string has no clear() and no erase( pos )

#include <cstddef>
#include <string>

namespace atui {
namespace tools {

// Cap for a call preview: long enough for a whole command, including a script
// written out over a dozen lines, and short enough that a model pasting a file
// into an argument cannot flood the transcript.  What is *drawn* is bounded
// separately -- the transcript keeps a collapsed record to `kToolRows` rows --
// so this number is only about not losing the text.
const std::size_t kMaxPreview = 4000;

// Cap for the approval box, which is a different shape of problem: it lays
// itself out around this text and has to leave room for "Allow this to run?"
// and the keystrokes, so a command that fills the screen would push the
// question off the box (the box clips its own body and says "..." at the cut).
// 500 bytes is about eight rows of a 64-column box, which is what the box has
// once the tool's name, the reason it is asking and the question are laid out.
const std::size_t kMaxApprovalPreview = 500;

// A cap taken by byte count can land in the middle of a UTF-8 character and
// leave half of it on the screen as junk -- or, when it lands after the lead
// byte, leave a character that swallows whatever comes next.  If the end of
// `out` is the beginning of a sequence that did not fit, drop it: the preview
// ends on a whole character.
inline void dropPartialTail( std::string &out )
{
    const std::size_t n = out.size();
    if( n == 0 ) return;
    // The bytes of the last sequence that are here: the run of continuation
    // bytes (10xxxxxx), and the byte in front of them, which is either the lead
    // byte they belong to or nothing of the sort.
    std::size_t cont = 0;
    while( cont + 1 < n && ( (unsigned char) out[ n - 1 - cont ] & 0xC0 ) == 0x80 )
        ++cont;
    const unsigned char lead = (unsigned char) out[ n - 1 - cont ];
    std::size_t want = 0;
    if( ( lead & 0x80 ) == 0 )              return;   // ASCII: whole by definition
    else if( ( lead & 0xE0 ) == 0xC0 )      want = 2;
    else if( ( lead & 0xF0 ) == 0xE0 )      want = 3;
    else if( ( lead & 0xF8 ) == 0xF0 )      want = 4;
    else                                    return;   // a stray tail: not ours to fix
    if( cont + 1 < want )
        core::eraseFrom( out, n - cont - 1 );
}

// `s` collapsed onto one line: line breaks and tabs become spaces, other control
// bytes become '?'. At most `max` bytes are kept, with "..." when anything was
// dropped. Used where a single line is available (dialog summaries).
inline std::string oneLineClip( const std::string &s, std::size_t max )
{
    std::string out;
    for( std::size_t i = 0; i < s.size() && out.size() < max; ++i )
    {
        char c = s[i];
        if( c == '\n' || c == '\r' || c == '\t' ) out += ' ';
        else if( (unsigned char) c < 32 )         out += '?';
        else                                      out += c;
    }
    if( s.size() > max )
    {
        // The dots go on last: the tail check looks at what the cut left, and a
        // '.' would hide a half character underneath them.
        dropPartialTail( out );
        out += "...";
    }
    return out;
}

// `s` kept as printed text, line for line: CR is dropped, tabs become spaces and
// other control bytes become '?'. Capped at `max` bytes. Used for command
// previews, where the line breaks of a multi-line command are the point.
inline std::string previewClip( const std::string &s, std::size_t max )
{
    std::string out;
    for( std::size_t i = 0; i < s.size() && out.size() < max; ++i )
    {
        char c = s[i];
        if( c == '\r' )                                continue;
        if( c == '\t' )                                out += ' ';
        else if( c == '\n' || (unsigned char) c >= 32 ) out += c;
        else                                            out += '?';
    }
    if( s.size() > max )
    {
        dropPartialTail( out );         // before the dots, as in oneLineClip()
        out += "...";
    }
    while( !out.empty() && ( out[out.size() - 1] == ' '
           || out[out.size() - 1] == '\n' ) )
        core::eraseFrom( out, out.size() - 1 );
    return out;
}

} // namespace atui::tools
} // namespace atui

#endif // ATUI_TOOLS_PREVIEW_H
