// Definitions for the minimal JSON + SSE helpers.
#include "json_extract.h"

#include "core/jsonstr.h"     // decodeJsonString: the one string decoder

#include <cstddef>
#include <cstdio>             // std::fprintf, std::fflush: this file names std::
#include <cstdlib>            // std::strtol, std::getenv
#include <cstring>
#include <stdio.h>            // stderr, for the ATUI_HTTP_DEBUG note below

#include <utf8.h>             // utfcpp (submodule, our fork): the UTF-8 floor, and why

namespace atui {
namespace net {

namespace {

inline bool isWs( char c )
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

// Advance past whitespace within [i, end).
void skipWs( const std::string &s, size_t &i, size_t end )
{
    while( i < end && isWs( s[i] ) ) ++i;
}

// Decode a JSON string literal whose opening '"' is at s[i]; advances i past
// the closing quote and returns the decoded value. Bounded by end.
//
// The decoding itself lives in core/ (see core/jsonstr.h) because this and the
// tool-argument reader were two copies of the same scanner, and copies drift:
// this one had no `\u` at all, so a reply containing `caf\u00e9` arrived as the
// eleven characters `cafu00e9` on every platform.  What stays here is the
// tolerance -- a reply with a broken escape in it is still worth showing, so the
// "was it well formed" answer is dropped along with the bound.
std::string decodeString( const std::string &s, size_t &i, size_t end )
{
    std::string out;
    core::decodeJsonString( s, i, end, out );
    return out;
}

// Given s[i] == '{', return the index of the matching '}' (string-aware),
// or npos.
size_t matchBrace( const std::string &s, size_t i, size_t end )
{
    if( i >= end || s[i] != '{' ) return std::string::npos;
    int depth = 0;
    while( i < end )
    {
        char c = s[i];
        if( c == '"' )
        {
            ++i;
            while( i < end && s[i] != '"' )
            {
                if( s[i] == '\\' ) ++i;
                ++i;
            }
            if( i >= end ) return std::string::npos;
            ++i; // past closing quote
            continue;
        }
        if( c == '{' ) ++depth;
        else if( c == '}' ) { --depth; if( depth == 0 ) return i; }
        ++i;
    }
    return std::string::npos;
}

// Scan for a member named `key` (no quotes) whose string-token boundary is
// respected; if found, return the index just after the ':' (value start),
// else npos.
size_t valuePosForKey( const std::string &s, size_t i, size_t end,
                       const char *key )
{
    size_t klen = std::strlen( key );
    while( i < end )
    {
        if( s[i] == '"' )
        {
            size_t start = i + 1;
            size_t j = start;
            while( j < end && s[j] != '"' )
            {
                if( s[j] == '\\' ) ++j;
                ++j;
            }
            if( j < end && s[j] == '"' )
            {
                if( (size_t)( j - start ) == klen &&
                    std::strncmp( s.c_str() + start, key, klen ) == 0 )
                {
                    size_t k = j + 1;
                    skipWs( s, k, end );
                    if( k < end && s[k] == ':' ) return k + 1;
                }
                i = j + 1;
            }
            else
            {
                i = j;
            }
        }
        else
        {
            ++i;
        }
    }
    return std::string::npos;
}

bool readStr( const std::string &s, size_t rangeStart, size_t rangeEnd,
              const char *key, std::string &out )
{
    size_t vp = valuePosForKey( s, rangeStart, rangeEnd, key );
    if( vp == std::string::npos ) return false;
    skipWs( s, vp, rangeEnd );
    if( vp >= rangeEnd || s[vp] != '"' ) return false;
    out = decodeString( s, vp, rangeEnd );
    return true;
}

bool readInt( const std::string &s, size_t rangeStart, size_t rangeEnd,
              const char *key, int &out )
{
    size_t vp = valuePosForKey( s, rangeStart, rangeEnd, key );
    if( vp == std::string::npos ) return false;
    skipWs( s, vp, rangeEnd );
    if( vp >= rangeEnd ) return false;
    const char *b = s.c_str() + vp;
    const char *limit = s.c_str() + rangeEnd;
    char *e = 0;
    long v = std::strtol( b, &e, 10 );
    if( e == b || e > limit ) return false;
    out = (int) v;
    return true;
}

// Within the "delta" object of a streaming chunk, return the value of `key`
// when it is a JSON string, else "". Bounded to the delta object so sibling
// fields (e.g. a top-level "content") are never mistaken for it.
std::string deltaStr( const std::string &json, const char *key )
{
    size_t dpos = json.find( "\"delta\"" );
    if( dpos == std::string::npos ) return std::string();
    size_t ds = json.find( '{', dpos );
    if( ds == std::string::npos ) return std::string();
    size_t de = matchBrace( json, ds, json.size() );
    if( de == std::string::npos ) return std::string();

    size_t vp = valuePosForKey( json, ds, de, key );
    if( vp == std::string::npos ) return std::string();
    skipWs( json, vp, de );
    if( vp >= de || json[vp] != '"' ) return std::string(); // null/absent
    return decodeString( json, vp, de );
}

// ---------------------------------------------------------------------------
// The UTF-8 floor.
//
// This exists because of a measurement, not a theory.  A request body carrying one
// ill-formed UTF-8 sequence in one string is answered by a real llama.cpp endpoint
// with
//
//     500 {"message":"[json.exception.parse_error.101] Parse error at line 1 column
//          62: invalid string: ill-formed UTF-8 byte; last read:
//          '\"Meeting notes for the caf\xe9.'"}
//
// -- the entire request refused over three bytes in one string of it, and every
// layer above then reporting a server error, which is true and useless: what
// happened is that this program encoded something JSON cannot hold.  RFC 8259 8.1
// leaves a JSON text no encoding but UTF-8, UTF-16 or UTF-32 and gives no escape
// hatch for a byte sequence that is none of them, so a program whose strings can
// arrive from a CP850 terminal, a DOS tool's output or a truncated read has to
// settle that question before the encoder, not after the server.
//
// It settles it to U+FFFD, REPLACEMENT CHARACTER: what UTF-8 reserves for a
// sequence that is not well formed, what JSON allows, and what utfcpp's repair
// emits -- one per ill-formed sequence, valid sequences untouched, including a
// U+FFFD that arrived legitimately, which passes through as itself.
//
// jsonEscape() below is the choke point this is worth doing at: every string in
// every request body is escaped by it (oai_body.cpp builds the bodies and escapes
// nothing itself), and the bytes it can rewrite are all ASCII, so a string that
// leaves this function is well-formed UTF-8 whatever produced it.  See also the
// comment in the control-character case below: 0x1B is the sibling bug, same
// encoder, same shape of failure, caught in 0bbfc57.
//
// The helpers live in this file's one anonymous namespace rather than in a second
// one of their own, because Borland 5.02 answers "Multiple declaration for
// 'atui::net::<unnamedNS>'" for a second unnamed namespace in the same enclosing
// one -- which C++98 permits and no other compiler here objects to, and which is
// why the rest of src/ has exactly one per file (measured: this file was the only
// one in the tree with two, and it was this change that put the second there).

// What utf8::replace_invalid writes through: an output iterator that appends one
// byte to a std::string.
//
// Written out instead of using std::back_insert_iterator for two reasons.  Borland
// cannot compile that iterator over std::string at all -- its basic_string has no
// push_back, and its <iterator> fails inside itself when the instantiation is
// attempted -- and where a library offers two shapes, atui uses the one that exists
// on every target, so the repair is one code path in the program rather than one
// per toolchain.  That it costs nothing in behaviour is not assumed: tools/utf8_digest.cpp
// compares this appender's output against the convenience form's on 17 million inputs, on
// four g++ configurations and on Borland 5.02 and Open Watcom 1.9, and the numbers it
// printed against this library as the utfcpp submodule carries it are in that branch's
// commit message.
class ByteAppender
{
public:
    explicit ByteAppender( std::string &s ) : s_( &s ) {}
    ByteAppender &operator*()       { return *this; }
    ByteAppender &operator++()      { return *this; }
    ByteAppender  operator++( int ) { return *this; }
    ByteAppender &operator=( unsigned char c ) { *s_ += static_cast< char >( c ); return *this; }

private:
    std::string *s_;
};

// How many U+FFFD a string contains, counted as the byte triple EF BF BD.  The scan
// cannot double-count: a second match beginning inside the first would need the
// byte after EF to be EF, and it is BF.
unsigned long countReplacements( const std::string &s )
{
    unsigned long n = 0;
    for( size_t i = 0; i + 3 <= s.size(); ++i )
    {
        if( static_cast< unsigned char >( s[i] )      == 0xef
         && static_cast< unsigned char >( s[i + 1] )  == 0xbf
         && static_cast< unsigned char >( s[i + 2] )  == 0xbd )
            ++n;
    }
    return n;
}

// The floor: `s` back when it is already well-formed UTF-8, and a repaired copy
// when it is not.  `replaced` comes back as the number of sequences that were not
// well formed -- 0 in the usual case, where the only cost is the one pass to look.
//
// The count is utfcpp's own answer, not a second opinion: its repair passes a valid
// sequence through byte for byte and emits exactly one U+FFFD per ill-formed one,
// so the number it introduced is the difference between how many the result holds
// and how many the input already held.  Clamped at zero because a negative count
// would be a bug in this file, and a wrapped one would be a bug that reports a
// hundred million.
std::string utf8Floor( const std::string &s, long &replaced, size_t &firstBad )
{
    replaced = 0;
    firstBad = std::string::npos;

    // find_invalid rather than is_valid: it costs the same single pass and it
    // answers both questions, and the second one -- where -- is the difference
    // between a debug line someone can act on and one that only says "bad".
    const std::string::const_iterator bad = utf8::find_invalid( s.begin(), s.end() );
    if( bad == s.end() )
        return s;

    firstBad = static_cast< size_t >( bad - s.begin() );
    std::string fixed;
    fixed.reserve( s.size() + 8 );
    utf8::replace_invalid( s.begin(), s.end(), ByteAppender( fixed ) );

    const long already = static_cast< long >( countReplacements( s ) );
    const long now     = static_cast< long >( countReplacements( fixed ) );
    replaced = ( now > already ) ? now - already : 0;
    return fixed;
}

// One line, on the same switch as http.cpp's request dump, and for whoever is
// reading that dump rather than for the screen: a person watching a transcript does
// not need to know that a tool's output contained a byte their terminal
// mis-decoded, and a person debugging why a provider called one request malformed
// needs the number next to the request that carried it.  Nothing about the floor is
// reported anywhere else, deliberately -- the repair is not an error, it is what a
// program that speaks UTF-8 on the wire does with input that is not.
void reportUtf8Floor( const std::string &s, size_t firstBad, long replaced )
{
    const char *on = std::getenv( "ATUI_HTTP_DEBUG" );
    if( !on || !*on || *on == '0' )
        return;
    std::fprintf( stderr,
                  "[http utf8] %ld ill-formed UTF-8 sequence(s) replaced with U+FFFD"
                  " in a %lu-byte string, first at offset %lu\n",
                  replaced,
                  static_cast< unsigned long >( s.size() ),
                  static_cast< unsigned long >( firstBad ) );
    std::fflush( stderr );
}

} // anonymous namespace

std::string jsonEscape( const std::string &s )
{
    std::string out;
    out.reserve( s.size() + 8 );
    for( std::size_t i = 0; i < s.size(); ++i )
    {
        const unsigned char c = static_cast< unsigned char >( s[i] );
        switch( c )
        {
            case '"':  out += "\\\"";   break;
            case '\\': out += "\\\\";   break;
            case '\n': out += "\\n";    break;
            case '\r': out += "\\r";    break;
            case '\t': out += "\\t";    break;
            case '\b': out += "\\b";    break;
            case '\f': out += "\\f";    break;
            default:
                // RFC 8259: every code point below U+0020 has to be escaped, and the
                // six above are the only ones with a short form.  Letting the rest
                // through raw is not a matter of style -- measured against a real
                // llama.cpp endpoint, a body carrying 0x1B is answered
                //     500 {"message":"[json.exception.parse_error.101] ...
                //          invalid string: control character U+001B (ESC) must be escaped"}
                // and every layer above reports a server error, which is true and
                // useless: what happened is that the encoder failed.  Two ordinary
                // paths put control characters in here -- a terminal that hands the
                // input line its escape sequences as text (measured on the OS/2
                // target, where Home arrives as characters) and a tool's output,
                // which is routinely full of colour escapes.
                if( c < 0x20 )
                {
                    static const char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out += kHex[ ( c >> 4 ) & 0x0f ];
                    out += kHex[ c & 0x0f ];
                }
                else
                    out += s[i];
                break;
        }
    }

    // And the floor.  The escaping above cannot have introduced anything a UTF-8
    // decoder objects to -- it rewrites control characters, '"' and '\\', all ASCII
    // -- so what is ill-formed here came in that way, and this is where it stops.
    long replaced = 0;
    size_t firstBad = 0;
    const std::string wellFormed = utf8Floor( out, replaced, firstBad );
    if( replaced > 0 )
        reportUtf8Floor( out, firstBad, replaced );
    return wellFormed;
}

std::vector<std::string> modelIds( const std::string &json )
{
    std::vector<std::string> out;

    // Scope the scan to the "data" array; without one there are no model ids,
    // and we must not pick up stray "id" members elsewhere in the payload.
    size_t dpos = json.find( "\"data\"" );
    if( dpos == std::string::npos )
        return out;
    size_t b = json.find( '[', dpos );
    if( b == std::string::npos )
        return out;

    int depth = 0;
    size_t close = b;
    for( ; close < json.size(); ++close )
    {
        if( json[close] == '[' )      ++depth;
        else if( json[close] == ']' ) { if( --depth == 0 ) break; }
    }
    size_t start   = b;
    size_t endpos  = ( close < json.size() ) ? close : json.size();

    // Collect every string "id" member within [start, endpos).
    size_t i = start;
    while( i < endpos )
    {
        size_t vp = valuePosForKey( json, i, endpos, "id" );
        if( vp == std::string::npos ) break;
        skipWs( json, vp, endpos );
        if( vp < endpos && json[vp] == '"' )
        {
            std::string id = decodeString( json, vp, endpos );
            if( !id.empty() ) out.push_back( id );
        }
        i = vp;
    }
    return out;
}

std::string deltaContent( const std::string &json )
{
    // Only look for "delta" once; the OpenAI chunk format has a single
    // delta object per chunk, so the first occurrence is the right one.
    size_t dpos = json.find( "\"delta\"" );
    if( dpos == std::string::npos )
        return std::string();

    // Within that object, find "content" followed by a value.
    size_t cpos = json.find( "\"content\"", dpos );
    if( cpos == std::string::npos )
        return std::string();

    // Find the colon after the key.
    size_t colon = json.find( ':', cpos + 9 ); // strlen("\"content\"") == 9
    if( colon == std::string::npos )
        return std::string();

    // Skip whitespace.
    size_t i = colon + 1;
    while( i < json.size() &&
           ( json[i] == ' ' || json[i] == '\t' || json[i] == '\n' ||
             json[i] == '\r' ) )
        ++i;

    // If it is not a quoted string, the value is null (or absent).
    if( i >= json.size() || json[i] != '"' )
        return std::string();

    // Decode the JSON string value.
    return decodeString( json, i, json.size() );
}

std::string deltaReasoning( const std::string &json )
{
    // Ollama uses "reasoning"; DeepSeek-style servers "reasoning_content".
    std::string r = deltaStr( json, "reasoning_content" );
    if( !r.empty() ) return r;
    return deltaStr( json, "reasoning" );
}

std::string finishReason( const std::string &json )
{
    size_t pos = json.find( "\"finish_reason\"" );
    if( pos == std::string::npos )
        return std::string();
    size_t i = pos + 15; // strlen("\"finish_reason\"")
    skipWs( json, i, json.size() );
    if( i >= json.size() || json[i] != ':' ) return std::string();
    ++i;
    skipWs( json, i, json.size() );
    if( i >= json.size() || json[i] != '"' ) return std::string(); // null/absent
    return decodeString( json, i, json.size() );
}

bool parseToolCallFrags( const std::string &json,
                         std::vector<ToolCallFrag> &out )
{
    size_t dp = json.find( "\"delta\"" );
    if( dp == std::string::npos ) dp = 0;
    size_t tc = json.find( "\"tool_calls\"", dp );
    if( tc == std::string::npos ) return false;

    size_t i = tc + 12; // strlen("\"tool_calls\"")
    size_t end = json.size();
    skipWs( json, i, end );
    if( i >= end || json[i] != ':' ) return false;
    ++i;                        // past ':'
    skipWs( json, i, end );
    if( i >= end || json[i] != '[' ) return false;
    ++i; // past '['

    bool found = false;
    while( i < end )
    {
        skipWs( json, i, end );
        if( i >= end || json[i] == ']' ) break;
        if( json[i] != '{' ) break;
        size_t os = i;
        size_t oe = matchBrace( json, os, end );
        if( oe == std::string::npos ) break;

        ToolCallFrag frag;
        readInt( json, os, oe, "index", frag.index );
        readStr( json, os, oe, "id", frag.id );

        size_t fp = valuePosForKey( json, os, oe, "function" );
        if( fp != std::string::npos )
        {
            skipWs( json, fp, oe );
            if( fp < oe && json[fp] == '{' )
            {
                size_t fes = fp;
                size_t fees = matchBrace( json, fes, oe );
                if( fees != std::string::npos )
                {
                    readStr( json, fes, fees, "name", frag.name );
                    readStr( json, fes, fees, "arguments", frag.arguments );
                }
            }
        }

        out.push_back( frag );
        found = true;

        i = oe + 1;
        skipWs( json, i, end );
        if( i < end && json[i] == ',' ) ++i;
    }
    return found;
}

} // namespace atui::net
} // namespace atui
