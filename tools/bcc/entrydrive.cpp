/* entrydrive -- poke the windowed front's entry field from outside its process.
   ---------------------------------------------------------------------------
   The entry field is a real EDIT owned by a real window, and the thing to measure
   about it is where it is, how tall it is, what it holds and what the application
   receives when Enter arrives.  None of that needs a hand on a keyboard: every
   one of it is answerable with messages, and every one of it is provokable with
   messages, which matters on both hosts right now -- the Windows box has LogonUI
   holding the mouse and this one has the screensaver holding XTEST.

   So: this finds the frame, finds the field under it, and does one thing per run
   so that a shell script can be the test sequence.  Geometry goes out as numbers
   and hashes rather than pixels, because the numbers are what get compared
   between a Wine prefix and a Windows 98-era box.

   What it cannot fake is modifier state.  keybd_event and SendInput go through
   the system input queue, which is what the grab is on, and PostMessage of
   WM_KEYDOWN does not touch the target thread's GetKeyState at all -- it is the
   target's own GetKeyState that says whether Shift is down.  So Shift+Enter is
   not testable from here, and a run that appears to test it would be a run
   reporting on a keystroke it never sent.  PgUp and PgDn are testable because
   the driver takes those by virtual key rather than by modifier.

   Usage (one command per run):

     entrydrive geom                    geometry and text: everything comparable
     entrydrive set <text>              WM_SETTEXT, the whole string at once; a
                                        backslash-n in it becomes a hard break
     entrydrive paste <text>            EM_REPLACESEL, as a Ctrl-V does it
     entrydrive type <text>             WM_CHAR per character, as typed
     entrydrive enter                   WM_CHAR 0x0D: the submit
     entrydrive page <up|down>          VK_PRIOR / VK_NEXT
     entrydrive alt <letter>            WM_SYSKEYDOWN + WM_SYSCHAR, the Alt chord
     entrydrive click <x> <y>           a button press at client coordinates
     entrydrive framesize <w> <h>       resize the window without a mouse
     entrydrive wheel <up|down> <y>     the wheel at a client y, sent to the frame
     entrydrive framechar <text>        WM_CHAR at the frame, for when a modal has
                                        taken the keys from the field (Escape)
     entrydrive close                   WM_CLOSE: the close box, and whether the
                                        application ends because it was asked to
     entrydrive wheelentry <up|down>    the wheel sent to the field, which is what
                                        a wheel over the prompt is, and the only
                                        way to see whether it is forwarded
     entrydrive bar <info|down|move|up|click> <y>
                                        the bar's own state, and its mouse
                                        messages: what the control says when it is
                                        pressed at y
     entrydrive bardrag <y0> <y1> [n]   down, n moves, up: a thumb dragged in one
                                        sender's hands
     entrydrive vsb <code> [pos]        WM_VSCROLL straight to the frame: the
                                        driver's switch, with the control's
                                        hit-testing out of the way
     entrydrive vsbmany <code> <n>     n of them in one go: a burst with no bar
                                        and no repeat timer in the picture

   Text arguments are joined with single spaces, since BC5's startup splits the
   command line on them anyway.
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <windows.h>

/* The driver's own constants, copied rather than included: this file is not
 * built with the driver and the numbers are its contract with it.  kEntryCtl is
 * the field's control id (hardwwin.cpp); the class and title are the frame's. */
static const char *kClass = "atui";
static const char *kTitle = "atui";
static const int   kEntryCtl = 1401;   /* the field's control id, for the log:
                                          it is found by its class, which is how
                                          anything outside the driver has to find
                                          it */

static HWND frame, entry, band;

static void fail( const char *what )
{
    printf( "entrydrive: %s failed, error %lu\n", what,
            (unsigned long) GetLastError() );
}

/* FNV-1a, the same hash hardwspm.cpp uses for its entry text: the text a
 * measurement is about goes out as a number, so two hosts can be compared
 * without either one's code page ending up in the diff. */
static unsigned long hash82( const char *p )
{
    unsigned long h = 2166136261UL;
    for( ; *p != '\0'; ++p )
        h = ( h ^ (unsigned char) *p ) * 16777619UL;
    return h;
}

