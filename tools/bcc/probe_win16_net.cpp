/* Can a Windows 3.1 build of atui reach the network?
   ---------------------------------------------------------------------------
   The first answer here was "no", and it was wrong: BC5 ships no 16-bit winsock
   import library, and that was read as a dead end.  It is not.  What the
   installation has is INCLUDE\winsock.h -- the Winsock 1.1 header, its own first
   line naming WINSOCK.DLL and every prototype declared `PASCAL FAR`, i.e. the
   16-bit shape -- and implib builds the missing import library from the DLL
   itself.  tools/bcc/win16.sh implib does it; this file is the other half of
   the measurement, the one that says whether the generated library binds.

   It calls the entry points atui's transport needs and nothing else, so a clean
   link means the API is there.  Measured result on the machine this was written
   on, against a Trumpet Winsock 16-bit DLL:

     * bcc.exe -tW compiles every one of these calls (one warning, a suspicious
       pointer conversion at the h_addr_list cast, which is the header's own
       shape: h_addr_list is a char far * far *, and taking the first address
       needs the cast);
     * implib reads that DLL into a 6144-byte import library: the Winsock 1.1
       set -- socket, closesocket, connect, send, recv, select, the get* family,
       WSAStartup through WSAUnhookBlockingHook, and the six WSAAsync* calls --
       plus Trumpet's own TCP* extensions and WEP, which a Windows 3.1 DLL has
       to export.  6144 bytes for the whole thing.
     * tlink links it with no error and no warning, and the image's module
       reference table reads KERNEL, USER, WINSOCK.  The binding is in the
       header of the EXE, not a hope.

   Two naming rules showed up on the way to that link, and a Win16 build of this
   whole tree will meet both: tlink is a 16-bit program in an 8.3 world, so it
   cannot open `probe_win16_net.obj` (measured: "Fatal: Unable to open file"
   with the file in front of it), and it reads the module-definition filename
   through an eleven-character buffer, so a .def named probe_01.def is answered
   with the name cut to 'probe_01.de'.  tools/bcc/win16.sh carries both rules.

   What this file does not measure, and cannot from here: running it.  A 16-bit
   WINSOCK.DLL is a Windows 3.x stack -- this one is Trumpet -- and the 32-bit
   Windows 10 box that runs our other Win16 binaries for everything else has no
   16-bit winsock to load.  The runtime answer comes from a real 3.x stack.

   What it also does not settle, and is the honest list of remaining work:
   Windows 3.x has no threads, so the blocking calls below have to be driven
   from the message loop (WSAAsyncSelect, or FIONBIO with select, and
   WSACancelBlockingCall to break one); 16-bit Borland C++ has no 64-bit integer
   type at all; and a Win16 build must not be told it is a Win32 build, which is
   what atui's current socket arms assume -- src/net has a Win32 one behind
   _WIN32, a POSIX one, and an OS/2 one behind __OS2__, so Winsock 1.1 is a
   fourth arm of a seam that already exists.
*/
#include <windows.h>
#include <winsock.h>
#include <string.h>

int PASCAL WinMain( HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow )
{
    WSADATA wsa;
    struct sockaddr_in sa;
    SOCKET sck;
    char buf[ 64 ];
    hostent *he;

    (void) hInst; (void) hPrev; (void) lpCmd; (void) nShow;

    if ( WSAStartup( 0x0101, &wsa ) != 0 )
        return 1;

    sck = socket( AF_INET, SOCK_STREAM, IPPROTO_TCP );
    if ( sck == INVALID_SOCKET ) {
        WSACleanup();
        return 2;
    }

    memset( &sa, 0, sizeof sa );
    sa.sin_family = AF_INET;
    sa.sin_port = htons( 80 );
    sa.sin_addr.s_addr = inet_addr( "127.0.0.1" );

    he = gethostbyname( "localhost" );
    if ( he != 0 && he->h_addr_list != 0 )
        sa.sin_addr.s_addr = *( (unsigned long *) he->h_addr_list[ 0 ] );

    connect( sck, (struct sockaddr *) &sa, sizeof sa );
    send( sck, "GET / HTTP/1.0\r\n\r\n", 18, 0 );
    recv( sck, buf, sizeof buf, 0 );

    closesocket( sck );
    WSACleanup();
    return 0;
}
