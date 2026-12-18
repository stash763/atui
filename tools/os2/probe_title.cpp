// probe_title.cpp -- what a PM message queue has to do with window text.
//
// Measured on the box 2026-12-18 with the shipping image and a scripted model:
// `windows` answered five top-level windows with the geometry right (the image's
// own frame at 244x180 662x505, the desktop folder, PM's own bar) and `""` as
// the title of every one of them; `app_get_text` on the image's own frame --
// whose title bar reads "atui" -- answered "(nothing)"; and `window_wait` for
// 'cmd' timed out against a CMD.EXE window that was on the screen the whole
// time. Classes came back fine (`XWPCenterFrame`, `wpFolder window`, and atui's
// own client reads `AtuiGroup`), so the enumeration is not the problem: the text
// read is. The capture in the same run wrote a correct 1152x864 BMP, and
// geometry and class arrive on the same thread without complaint -- so whatever
// it is, it is specific to the two text calls.
//
// The first run of this probe (2026-12-18, 01:4x) answered the question, and the
// answer was not about text at all:
//
//   A. WinInitialize only, no message queue on the thread: every window answers
//      length=0 query=0 with WinGetLastError left at 0x00081036, which pmerr.h
//      spells PMERR_NO_MSG_QUEUE.
//   B. The same thread after one WinCreateMsgQueue call: the same windows answer
//      `atui`, `CMD.EXE`, `TELNETD.EXE`, `FTPD.EXE`, `CAD-Popup`,
//      `Telnet Session`, `Desktop`, error 0x00000000.
//
// So the text calls need a message queue on the calling thread, and atui runs
// its tools on the turn thread (core/thread.h), which never made one. The frame
// holds its own title -- no child walk is needed, which retires the claim in
// screen_os2.cpp that the title lives on a child -- and the two calls agree:
// `WinQueryWindowTextLength` and `WinQueryWindowText` both returned the count
// (`atui` is 4, `CMD.EXE` is 7), so the existing `length > 0` gate is fine once
// the queue exists.
//
// What is still open, and what the phases below now ask:
//
//   C. Whether a second WinCreateMsgQueue on a thread that already owns one is
//      harmless. The seam would call it per tool call, and that is only
//      acceptable if "already has one" answers NULL and leaves the first queue
//      working. (Measured on the first run that a queue-creating success can
//      leave WinGetLastError at a stale 0x000820a1 -- PMERR_INV_MICROPS_FUNCTION,
//      from something else entirely -- so the return value is what to read, not
//      the error.)
//   D. Whether the write side, WinSetWindowText, wants the same queue: a frame
//      this probe owns, titled through the create call, then re-titled, then
//      read back both times. A foreign window is deliberately not written to.
//   E. Whether the frame itself carries the title or a child does, now that the
//      frame answers: children print alongside.
//
// Build from the host the way the PM image is built (see tools/ow/build.sh):
//
//     wpp386 -bt=os2 -5 -od -w3 -xs -xr -i=$OWINC_OS2 tools/os2/probe_title.cpp
//     wlink system os2v2_pm name probe_title.exe file probe_title.o
//           library $WATCOM/lib386/os2/os2386.lib
//
// Run on the box from the telnet anchor -- PM calls work from that session,
// which probe_pmdrive.cpp is built on -- and read the answer back:
//
//     start /wait probe_title.exe
//     type C:\atui\title_out.txt
#ifndef INCL_DOS
#define INCL_DOS
#endif
#define INCL_WIN

#include <os2.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace {

const char *K_OUT = "C:\\atui\\title_out.txt";

FILE *g_out = 0;
HAB g_hab = 0;

void say( const char *fmt, ... )
{
    va_list ap;
    va_start( ap, fmt );
    vfprintf( g_out, fmt, ap );
    va_end( ap );
    std::fflush( g_out );
}

// One window, asked the two text questions separately.
void ask( const char *tag, HWND hwnd )
{
    if( !hwnd )
    {
        say( "%s: (no window)\n", tag );
        return;
    }

    CHAR cls[ 64 ];
    cls[ 0 ] = '\0';
    const LONG cl = WinQueryClassName( hwnd, (LONG)sizeof cls - 1, cls );

    CHAR txt[ 128 ];
    txt[ 0 ] = '\0';
    const LONG len = WinQueryWindowTextLength( hwnd );
    const ULONG errLen = WinGetLastError( g_hab );
    const LONG got = WinQueryWindowText( hwnd, (LONG)sizeof txt - 1, txt );
    const ULONG errGot = WinGetLastError( g_hab );

    SWP swp;
    WinQueryWindowPos( hwnd, &swp );

    say( "%s h=%p vis=%d %ldx%ld %ldx%ld\n",
         tag, (void *)hwnd, WinIsWindowVisible( hwnd ) ? 1 : 0,
         (long)swp.x, (long)swp.y, (long)swp.cx, (long)swp.cy );
    say( "    class rc=%ld '%s' | length=%ld err=0x%08x | query=%ld err=0x%08x text='%s'\n",
         (long)cl, cls, (long)len, (unsigned)errLen,
         (long)got, (unsigned)errGot, txt );
}

