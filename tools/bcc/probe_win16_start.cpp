/* The control for a 16-bit Windows image that will not start.
   ---------------------------------------------------------------------------
   A Win16 image whose imports cannot be satisfied fails without ceremony: no
   error dialog, no event-log entry, and nothing from the program itself, because
   the loader stops before WinMain runs.  That is indistinguishable from a program
   that starts and cannot write its log, which is exactly the ambiguity this file
   resolves -- it is built the same way, from the same compiler and startup object,
   with the same stdio and the same directory, and it imports nothing but KERNEL.

   Measured with tools/bcc/win16.sh and the winsock probe beside it: the winsock
   image would not start until a copy of WINSOCK.DLL sat in its own directory,
   while this one started the whole time and wrote its log.  That is how a missing
   import was told apart from a broken file-system path, and it is why this is
   worth keeping: the next silent 16-bit start failure wants the same question
   asked the same way.

   It also measured something about the loader.  The return value of WinMain here
   did not reach the caller -- it reported 0 for this file's 7 -- so under NTVDM a
   16-bit exit code is a hint and a log line is evidence.
*/
#include <windows.h>
#include <stdio.h>

int PASCAL WinMain( HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow )
{
    FILE *f;

    (void) hInst; (void) hPrev; (void) lpCmd; (void) nShow;
    f = fopen( "wctl.log", "w" );
    if ( f != 0 ) {
        fprintf( f, "wctl: a Win16 app reached fopen under this loader\n" );
        fclose( f );
        return 7;
    }
    return 9;
}
