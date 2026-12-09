/* probe_entry_rect -- what does a multiline EDIT in this SDK say about the
   rectangle its text lives in?
   ---------------------------------------------------------------------------
   The entry field's height has to follow the text it holds, which needs two
   numbers from the control: how much room it keeps around its text (so that one
   line can be turned into a window height), and the width it will really wrap at
   (so that a wrapped-line count is not arithmetic on a width the control was
   never going to use).  EM_GETRECT is the documented answer to both.

   It answers FALSE.

   Not because the control is single-line -- the style was read back with
   ES_MULTILINE set, and EM_GETRECT is 0x00B2 in BC5's winuser.h, which is what
   the platform names it.  This probe finds out what else is true, in one process
   and one run, at the four moments the driver could ask: before the parent is
   shown, after it is shown, after the control is resized, and after an explicit
   EM_SETRECT.  It also asks the two questions EM_GETRECT is being used to answer
   -- the padding and the wrap count -- from two other directions, so that
   whichever way the answer goes there is a measurement of the alternative:
   GetClientRect, which cannot fail and does not know about the padding; and
   DrawTextW with DT_CALCRECT, which is the platform's own word-wrap engine and
   the closest thing to an oracle for "how many lines".

   Nothing here is a claim about the product.  It is one question asked of the
   SDK three ways, and its log is the answer.
*/

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <windows.h>

static FILE *logf = 0;

static void say( const char *fmt, ... )
{
    va_list ap;

    if( logf == 0 )
        logf = fopen( "probe_entry_rect.log", "w" );
    if( logf == 0 )
        return;
    va_start( ap, fmt );
    vfprintf( logf, fmt, ap );
    va_end( ap );
    fflush( logf );
}

static void askRect( const char *when, HWND ctl )
{
    RECT fr;
    RECT cr;
    BOOL r;
    LONG padX, padY;

    fr.left = fr.top = fr.right = fr.bottom = 0;
    GetClientRect( ctl, &cr );
    r = (BOOL) SendMessage( ctl, EM_GETRECT, 0, (LPARAM) &fr );
    /* The padding is the room between the client area and the formatting
     * rectangle, on both sides: what has to be added to one text line to make a
     * window that holds it. */
    padX = fr.left + ( cr.right - fr.right );
    padY = fr.top + ( cr.bottom - fr.bottom );
    say( "%s: EM_GETRECT -> %d error %lu; rect %ld,%ld-%ld,%ld; client 0,0-%ld,%ld; padding x %ld y %ld\n",
            when, (int) r, (unsigned long) GetLastError(),
            (long) fr.left, (long) fr.top, (long) fr.right, (long) fr.bottom,
            (long) cr.right, (long) cr.bottom, padX, padY );
}

/* How many lines the platform says the text needs at a given width. */
static void askLines( const char *what, HDC dc, const WCHAR *text, int width )
{
    RECT rc;
    SIZE sz;
    int n = (int) wcslen( text );

    rc.left = 0;
    rc.top = 0;
    rc.right = (LONG) width;
    rc.bottom = 10000;
    DrawTextW( dc, text, n, &rc, DT_CALCRECT | DT_WORDBREAK | DT_LEFT );
    sz.cx = 0;
    sz.cy = 0;
    GetTextExtentPoint32W( dc, L" ", 1, &sz );
    say( "%s at width %d: DrawText wants h %ld; one line is %d; that is %ld line(s); a space is %d px\n",
            what, width, (long) rc.bottom, sz.cy,
            sz.cy > 0 ? (long) rc.bottom / (long) sz.cy : 0, sz.cx );
}

/* The control, so the frame's procedure can say whether what it is handed is it
 * or a zero. */
static HWND gCtl = 0;

static LRESULT CALLBACK frameProc( HWND h, UINT m, WPARAM w, LONG l )
{
    /* Every notification the control sends, logged with the three things a
     * listener has to agree with: the id, the code, and whether lParam is the
     * control.  WM_COMMAND's lParam is documented as the control handle, and a
     * listener that tests the handle and is handed zero hears nothing at all. */
    if( m == WM_COMMAND )
        {
        say( "WM_COMMAND from lParam %s, id %u, code %u\n",
                l == 0 ? "zero" : ( (HWND) l == gCtl ? "the control" : "something else" ),
                (unsigned) LOWORD( w ), (unsigned) HIWORD( w ) );
        return 0;
        }
    return DefWindowProc( h, m, w, l );
}