// The visible windows, in one pass.
void sweep( const char *phase )
{
    say( "\n== %s ==\n", phase );
    HWND hwnd = WinQueryWindow( HWND_DESKTOP, QW_TOP );
    for( int i = 0; hwnd != 0 && i < 40; ++i )
    {
        SWP swp;
        WinQueryWindowPos( hwnd, &swp );
        if( WinIsWindowVisible( hwnd ) && swp.cx > 0 && swp.cy > 0 )
        {
            char tag[ 16 ];
            std::snprintf( tag, sizeof tag, "[%02d]", i );
            ask( tag, hwnd );
        }
        hwnd = WinQueryWindow( hwnd, QW_NEXT );
    }
}

// A frame of our own, with no frame controls: FCF_NONE keeps this off the
// resource trail the first run died on (PMERR_RESOURCE_NOT_FOUND for a
// FCF_SYSMENU frame in an image with no resources of its own).
HWND ownFrame( const char *title )
{
    return WinCreateWindow( HWND_DESKTOP, WC_FRAME, (PSZ)title, 0L,
                            100, 100, 200, 120, HWND_DESKTOP,
                            0, 0, 0, 0 );
}

}   // namespace

int main()
{
    g_out = std::fopen( K_OUT, "w" );
    if( !g_out )
        g_out = stderr;

    g_hab = WinInitialize( 0 );
    say( "WinInitialize -> %p, our pid %d\n", (void *)g_hab, (int)getpid() );
    if( !g_hab )
    {
        say( "no PM from this session: err=0x%08x\n",
             (unsigned)WinGetLastError( 0 ) );
        return 1;
    }

    // ---- A: no queue, and can we even own a window? --------------------
    sweep( "A: this thread, no WinCreateMsgQueue" );
    HWND early = ownFrame( "ATUI-NOQUEUE" );
    say( "\nA2: own frame before any queue -> %p err=0x%08x\n",
         (void *)early, (unsigned)WinGetLastError( g_hab ) );
    ask( "A2", early );

    // ---- B: the queue, and the same windows again ----------------------
    HMQ mq = WinCreateMsgQueue( g_hab, 0 );
    say( "\nB: WinCreateMsgQueue -> %p (err after a successful create is stale: 0x%08x)\n",
         (void *)mq, (unsigned)WinGetLastError( g_hab ) );
    sweep( "B: same thread, message queue created" );

    // ---- C: a second create on a thread that already owns one ----------
    HMQ mq2 = WinCreateMsgQueue( g_hab, 0 );
    say( "\nC: second WinCreateMsgQueue -> %p err=0x%08x\n",
         (void *)mq2, (unsigned)WinGetLastError( g_hab ) );
    say( "C: after the second call, the desktop still answers:\n" );
    ask( "C", WinQueryWindow( HWND_DESKTOP, QW_TOP ) );
    HWND known = 0;
    for( HWND w = WinQueryWindow( HWND_DESKTOP, QW_TOP ); w != 0;
         w = WinQueryWindow( w, QW_NEXT ) )
    {
        CHAR t[ 64 ];
        t[ 0 ] = '\0';
        if( WinQueryWindowText( w, (LONG)sizeof t - 1, t ) > 0
            && std::strcmp( t, "CMD.EXE" ) == 0 )
            known = w;
    }
    say( "C: window titled CMD.EXE found=%p\n", (void *)known );

    // ---- D: the write side, on a window we own -------------------------
    say( "\n== D: our own frame, written by us ==\n" );
    HWND frame = ownFrame( "ATUI-TITLE-CTRL" );
    say( "own frame -> %p err=0x%08x\n", (void *)frame,
         (unsigned)WinGetLastError( g_hab ) );
    if( frame )
    {
        ask( "  D: as created", frame );
        ask( "  D: its children", WinQueryWindow( frame, QW_TOP ) );
        const BOOL set = WinSetWindowText( frame, (PSZ)"ATUI-TITLE-2" );
        say( "  WinSetWindowText -> %d err=0x%08x\n",
             set, (unsigned)WinGetLastError( g_hab ) );
        ask( "  D: after set", frame );

        // WinPostMsg on our own frame, with a message no application owns:
        // this only asks whether the post is accepted without a queue or with
        // one, which is what app_close and app_click depend on.
        const BOOL post = WinPostMsg( frame, WM_USER + 0x400, MPVOID, MPVOID );
        say( "  WinPostMsg(WM_USER+0x400) -> %d err=0x%08x\n",
             post, (unsigned)WinGetLastError( g_hab ) );
        WinDestroyWindow( frame );
    }

    say( "\ndone\n" );
    if( mq )
        WinDestroyMsgQueue( mq );
    WinTerminate( g_hab );
    std::fclose( g_out );
    return 0;
}
