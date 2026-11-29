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

   Two things had to be measured to get a Win16 image to the network at all, and
   both are rules rather than details:

     * Windows 10 does ship a 16-bit winsock, as C:\Windows\System32\WINSOCK.DLL
       (2,864 bytes, an NE whose version information calls itself "Windows Socket
       16-Bit DLL", file version 3.10, internal name WINSOCK).  Through it
       WSAStartup(0x0101) returns 0 with version 1.1, description "16-bit Windows
       Sockets", status "Running.", and socket() returns a real descriptor.
     * knowing it exists is not the same as the loader finding it.  Measured: our
       image imported WINSOCK and would not start -- no WinMain, so not even the
       first line of its log appeared, and no error dialog and no event log entry
       either -- and the same image ran as soon as a copy of that WINSOCK.DLL was
       placed in the image's own directory.  The 16-bit import search on this
       loader does not reach the one place the file is.  A control built without
       the WINSOCK import started in the same directory the whole time, which is
       how the two were told apart.

   That is a loader difference, not a Winsock one: on a real Windows 3.x machine
   WINSOCK.DLL lives in the Windows directory, which is where that search looks.
   It does mean the 3.1 build has to say where its WINSOCK comes from, and that a
   failure to start has to be diagnosed by whether the log's first line exists.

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
   Marked arguments, not bare positionals, for a reason measured here: what a
   16-bit Windows program receives as WinMain's command line is the loader's
   business, and under NTVDM it arrives with the module name in front of it --
   the first bare-token version of this probe read the drive letter out of that
   and dutifully tried to connect to a host named "w:".  Anything without the
   marker is ignored.
   16-bit Winsock 1.1 has no getaddrinfo, so a dotted-quad is tried first and a
   name only second -- which is itself part of the measurement. */
static void parse_args( LPSTR lpCmd, char *host, int *port )
{
    char *p = lpCmd, *end;

    while ( p != 0 && *p != 0 ) {
        while ( *p == ' ' || *p == '\t' )
            p++;
        if ( *p != '/' ) {
            /* Not ours: skip the token, which for the first one is the module
               name the loader put there. */
            while ( *p != 0 && *p != ' ' && *p != '\t' )
                p++;
            continue;
        }
        if ( strncmp( p, "/h=", 3 ) == 0 ) {
            p += 3;
            end = p;
            while ( *end != 0 && *end != ' ' && *end != '\t' )
                end++;
            {
                int n = 0;
                while ( p + n < end && n < 63 ) {
                    host[ n ] = p[ n ];
                    n++;
                }
                host[ n ] = 0;
            }
            p = end;
        }
        else if ( strncmp( p, "/p=", 3 ) == 0 ) {
            p += 3;
            *port = atoi( p );
            while ( *p != 0 && *p != ' ' && *p != '\t' )
                p++;
        }
        else {
            while ( *p != 0 && *p != ' ' && *p != '\t' )
                p++;
        }
    }
}

int PASCAL WinMain( HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow )
{
    WSADATA wsa;
    struct sockaddr_in sa;
    SOCKET sck;
    char buf[ 512 ];
    char host[ 64 ];
    int port = 8080;
    int rc, sent, got, timeout;
    hostent far *he;

    (void) hPrev; (void) nShow;

    strcpy( host, "10.196.88.106" );
    parse_args( lpCmd, host, &port );

    /* Each stage gets its own exit code, because under a loader the exit code is
       the one signal that cannot be lost: 1 WSAStartup, 2 socket, 3 name,
       4 connect, 5 send, 6 recv, 0 with data means the whole path worked.
       (Measured against a control: this code's return value did NOT reach
       Start-Process's ExitCode for a 16-bit image -- it reported 0 for a WinMain
       that returned 7 -- so the log is the primary evidence and the exit code a
       hint.) */
    open_log( hInst );
    say( "probe_win16_net: peer %s:%d, command line [%s], log %s\n",
         host, port, lpCmd != 0 ? lpCmd : "(none)",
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
