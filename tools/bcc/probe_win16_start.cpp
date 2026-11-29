/* The control for a 16-bit Windows image: does it start, and can it write?
   ---------------------------------------------------------------------------
   A Win16 image that cannot be loaded says almost nothing: no dialog you can rely
   on, nothing in the event log, and nothing from the program, because the loader
   stops before WinMain.  When a run produces no output at all, the two candidates
   -- "the image never started" and "it started and its output went somewhere else"
   -- look identical, and telling them apart needs a second program built the same
   way, in the same directory, importing nothing but KERNEL.  That is this file.
   If it writes its log and the other image does not, the difference is in the
   other image; if neither writes, the question is the launcher or the directory.

   It measured one more thing, which is why the probes in this directory trust
   their logs and not their exit codes: WinMain's return value did not reach the
   launcher.  Start-Process reported 0 for this file, which returns 7 after writing
   its log.

   History, because this file was written to disprove something in a hurry and
   said the wrong thing while doing it: the winsock probe's image was failing to
   produce a log, this control was producing one, and the conclusion drawn was that
   the loader could not find WINSOCK.DLL.  That was wrong -- the loader finds it,
   twelve runs out of twelve, with no private copy anywhere near the image.  The
   log had been missing for a dumb reason (a stale image and a log name the current
   build no longer used).  The control is still the right tool for the silent case;
   it just was not the answer to this particular question.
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
    }

    /* Two files that differ only in how long their names are, because that is a
       question this directory needed answered the hard way: a log written under a
       long name is not necessarily found under it again (measured on NTVDM:
       `probe_win16_net.log` came back off the disk as `probe_wi.log`, and looking
       for the name the program asked for looked exactly like a program that had
       never run).  What the directory says after this file runs is the answer. */
    f = fopen( "wctl_long_filename.log", "w" );
    if ( f != 0 ) {
        fprintf( f, "wctl: asked for wctl_long_filename.log\n" );
        fclose( f );
    }
    f = fopen( "wctl83.log", "w" );
    if ( f != 0 ) {
        fprintf( f, "wctl: asked for wctl83.log\n" );
        fclose( f );
    }
    return f != 0 ? 7 : 9;
}