static void printRect( const char *what, HWND h )
{
    RECT r;

    if( h == 0 )
        {
        printf( "%s: (none)\n", what );
        return;
        }
    if( GetWindowRect( h, &r ) == 0 )
        {
        fail( "GetWindowRect" );
        return;
        }
    printf( "%s: x %ld y %ld w %ld h %ld", what, (long) r.left, (long) r.top,
            (long) ( r.right - r.left ), (long) ( r.bottom - r.top ) );
    if( GetParent( h ) != 0 )
        {
        /* Screen coordinates say where the window manager put it; parent-relative
         * ones say where the driver docked it, which is the claim being checked. */
        POINT tl;

        tl.x = r.left;
        tl.y = r.top;
        ScreenToClient( GetParent( h ), &tl );
        printf( ", in parent at %ld,%ld", (long) tl.x, (long) tl.y );
        }
    printf( "\n" );
}

static void geom( void )
{
    RECT client, fr;
    WCHAR wide[ 4200 ];
    char narrow[ 4200 ];
    int n, len;

    client.left = client.top = client.right = client.bottom = 0;
    GetClientRect( frame, &client );
    printf( "frame client: w %ld h %ld\n", (long) client.right,
            (long) client.bottom );
    printRect( "frame", frame );
    printRect( "band", band );
    printRect( "entry", entry );
    if( entry != 0 )
        {
        /* The style the window actually has, and the constants that went into it:
         * EM_GETRECT answers FALSE for a single-line edit, so a refused
         * measurement has to be shown to be about multiline rather than assumed.
         * BC5's headers are from 1997 and this front is measured against them. */
        printf( "entry style: %08lx (ES_MULTILINE 0x%04X set %d, ES_AUTOVSCROLL 0x%04X set %d, ES_WANTRETURN 0x%04X, EM_GETRECT 0x%04X)\n",
                (unsigned long) GetWindowLong( entry, GWL_STYLE ),
                (unsigned) ES_MULTILINE,
                ( GetWindowLong( entry, GWL_STYLE ) & ES_MULTILINE ) != 0,
                (unsigned) ES_AUTOVSCROLL,
                ( GetWindowLong( entry, GWL_STYLE ) & ES_AUTOVSCROLL ) != 0,
                (unsigned) ES_WANTRETURN, (unsigned) EM_GETRECT );
        /* The return code and the rectangle, both printed, because they disagree
         * between hosts in a way that this file's first version reproduced: it
         * asked whether the call succeeded and printed "failed" under Wine, where
         * the rectangle it had just filled in was correct.  The margin the driver
         * budgets one line with is printed alongside, so the number the product
         * used is visible next to the number this reader saw. */
        {
        BOOL r;

        fr.left = fr.top = fr.right = fr.bottom = 0;
        r = (BOOL) SendMessage( entry, EM_GETRECT, 0, (LPARAM) &fr );
        printf( "entry format rect: x %ld y %ld w %ld h %ld; margin left %ld top %ld; EM_GETRECT returned %d, error %lu\n",
                (long) fr.left, (long) fr.top,
                (long) ( fr.right - fr.left ), (long) ( fr.bottom - fr.top ),
                (long) fr.left, (long) fr.top, (int) r,
                (unsigned long) GetLastError() );
        }
        n = (int) SendMessage( entry, WM_GETTEXTLENGTH, 0, 0 );
        printf( "entry chars: %d\n", n );
        /* The count the driver grows on, read from outside its process: no
         * pointer crosses the boundary here, so this is the control's own answer
         * rather than the driver's report of it. */
        printf( "entry lines: %ld (EM_GETLINECOUNT)\n",
                (long) SendMessage( entry, EM_GETLINECOUNT, 0, 0 ) );
        /* The control id the driver gave the field, read back: proof that the
         * EDIT this program found by class is the one hardwwin.cpp made, and
         * that the id it chose is the one that landed. */
        printf( "entry id: %ld (driver's %d)\n",
                (long) GetWindowLong( entry, GWL_ID ), kEntryCtl );
        /* GetWindowTextW cross-process is the system marshalling WM_GETTEXT; the
         * driver's own reads use the same call, so this is the same text. */
        wide[ 0 ] = 0;
        if( GetWindowTextW( entry, wide, (int) (sizeof wide / sizeof wide[ 0 ]) - 1 ) < 0 )
            fail( "GetWindowTextW" );
        /* Into the narrow page the front uses, for a hash that means the same on
         * both hosts: WideCharToMultiByte with the OEM page, which is what
         * winuiWideToText is documented to use. */
        len = WideCharToMultiByte( CP_OEMCP, 0, wide, -1, narrow,
                                   (int) sizeof narrow - 1, 0, 0 );
        if( len < 0 )
            fail( "WideCharToMultiByte" );
        narrow[ len < 0 ? 0 : len ] = 0;
        printf( "entry bytes: %d hash %08lx\n", len, hash82( narrow ) );
        }
    if( band != 0 )
        {
        WCHAR w[ 512 ];

        w[ 0 ] = 0;
        GetWindowTextW( band, w, (int) (sizeof w / sizeof w[ 0 ]) - 1 );
        len = WideCharToMultiByte( CP_OEMCP, 0, w, -1, narrow,
                                   (int) sizeof narrow - 1, 0, 0 );
        narrow[ len < 0 ? 0 : len ] = 0;
        printf( "band bytes: %d hash %08lx\n", len, hash82( narrow ) );
        }
}

