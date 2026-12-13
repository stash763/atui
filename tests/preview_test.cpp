// Tests for the shaping a tool call goes through before it is printed.
//
// These are worth having because the input is model-produced: an argument string
// can hold newlines, tabs, control bytes, megabytes of pasted file, or a character
// that happens to straddle the cap. None of those may reach the transcript as
// junk, and a cut in the middle of a character is the worst of them, because the
// transcript is also what gets sent back to the model on the next turn.
#include "harness.h"
#include "tools/preview.h"

#include <string>

namespace atui_test {

namespace {

using atui::tools::oneLineClip;
using atui::tools::previewClip;

// Is `s` whole UTF-8: every sequence complete, no stray continuation byte?
bool wellFormed( const std::string &s )
{
    for( std::size_t i = 0; i < s.size(); )
    {
        const unsigned char c = (unsigned char) s[i];
        std::size_t want = 0;
        if( ( c & 0x80 ) == 0 )    want = 1;
        else if( ( c & 0xE0 ) == 0xC0 ) want = 2;
        else if( ( c & 0xF0 ) == 0xE0 ) want = 3;
        else if( ( c & 0xF8 ) == 0xF0 ) want = 4;
        else return false;                 // a continuation byte with no head
        if( i + want > s.size() ) return false;
        for( std::size_t k = 1; k < want; ++k )
            if( ( (unsigned char) s[i + k] & 0xC0 ) != 0x80 ) return false;
        i += want;
    }
    return true;
}

std::string repeated( const char *unit, std::size_t times )
{
    std::string s;
    for( std::size_t i = 0; i < times; ++i ) s += unit;
    return s;
}

// Every cap in range, over text built so that the cap falls after an ASCII
// byte, after a lead byte, and after each continuation byte of a character.
// One case per shape is not enough: the tail check has to hold for all four.
int clipEveryCap( const std::string &s )
{
    for( std::size_t cap = 0; cap <= s.size() + 4; ++cap )
    {
        const std::string a = previewClip( s, cap );
        if( !wellFormed( a ) ) return -1;
        const std::string b = oneLineClip( s, cap );
        if( !wellFormed( b ) ) return -2;
    }
    return 0;
}

int test_preview_keeps_lines()
{
    const std::string s = previewClip( "echo one\ncd /tmp\tpwd\r\n\001done\n", 100 );
    if( s != "echo one\ncd /tmp pwd\n?done" ) return -1;
    return 0;
}

int test_preview_short_text_is_unchanged()
{
    const std::string s = previewClip( "make -j8", 100 );
    if( s != "make -j8" ) return -1;
    return 0;
}

int test_preview_cut_says_so()
{
    const std::string s = previewClip( "abcdefghij", 4 );
    if( s != "abcd..." ) return -1;
    return 0;
}

// A cap is a byte count, so it lands in the middle of a character whenever the
// model wrote one; the preview has to end on the last whole one.
int test_preview_cut_never_splits_a_character()
{
    if( clipEveryCap( repeated( "ab", 8 ) ) != 0 ) return -1;
    if( clipEveryCap( "a\xc3\xa9" + repeated( "b", 6 ) ) != 0 ) return -2;      // 2 bytes
    if( clipEveryCap( "a\xe6\xbc\xa2" + repeated( "b", 6 ) ) != 0 ) return -3;  // 3 bytes
    if( clipEveryCap( "a\xf0\x9f\x98\x80" + repeated( "b", 6 ) ) != 0 ) return -4; // 4
    if( clipEveryCap( repeated( "\xe6\xbc\xa2", 5 ) ) != 0 ) return -5;
    return 0;
}

int test_preview_drops_trailing_blanks()
{
    const std::string s = previewClip( "make test  \n \n", 100 );
    if( s != "make test" ) return -1;
    // And the cut keeps its dots: the trim runs after them, so it can only
    // take off blanks, never the "..." that says something was dropped.
    const std::string c = previewClip( "one two three four five six\n \n", 9 );
    if( c != "one two t..." ) return -2;
    return 0;
}

int test_oneline_collapses()
{
    const std::string s = oneLineClip( "make\ntest\t--verbose\007", 100 );
    if( s != "make test --verbose?" ) return -1;
    return 0;
}

int test_the_budgets_are_the_shapes_they_claim()
{
    // The transcript's budget is for a whole command; the box's is smaller,
    // because the box has a question to fit under the command.
    if( !( atui::tools::kMaxApprovalPreview < atui::tools::kMaxPreview ) ) return -1;
    return 0;
}

} // anonymous namespace

void init_preview_tests()
{
    register_test( "preview: lines kept, tabs and control bytes not",
                   &test_preview_keeps_lines );
    register_test( "preview: text that fits is untouched",
                   &test_preview_short_text_is_unchanged );
    register_test( "preview: a cut says it cut",
                   &test_preview_cut_says_so );
    register_test( "preview: no cut lands inside a character",
                   &test_preview_cut_never_splits_a_character );
    register_test( "preview: trailing blanks go",
                   &test_preview_drops_trailing_blanks );
    register_test( "preview: one line means one line",
                   &test_oneline_collapses );
    register_test( "preview: the two budgets are two budgets",
                   &test_the_budgets_are_the_shapes_they_claim );
}

} // namespace atui_test
