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
     entrydrive menu                    the frame's menu bar, read off the menu
                                        object: positions, ids, separators,
                                        check marks, and the text as held
     entrydrive menucmd <id>            WM_COMMAND for that id, posted: a menu
                                        pick with no mouse and no keyboard
     entrydrive menupop <letter>        SC_KEYMENU for that menu mnemonic: the
                                        popup opens as a window that can be
                                        found, measured and captured
     entrydrive menuend                 WM_CANCELMODE: out of menu mode again
     entrydrive dlgclick <word> <text>  BM_CLICK to the button labelled <text>, or
                                        labelled #<control id>, in the window
                                        whose title contains <word>
     entrydrive menubar [x] [h]         WM_NCLBUTTONDOWN with HTMENU, x px from
                                        the client's left edge and h/2 above its
                                        top: a menu-bar click with no pointer
     entrydrive focus [word]           who holds the keyboard: the foreground
                                        window's focus by thread, or the named
                                        window's, plus every child with its class,
                                        id, label, and TABSTOP/GROUP/DISABLED --
                                        the map a real Tab walk is measured on
     entrydrive wins                    every top-level window with its class:
                                        the answer to what two verbs guessed at
     entrydrive grid                    ask the driver to write the grid it is
                                        showing into its own log: the transcript
                                        has no outside reader (PrintWindow paints
                                        nothing), so this is the box's only way to
                                        see what the application actually says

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

