/* The first tvision program on a Windows window: what does the classic layer
   still need when the screen is a window?
   ---------------------------------------------------------------------------
   tools/os2/tvhello.cpp asked this question for OS/2 and the answer was a list
   of undefined symbols: the classic classes were compiled, but a program that
   uses them needs a console, and the bodies of THardwareInfo were only where
   the compiler that wrote them was.  This asks the same question of the Win32
   windowed front (tvision/source/winui/hardwwin.cpp), and it asks it the same
   way -- the whole path and nothing extra: construct an application, which
   brings the screen up through the driver; insert a dialog, which marks views
   exposed; draw the desktop, which hands cells to screenWrite; then take
   events, which is the input side.

   Two things make it a different file from the OS/2 one, and both are about the
   window rather than the classes.

   Entry.  A windowed image starts at WinMain, not main: -tW links the windowed
   startup object, which calls WinMain (measured with tools/bcc/probe_winui.cpp).
   So this file has one, and it does the little that main() would have done.
   atui's own GUI image will need the same shim in front of its main(), which is
   a thing to settle when the application is built this way rather than now.

   Mouth.  There is no console to write into, so progress goes to a file beside
   the image -- the driver's log is hardwwin.log and this app's is tvhello.log.
   The two together are the whole evidence: one says what the driver measured and
   painted, the other says what the application saw and received.  Log lines are
   the evidence rather than the exit code, which a GUI image does not give back to
   a caller that has no console either.

   What to look for in tvhello.log: the grid the driver reported and whether
   THardwareInfo::windowed() says True (the application stops drawing its own
   menu bar on that answer); that the desktop drew without the driver refusing;
   and then the events -- keys, including their translated keyCode, and mouse
   moves and clicks in cell coordinates.  Press Escape, or click the close box,
   to finish.

     tools/bcc/bcc-run.sh gui-build tools/bcc/tvhello.cpp
*/

#define Uses_TApplication
#define Uses_TDeskTop
#define Uses_TDialog
#define Uses_TEvent
#define Uses_TKeys
#define Uses_TProgram
#define Uses_THardwareInfo
#define Uses_TRect
#define Uses_TStaticText
#include <tvision/tv.h>

#include <stdio.h>
#include <stdarg.h>
#include <string.h>      // memcpy, strlen: the clipboard strings are this program's
#include <stdlib.h>      // getenv, for ATUI_IGNORE_QUIT

static FILE *logf = 0;

static void say( const char *fmt, ... )
{
    va_list ap;

    if( logf == 0 )
        {
        logf = fopen( "tvhello.log", "w" );
        if( logf == 0 )
            return;
        }
    va_start( ap, fmt );
    vfprintf( logf, fmt, ap );
    va_end( ap );
    fflush( logf );
}

class TvHello : public TApplication
{

public:

    // TProgInit is a virtual base, so the most derived class has to name it:
    // the three create-functions are TProgram's own statics, which is what
    // TApplication passes too.  Forgetting it is E390 "cannot generate default
    // constructor to initialize 'TProgInit'" rather than anything clearer.
    TvHello() :
        TProgInit( &TProgram::initStatusLine,
                   &TProgram::initMenuBar,
                   &TProgram::initDeskTop ),
        TApplication()
    {
    }

};

/* Where the driver's clipboard callback puts its text, and how much of it.  The
 * accept function of requestClipboardText is called with a view that only lives
 * for the call, so anything that outlives it has to be copied here. */
static char gotText[ 256 ];
static int  gotLen;

static void noteClipboard( TStringView text )
{
    gotLen = (int) text.size();
    if( gotLen > (int) sizeof( gotText ) - 1 )
        gotLen = (int) sizeof( gotText ) - 1;
    memcpy( gotText, text.data(), gotLen );
    gotText[ gotLen ] = '\0';
}

