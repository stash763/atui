/* The floor gate's negative fixture: a direct call to a late export, which is
   exactly the shape that put two old Windows boxes on a dialog.

   The point of this file is what does NOT happen when it is built.  Calling
   `GetFinalPathNameByHandleA` or `CreateJobObjectA` directly compiles with "no
   warnings, no errors" and links with nothing said, because Watcom's and Borland's
   import libraries carry a stub for every name their SDK knows.  So the only
   reliable witness is an image read from outside, and the only proof that
   `tools/pe_imports.py --floor nt4` means anything is that this file makes it fail.
   A gate checked only from the passing side is a decoration.

   Build it the way an image is built, then read it:

       wpp386 -bt=nt -5 -od -w3 -xs -xr -D__WIN32__ -DWIN32 \
              -DWINVER=0x0600 -D_WIN32_WINNT=0x0600 \
              -i="$OWINC_NT" -i=$OWINC_COMMON \
              tools/win/late_call.cpp -fo=/tmp/late_call.obj
       wlink system nt name /tmp/late_call.exe file /tmp/late_call.obj \
             library kernel32.lib
       python3 tools/pe_imports.py --quiet --floor nt4 /tmp/late_call.exe

   and the expected result is rc=1 naming both:

       PROMISES MORE THAN nt4 (2 names):
           KERNEL32.DLL CreateJobObjectA -- win2000 (...)
           KERNEL32.DLL GetFinalPathNameByHandleA -- vista (...)

   Measured that way on 2026-12-15, the day two boxes each reported one function
   name of the same class of problem.  Nothing builds or runs this: it is not meant
   to work, it is meant to be refused.  What doing it right instead looks like is
   src/core/winlate.h.
 */
#include <windows.h>

int main()
{
    char buf[ 260 ];
    volatile DWORD n = 0;
    HANDLE h = CreateFileA( "C:\\", 0, 0, 0, OPEN_EXISTING,
                            FILE_FLAG_BACKUP_SEMANTICS, 0 );
    // Vista.  Whether the path resolves is beside the point: the import is the
    // thing this file exists to put in a table.
    n += GetFinalPathNameByHandleA( h, buf, sizeof buf, 0 );
    if( h != INVALID_HANDLE_VALUE )
        CloseHandle( h );
    // Windows 2000, and the name NT 4.0 gave when it refused the image.
    HANDLE j = CreateJobObjectA( 0, 0 );
    if( j )
        CloseHandle( j );
    return (int) ( n & 1 );
}
