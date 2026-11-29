/* Can a Windows 3.1 build of atui reach the network?
   ---------------------------------------------------------------------------
   The first answer here was "no", and it was wrong: BC5 ships no 16-bit winsock
   import library, and that was read as a dead end.  It is not.  What the
   installation has is INCLUDE\winsock.h -- the Winsock 1.1 header, its own first
   line naming WINSOCK.DLL and every prototype declared `PASCAL FAR`, i.e. the
   16-bit shape -- and implib builds the missing import library from the DLL
   itself.  tools/bcc/win16.sh implib does it; this file is the other half of the
   measurement, the one that says whether the generated library binds, and then
   whether it works.

   Measured, in order, against a 16-bit Trumpet Winsock DLL and on the targets:

     * bcc.exe -tW compiles every one of these calls (one warning, a suspicious
       pointer conversion at the h_addr_list cast, which is the header's own
       shape: h_addr_list is a char far * far *, and taking the first address
       needs the cast);
     * implib reads the DLL into a 6144-byte import library: the Winsock 1.1
       set -- socket, closesocket, connect, send, recv, select, the get* family,
       WSAStartup through WSAUnhookBlockingHook, and the six WSAAsync* calls --
       plus Trumpet's own TCP* extensions and WEP, which a Windows 3.1 DLL has to
       export;
     * tlink links it with no error and no warning, and the image's module
       reference table reads KERNEL, USER, WINSOCK.  The binding is in the
       header of the EXE, not a hope.

   Two naming rules showed up on the way to that link, and a Win16 build of this
   whole tree will meet both: tlink is a 16-bit program in an 8.3 world, so it
   cannot open `probe_win16_net.obj` (measured: "Fatal: Unable to open file"
   with the file in front of it), and it reads the module-definition filename
   through an eleven-character buffer, so a .def named probe_01.def is answered
   with the name cut to 'probe_01.de'.  tools/bcc/win16.sh carries both rules.

   Running it: the exit code says how far it got, and PROBE.LOG next to the image
   says why in words -- the stack's own version string, the resolved address, the
   byte counts.

    Windows 10 ships a 16-bit winsock and the loader finds it.  The file is
    C:\Windows\System32\WINSOCK.DLL (2,864 bytes, an NE whose version information
    calls itself "Windows Socket 16-Bit DLL", file version 3.10, internal name
    WINSOCK).  Measured with this image and nothing else on the search path -- no
    WINSOCK.DLL in the image's directory, none in C:\Windows, both verified absent
    before each run -- twelve runs in a row started and completed: WSAStartup 1.1
    ("16-bit Windows Sockets", status "Running."), a socket, connect, send, and a
    recv returning the server's response, which that server logged independently.
    gethostbyname works through it as well, and the strongest form of the test is
    the loopback: /h=localhost /p=18080 resolved to 127.0.0.1, connected to a
    listener running on the Windows box, sent 35 bytes (which that listener wrote
    out: "GET / HTTP/1.0", "Host: localhost"), and received the reply.  A wrong
    port gave WSAECONNREFUSED (10061), which is the stack answering correctly rather
    than this program failing quietly.

    This file claimed the opposite once, and what it had actually run into was its
    own log file name.  A 16-bit program's file names are truncated to 8.3 by this
    loader: the first build of this probe asked to write `probe_win16_net.log`, the
    file on disk was `probe_wi.log`, and searching for the name the program had
    asked for found nothing -- which is indistinguishable, from here, from an image
    that never started.  (The truncation is blunt, not a `~1` alias: measured with
    tools/bcc/probe_win16_start.cpp, `wctl_long_filename.log` comes back as
    `wctl_lon.log`, so two names sharing their first eight characters are one file.)
    The later "fix" of putting WINSOCK.DLL beside the image was the same artifact:
    the edit that added this open_log also renamed the log to PROBE.LOG, which fits
    in 8.3, and that was the whole difference.  The image had loaded, and winsock
    had answered, from the first run.

    Three guards came out of that, and they are why the probe looks like this:
    `win16.sh probe` prints the image's sha256, so the thing that ran can be tied to
    the thing that was built; the first log line says what the run was asked to do
    (peer and command line); and each stage writes its line as it is reached, so a
    partial log localises a stop instead of looking like a program that never
    started.  And a 16-bit build of atui inherits the file-name rule: every file it
    creates -- configuration, journal, decision log, temp -- has to be 8.3-legal and
    distinct in its first eight characters, because that is all the name it gets.

    What is strict here is 16-bit C, not the loader.  Small model, and the API and
    the C library disagree about pointer size: WinMain's command line is a FAR
    pointer, so reading it through a near `char *` silently reads the data segment
    instead (measured: a first parser reported a peer named "w:"), and small-model
    printf's %s is near, so a far string is copied near before it is printed.  The
    library side is as picky: atoi takes a near pointer, and handing it the far
    command-line token turned /p=18080 into port 196.  Every crossing between the
    two copies.  Warnings are on for this file (-w in WIN16_FLAGS) so the next one
    surfaces at compile time rather than in a log.

   What networking still costs on 3.1, now that the toolchain is not the
   objection: every entry point src/net uses is in Winsock 1.1 -- inet_pton and
   inet_ntop are in the POSIX arm, not the Windows one -- so Winsock 1.1 is a
   fourth arm of a seam that already has three, sock_win, sock_posix and
   sock_os2.  The rest is Windows 3.x itself: no threads, so a blocking call has
   to be driven from the message loop (WSAAsyncSelect, or FIONBIO with select,
   and WSACancelBlockingCall to break one); 16-bit Borland C++ has no 64-bit
   integer type at all; and a Win16 build must not be told it is a Win32 build.
*/
#include <windows.h>
#include <winsock.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>

