/* Can a text-subsystem OS/2 image reach PM at all?  The question the VIO front's
   eyes and hands are waiting on, asked of the live box.

   Why it is a question at all.  "Does an anchor appear outside a PM window" was
   measured on this box on 2026-11-05 and answers yes: WinInitialize, enumeration
   and the whole DevOpenDC/GpiBitBlt recipe ran clean from an IFS session
   (TESTING.md, "The PM backend lands").  What has never been measured is the
   other half of the sentence, and it is a different half: that measurement was
   made by pmcap.exe, which links `system os2v2_pm` and is therefore a PM image
   that PM agreed to host.  atui's text front links `system os2v2`
   (tools/ow/build.sh: target_os2) and ships no PM imports, and for it two things
   are open, not one:

     load time   does a text-subsystem image get PM's code, in a session where
                 PM may not be started at all?
     run time    does PM hand an anchor to a process whose own front is VIO?

   Load time has an answer that cannot fail, and that is the route this probe
   takes: DosLoadModule and DosQueryProcAddr are DOSCALLS entry points, so the
   image imports nothing from PM, and there is no new load-time dependency for a
   machine to refuse.  A lookup that fails costs one printed line; an import table
   with one name too new costs the machine the program.  It is the same posture
   src/core/winlate.h takes on Windows for the same reason.

   Run it in BOTH session types the text front is used in -- the box's own
   full-screen session, and a telnet/IFS session.  It changes nothing: no window is
   created, no window's text is set, no message is posted to anybody, no bitmap is
   allocated.  What it calls is DosLoadModule, a handful of DosQueryProcAddr
   lookups, WinInitialize(0), and WinQueryWindowPos of HWND_DESKTOP.

   Build it with the OS/2 flags the text image uses (tools/os2/defs.rsp: -bt=os2
   -5) and link it `system os2v2` -- the same system file the text image links,
   which makes the link itself half the answer: Watcom reports an unresolved
   external as E204/E2028, and the control was run -- linking an object that names
   WinInitialize under `system os2v2` fails there with "WinInitialize is an
   undefined reference", so `system os2v2` carries no PM imports and a clean link
   of this probe means its import table asks PM for nothing.  Anything that later
   refuses is PM's answer, not the loader's.

   Paths as the box sees them: tools/os2 mirrors to the target root, so this file
   is a sibling of build.cmd there (the same note pmprobe's target carries), and the
   INCL_* marks are in the source rather than on the command line so a build line
   cannot leave one out and quietly ask a different question.

       wpp386 -bt=os2 -5 -od -w3 -xs -xr \
              -i=%OWINC_OS2% -i=%OWINC_COMMON% -i=src \
              probe_textpm.cpp -fo=obj\txt\probe_textpm.obj
       wlink system os2v2 name textpm.exe file obj\txt\probe_textpm.obj
       textpm                       (or textpm --call-focus, see 6)

   Before carrying it to the box, compile probe_textpm_sigcheck.cpp the same way
   (compile only; wpp386 does not link): it checks this file's function-pointer
   types against the PM prototypes of whichever headers it is compiled with, so a
   wrong signature is a compile error here rather than a corrupt stack there.  It
   found two during writing, which is the whole argument for it: WinQueryWindowPos
   takes a PSWP in these headers, not a rectangle, and WinGetFocus is not in them.
   No build.cmd target is added for either: the commands above are the ones that
   were run, and an untested batch target is a worse bet at the box than two lines
   copied from a file that compiled.

   WHAT IT ANSWERED.  Nothing yet: written 2026-12-16 and never run, because this
   host has no OS/2.  Fill the answers in under this line the way
   tools/win/console_input_probe.cpp does, and write the date and the box with
   them.

     1. DosLoadModule("PMWIN")   ->
     2. DosLoadModule("PMSHELL") ->
     3. which seam names this PM exports ->
     4. WinInitialize(0)         ->
     5. HWND_DESKTOP's position    ->
     6. WinGetFocus              ->
     7. VioGetMode (this session's own screen) ->
*/

#define INCL_DOS
#define INCL_VIO
#define INCL_WIN