int APIENTRY WinMain( HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow )
{
    WNDCLASS wc;
    HWND frame, ctl;
    HFONT fixed;
    static const WCHAR *para =
        L"the quick brown fox jumps over the lazy dog while the entry field "
        L"waits to be measured and the paragraph keeps on wrapping past the "
        L"edge of whatever box the driver gives it";

    (void) hPrev; (void) lpCmd; (void) nShow;

    memset( &wc, 0, sizeof wc );
    wc.lpfnWndProc = frameProc;
    wc.hInstance = hInst;
    wc.lpszClassName = "probeframe";
    RegisterClass( &wc );

    frame = CreateWindow( "probeframe", "probeframe", WS_OVERLAPPEDWINDOW,
                          10, 10, 400, 300, 0, 0, hInst, 0 );
    fixed = (HFONT) GetStockObject( SYSTEM_FIXED_FONT );

    ctl = CreateWindowExW( WS_EX_CLIENTEDGE, L"EDIT", 0,
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE
                             | ES_WANTRETURN | ES_AUTOVSCROLL,
                           0, 0, 380, 52, frame, (HMENU) 1401, hInst, 0 );
    SendMessageW( ctl, WM_SETFONT, (WPARAM) fixed, TRUE );
    gCtl = ctl;

    /* Which of these ways of putting text into the control produce the
     * notification the growth engine listens for?  Measured in one process, on
     * the same SDK, because the driver saw EN_CHANGE from typed characters and
     * not from WM_SETTEXT, and those two paths are not supposed to differ. */
    say( "EN_CHANGE is %u, EN_UPDATE %u, EN_SETFOCUS %u, EM_REPLACESEL 0x%04X\n",
            (unsigned) EN_CHANGE, (unsigned) EN_UPDATE, (unsigned) EN_SETFOCUS,
            (unsigned) EM_REPLACESEL );
    say( "-- WM_SETTEXT, fresh:\n" );
    SendMessageW( ctl, WM_SETTEXT, 0, (LPARAM) L"alpha" );
    say( "-- WM_SETTEXT, the same string again:\n" );
    SendMessageW( ctl, WM_SETTEXT, 0, (LPARAM) L"alpha" );
    say( "-- SetWindowTextW, different:\n" );
    SetWindowTextW( ctl, L"beta" );
    say( "-- EM_REPLACESEL with the caret at the end:\n" );
    SendMessage( ctl, EM_SETSEL, (WPARAM) -1, (LPARAM) -1 );
    SendMessageW( ctl, EM_REPLACESEL, TRUE, (LPARAM) L" gamma" );
    say( "-- SetWindowTextW, empty (the driver's clear):\n" );
    SetWindowTextW( ctl, L"" );
    say( "-- notifications done\n" );

    say( "EM_GETRECT is 0x%04X, EM_SETRECT 0x%04X, ES_MULTILINE 0x%04X, SM_CYEDGE %d, SM_CXEDGE %d\n",
            (unsigned) EM_GETRECT, (unsigned) EM_SETRECT, (unsigned) ES_MULTILINE,
            GetSystemMetrics( SM_CYEDGE ), GetSystemMetrics( SM_CXEDGE ) );
    say( "style at birth %08lx\n",
            (unsigned long) GetWindowLong( ctl, GWL_STYLE ) );
    askRect( "before ShowWindow", ctl );

    ShowWindow( frame, SW_SHOWNORMAL );
    UpdateWindow( frame );
    askRect( "after ShowWindow", ctl );

    MoveWindow( ctl, 0, 0, 300, 52, TRUE );
    askRect( "after MoveWindow to 300 wide", ctl );

    /* Is the rectangle writable at all?  If EM_SETRECT lands and EM_GETRECT
     * still says no, the reader is the broken half; if neither works, the
     * control is not talking about its layout. */
    {
    RECT set;

    set.left = 3;
    set.top = 4;
    set.right = 200;
    set.bottom = 40;
    say( "EM_SETRECT -> %d error %lu\n",
            (int) SendMessage( ctl, EM_SETRECT, 0, (LPARAM) &set ),
            (unsigned long) GetLastError() );
    }
    askRect( "after EM_SETRECT", ctl );

    /* The same question with the text in place, and with the scroll bar style
     * the driver decided against: does the answer change? */
    SendMessageW( ctl, WM_SETTEXT, 0, (LPARAM) para );
    askRect( "with text, no WS_VSCROLL", ctl );
    {
    LONG style = GetWindowLong( ctl, GWL_STYLE ) | WS_VSCROLL;

    SetWindowLong( ctl, GWL_STYLE, style );
    MoveWindow( ctl, 0, 0, 300, 52, TRUE );
    askRect( "with text and WS_VSCROLL", ctl );
    }

    {
    HDC dc = GetDC( ctl );
    HFONT old = (HFONT) SelectObject( dc, fixed );

    askLines( "the paragraph", dc, para, 380 );
    askLines( "the paragraph", dc, para, 300 );
    askLines( "one word", dc, L"supercalifragilisticexpialidocious", 60 );
    (void) old;
    SelectObject( dc, old );
    ReleaseDC( ctl, dc );
    }

    /* The control's own answer to the one question the growth engine asks.  If
     * the EDIT will say how many display lines it laid out -- wrapped lines
     * included, in its own font, at its own width -- then a hand-rolled ruler is
     * a second opinion nobody needs, and a worse one, because it can disagree
     * with what the control draws.  EM_GETLINECOUNT takes no buffer, which has a
     * second use: a count read across a process boundary is a measurement nobody
     * had to trust the driver's word for. */
    say( "EM_GETLINECOUNT is 0x%04X\n", (unsigned) EM_GETLINECOUNT );
    say( "empty control, 300 wide: %ld line(s)\n",
            (long) SendMessage( ctl, EM_GETLINECOUNT, 0, 0 ) );
    SendMessageW( ctl, WM_SETTEXT, 0, 0 );
    say( "cleared: %ld line(s)\n",
            (long) SendMessage( ctl, EM_GETLINECOUNT, 0, 0 ) );
    SendMessageW( ctl, WM_SETTEXT, 0, (LPARAM) para );
    say( "the paragraph, 300 wide: %ld line(s)\n",
            (long) SendMessage( ctl, EM_GETLINECOUNT, 0, 0 ) );
    MoveWindow( ctl, 0, 0, 380, 52, TRUE );
    say( "the paragraph, 380 wide: %ld line(s)\n",
            (long) SendMessage( ctl, EM_GETLINECOUNT, 0, 0 ) );
    SendMessageW( ctl, WM_SETTEXT, 0, (LPARAM) L"a\nb" );
    say( "a hard break [a\\nb]: %ld line(s)\n",
            (long) SendMessage( ctl, EM_GETLINECOUNT, 0, 0 ) );
    SendMessageW( ctl, WM_SETTEXT, 0, (LPARAM) L"a\nb\n" );
    say( "a trailing break [a\\nb\\n]: %ld line(s)\n",
            (long) SendMessage( ctl, EM_GETLINECOUNT, 0, 0 ) );
    SendMessageW( ctl, WM_SETTEXT, 0, (LPARAM) L"\r\n\r\n" );
    say( "two CRLF pairs: %ld line(s)\n",
            (long) SendMessage( ctl, EM_GETLINECOUNT, 0, 0 ) );
    SendMessageW( ctl, WM_SETTEXT, 0, (LPARAM) L"supercalifragilisticexpialidocious" );
    MoveWindow( ctl, 0, 0, 60, 52, TRUE );
    say( "one long word, 60 wide: %ld line(s)\n",
            (long) SendMessage( ctl, EM_GETLINECOUNT, 0, 0 ) );
    MoveWindow( ctl, 0, 0, 300, 52, TRUE );
    say( "one long word, 300 wide: %ld line(s)\n",
            (long) SendMessage( ctl, EM_GETLINECOUNT, 0, 0 ) );

    say( "done\n" );
    if( logf != 0 )
        fclose( logf );
    return 0;
}