static FILE *logf;

/* Where the log goes: next to the module, not in the current directory.  Under a
   loader that starts 16-bit code with a working directory of its own choosing
   (measured: launched from PowerShell with -WorkingDirectory set to the image's
   own folder, a relative `fopen` produced no file anywhere under the profile), a
   relative name is not a fixed point.  GetModuleFileName gives the image's own
   path, so the log is built from that; if even that fails, fall back to relative
   and let the exit code carry the answer instead. */
static void open_log( HINSTANCE hInst )
{
    /* 144, spelled: the 16-bit windows.h has no MAX_PATH (measured: "Undefined
       symbol 'MAX_PATH'") -- that name arrived with Win32 -- and Win16's
       GetModuleFileName documents its buffer as "at least 80 bytes". */
    char path[ 144 ];
    char *slash;
    int n;

    logf = 0;
    n = GetModuleFileName( hInst, path, sizeof path );
    if ( n > 0 && n < (int) sizeof path ) {
        slash = strrchr( path, '\\' );
        if ( slash != 0 ) {
            strcpy( slash + 1, "PROBE.LOG" );
            logf = fopen( path, "w" );
        }
    }
    if ( logf == 0 )
        logf = fopen( "PROBE.LOG", "w" );
}

static void say( const char *fmt, ... )
{
    va_list args;

    va_start( args, fmt );
    if ( logf != 0 ) {
        vfprintf( logf, fmt, args );
        fflush( logf );
    }
    va_end( args );
}

/* The peer to talk to, so the probe can be aimed at whatever is listening
   without rebuilding it:  PROBE_01 /h=<host> /p=<port>.
   Marked arguments, because a 16-bit Windows program's command line deserves no
   confidence about what the loader put in front of it.

   Far, and only far: WinMain's command line is an LPSTR, which in a 16-bit
   program is a FAR pointer, and this file builds in the small model where an
   ordinary char * is near.  Reading it through a near pointer silently works
   about as well as it looks -- measured, the first version of this parser
   assigned lpCmd to a `char *`, saw a token that was whatever sat at that offset
   in the data segment, and reported the peer as "w:".  Printing it has the same
   trap twice over: small-model printf takes %s as near, so the far string is
   copied into a near buffer first.  Both are the general Win16 rule in
   miniature: every string that crosses the API boundary is far, and warnings are
   switched on for this file (-w, in WIN16_FLAGS) to catch exactly this class.
   16-bit Winsock 1.1 has no getaddrinfo, so a dotted-quad is tried first and a
   name only second -- which is itself part of the measurement. */
