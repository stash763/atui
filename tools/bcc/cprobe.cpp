/* tools/bcc/cprobe.cpp -- what a machine's code pages actually say, byte by byte.

   A question this port keeps asking without an answer at hand: the front's text is
   CP437, a Win32 control filled through an A call reads bytes as the ANSI page, and
   what the user sees is whichever of those two the code took.  Arguing about the
   tables is pointless because they are not memorable -- 0x80 is a C-cedilla in 437 and
   a euro sign in 1252, and it is easy to be certain of the opposite -- so this asks
   the machine.

   It is deliberately not a test of the front: it calls MultiByteToWideChar with the
   three page selectors that matter and prints the code points, so it says what the
   system's tables hold here, today, and every claim about a conversion can be read
   against it.  Run it on an era box and it will say what that box says; the point is
   that the answer is printed rather than assumed.

   Console, not GUI: its whole output is the log, and a console image is what the
   script's plain compile-and-run path builds. */

#include <windows.h>
#include <stdio.h>

/* The bytes that matter to this front: the accented letters just above 0x7f, which is
   where the ANSI and OEM tables part company, and the shade and box-drawing range the
   frame borders are built from. */
static const unsigned char kBytes[] = {
    0x80, 0x81, 0x82, 0x83, 0x84, 0x85,
    0xB0, 0xB1, 0xB2, 0xDB, 0xDC, 0xDD, 0xDE, 0xDF
    };

static void one( unsigned char b )
{
    WCHAR w437, wacp, woem;
    const int n437 = MultiByteToWideChar( 437, 0, (LPCSTR) &b, 1, &w437, 1 );
    const int nacp = MultiByteToWideChar( CP_ACP, 0, (LPCSTR) &b, 1, &wacp, 1 );
    const int noem = MultiByteToWideChar( CP_OEMCP, 0, (LPCSTR) &b, 1, &woem, 1 );

    /* Each page printed with its own return count: a zero means the byte is
     * undefined in that page, which is a result and not a failure, and printing
     * U+0000 for it would be a lie about a character. */
    printf( "byte %02X: 437 %d", b, n437 );
    if( n437 > 0 )
        printf( " U+%04X", (unsigned) w437 );
    printf( " | ACP %d", nacp );
    if( nacp > 0 )
        printf( " U+%04X", (unsigned) wacp );
    printf( " | OEMCP %d", noem );
    if( noem > 0 )
        printf( " U+%04X", (unsigned) woem );
    printf( "\n" );
}

int main( void )
{
    size_t i;

    printf( "GetACP=%u GetOEMCP=%u\n", (unsigned) GetACP(), (unsigned) GetOEMCP() );
    for( i = 0; i < sizeof( kBytes ) / sizeof( kBytes[ 0 ] ); ++i )
        one( kBytes[ i ] );
    return 0;
}