int main( int argc, char **argv )
{
    const char *cmd;
    char joined[ 4200 ];
    int i, first;

    if( argc < 2 )
        {
        printf( "usage: entrydrive geom|set|paste|type|enter|page|alt|click|framesize|wheel|wheelentry|framechar|close|bar|bardrag|vsb|vsbmany\n" );
        return 2;
        }
    cmd = argv[ 1 ];
    frame = FindWindowA( kClass, kTitle );
    if( frame == 0 )
        {
        printf( "entrydrive: no [%s] window running\n", kTitle );
        return 2;
        }
    entry = FindWindowExA( frame, 0, "EDIT", 0 );
    band = FindWindowExA( frame, 0, "STATIC", 0 );
    /* The commands that act on the frame or on the bar work without a field: a
     * run measuring what happens when the field could not be made must not be
     * stopped by the field being absent. */
    if( entry == 0 && strcmp( cmd, "click" ) != 0
        && strcmp( cmd, "framesize" ) != 0 && strcmp( cmd, "wheel" ) != 0
        && strcmp( cmd, "close" ) != 0 && strcmp( cmd, "framechar" ) != 0
        && strcmp( cmd, "bar" ) != 0 && strcmp( cmd, "bardrag" ) != 0
        && strcmp( cmd, "vsb" ) != 0 && strcmp( cmd, "vsbmany" ) != 0 )
        {
        printf( "entrydrive: the frame has no entry field\n" );
        return 2;
        }

    joined[ 0 ] = 0;
    first = 1;
    for( i = 2; i < argc; ++i )
        {
        if( !first )
            strncat( joined, " ", sizeof joined - strlen( joined ) - 1 );
        strncat( joined, argv[ i ], sizeof joined - strlen( joined ) - 1 );
        first = 0;
        }

    if( strcmp( cmd, "geom" ) == 0 )
        geom();
    else if( strcmp( cmd, "set" ) == 0 )
        {
        WCHAR wide[ 4200 ];
        char text[ 4200 ];
        int i, w = 0;
        int n;

        /* A backslash followed by 'n' in the argument becomes CR/LF.  It has to
         * be the set command that spells breaks out: a newline arrives from a
         * keyboard as Shift+Enter, and the shift half of that is a state this
         * program cannot fake -- so the only way to put a hard break in the
         * field from outside is to say so in the text and let WM_SETTEXT carry
         * it, which is also how a paste of several lines arrives. */
        for( i = 0; joined[ i ] != '\0' && w < (int) sizeof text - 3; ++i )
            {
            if( joined[ i ] == '\\' && joined[ i + 1 ] == 'n' )
                {
                text[ w++ ] = '\r';
                text[ w++ ] = '\n';
                ++i;
                }
            else
                text[ w++ ] = joined[ i ];
            }
        text[ w ] = 0;
        n = MultiByteToWideChar( CP_OEMCP, 0, text, -1, wide,
                                 (int) (sizeof wide / sizeof wide[ 0 ]) - 1 );
        wide[ n < 0 ? 0 : n ] = 0;
        if( SendMessageW( entry, WM_SETTEXT, 0, (LPARAM) wide ) == 0 )
            fail( "WM_SETTEXT" );
        }
    else if( strcmp( cmd, "type" ) == 0 )
        {
        /* One WM_CHAR per character, with a scan code of 0 and the count bit set:
         * what a posted character looks like when it arrives from a keyboard, and
         * what the control will insert and report as EN_CHANGE either way. */
        for( i = 0; joined[ i ] != '\0'; ++i )
            PostMessageA( entry, WM_CHAR, (WPARAM) (unsigned char) joined[ i ],
                          1L | ( 0L << 16 ) | ( 1L << 30 ) );
        }
    else if( strcmp( cmd, "paste" ) == 0 )
        {
        /* What a Ctrl-V inside the control does to its own text: EM_REPLACESEL
         * with the selection collapsed at the end.  Worth its own command because
         * it is the second user path into the field, and the probe measured this
         * one notifying where WM_SETTEXT does not -- `set` and `paste` are the two
         * halves of a difference a growth engine has to know about. */
        WCHAR wide[ 4200 ];
        int n = MultiByteToWideChar( CP_OEMCP, 0, joined, -1, wide,
                                     (int) (sizeof wide / sizeof wide[ 0 ]) - 1 );
        wide[ n < 0 ? 0 : n ] = 0;
        SendMessage( entry, EM_SETSEL, (WPARAM) -1, (LPARAM) -1 );
        SendMessageW( entry, EM_REPLACESEL, TRUE, (LPARAM) wide );
        }
    else if( strcmp( cmd, "enter" ) == 0 )
        {
        /* The keydown and its release, and no character of our own.  The target's
         * message loop calls TranslateMessage, and a WM_KEYDOWN for VK_RETURN
         * coming off the queue becomes the WM_CHAR the focused control then reads
         * -- which is the path a keyboard takes.  Posting the character as well,
         * which is what this command did first, produces two of them and two
         * submits, and a test that types one Enter and gets two turns is measuring
         * the test. */
        PostMessageA( entry, WM_KEYDOWN, VK_RETURN, 1L | ( 0x1C << 16 ) );
        PostMessageA( entry, WM_KEYUP, VK_RETURN,
                      1L | ( 0x1C << 16 ) | ( 1L << 30 ) | 0x80000000L );
        }
    else if( strcmp( cmd, "page" ) == 0 )
        {
        const UINT vk = strcmp( joined, "down" ) == 0 ? VK_NEXT : VK_PRIOR;

        PostMessageA( entry, WM_KEYDOWN, vk, 1L | ( 0x49 << 16 ) | ( 1L << 24 ) );
        PostMessageA( entry, WM_KEYUP, vk,
                      1L | ( 0x49 << 16 ) | ( 1L << 24 ) | ( 1L << 30 )
                        | 0x80000000L );
        }
    else if( strcmp( cmd, "alt" ) == 0 )
        {
        /* The Alt chord, in the order a keyboard produces it: WM_SYSKEYDOWN, then
         * WM_SYSCHAR carrying the character the chord means.  The driver forwards
         * both to the frame, where the stash joins them into a tvision event.
         *
         * The lParam is built the way Windows builds one, because the driver now
         * reads the Alt fact out of it and a tool that sent a made-up lParam
         * would be testing its own invention: bit 29 is the system key held down,
         * and bit 30 -- previous key state -- is set on the character Windows
         * produces while Alt is held.  The scan code comes from the system rather
         * than being hardcoded: an earlier version of this verb always claimed
         * scan 0x1E, which is 'A', so every chord it sent was a key event with
         * one key's scan and another key's character in it, and the number that
         * came back described a keystroke nobody could make. */
        /* A virtual key for letters is the UPPERCASE letter: 0x50 is 'P', and
         * 0x70 -- a lowercase 'p' -- is VK_F1.  The first version of this verb
         * passed the letter as typed, so MapVirtualKeyA dutifully returned F1's
         * scan code 0x3B and every chord it sent was F1 with somebody else's
         * character in the message.  The SDK's answer was right and mine was
         * not, which is the useful kind of surprise: measured by
         * MapVirtualKeyA/MapVirtualKeyExA at both layouts this prefix offers.
         * The character channel keeps what was typed -- Windows puts the VK in
         * the key message and the produced character in the character message,
         * and the driver takes the OEM byte from the second. */
        const UINT vk = (UINT) (unsigned char) toupper( joined[ 0 ] );
        const UINT scan = MapVirtualKeyA( vk, 0 /* MAPVK_VK_TO_VSC */ );

        PostMessageA( entry, WM_SYSKEYDOWN, vk,
                      1L | ( scan << 16 ) | ( 1L << 29 ) );
        PostMessageA( entry, WM_SYSCHAR, (WPARAM) (unsigned char) joined[ 0 ],
                      1L | ( scan << 16 ) | ( 1L << 29 ) | ( 1L << 30 ) );
        }
    else if( strcmp( cmd, "click" ) == 0 )
        {
        const int x = argc > 2 ? atoi( argv[ 2 ] ) : 10;
        const int y = argc > 3 ? atoi( argv[ 3 ] ) : 10;
        const LPARAM p = (LPARAM) MAKELONG( (short) x, (short) y );

        PostMessageA( frame, WM_LBUTTONDOWN, MK_LBUTTON, p );
        PostMessageA( frame, WM_LBUTTONUP, 0, p );
        }
    else if( strcmp( cmd, "framechar" ) == 0 )
        {
        /* Typed at the frame rather than at the field.  While a tvision modal is
         * up the frame owns the keys -- that is what the front's keysToPage is
         * for -- so a message posted to the field would land in the prompt
         * instead of reaching the dialog.  Escape, the way out of every dialog,
         * is the reason this exists. */
        for( i = 2; i < argc; ++i )
            {
            const char *p = argv[ i ];
            for( ; *p; ++p )
                PostMessageA( frame, WM_CHAR, (WPARAM) (unsigned char) *p,
                              1L | ( 0x01 << 16 ) );
            }
        }
    else if( strcmp( cmd, "close" ) == 0 )
        {
        /* The close box.  The front answers it by handing the application the
         * chord its command table already knows, and the window is supposed to
         * go because the application decided to end -- not because a watchdog
         * ran out of patience, which is the difference these lines can show. */
        SendMessageA( frame, WM_CLOSE, 0, 0 );
        }
    else if( strcmp( cmd, "bar" ) == 0 )
        {
        /* The transcript's bar, driven by its own mouse messages.
         *
         * Why messages and not the real pointer: the box's interactive session
         * belongs to LogonUI and this host's XTEST is held by the screensaver,
         * so no program here can move a real mouse.  What is left is to say what
         * the mouse would say -- a WM_LBUTTONDOWN at the thumb, a few moves, a
         * WM_LBUTTONUP -- and to treat the bar's replies as the measurement.  A
         * bar that answers SB_THUMBTRACK with rising positions and moves the
         * transcript with them has been shown to work, and the one thing this
         * cannot show is that a hand finds the thumb one pixel wide; that stays
         * owed, and it is the bar's ergonomics, not its arithmetic.
         *
         * The y is the bar's own client coordinate (its height is the page's),
         * and the x is its middle: the thumb is the full width of the control. */
        const char *what = argc > 2 ? argv[ 2 ] : "info";
        HWND bar = FindWindowExA( frame, 0, "SCROLLBAR", 0 );

        if( bar == 0 )
            {
            printf( "bar: the front made none\n" );
            return 3;
            }
        if( strcmp( what, "info" ) == 0 )
            {
            RECT rc;
            POINT tl, br;
            SCROLLINFO si;
            int ret;

            GetWindowRect( bar, &rc );
            tl.x = rc.left;   tl.y = rc.top;
            br.x = rc.right;  br.y = rc.bottom;
            ScreenToClient( frame, &tl );
            ScreenToClient( frame, &br );
            memset( &si, 0, sizeof si );
            si.cbSize = sizeof( SCROLLINFO );
            /* fMask is the question: GetScrollInfo only fills the fields whose
             * bit is set, so a zero mask asks nothing and leaves the structure
             * as the caller left it -- which this verb did, and then printed
             * `range 0..0 page 0 pos 0` as though the bar had answered.  It was
             * the tool reporting its own initialisation, not the control. */
            si.fMask = SIF_ALL;
            /* SB_CTL: the bar of a control is asked through the control's own
             * handle, and GetScrollInfo answers with the position while its
             * return value says whether the structure was filled. */
            ret = GetScrollInfo( bar, SB_CTL, &si );
            /* Both frames of reference, because the two ways this line gets used
             * need different ones: the driver's own arithmetic is in its client,
             * while a screenshot of the thumb is a rectangle of the screen.  The
             * screen origin is here so the crop does not have to be guessed from
             * the window's position plus an assumed border -- the error that made
             * an early version of barprofile.py sample a column beside the bar and
             * report the background as the thumb. */
            printf( "bar: at %d,%d size %dx%d in the client, screen %ldx%ld at %ld,%ld\n",
                    (int) tl.x, (int) tl.y, (int) ( br.x - tl.x ),
                    (int) ( br.y - tl.y ),
                    (long) ( rc.right - rc.left ), (long) ( rc.bottom - rc.top ),
                    (long) rc.left, (long) rc.top );
            printf( "bar: getinfo=%d flags=%04X range %d..%d page %u pos %d  visible=%d enabled=%d\n",
                    ret, (unsigned) si.fMask, si.nMin, si.nMax,
                    (unsigned) si.nPage, si.nPos,
                    IsWindowVisible( bar ), IsWindowEnabled( bar ) );
            }
        else
            {
            const int y = argc > 3 ? atoi( argv[ 3 ] ) : 10;
            RECT rc;
            LONG mid;

            GetWindowRect( bar, &rc );
            /* The middle of the bar in its own coordinates, and asked for after
             * the query: an x of 0 is the bar's left border, a click there is a
             * click on the border rather than the thumb, and the thumb is the
             * full width of the control. */
            mid = ( rc.right - rc.left ) / 2;
            /* PostMessage, not SendMessage, and the reason is a measurement: the
             * first version of these verbs sent, and never came back.  A scroll
             * bar control takes the mouse and runs its own modal message loop
             * from the button-down until the button-up -- SendMessage waits for a
             * handler that does not return until the drag ends, so the sender sat
             * there with the drag held open forever.  A real mouse does not wait
             * for the application to finish thinking, and neither should the tool
             * that stands in for it.  Ordering is still guaranteed: posted
             * messages go to one queue in the order they are posted.
             *
             * What a posted press is worth differs by host, and both were
             * measured.  Under wine it behaves like a held button: 700 ms on the
             * top arrow is 16 SB_LINEUPs, 2 s on the trough is 39 SB_PAGEDOWNs.
             * On the Windows box the same posted press is ONE code and then
             * SB_ENDSCROLL, and a bardrag reports a single SB_THUMBTRACK for the
             * position the thumb already had -- the control's repeat timer and its
             * thumb tracking consult state a message from another process does not
             * carry (its thread's asynchronous mouse state, and the cursor's real
             * position, which is the likely mechanism; this rig can show the
             * difference but not prove the why, since the box will not take real
             * input while LogonUI owns it).  So: on wine these verbs measure a
             * held button; on Windows they measure one press and the code it
             * produces.  A step is still a step -- the box's single SB_LINEUP moved
             * the view 3 lines and the single SB_PAGEDOWN jumped to the bottom --
             * but "it repeats at the right rate" and "a dragged thumb tracks"
             * remain, on the box, owed to a hand or to SendInput. */
            if( strcmp( what, "down" ) == 0 )
                PostMessageA( bar, WM_LBUTTONDOWN, MK_LBUTTON, MAKELONG( mid, y ) );
            else if( strcmp( what, "move" ) == 0 )
                /* MK_LBUTTON in wParam, because the bar is tracking a held
                 * button: an unheld move is a hover and buys nothing. */
                PostMessageA( bar, WM_MOUSEMOVE, MK_LBUTTON, MAKELONG( mid, y ) );
            else if( strcmp( what, "up" ) == 0 )
                PostMessageA( bar, WM_LBUTTONUP, 0, MAKELONG( mid, y ) );
            else if( strcmp( what, "click" ) == 0 )
                {
                PostMessageA( bar, WM_LBUTTONDOWN, MK_LBUTTON, MAKELONG( mid, y ) );
                PostMessageA( bar, WM_LBUTTONUP, 0, MAKELONG( mid, y ) );
                }
            else
                {
                printf( "entrydrive bar: unknown [%s] (info|down|move|up|click)\n", what );
                return 2;
                }
            printf( "bar: %s at y=%d sent\n", what, y );
            }
        }
    else if( strcmp( cmd, "vsb" ) == 0 )
        {
        /* A WM_VSCROLL straight to the frame: the code the bar would send,
         * without the bar's hit-testing in the way.  The two are different tests
         * -- this one is the driver's switch, `bar click` is the control's -- and
         * saying which one was run is what keeps a dead switch from being
         * mistaken for a dead bar. */
        const char *code = argc > 2 ? argv[ 2 ] : "";
        int c = -1;

        if( strcmp( code, "lineup" ) == 0 )
            c = SB_LINEUP;
        else if( strcmp( code, "linedown" ) == 0 )
            c = SB_LINEDOWN;
        else if( strcmp( code, "pageup" ) == 0 )
            c = SB_PAGEUP;
        else if( strcmp( code, "pagedown" ) == 0 )
            c = SB_PAGEDOWN;
        else if( strcmp( code, "thumb" ) == 0 )
            c = SB_THUMBPOSITION;
        else if( strcmp( code, "track" ) == 0 )
            c = SB_THUMBTRACK;
        else if( strcmp( code, "end" ) == 0 )
            c = SB_ENDSCROLL;
        if( c < 0 )
            {
            printf( "entrydrive vsb: unknown [%s] (lineup|linedown|pageup|pagedown|thumb|track|end)\n", code );
            return 2;
            }
        {
        const int pos = argc > 3 ? atoi( argv[ 3 ] ) : 0;
        const HWND bar = FindWindowExA( frame, 0, "SCROLLBAR", 0 );
        const WPARAM wp = (WPARAM) MAKEWPARAM( (WORD) c, (WORD) pos );

        /* lParam names the control that sent it, the way the real message does:
         * a handler that ever asks who is speaking should be able to ask. */
        PostMessageA( frame, WM_VSCROLL, wp, (LPARAM) (long) bar );
        printf( "vsb: code %d pos %d posted\n", c, pos );
        }
        }
    else if( strcmp( cmd, "vsbmany" ) == 0 )
        {
        /* A burst of the same notification, from one process, with the bar's
         * hit-testing and its repeat timer out of the picture entirely.  This
         * exists because a held trough produced two hundred of these in a second
         * and the window then did not; whether the code or the rate was the
         * thing that mattered could not be settled any other way. */
        const char *code = argc > 2 ? argv[ 2 ] : "pagedown";
        const int n = argc > 3 ? atoi( argv[ 3 ] ) : 100;
        const HWND bar = FindWindowExA( frame, 0, "SCROLLBAR", 0 );
        int c = -1, i;

        if( strcmp( code, "lineup" ) == 0 )
            c = SB_LINEUP;
        else if( strcmp( code, "linedown" ) == 0 )
            c = SB_LINEDOWN;
        else if( strcmp( code, "pageup" ) == 0 )
            c = SB_PAGEUP;
        else if( strcmp( code, "pagedown" ) == 0 )
            c = SB_PAGEDOWN;
        if( c < 0 )
            {
            printf( "entrydrive vsbmany: unknown [%s] (lineup|linedown|pageup|pagedown)\n", code );
            return 2;
            }
        for( i = 0; i < n; ++i )
            PostMessageA( frame, WM_VSCROLL, (WPARAM) MAKEWPARAM( (WORD) c, 0 ),
                          (LPARAM) (long) bar );
        printf( "vsbmany: %d x code %d posted\n", n, c );
        }
    else if( strcmp( cmd, "bardrag" ) == 0 )
        {
        /* A whole drag in one run of this program: button down at y0, moves in
         * between, button up at y1.
         *
         * The single-message verb above can do this too, three processes at a
         * time, and that is the reason for the pair rather than the one: a thumb
         * being held is a state, and a state that lives inside the bar's own
         * message handling is better watched with one sender that does not stop
         * between the frames.  Whether the two agree is itself worth knowing, so
         * both are run and both are logged. */
        HWND bar = FindWindowExA( frame, 0, "SCROLLBAR", 0 );
        const int y0 = argc > 2 ? atoi( argv[ 2 ] ) : 10;
        const int y1 = argc > 3 ? atoi( argv[ 3 ] ) : 60;
        const int steps = argc > 4 ? atoi( argv[ 4 ] ) : 4;
        RECT rc;
        LONG mid;
        int i;

        if( bar == 0 )
            {
            printf( "bardrag: the front made no bar\n" );
            return 3;
            }
        GetWindowRect( bar, &rc );
        mid = ( rc.right - rc.left ) / 2;
        /* Posted, with a pause the size of a frame: see the note in `bar` on why
         * a scroll bar must not be Sent to.  The sleep is what makes it a drag
         * rather than a teleport -- the control's own loop reads one message per
         * beat, and the beat is what produces the intermediate thumb positions. */
        PostMessageA( bar, WM_LBUTTONDOWN, MK_LBUTTON, MAKELONG( mid, y0 ) );
        for( i = 1; i <= steps; ++i )
            {
            const int y = y0 + ( ( y1 - y0 ) * i ) / steps;

            Sleep( 80 );
            PostMessageA( bar, WM_MOUSEMOVE, MK_LBUTTON, MAKELONG( mid, y ) );
            }
        Sleep( 80 );
        PostMessageA( bar, WM_LBUTTONUP, 0, MAKELONG( mid, y1 ) );
        printf( "bardrag: %d -> %d in %d step(s) sent\n", y0, y1, steps );
        }
    else if( strcmp( cmd, "framesize" ) == 0 )
        {
        const int w = argc > 2 ? atoi( argv[ 2 ] ) : 640;
        const int h = argc > 3 ? atoi( argv[ 3 ] ) : 400;

        if( SetWindowPos( frame, 0, 0, 0, w, h,
                          SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE ) == 0 )
            fail( "SetWindowPos" );
        }
    else if( strcmp( cmd, "wheel" ) == 0 )
        {
        const int y = argc > 3 ? atoi( argv[ 3 ] ) : 40;
        POINT pt;
        SHORT delta;

        pt.x = 20;
        pt.y = y;
        ClientToScreen( frame, &pt );
        delta = strcmp( joined, "down" ) == 0 ? -120 : 120;
        /* WM_MOUSEWHEEL carries the delta in the HIGH word of wParam, which is
         * not where a first guess put it: casting the delta straight to WPARAM
         * lands it in the low word, and the driver's HIWORD read then sees 0 --
         * neither up nor down, and it takes the down branch.  Measured: every
         * wheel this tool sent arrived as tvision's mwDown, in both directions,
         * until the shift was put in. */
        PostMessageA( frame, 0x020A, (WPARAM) ( (UINT) (SHORT) delta << 16 ),
                      MAKELPARAM( (short) pt.x, (short) pt.y ) );
        }
    else if( strcmp( cmd, "wheelentry" ) == 0 )
        {
        /* The same wheel, aimed at the entry instead of at the frame.
         *
         * Two verbs exist because the driver's rule is about which of the two
         * scrolls: a wheel that arrives at the field is forwarded to the frame, so
         * the transcript pages and the prompt stays where it is.  Sending the wheel
         * to the frame -- as `wheel` does -- cannot tell those two outcomes apart,
         * because the transcript pages either way.  This one lands on the child,
         * which is where a wheel over the prompt actually lands, and the answer is
         * read from whether the application saw a wheel event at all. */
        const int y = argc > 3 ? atoi( argv[ 3 ] ) : 4;
        POINT pt;
        SHORT delta;

        pt.x = 20;
        pt.y = y;
        ClientToScreen( entry, &pt );
        delta = strcmp( joined, "down" ) == 0 ? -120 : 120;
        PostMessageA( entry, 0x020A, (WPARAM) ( (UINT) (SHORT) delta << 16 ),
                      MAKELPARAM( (short) pt.x, (short) pt.y ) );
        }
    else
        {
        printf( "entrydrive: unknown command [%s]\n", cmd );
        return 2;
        }

    if( strcmp( cmd, "geom" ) != 0 && strcmp( cmd, "close" ) != 0 )
        {
        /* Let the target take what was posted before reading it back: the actions
         * post rather than send because a keyboard posts, and a geometry read one
         * microsecond after a post measures the post queue instead of the window.
         * A quarter of a second is not a threshold, it is a pause long enough that
         * the number printed is the number on the screen. */
        Sleep( 250 );
        geom();
        }
    return 0;
}