static void parse_args( LPSTR lpCmd, char *host, int *port )
{
    char far *p = lpCmd;
    int n;

    if ( p == 0 )
        return;
    while ( *p != 0 ) {
        while ( *p == ' ' || *p == '\t' )
            p++;
        if ( *p == 0 )
            break;
        if ( p[ 0 ] == '/' && p[ 1 ] == 'h' && p[ 2 ] == '=' ) {
            p += 3;
            n = 0;
            while ( *p != 0 && *p != ' ' && *p != '\t' && n < 63 )
                host[ n++ ] = *p++;
            host[ n ] = 0;
        }
        else if ( p[ 0 ] == '/' && p[ 1 ] == 'p' && p[ 2 ] == '=' ) {
            char tok[ 8 ];
            p += 3;
            /* atoi takes a near char *, and this string is in the loader's far
               segment: handing it the far pointer straight produced port 196 for
               "/p=18080" (measured).  Copy the token near, then convert.  This is
               the same rule as the printing above in the other direction -- the
               16-bit C library speaks near, the 16-bit API speaks far, and
               everything between them is copied. */
            n = 0;
            while ( *p != 0 && *p != ' ' && *p != '\t' && n < (int) sizeof tok - 1 )
                tok[ n++ ] = *p++;
            tok[ n ] = 0;
            *port = atoi( tok );
        }
        else {
            while ( *p != 0 && *p != ' ' && *p != '\t' )
                p++;
        }
    }
}

/* The command line as a near string, for logging.  The tail is what a 16-bit
   loader hands WinMain, so this is printed on every run: it is the difference
   between knowing the arguments arrived and knowing what they said. */
static void near_copy( LPSTR lpCmd, char *buf, int size )
{
    char far *p = lpCmd;
    int n = 0;

    buf[ 0 ] = 0;
    if ( p == 0 )
        return;
    while ( *p != 0 && n < size - 1 )
        buf[ n++ ] = *p++;
    buf[ n ] = 0;
}