static void printEscaped( const char *what, const char *p )
{
    printf( "%s: \"", what );
    for( ; *p != '\0'; ++p )
        {
        unsigned char c = (unsigned char) *p;
        if( c == '\t' )
            fputs( "\\t", stdout );
        else if( c == '\r' )
            fputs( "\\r", stdout );
        else if( c == '\n' )
            fputs( "\\n", stdout );
        else if( c < 0x20 || c >= 0x7F )
            printf( "\\x%02X", c );
        else
            putchar( c );
        }
    fputs( "\"\n", stdout );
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
        /* The text itself, by both ways an outside process can ask for it, each
         * printed with its own return value.  This is the fix for a line that
         * reported an empty field for a fortnight: GetWindowTextW answered zero
         * characters on wine and on the box while WM_GETTEXTLENGTH, one line above
         * it in this same print, counted one, two, three characters as fast as real
         * keys typed them, and the FNV-1a below printed 811c9dc5 -- its offset
         * basis, which is what it prints for an empty string.  So the record held
         * a number that looked like a measurement of the text and was a measurement
         * of the call.  SendMessageA with WM_GETTEXT is the very message the first
         * reader sends internally, and it is the one that reaches this edit; both
         * numbers stay in the print, because a reader of a log has to be able to
         * see which line it is trusting and whether the other has started working.
         *
         * The band, a static, has always read fine through GetWindowTextW: its text
         * is the window text.  An edit's is not, and that is the difference this
         * line was built without. */
        wide[ 0 ] = 0;
        n = (int) GetWindowTextW( entry, wide, (int) (sizeof wide / sizeof wide[ 0 ]) - 1 );
        printf( "entry GetWindowTextW: %d wide char(s), error %lu\n", n,
                (unsigned long) GetLastError() );
        narrow[ 0 ] = 0;
        len = (int) SendMessageA( entry, WM_GETTEXT,
                                  (WPARAM) (sizeof narrow - 1), (LPARAM) narrow );
        printf( "entry WM_GETTEXT(A): %d byte(s), error %lu\n", len,
                (unsigned long) GetLastError() );
        if( len <= 0 && n > 0 )
            {
            /* Only if the narrow ask failed: into the page the front uses, on the
             * code page winuiWideToText is documented to use, so a hash means the
             * same thing on both hosts. */
            WideCharToMultiByte( CP_OEMCP, 0, wide, -1, narrow,
                                 (int) sizeof narrow - 1, 0, 0 );
            }
        printEscaped( "entry text", narrow );
        printf( "entry bytes: %d hash %08lx\n", (int) strlen( narrow ),
                hash82( narrow ) );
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

/* Every top-level window, with what this tool needs to name one later.
 *
 * Both `menupop` and `dlgclick` start by finding a window from outside the
 * application, and the first runs of both failed to find windows that xwininfo
 * could see -- which is a fact about this tool's assumptions, not about the
 * front.  Guessing at the class of a dialog (#32768) or of a menu popup is
 * exactly the kind of assumption this port has been made the hard way, so this
 * prints the truth instead: class, title, visibility, rectangle and process,
 * for every top-level window, which answers "what is this window's class"
 * without a second guess.  Windows without a title are printed as such, since
 * a menu popup has none and that is the interesting case. */
static void listTopWindows( void )
{
    HWND w = 0;
    int n = 0;

    while( (w = FindWindowExA( 0, w, 0, 0 )) != 0 )
        {
        char cls[ 80 ], title[ 128 ];
        RECT rc;
        DWORD pid = 0;
        int len;

        cls[ 0 ] = title[ 0 ] = 0;
        GetClassNameA( w, cls, (int) sizeof cls - 1 );
        len = GetWindowTextA( w, title, (int) sizeof title - 1 );
        /* Checked, not assumed: a message-only window has no rectangle, and
         * printing whatever the RECT held before the call failed is how the
         * first version of this printed widths of 4248298 -- which was not a
         * width but the address of a string literal, because the format had one
         * %s fewer than the arguments. */
        if( GetWindowRect( w, &rc ) == 0 )
            SetRectEmpty( &rc );
        GetWindowThreadProcessId( w, &pid );
        printf( "win: 0x%lx %s%s%s%s%s %ldx%ld+%ld+%ld pid %lu\n",
                (unsigned long) (void *) w,
                IsWindowVisible( w ) ? "" : "(hidden) ",
                cls[ 0 ] ? cls : "(no class)",
                len > 0 ? " \"" : "", len > 0 ? title : "", len > 0 ? "\"" : "",
                (long) ( rc.right - rc.left ), (long) ( rc.bottom - rc.top ),
                (long) rc.left, (long) rc.top, (unsigned long) pid );
        ++n;
        }
    printf( "win: %d top-level window(s) seen\n", n );
}

/* The frame's menu, printed from the top down, as an outside process can read
 * it.  Depth is the nesting level and the recursion stops at two: this front's
 * menu is bar/popup/item and nothing deeper.
 *
 * Indentation is two literal spaces rather than a `%*s` width, because that
 * conversion is what made the first version of this print nothing at all and
 * every number after the first come out as a string: one `%s` in the format
 * fewer than there were arguments, and BC5's printf takes the arguments in the
 * order it is given them without complaining. */
static void dumpMenu( HMENU m, int depth )
{
    const int n = GetMenuItemCount( m );
    const char *pad = depth > 0 ? "  " : "";
    char text[ 160 ];
    int i;

    for( i = 0; i < n; ++i )
        {
        const UINT st = GetMenuState( m, (UINT) i, MF_BYPOSITION );
        int len;

        if( st == (UINT) -1 )
            {
            printf( "menu: %s[%d] unreadable, error %lu\n", pad, i,
                    (unsigned long) GetLastError() );
            continue;
            }
        len = GetMenuStringA( m, (UINT) i, text, (int) sizeof text - 1,
                              MF_BYPOSITION );
        text[ len > 0 ? len : 0 ] = 0;
        /* A popup's id is -1: measured on both hosts, and the reason the ids in
         * atuipm.rc that belong to submenus (File 1100, Sessions 1300, About
         * 1200) have no counterpart in this front's menu. */
        printf( "menu: %s[%d] id=%ld %s%s%s%s\"%s\"\n", pad, i,
                (long) GetMenuItemID( m, i ),
                ( st & MF_POPUP )     ? "popup "     : "",
                ( st & MF_SEPARATOR ) ? "separator " : "",
                ( st & MF_CHECKED )   ? "CHECKED "   : "",
                ( st & MF_GRAYED )    ? "grayed "    : "",
                text );
        if( ( st & MF_POPUP ) != 0 && depth < 2 )
            dumpMenu( GetSubMenu( m, i ), depth + 1 );
        }
}

/* Which control actually holds the keyboard, read from outside the process.
 *
 * The dialog pass recorded this as the thing it could not have: the only call that
 * reports another thread's focus is GetGUIThreadInfo, and BC5's windows.h has
 * never heard of it.  That is true of the *declaration*.  The entry point is in
 * user32 on every system this front runs on, and a harness is not the front --
 * atui.exe must not import a name an era box may lack, while a tool that runs
 * where the tester runs can ask for the name at run time and say out loud when the
 * answer is no.  Hence LoadLibrary and GetProcAddress rather than a prototype and
 * a link: an image that will not load is silent, and one that prints that this
 * user32 has no such call is a measurement of the absence.
 *
 * The struct is the public one, spelled here because no header this SDK has seen
 * contains it: cbSize, a flags word, then the six windows in the order winuser.h
 * gives them and the caret rectangle last.  A wrong layout is not a compile error,
 * so the size goes in the field the call checks and a rejected call is printed as
 * a failed call rather than read as an empty answer.  That guard earned its keep
 * the first time this ran: the flags word was missing, cbSize said 44 where the
 * system wanted 48, and the pass got error 87 on a window that plainly had a focus
 * -- which reads as a broken instrument, the true report, instead of the
 * "nothing has the focus" a silent zero would have become. */
typedef struct ATUI_GUIINFO {
    DWORD cbSize;
    DWORD flags;
    HWND hwndActive;
    HWND hwndFocus;
    HWND hwndCapture;
    HWND hwndMenuOwner;
    HWND hwndMoveSize;
    HWND hwndCaret;
    RECT rcCaret;
} ATUI_GUIINFO;

typedef BOOL (WINAPI *GuiThreadInfoProc)( DWORD idThread, ATUI_GUIINFO *info );

static HWND gKids[ 64 ];
static int gKidCount = 0;
static HWND gFocused = 0;

static BOOL CALLBACK collectKid( HWND c, LPARAM l )
{
    if( gKidCount < (int) (sizeof gKids / sizeof gKids[ 0 ]) )
        gKids[ gKidCount++ ] = c;
    return TRUE;
}

/* The two style words that decide whether the Tab key can stop on a control at
 * all, spelled out next to its class, id and label: a walk that lands somewhere
 * unexpected is only evidence once the reader can see whether the control was ever
 * a stop, and a disabled control is a stop the dialog manager skips.
 *
 * CHECKED is here for the same reason and measured the same way, because a radio
 * group turns out to be one tab stop rather than two, and which of its buttons is
 * the stop is which of them is checked: without the check state in the map, the
 * Theme dialog looks like it lost a stop.  BM_GETCHECK is asked with
 * SendMessageTimeout so a target that is busy thinking cannot take this reader
 * down with it, and the constants are spelled as numbers with their names in
 * comments: BC5 has BST_CHECKED but this file has decided not to depend on which
 * names a 1997 SDK happens to have. */
static void printControl( const char *mark, HWND c )
{
    char cls[ 60 ], text[ 60 ];
    LONG st;
    DWORD got = 0;   /* LPDWORD, not DWORD_PTR: BC5's SendMessageTimeout predates them */
    const char *check = "";

    if( c == 0 )
        {
        printf( "focus: %s(none)\n", mark );
        return;
        }
    GetClassNameA( c, cls, (int) sizeof cls - 1 );
    cls[ sizeof cls - 1 ] = 0;
    GetWindowTextA( c, text, (int) sizeof text - 1 );
    text[ sizeof text - 1 ] = 0;
    st = GetWindowLong( c, GWL_STYLE );
    if( SendMessageTimeoutA( c, BM_GETCHECK, 0, 0, SMTO_ABORTIFHUNG, 200, &got )
        && got == 1 /* BST_CHECKED */ )
        check = " CHECKED";
    printf( "focus: %s[%s] id=%ld%s%s%s%s%s 0x%08lX \"%s\"\n", mark, cls,
            (long) GetDlgCtrlID( c ),
            ( st & WS_TABSTOP ) ? " TABSTOP" : "        ",
            ( st & WS_GROUP ) ? " GROUP" : "",
            ( st & WS_DISABLED ) ? " DISABLED" : "",
            check,
            c == gFocused ? " <---- focused" : "",
            (unsigned long) c, text );
}

int main( int argc, char **argv )
{
    const char *cmd;
    char joined[ 4200 ];
    int i, first;

    if( argc < 2 )
        {
        printf( "usage: entrydrive geom|set|paste|type|enter|page|alt|click|framesize|wheel|wheelentry|framechar|close|bar|bardrag|vsb|vsbmany|menu|menucmd|menupop|menuend|menubar|dlgclick|focus|grid|wins\n" );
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
        && strcmp( cmd, "vsb" ) != 0 && strcmp( cmd, "vsbmany" ) != 0
        && strcmp( cmd, "menu" ) != 0 && strcmp( cmd, "menucmd" ) != 0
        && strcmp( cmd, "menupop" ) != 0 && strcmp( cmd, "menuend" ) != 0
        && strcmp( cmd, "menubar" ) != 0 && strcmp( cmd, "wins" ) != 0
        && strcmp( cmd, "grid" ) != 0
        && strcmp( cmd, "dlgclick" ) != 0
        && strcmp( cmd, "focus" ) != 0 )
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
         * ran out of patience, which is the difference these lines can show.
         *
         * With a title, it is some other window's close box: a kit dialog, for
         * instance, which the menu now opens and which nothing else in this tool
         * can dismiss without a pointer.  Posted rather than sent, because a
         * dialog's WM_CLOSE ends a modal loop and a sender that asks for that
         * synchronously has no reason to expect to be told when. */
        if( argc > 2 )
            {
            HWND w = FindWindowA( 0, joined );

            if( w == 0 )
                {
                printf( "close: no window titled [%s]\n", joined );
                return 3;
                }
            PostMessageA( w, WM_CLOSE, 0, 0 );
            printf( "close: WM_CLOSE posted to [%s]\n", joined );
            }
        else
            SendMessageA( frame, WM_CLOSE, 0, 0 );
        }
    else if( strcmp( cmd, "bar" ) == 0 )
        {
        /* The transcript's bar, driven by its own mouse messages.
         *
         * Why messages and not the real pointer, which is reachable on both
         * hosts after all -- XTEST on the wine host, SetCursorPos and
         * mouse_event through PowerShell in the box's own session, both measured
         * and written up with their date: a message names the pixel it means and
         * arrives when it is told to, so a pass can ask the bar the same question
         * two hundred times at a rate no hand keeps, and can ask about a pixel a
         * hand would not aim at.  The real pointer is the witness that these
         * messages are the ones a hand would send; it cannot be the only test,
         * and this cannot be the witness for it.  What each arrangement does with
         * a held button differs by host and is recorded where it was measured,
         * because a comment is the wrong place to keep two timers straight.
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
    else if( strcmp( cmd, "menu" ) == 0 )
        {
        /* What the frame is wearing, item by item, read back from the menu
         * object rather than from the source that built it: positions, ids,
         * separators, check marks and greyed items, and the text between the
         * ampersands as the menu holds it.  The check marks are the reason this
         * verb exists: the Sessions rows are the store's copy, and "the menu
         * follows the store" is a claim about a mark on a row nobody can point a
         * message at. */
        HMENU m = GetMenu( frame );

        if( m == 0 )
            {
            printf( "menu: the frame has no menu bar\n" );
            return 3;
            }
        if( GetMenuItemCount( m ) <= 0 )
            {
            /* A non-null handle that reads as an empty menu, which is what wine
             * answers: the number came back (0x2005e there), GetMenuItemCount said
             * 0, and no error was set to say the read had not happened.  On the
             * Windows 10 target the same call reads three items, so this is a
             * difference between the two hosts rather than a property of menus --
             * and it is the reason the driver logs its own dump as well: the log
             * is the same record on both. */
            printf( "menu: GetMenu gave 0x%lx and GetMenuItemCount says 0 with no error set\n"
                    "        (wine reads a foreign menu as empty; the Windows target reads its\n"
                    "        items).  The driver's own `menu built' / `menu rows' lines are the\n"
                    "        record either way, and `menupop <letter>' shows the popup's window.\n",
                    (unsigned long) (void *) m );
            return 3;
            }
        dumpMenu( m, 0 );
        }
    else if( strcmp( cmd, "menucmd" ) == 0 )
        {
        /* A pick, delivered the way a pick is delivered: WM_COMMAND to the
         * frame, the id in the low word and 0 in the high one -- 0 because a
         * menu command has no notification code, which is how the driver tells a
         * pick from the field's EN_CHANGE.
         *
         * Posted.  The bar taught this lesson and the menu is the same shape: a
         * pick whose command opens a dialog puts a modal loop on the target's
         * stack, and a SendMessage would sit in it; the provider dialog alone is
         * enough to hang the sender forever. */
        const int id = argc > 2 ? atoi( argv[ 2 ] ) : 0;

        PostMessageA( frame, WM_COMMAND, (WPARAM) MAKEWPARAM( (WORD) id, 0 ), 0 );
        printf( "menucmd: WM_COMMAND id %d posted\n", id );
        }
    else if( strcmp( cmd, "menupop" ) == 0 )
        {
        /* Open one of the frame's popups with the keyboard's own door: a
         * WM_SYSCOMMAND of SC_KEYMENU carrying the menu's mnemonic character is
         * what Alt+letter turns into, and it needs no pointer and no real key.
         *
         * The reason for the verb is the one in `menu`'s comment: menu handles
         * do not cross a process boundary, so the outside reader for a menu is
         * its window.  A popup in tracking mode is a window of class #32768, and
         * a window can be found, measured and captured.  It is also a modal
         * loop in the target -- which is itself the thing worth knowing, and
         * what the driver's beat counter will show while it is up. */
        const char c = joined[ 0 ] ? (char) tolower( joined[ 0 ] ) : 'f';

        PostMessageA( frame, WM_SYSCOMMAND, (WPARAM) 0xF102 /* SC_KEYMENU */,
                      (LPARAM) (DWORD) (UINT) c );
        printf( "menupop: SC_KEYMENU '%c' posted\n", c );
        Sleep( 400 );
        {
        HWND pop = FindWindowExA( 0, 0, "#32768", 0 );
        RECT rc;

        if( pop == 0 )
            {
            printf( "menupop: no popup window appeared; every top-level window:\n" );
            listTopWindows();
            }
        else
            {
            GetWindowRect( pop, &rc );
            printf( "menupop: popup at %ld,%ld size %ldx%ld\n",
                    (long) rc.left, (long) rc.top,
                    (long) ( rc.right - rc.left ), (long) ( rc.bottom - rc.top ) );
            }
        }
        }
    else if( strcmp( cmd, "menuend" ) == 0 )
        {
        /* Out of menu mode: WM_CANCELMODE is the documented way to tell a window
         * to drop whatever modal tracking it is in, and a menu that is still
         * there afterwards is reported, not assumed to have gone. */
        PostMessageA( frame, WM_CANCELMODE, 0, 0 );
        Sleep( 400 );
        printf( "menuend: popup %s after WM_CANCELMODE\n",
                FindWindowExA( 0, 0, "#32768", 0 ) == 0 ? "gone" : "still up" );
        }
    else if( strcmp( cmd, "grid" ) == 0 )
        {
        /* Ask the driver to write what it is showing into its own log.
         *
         * This verb exists because the transcript has no outside reader on the
         * Windows target.  PrintWindow returns TRUE for the frame and paints a
         * blank bitmap -- measured, with the pixel count in the pass log --
         * because the grid is ExtTextOut'd from the driver's shadow and lives in
         * no object the system can draw on request; the band is a static and can
         * be read, the grid cannot, and there is no MSAA here to ask.  What the
         * driver can do is say what it holds, so the request is a message and the
         * answer is `grid:' lines in hardwwin.log beside all the other evidence.
         *
         * The message is the same registered string in both programs, which is
         * what makes it the same message: RegisterWindowMessageA gives a string
         * the same number for every caller and allocates well above WM_USER --
         * measured on wine, 0xC02D twice for one string and 0xC02E for a string
         * one character longer, with WM_USER at 0x0400 for scale.  The old
         * spelling is deliberately not used: BC5's headers do not declare
         * RegisterClipboardMessage at all, and in later SDKs it is not a call but
         * the constant WM_USER+501, so the two spellings are two different
         * messages that read the same in a source file. */
        const UINT m = RegisterWindowMessageA( "atui.dumpgrid" );

        if( m == 0 )
            {
            printf( "entrydrive: grid: RegisterWindowMessage failed, error %lu\n",
                    (unsigned long) GetLastError() );
            return 3;
            }
        if( m < 0xC000 )
            {
            /* Below the registered range means the two programs did not get the
             * number they believe they share, and a dump that silently never
             * happens is worse than a verb that refuses to post. */
            printf( "entrydrive: grid: 0x%04X is not in the registered range: not posting\n",
                    (unsigned) m );
            return 3;
            }
        printf( "grid: posted 0x%04X to the frame; the rows come back in the driver's log\n",
                (unsigned int) m );
        PostMessageA( frame, m, 0, 0 );
        }
    else if( strcmp( cmd, "dlgclick" ) == 0 )
        {
        /* Press a dialog's button: find the dialog by a word in its title, the
         * button by its own text, and post the button's own click.
         *
         * The menu's rows are the store's copy, and the only way to change the
         * store without a pointer is the dialog that manages it -- so measuring
         * "the rows follow" needs this.  BM_CLICK is what a click is to a
         * button: the same notification the mouse produces, with the button's
         * own id, and posted for the same reason everything else here is posted.
         *
         * Two ways of naming the dialog and two of naming the button, because the
         * first attempt at each failed in a way worth recording.  The title is
         * matched as a substring of any top-level window rather than looked up
         * exactly: exact lookup needs quotes, and BC5's startup splits arguments
         * on spaces whatever the quoting looks like.  And every class is walked
         * rather than just #32768, because the first version asked only for that
         * class and found nothing while a dialog that xwininfo could see was on
         * screen -- the class of a window this tool did not make is not something
         * to guess at, which is why a failure prints all of them.  The button may
         * be named by its text or by `#<control id>`: the ids are in dlgres.h, an
         * id needs no quoting, and it cannot disagree with a translated label.
         *
         * Usage: dlgclick <word in title> <button text...>
         *        dlgclick <word in title> #<control id> */
        HWND dlg = 0, btn = 0, prev = 0;
        char label[ 80 ];
        char title[ 200 ];
        int i;

        if( argc < 4 )
            {
            printf( "dlgclick: needs a word from the dialog title and a button text\n" );
            return 2;
            }
        /* The button label is the remaining arguments rejoined: button texts are
         * two words sometimes and BC5's startup has already split them. */
        label[ 0 ] = 0;
        for( i = 3; i < argc; ++i )
            {
            if( label[ 0 ] )
                strncat( label, " ", sizeof label - strlen( label ) - 1 );
            strncat( label, argv[ i ], sizeof label - strlen( label ) - 1 );
            }

        while( (prev = FindWindowExA( 0, prev, 0, 0 )) != 0 )
            {
            title[ 0 ] = 0;
            GetWindowTextA( prev, title, (int) sizeof title - 1 );
            if( strstr( title, argv[ 2 ] ) != 0 )
                {
                dlg = prev;
                break;
                }
            }
        if( dlg == 0 )
            {
            printf( "dlgclick: no top-level window with [%s] in its title; all of them:\n",
                    argv[ 2 ] );
            listTopWindows();
            return 3;
            }
        if( label[ 0 ] == '#' )
            btn = GetDlgItem( dlg, atoi( label + 1 ) );
        else
            btn = FindWindowExA( dlg, 0, 0, label );
        if( btn == 0 )
            {
            printf( "dlgclick: [%s] has no button [%s]\n", title, label );
            return 3;
            }
        PostMessageA( btn, BM_CLICK, 0, 0 );
        printf( "dlgclick: BM_CLICK posted to [%s] in [%s]\n", label, argv[ 2 ] );
        }
    else if( strcmp( cmd, "focus" ) == 0 )
        {
        /* Who holds the keyboard, and where the Tab key is allowed to stop.
         *
         * The template's order has been read out of the resource script and out of
         * a posted WM_KEYDOWN; what neither shows is that a real Tab key reaches
         * the control the template names, in the order it names them, on the host
         * the user is in front of.  That needs the focus, which lives in the other
         * process's thread, and it needs the answer without a guess in it: so this
         * prints the foreground window's own focus, then every child of the window
         * in the order EnumChildWindows reports -- which is the child z-order, NOT
         * a promise about the template, which is exactly why the walk below is the
         * measurement and this list is only its map.
         *
         * With an argument, the window is the first top-level whose title contains
         * it, which is how a pass names a dialog; without one it is the foreground
         * window, which is itself a fact worth printing before a Tab walk. */
        HWND w = GetForegroundWindow();
        char title[ 200 ];
        DWORD pid = 0, tid;
        GuiThreadInfoProc gtii = 0;
        ATUI_GUIINFO gi;
        HMODULE u32;
        int i;

        if( argc > 2 )
            {
            HWND prev = 0;
            w = 0;
            while( (prev = FindWindowExA( 0, prev, 0, 0 )) != 0 )
                {
                char t[ 200 ];
                t[ 0 ] = 0;
                GetWindowTextA( prev, t, (int) sizeof t - 1 );
                if( strstr( t, argv[ 2 ] ) != 0 )
                    {
                    w = prev;
                    break;
                    }
                }
            if( w == 0 )
                {
                printf( "focus: no top-level window with [%s] in its title\n", argv[ 2 ] );
                listTopWindows();
                return 3;
                }
            }
        if( w == 0 )
            {
            printf( "focus: there is no foreground window\n" );
            return 3;
            }
        title[ 0 ] = 0;
        GetWindowTextA( w, title, (int) sizeof title - 1 );
        tid = GetWindowThreadProcessId( w, &pid );
        printf( "focus: window 0x%08lX \"%s\" thread %lu pid %lu visible=%d enabled=%d foreground=%d\n",
                (unsigned long) w, title, (unsigned long) tid, (unsigned long) pid,
                IsWindowVisible( w ), IsWindowEnabled( w ), w == GetForegroundWindow() );

        u32 = LoadLibraryA( "user32" );
        gtii = u32 != 0 ? (GuiThreadInfoProc) GetProcAddress( u32, "GetGUIThreadInfo" ) : 0;
        if( gtii == 0 )
            {
            /* Said out loud, because the alternative is an empty focus line that a
             * reader files as "nothing has the focus". */
            printf( "focus: this user32 has no GetGUIThreadInfo: nothing here can say who holds the keyboard\n" );
            return 3;
            }
        memset( &gi, 0, sizeof gi );
        gi.cbSize = sizeof gi;
        if( !gtii( tid, &gi ) )
            {
            printf( "focus: GetGUIThreadInfo(%lu) failed, error %lu\n",
                    (unsigned long) tid, (unsigned long) GetLastError() );
            return 3;
            }
        gFocused = gi.hwndFocus;
        printControl( "thread focus ", gi.hwndFocus );
        printControl( "active window ", gi.hwndActive );
        printControl( "capture       ", gi.hwndCapture );

        gKidCount = 0;
        /* The cast is BC5's, not the API's: this SDK's winuser.h declares the
         * callback as taking (HWND, LPARAM) while the enum it names in the
         * parameter is the old unspecified-args form, and the C++ compiler
         * believes the parameter.  The function called at run time is the two
         * arguments the system actually passes. */
        EnumChildWindows( w, (WNDENUMPROC) collectKid, 0 );
        printf( "focus: %d child(ren) of \"%s\", in EnumChildWindows order (the child z-order, not a promise)\n",
                gKidCount, title );
        for( i = 0; i < gKidCount; ++i )
            {
            char mark[ 8 ];
            sprintf( mark, "  %2d", i + 1 );
            printControl( mark, gKids[ i ] );
            }
        }
    else if( strcmp( cmd, "wins" ) == 0 )
        {
        /* What is on the desktop, by class as well as title: the answer to the
         * question two other verbs got wrong by guessing. */
        listTopWindows();
        }
    else if( strcmp( cmd, "menubar" ) == 0 )
        {
        /* Click the frame's menu bar at a point, with no pointer.
         *
         * Two ways of opening a popup were tried before this one and neither
         * worked: SC_KEYMENU carrying the mnemonic posted to the frame produced no
         * popup window at all, and a key on the keyboard cannot reach a menu here
         * whatever it is posted to, because the front's window procedure
         * translates every key for the grid and does not pass it on.  What a mouse
         * does is a different message entirely: the bar is non-client area, so the
         * click arrives as WM_NCLBUTTONDOWN carrying the hit-test code HTMENU, and
         * the default handler takes it from there into the menu's own loop.  This
         * posts that message, with the point computed from the two rectangles this
         * tool can read -- the bar sits in the non-client strip directly above the
         * client area, so its centre is menuH/2 above the client's top edge -- and
         * reports whatever window appeared afterwards, by comparing the desktop
         * before with the desktop after.
         *
         * Which item the point lands on is the system's decision, not this tool's:
         * pass the x offset from the client's left edge, and the menu's height as
         * the driver measured it, and the point is reproducible.  Posted, as ever,
         * because the menu's loop is modal and a sender that waits for it waits for
         * the user. */
        const int xoff = argc > 2 ? atoi( argv[ 2 ] ) : 8;
        const int menuH = argc > 3 ? atoi( argv[ 3 ] ) : 20;
        HWND before[ 40 ], pop = 0, seen = 0, cur = 0;
        RECT wr;
        POINT tl;
        int nBefore = 0, i, found = 0;
        char cls[ 64 ];

        while( nBefore < 40 && ((seen = FindWindowExA( 0, seen, 0, 0 )) != 0) )
            before[ nBefore++ ] = seen;

        GetWindowRect( frame, &wr );
        tl.x = 0;
        tl.y = 0;
        ClientToScreen( frame, &tl );
        {
        const LPARAM p = (LPARAM) MAKELONG( (short) (tl.x + xoff),
                                           (short) (tl.y - menuH / 2) );

        PostMessageA( frame, WM_NCLBUTTONDOWN, (WPARAM) 4 /* HTMENU */, p );
        PostMessageA( frame, WM_NCLBUTTONUP,   (WPARAM) 4 /* HTMENU */, p );
        printf( "menubar: HTMENU click at %ld,%ld (client top %ld,%ld, window %ldx%ld)\n",
                (long) (tl.x + xoff), (long) (tl.y - menuH / 2),
                (long) tl.x, (long) tl.y,
                (long) ( wr.right - wr.left ), (long) ( wr.bottom - wr.top ) );
        }
        Sleep( 600 );
        cur = 0;
        while( (cur = FindWindowExA( 0, cur, 0, 0 )) != 0 )
            {
            for( i = 0; i < nBefore; ++i )
                if( before[ i ] == cur )
                    break;
            if( i == nBefore )
                {
                cls[ 0 ] = 0;
                GetClassNameA( cur, cls, (int) sizeof cls - 1 );
                if( GetWindowRect( cur, &wr ) == 0 )
                    SetRectEmpty( &wr );
                printf( "menubar: appeared 0x%lx %s %ldx%ld at %ld,%ld%s\n",
                        (unsigned long) (void *) cur, cls,
                        (long) ( wr.right - wr.left ), (long) ( wr.bottom - wr.top ),
                        (long) wr.left, (long) wr.top,
                        pop == 0 ? " (first)" : "" );
                if( pop == 0 )
                    pop = cur;
                ++found;
                }
            }
        if( found == 0 )
            {
            printf( "menubar: nothing appeared; every top-level window:\n" );
            listTopWindows();
            }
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

    if( strcmp( cmd, "geom" ) != 0 && strcmp( cmd, "close" ) != 0
        && strcmp( cmd, "menu" ) != 0 && strcmp( cmd, "menupop" ) != 0
        && strcmp( cmd, "menuend" ) != 0 && strcmp( cmd, "grid" ) != 0
        && strcmp( cmd, "focus" ) != 0 )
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
