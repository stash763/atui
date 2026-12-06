/* tools/os2/probe_live.cpp -- a child that stays alive and says so, once per second.

   Written for one question, asked by probe_spawn.cpp: does the C library's system()
   wait for a child that is still running?  Answering it needs a child whose lifetime
   is known and whose liveness is recorded, and neither of those comes from a program
   that exits at once.  So this one sleeps for a number of seconds, writing a line each
   second with the clock beside it, and exits by itself -- nothing on the box has to be
   killed, which is the property that makes the measurement safe to run unattended.

   It is deliberately a character-mode program, because that is what atui's OS/2 editor
   default is: promptsEditor() answers "e.exe" under __OS2__, and the full screen editor
   is a text-mode application.  Whether system() waits for a PM child is a different
   question, and it is not this program's to answer.

   The heartbeat matters more than it looks: the pair of logs is the finding.  The
   parent writes "calling system()" and then nothing for 25 seconds, while this file
   writes one line a second in the same span, and the two files together show a call
   that waited for a child that was alive, which is what the design note about "arrives
   with its window and its work still ahead" would have to be false for. */

#include <stdio.h>
#include <stdlib.h>
#include <process.h>
#include <string.h>
#include <time.h>

#ifdef __OS2__
#include <os2.h>
#endif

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
    fprintf( f, "%s pid %ld %s\n", stamp, (long) getpid(), what );
    fflush( f );
}

int main( int argc, char **argv )
{
    FILE *f = fopen( "sp_live.log", "a" );
    int seconds = argc > 1 ? atoi( argv[ 1 ] ) : 20;
    int i;
    char line[ 64 ];

    if( f == 0 )
        return 2;
    if( seconds < 1 )
        seconds = 1;
    if( seconds > 120 )
        seconds = 120;

    sprintf( line, "alive, %d second(s) ahead", seconds );
    note( f, line );

    for( i = 0; i < seconds; ++i )
        {
#ifdef __OS2__
        DosSleep( 1000 );
#else
        sleep( 1 );
#endif
        note( f, "still alive" );
        }

    note( f, "done, exiting by itself" );
    fclose( f );
    return 0;
}