static void runApp()
{
    TvHello app;
    TRect area( 10, 4, 66, 14 );
    TDialog *dialog = new TDialog( area, "atui on a Windows window" );
    char line[ 128 ];

    /* What the driver answered, before anything is drawn: the grid, and the one
     * question that decides how the application lays itself out. */
    say( "driver: grid %dx%d, windowed=%d, buttons=%lu\n",
         (int) THardwareInfo::getScreenCols(), (int) THardwareInfo::getScreenRows(),
         (int) THardwareInfo::windowed(),
         (unsigned long) THardwareInfo::getButtonCount() );
    say( "desktop: %dx%d\n", TProgram::deskTop->size.x, TProgram::deskTop->size.y );

    sprintf( line, "A %dx%d cell window: type, click, drag.",
             (int) THardwareInfo::getScreenCols(), (int) THardwareInfo::getScreenRows() );
    dialog->insert( new TStaticText( TRect( 2, 1, 52, 2 ), line ) );
    dialog->insert( new TStaticText( TRect( 2, 3, 52, 4 ),
        "Escape quits.  The close box quits by sending Alt-X." ) );
    dialog->insert( new TStaticText( TRect( 2, 5, 52, 6 ),
        "Every event goes to tvhello.log." ) );
    TProgram::deskTop->insert( dialog );
    TProgram::deskTop->draw();
    say( "drawn: the desktop and one dialog; now taking events\n" );

    /* The clipboard, when asked for.  Two environment variables, because the two
     * directions need different things to be believed.  Reading is only evidence
     * if the text was put there by somebody else -- so the test seeds the host
     * clipboard from outside this process and this program reports what it finds.
     * Writing is only evidence if somebody else can read it back -- so this
     * program writes, leaves the window up, and the text is fetched afterwards
     * from another process.
     *
     * Both go through THardwareInfo rather than the Win32 calls directly, because
     * that is the seam the application uses: an answer of False here is the
     * driver saying it cannot, which is the thing that used to be permanently
     * true of this front. */
    const char *clipWrite = getenv( "ATUI_CLIP_WRITE" );
    const char *clipRead = getenv( "ATUI_CLIP_READ" );

    if( clipWrite != 0 )
        say( "clipboard: write answered %d for [%s]\n",
             (int) THardwareInfo::setClipboardText( TStringView( clipWrite,
                                                                 strlen( clipWrite ) ) ),
             clipWrite );
    if( clipRead != 0 )
        {
        gotLen = 0;
        Boolean got = THardwareInfo::requestClipboardText( &noteClipboard );
        say( "clipboard: read answered %d, %d byte(s) [%.*s]\n", (int) got, gotLen,
             gotLen, gotText );
        }

    /* Twelve real events, because a run that only proves the first key arrives
     * proves the first key arrives.  TProgram::getEvent is a poll: it waits
     * eventWaitTimeout() -- 20 ms -- and returns evNothing when nothing came, so
     * the loop counts the events that are not nothing and stops when an
     * unattended run has gone quiet.
     *
     * Two minutes of the clock, not a count of polls, for two reasons learned the
     * slow way.  A lifetime bound is what made the first two target runs report
     * that no input had arrived: the harness across a network is slower than a
     * minute, and then slower than five, and both times the process had left
     * before the keystrokes did -- a test that times out before the input does is
     * a test of the clock.  And a poll is only 20 ms when the driver is actually
     * waiting: with its window destroyed, one version of this loop went through
     * 6000 polls in under a second, which measures a CPU rather than a timeout.
     * The heartbeat is there so a log says which of the two it is looking at. */
    const unsigned long kIdleMsToGiveUp = 120000;
    int taken = 0;
    unsigned long idleSince = GetTickCount();
    int shownCols = (int) THardwareInfo::getScreenCols();
    int shownRows = (int) THardwareInfo::getScreenRows();

    /* A third of the point of this application is to be deaf on purpose.  The
     * driver injects Alt-X when the window closes and gives the application
     * five seconds to act before it ends the process itself; that grace can only
     * be measured against something that ignores the injected key. */
    const Boolean ignoreQuit = getenv( "ATUI_IGNORE_QUIT" ) != 0;

    /* ATUI_RESIZE_TO=WxH asks for a window of that size at a fixed moment, and a
     * smaller one a little later.  A resize is otherwise unmeasurable except by
     * somebody dragging a title bar, and a path that can only be reached by hand
     * is a path that quietly stops working.  It is done from here, the
     * application's thread, with the ordinary Win32 call, because that is what
     * the window manager would do: the window procedure receives WM_SIZE like any
     * other, and the driver's resize path is not written for a special case. */
    int resizeW = 0, resizeH = 0;
    const char *want = getenv( "ATUI_RESIZE_TO" );

    if( want != 0 && sscanf( want, "%dx%d", &resizeW, &resizeH ) != 2 )
        resizeW = resizeH = 0;
    /* The grow lands about 200 ms in and the shrink about three seconds later:
     * far enough apart that a screenshot can catch the window in each size, which
     * is the only way to see whether what came back after the resize is the
     * application or the debris of the screen it had before. */
    int growPoll = 10, shrinkPoll = 150;
    const char *shrinkAt = getenv( "ATUI_RESIZE_SHRINK_AT" );

    if( shrinkAt != 0 )
        shrinkPoll = atoi( shrinkAt );  // a huge value holds the grown state for
                                        // a photograph: a screenshot across a
                                        // network is slower than three seconds

    for( int poll = 0; taken < 12; ++poll )
        {
        if( poll == growPoll || poll == shrinkPoll )
            {
            const int w = poll == growPoll ? resizeW : resizeW / 2;
            const int h = poll == growPoll ? resizeH : resizeH / 2;
            HWND wnd = FindWindow( "atui", "atui" );

            if( w > 0 && wnd != 0 )
                {
                say( "MoveWindow to %dx%d: %d\n", w, h,
                     (int) MoveWindow( wnd, 40, 30, w, h, TRUE ) );
                }
            }
        if( poll % 500 == 499 )
            say( "alive: %d poll(s), %d event(s), %lu s idle\n", poll + 1, taken,
                 (unsigned long) (GetTickCount() - idleSince) / 1000 );

        /* A resize is not an event this program has to wait for: the driver
         * retells tvision from inside its own window procedure, so the way to see
         * it from an application is to ask what the screen is now and compare.
         * The desktop's size is the number that matters -- it is what the
         * application's layout is built against -- so a resize that changed the
         * driver but not the desktop would show up here as one line and no
         * second. */
        const int cols = (int) THardwareInfo::getScreenCols();
        const int rows = (int) THardwareInfo::getScreenRows();
        if( cols != shownCols || rows != shownRows )
            {
            say( "grid now %dx%d, desktop %dx%d\n", cols, rows,
                 TProgram::deskTop->size.x, TProgram::deskTop->size.y );
            shownCols = cols;
            shownRows = rows;
            }
        TEvent event;

        app.getEvent( event );
        if( event.what == evNothing )
            {
            if( GetTickCount() - idleSince >= kIdleMsToGiveUp )
                {
                say( "two minutes with nothing: giving up\n" );
                break;
                }
            continue;
            }
        ++taken;
        idleSince = GetTickCount();

        if( (event.what & evKeyDown) != 0 )
            say( "event %d: key what=%04X keyCode=%04X char=%02X state=%04X\n", taken,
                 event.what, event.keyDown.keyCode, event.keyDown.charScan.charCode,
                 event.keyDown.controlKeyState );
        else if( (event.what & evMouse) != 0 )
            say( "event %d: mouse what=%04X at %d,%d buttons=%02X flags=%02X wheel=%d\n",
                 taken, event.what, event.mouse.where.x, event.mouse.where.y,
                 event.mouse.buttons, event.mouse.eventFlags, event.mouse.wheel );
        else
            say( "event %d: what=%04X command=%04X\n", taken, event.what,
                 event.message.command );

        /* Two ways a tvision application is told to leave: the key the driver
         * injects when the window closes, and the command that key becomes once
         * the hotkey table has had it (what the close box really delivers is
         * evCommand/cmQuit, seen as `what=0100 command=0001' on the target).
         * Treating only the key as a quit is how a closed window left this
         * program running for its whole timeout with its window gone. */
        const Boolean quitAsked =
            ((event.what & evKeyDown) != 0
             && (event.keyDown.keyCode == kbEsc
                 || event.keyDown.keyCode == kbAltX
                 || event.keyDown.keyCode == kbCtrlQ))
            || ((event.what & evCommand) != 0 && event.message.command == cmQuit);
        if( quitAsked )
            {
            say( "quit seen%s\n", ignoreQuit ? " (ignored: ATUI_IGNORE_QUIT)" : "" );
            if( !ignoreQuit )
                break;
            }
        }
    say( "exiting after %d event(s): the driver's destructor gets the last words\n",
         taken );
}

/* A windowed image's entry point.  -tW's startup object calls this; the arguments
 * arrive as one command-tail string, which this program has no use for beyond
 * saying that it arrived. */
extern "C" int APIENTRY WinMain( HINSTANCE hInst, HINSTANCE hPrev,
                                 LPSTR lpCmd, int nShow )
{
    (void) hInst; (void) hPrev; (void) nShow;

    say( "tvhello: starting, command line [%s]\n", lpCmd != 0 ? lpCmd : "(none)" );
    runApp();
    if( logf != 0 )
        fclose( logf );
    return 0;
}