#include <os2.h>

#include <cstdio>
#include <cstring>   // strcmp, for the one option this probe takes
#include <stddef.h>  // size_t, the way screen_os2.cpp spells it: not leaning on a
                     // container header for a type this file names itself

/* The PM entry points this file reaches through a pointer, as types.  Written out
   because DosQueryProcAddr hands back an address with no shape attached, and a
   typedef with one argument too few is a corrupt stack on a machine that was only
   asked to answer questions.  Two of these three are checked against the toolkit's
   own prototype by probe_textpm_sigcheck.cpp; the third cannot be, because this
   port's headers do not declare it (see 6). */
typedef HAB (APIENTRY *PFN_WinInitialize)( ULONG );
typedef BOOL (APIENTRY *PFN_WinQueryWindowPos)( HWND, PSWP );
typedef HWND (APIENTRY *PFN_WinGetFocus)( HAB );

namespace {

/* Look one name up in a loaded module.  Prints nothing: "absent" means different
   things to different callers, and each of them says which. */
void *lookup( HMODULE hmod, const char *name )
{
    PFN addr = 0;
    if( DosQueryProcAddr( hmod, 0, name, &addr ) != 0 )
        return 0;
    return (void *)( size_t )addr;
}

/* The names the desktop seam needs, anchor first, then listing, then the capture
   recipe.  Only the ones this file calls are risk-bearing; the rest of the list is
   a presence report, which is what a probe can say safely: it is enough to tell
   the next round whether the backend has a chance in this session, and it does not
   have to guess a signature to say it. */
const char *const kNames[] = {
    "WinInitialize", "WinTerminate", "WinQueryWindowPos", "WinGetFocus",
    "WinQueryWindow", "WinQueryWindowText", "WinQueryClassName",
    "WinQueryWindowUShort", "WinGetPS", "WinSetWindowText",
    "DevOpenDC", "DevCloseDC", "GpiCreatePS", "GpiAssociate",
    "GpiQueryDeviceBitmapFormats", "GpiCreateBitmap", "GpiBitBlt",
    "GpiQueryBitmapBits"
};

void report_names( HMODULE hmod, const char *which )
{
    const size_t n = sizeof kNames / sizeof kNames[0];
    size_t have = 0;
    for( size_t i = 0; i < n; ++i )
        if( lookup( hmod, kNames[ i ] ) != 0 )
            ++have;
    std::printf( "3. %s exports %u of %u seam names; absent:", which,
                 (unsigned)have, (unsigned)n );
    for( size_t i = 0; i < n; ++i )
        if( lookup( hmod, kNames[ i ] ) == 0 )
            std::printf( " %s", kNames[ i ] );
    std::printf( "\n" );
}

} // anonymous namespace