int PASCAL WinMain( HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow )
{
    WSADATA wsa;
    struct sockaddr_in sa;
    SOCKET sck;
    char buf[ 512 ];
    char host[ 64 ];
    char cmdline[ 128 ];
    int port = 8080;
    int rc, sent, got, timeout;
    hostent far *he;

    (void) hPrev; (void) nShow;

    strcpy( host, "10.196.88.106" );
    parse_args( lpCmd, host, &port );
    near_copy( lpCmd, cmdline, sizeof cmdline );

    /* Each stage gets its own exit code, because under a loader the exit code is
       the one signal that cannot be lost: 1 WSAStartup, 2 socket, 3 name,
       4 connect, 5 send, 6 recv, 0 with data means the whole path worked.
       (Measured against a control: this code's return value did NOT reach
       Start-Process's ExitCode for a 16-bit image -- it reported 0 for a WinMain
       that returned 7 -- so the log is the primary evidence and the exit code a
       hint.) */
    open_log( hInst );
    say( "probe_win16_net: peer %s:%d, command line [%s], log %s\n",
         host, port, cmdline,
         logf != 0 ? "open" : "COULD NOT BE CREATED" );

    rc = WSAStartup( 0x0101, &wsa );
    say( "WSAStartup(0x0101) -> %d", rc );
    if ( rc != 0 ) {
        say( " (asked for 1.1; this stack says %d.%d: %s)\n",
             LOBYTE( wsa.wVersion ), HIBYTE( wsa.wVersion ),
             wsa.szSystemStatus );
        return 1;
    }
    say( " -- version %d.%d, high %d.%d, max fd %u, max dg %u\n     description: %s\n     status: %s\n",
         LOBYTE( wsa.wVersion ), HIBYTE( wsa.wVersion ),
         LOBYTE( wsa.wHighVersion ), HIBYTE( wsa.wHighVersion ),
         wsa.iMaxSockets, wsa.iMaxUdpDg,
         wsa.szDescription, wsa.szSystemStatus );

    sck = socket( AF_INET, SOCK_STREAM, IPPROTO_TCP );
    say( "socket() -> %d%s\n", (int) sck,
         sck == INVALID_SOCKET ? " INVALID" : "" );
    if ( sck == INVALID_SOCKET ) {
        say( "  errno %d\n", WSAGetLastError() );
        WSACleanup();
        return 2;
    }

    memset( &sa, 0, sizeof sa );
    sa.sin_family = AF_INET;
    sa.sin_port = htons( (u_short) port );

    say( "inet_addr or gethostbyname next for %s\n", host );
    sa.sin_addr.s_addr = inet_addr( host );
    if ( sa.sin_addr.s_addr == (unsigned long) INADDR_NONE ) {
        say( "  not a dotted quad; gethostbyname next\n" );
        he = gethostbyname( host );
        say( "  gethostbyname returned %s\n", he == 0 ? "null" : "an entry" );
        if ( he != 0 && he->h_addr_list != 0 && he->h_addr_list[ 0 ] != 0 ) {
            /* The answer lives in the stack's own far heap and 16-bit memcpy
               takes near pointers only (measured: "Cannot convert 'char far*'
               to 'const void *'"), so it is copied a byte at a time.  This is
               the shape of every far read in a Win16 build. */
            unsigned char far *src = he->h_addr_list[ 0 ];
            unsigned char *dst = (unsigned char *) &sa.sin_addr.s_addr;
            int i;
            for ( i = 0; i < 4; ++i )
                dst[ i ] = src[ i ];
            say( "gethostbyname(%s) -> %u.%u.%u.%u\n", host,
                 dst[ 0 ], dst[ 1 ], dst[ 2 ], dst[ 3 ] );
        }
        else {
            say( "gethostbyname(%s) -> none, errno %d\n", host,
                 WSAGetLastError() );
            closesocket( sck );
            WSACleanup();
            return 3;
        }
    }
    else
        say( "inet_addr(%s) -> 0x%08lx\n", host, (unsigned long) sa.sin_addr.s_addr );

    timeout = 5000;
    rc = setsockopt( sck, SOL_SOCKET, SO_RCVTIMEO, (char *) &timeout,
                     sizeof timeout );
    say( "setsockopt(SO_RCVTIMEO, %dms) -> %d\n", timeout, rc );

    rc = connect( sck, (struct sockaddr *) &sa, sizeof sa );
    if ( rc != 0 ) {
        say( "connect() -> %d, errno %d\n", rc, WSAGetLastError() );
        closesocket( sck );
        WSACleanup();
        return 4;
    }
    say( "connect() -> ok\n" );

    sprintf( buf, "GET / HTTP/1.0\r\nHost: %s\r\n\r\n", host );
    sent = send( sck, buf, (int) strlen( buf ), 0 );
    say( "send(%d bytes) -> %d\n", (int) strlen( buf ), sent );
    if ( sent <= 0 ) {
        say( "  errno %d\n", WSAGetLastError() );
        closesocket( sck );
        WSACleanup();
        return 5;
    }

    got = recv( sck, buf, sizeof buf - 1, 0 );
    if ( got <= 0 ) {
        say( "recv() -> %d, errno %d\n", got, WSAGetLastError() );
        closesocket( sck );
        WSACleanup();
        return 6;
    }
    buf[ got ] = 0;
    say( "recv(%d) -> first line: %.80s\n", got, buf );

    closesocket( sck );
    rc = WSACleanup();
    say( "WSACleanup() -> %d\n", rc );
    say( "reached the end: the 16-bit Windows socket path works end to end\n" );
    if ( logf != 0 )
        fclose( logf );
    return 0;
}
