/* tools/os2/probe_spawn.cpp -- does system() come back while the child is still there?

   Why this exists: src/core/promptfile.cpp launches the prompts file's editor with
   system(), and its comment says the spawn is synchronous on Unix and asynchronous on
   OS/2 and Windows -- "cmd starts the editor's window and returns, and the dialog's
   Reload button is the second half".  The Windows half of that was measured on the
   Windows 10 target and is false: system("notepad <path>") had not returned while
   notepad was running and returned when notepad was stopped.  The OS/2 half has never
   been measured at all -- the OS/2 test record lists the Edit button's live behaviour
   as an outstanding console-acceptance item -- so the two platforms have been sharing a
   sentence that neither was asked.

   The question is not whether e.exe is a good editor.  It is whether the call at the
   centre of this design returns before the editor is finished, because if it does not,
   the modal dialog that made the call is not processing messages while the person is
   typing into the editor: it is inside system().  On the PM front that means a dialog
   and a window that stop answering for the editor's lifetime, which is exactly what the
   Windows target does.

   So: log the clock, call system(), log the clock and the return value.  probe_live.exe
   is the child, and it logs a line per second into its own file, so the two logs
   interleaved by timestamp say which of the two happened -- a call that waited, or a
   call that returned and left a live child behind.  A second of resolution is finer than
   the question needs.

   Run it with a command to measure, or with none, which uses probe_live.exe 25:

       probe_spawn.exe
       probe_spawn.exe "echo control"
       probe_spawn.exe "e.exe prompts.txt"

   The last one is the case atui actually reaches for.  It is offered rather than run by
   default, because e.exe is an interactive full-screen editor: from a session with no
   display in front of it, whether it starts at all is its own question, and a probe that
   hangs waiting for a keystroke is not answering the one it was written for.  The sleep
   child answers the wait, and e.exe's own behaviour at the box's display stays the
   display item it already was. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void note( FILE *f, const char *what )
{
    const time_t now = time( 0 );
    char stamp[ 32 ];
    struct tm *tmv;

    strcpy( stamp, "?" );
    if( now != (time_t) -1 )
        {
        tmv = localtime( &now );
        if( tmv != 0 )
            strftime( stamp, sizeof( stamp ), "%H:%M:%S", tmv );
        }
    fprintf( f, "%s %s\n", stamp, what );
    fflush( f );
}

static void measure( FILE *f, const char *command )
{
    const time_t before = time( 0 );
    char line[ 512 ];
    int rc;

    sprintf( line, "calling system() with [%s]", command );
    note( f, line );
    rc = system( command );
    sprintf( line, "system() returned %d after %ld second(s)", rc,
             (long) (time( 0 ) - before) );
    note( f, line );
}

int main( int argc, char **argv )
{
    FILE *f = fopen( "sp_parent.log", "a" );

    if( f == 0 )
        return 2;

    note( f, "probe_spawn starting" );

    /* The control first: a command that is already over when the call is made should
     * come back at once, and if it does not, the numbers below measure the toolchain
     * rather than the child. */
    measure( f, "echo control" );

    if( argc > 1 )
        measure( f, argv[ 1 ] );
    else
        measure( f, "probe_live.exe 25" );

    note( f, "probe_spawn done" );
    fclose( f );
    return 0;
}