int main( int argc, char **argv )
{
    const bool callFocus = argc > 1 && std::strcmp( argv[ 1 ], "--call-focus" ) == 0;

    /* 7 first, because it is the least interesting and the most easily lost:
       which kind of session is this.  Handle 0 is the default session -- the
       spelling probe_vio.c had to learn, where 1 answers ERROR_VIO_INVALID_HANDLE
       and invites the wrong conclusion about the machine. */
    VIOMODEINFO mode;
    mode.cb = (USHORT)sizeof mode;
    const APIRET vioRc = VioGetMode( &mode, 0 );
    std::printf( "7. VioGetMode rc=%u colour=0x%04x rows=%u cols=%u fbType=%u"
                 "   (rows 0 means no VIO screen here: a service session)\n",
                 (unsigned)vioRc, (unsigned)mode.color,
                 (unsigned)mode.row, (unsigned)mode.col, (unsigned)mode.fbType );

    /* 1 and 2.  PM's code, loaded as data.  Warp moved the API out of PMSHELL.DLL
       into PMWIN.DLL, so both names are asked: whichever answers is where this PM
       keeps the entry points, and the probe says which. */
    char errbuf[ 512 ];
    HMODULE pmwin = 0, pmshell = 0;
    const APIRET rcWin = DosLoadModule( errbuf, sizeof errbuf, "PMWIN", &pmwin );
    std::printf( "1. DosLoadModule(\"PMWIN\") rc=%u handle=0x%08x %s\n",
                 (unsigned)rcWin, (unsigned)pmwin,
                 rcWin == 0 ? "-- PM's code is loadable from this session"
                            : "-- refused" );
    const APIRET rcShell =
        DosLoadModule( errbuf, sizeof errbuf, "PMSHELL", &pmshell );
    std::printf( "2. DosLoadModule(\"PMSHELL\") rc=%u handle=0x%08x\n",
                 (unsigned)rcShell, (unsigned)pmshell );

    const HMODULE hmod = rcWin == 0 ? pmwin : ( rcShell == 0 ? pmshell : 0 );
    if( hmod == 0 )
    {
        std::printf( "3. no PM module: the seam has nothing to look up here\n" );
        std::printf( "   => the text front stays eyes-free on this box, and the"
                     " reason is the module, not the session\n" );
        return 1;
    }
    report_names( hmod, rcWin == 0 ? "PMWIN" : "PMSHELL" );

    /* 4. The run-time half, and the reason this probe exists. */
    PFN_WinInitialize pInit =
        (PFN_WinInitialize)lookup( hmod, "WinInitialize" );
    if( pInit == 0 )
    {
        std::printf( "4. WinInitialize is not exported: nothing else here can be"
                     " answered\n" );
        return 1;
    }
    const HAB hab = pInit( 0 );
    std::printf( "4. WinInitialize(0) -> %s\n",
                 hab == 0 ? "NO ANCHOR"
                          : "an anchor (a process whose front is VIO was accepted)" );

    /* 5. The screen, which is what a captureAvailable() on this route would one
       day ask.  PSWP, not a rectangle: WinQueryWindowPos fills a struct winpos
       (x, y, cx, cy), which is the kind of thing a header checked and a comment
       only promises. */
    PFN_WinQueryWindowPos pPos =
        (PFN_WinQueryWindowPos)lookup( hmod, "WinQueryWindowPos" );
    if( hab != 0 && pPos != 0 )
    {
        SWP swp;
        const BOOL ok = pPos( HWND_DESKTOP, &swp );
        std::printf( "5. HWND_DESKTOP rc=%u x=%ld y=%ld cx=%ld cy=%ld"
                     "   (a non-empty desktop is a screen)\n",
                     (unsigned)ok, (long)swp.x, (long)swp.y,
                     (long)swp.cx, (long)swp.cy );
    }
    else
        std::printf( "5. skipped (no anchor, or WinQueryWindowPos absent)\n" );

    /* 6. The name this port's headers do not have: WinGetFocus is Warp 4 and
       later, and that absence is why src/platform/screen_os2.cpp says a PM listing
       carries no ACTIVE marker.  Presence is the answer this probe is for -- it is
       what decides whether "resolve it by name" is a route at all -- so presence is
       what gets reported by default.  Calling it is behind an option, because
       nothing in the headers this file compiles against can check the signature
       being used (HAB -> HWND, per the Warp 4 documentation), and a probe that
       guesses a signature to save typing is not a probe. */
    PFN_WinGetFocus pFocus = (PFN_WinGetFocus)lookup( hmod, "WinGetFocus" );
    if( pFocus == 0 )
        std::printf( "6. WinGetFocus absent from this PM: no ACTIVE marker by any"
                     " route\n" );
    else if( hab == 0 )
        std::printf( "6. WinGetFocus present, not called (no anchor)\n" );
    else if( !callFocus )
        std::printf( "6. WinGetFocus present (not called: run with --call-focus to"
                     " ask it, and see the comment)\n" );
    else
    {
        const HWND focus = pFocus( hab );
        std::printf( "6. WinGetFocus answered hwnd=0x%08lx -- an ACTIVE marker is"
                     " available here\n", (unsigned long)focus );
    }

    std::printf( "\n(both halves, from one run: the link was `system os2v2`, so this"
                 " image imported no\n PM name and reached the answers above through"
                 " DOSCALLS lookups.)\n" );
    return 0;
}
