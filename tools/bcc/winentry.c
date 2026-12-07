/* tools/bcc/winentry.c -- how a Windows GUI image reaches atui's main().

   atui's entry is an ordinary main(), which is what every front of this program is
   started by, including the PM one: OS/2's PM image is linked `system os2v2_pm` and
   its C runtime calls main.  Windows does not work that way.  A GUI subsystem image
   starts at WinMain, and the startup object this image links (c0w32.obj, the one
   tools/bcc/probe_winui.cpp settled on) calls WinMain and nothing else -- which is
   question 2 of that probe's list, "what does it take to link a GUI image", answered
   with the one file it costs.

   So this file is that one file: it builds the argv a C runtime would have built,
   calls main, and returns its status.  It is in C on purpose.  C++ forbids a program
   from declaring main, and this file's whole job is to declare it and call it; in C
   the declaration is legal, and the definition it reaches is Borland's unmangled
   `_main` -- main is exempt from the decoration every other C++ name in this image
   gets.  Being C also means it constructs nothing, and the C++ global constructors
   have already run by the time c0w32 calls WinMain.

   What it does not do, each for a reason rather than by accident:

     - It does not honour nCmdShow.  The driver shows the window SW_SHOWNORMAL from
       its own constructor (hardwwin.cpp), and a front that parks a window handle is
       the same front that would have to be told; one line of comment in one file is
       cheaper than a static that can be wrong about it.
     - It does not implement Windows' full quoting rules.  Double quotes group, and
       that is the whole of it: a backslash before a quote is not an escape here.  The
       log below prints what the application was handed, so the day an argument needs
       more, it is visible rather than inferred from odd behaviour.
     - It does not widen the command line.  GetCommandLineA hands over the ANSI page
       Windows used to build it, and the front's own rule (winuiTextToWide, code page
       437) starts after main.  A non-ASCII argument to a GUI image is unmeasured
       territory, which is stated here rather than discovered by a user.
*/

#include <windows.h>
#include <stdio.h>
#include <string.h>

/* The application's entry, defined in src/main.cpp. */
extern int main( int argc, char **argv );

enum
    {
    kMaxArgs = 64,
    kMaxLine = 2048
    };

static char gLine[ kMaxLine ];      /* the words point into this, so it outlives main's
                                       argument-parsing, which stores argv[0] */

/* Split a command line into words.  Returns how many there were. */
static int splitLine( const char *line, char *argv[], int maxArgs )
{
    int argc = 0;
    int out = 0;
    const char *p = line;

    while( argc < maxArgs )
        {
        while( *p == ' ' || *p == '\t' )
            ++p;
        if( *p == '\0' )
            break;

        argv[ argc++ ] = &gLine[ out ];
        while( *p != '\0' && *p != ' ' && *p != '\t' && out + 1 < kMaxLine )
            {
            if( *p == '"' )
                {
                ++p;                    /* the quote itself is not part of the word */
                while( *p != '\0' && *p != '"' && out + 1 < kMaxLine )
                    gLine[ out++ ] = *p++;
                if( *p == '"' )
                    ++p;
                }
            else
                gLine[ out++ ] = *p++;
            }
        gLine[ out++ ] = '\0';
        }
    argv[ argc ] = 0;
    return argc;
}

/* Does this token name the image itself?  Compared on the base name, without regard
 * to case, tolerating a launcher that left the .exe off.
 *
 * The question exists because the two hosts this has been run on answer it
 * differently, and getting it wrong is silent.  Measured on this wine: launching the
 * image with one argument handed WinMain the command line "--version" and nothing
 * else, so a plain split gave argc == 1 with argv[0] == "--version".  `--version` is
 * a mode main() reads from argv[1], so it went unseen and the run answered with the
 * terminal message and status 2 instead of a version and 0; and main()'s first act is
 * setArgv0(argv[0]) -- the answer to "where is atui installed", which is where the
 * undo journal goes -- so the program was on its way to believing it lives in a file
 * called --version.  Real Windows is documented to include the image name, which is
 * the other answer, and the one this branch exists to recognise rather than assume. */
static int namesImage( const char *token, const char *image )
{
    const char *t = strrchr( token, '\\' );
    const char *i = strrchr( image, '\\' );
    size_t lt, li;

    t = ( t != 0 ) ? t + 1 : token;
    i = ( i != 0 ) ? i + 1 : image;

    if( stricmp( t, i ) == 0 )
        return 1;

    lt = strlen( t );
    li = strlen( i );
    if( li > 4 && stricmp( i + li - 4, ".exe" ) == 0
        && lt == li - 4 && strnicmp( t, i, lt ) == 0 )
        return 1;
    return 0;
}

int APIENTRY WinMain( HINSTANCE hInst, HINSTANCE hPrev, LPSTR cmdLine, int show )
{
    char *argv[ kMaxArgs + 2 ];
    static char self[ MAX_PATH ];
    FILE *log;
    int argc, i, rc, named;

    (void) hInst;
    (void) hPrev;
    (void) show;

    /* "Which image is this", from the loader rather than from a string: the
     * documented answer, independent of what the launcher put in the command line, and
     * what every C runtime on Windows puts in argv[0]. */
    self[ 0 ] = '\0';
    if( GetModuleFileNameA( 0, self, (int) sizeof( self ) - 1 ) == 0 )
        sprintf( self, "atui" );        /* no image handle: slot 0 still needs a name */

    argc = splitLine( cmdLine != 0 ? cmdLine : "", &argv[ 1 ], kMaxArgs );
    named = ( argc >= 1 && namesImage( argv[ 1 ], self ) );
    if( named )
        {
        /* The first token was the image's own name.  The arguments behind it slide one
         * slot left into the place it vacates, and the count is unchanged, because the
         * module path that fills argv[0] is the same information said better. */
        memmove( &argv[ 1 ], &argv[ 2 ], (size_t) ( argc - 1 ) * sizeof( char * ) );
        --argc;
        }
    /* The other case needs no move at all: splitLine was pointed at &argv[1], so the
     * arguments are already where they belong and argv[0] is simply still free.  What
     * is left is to count the slot it takes and put the sentinel past the last word --
     * and the sentinel is one past the count, which is the line that decides whether
     * the last argument survives.  An earlier draft wrote it before incrementing, and
     * the run named for it (--root "C:\Program Files\x" --version) came back as
     * [--root, --root, C:\Program Files\x] with --version gone: the null over the last
     * word and nothing noticing, which is why this whole file prints what it built. */
    argv[ 0 ] = self;
    ++argc;
    argv[ argc ] = 0;

    /* The same reason hardwwin.log exists: a GUI image has no console to talk into,
     * and this file is the one place the command line is reassembled by hand.  The raw
     * line is in there as well as the result, because which shape the launcher used is
     * the fact the branch above decides on, and a decision that prints its evidence
     * can be checked against the next machine rather than argued about. */
    log = fopen( "winentry.log", "wt" );
    if( log != 0 )
        {
        fprintf( log, "WinMain: command line [%s]\n",
                 cmdLine != 0 ? cmdLine : "(null)" );
        fprintf( log, "         module     [%s]\n", self );
        fprintf( log, "         first token %s the image's name\n",
                 named ? "is" : "is not" );
        fprintf( log, "         argv: %d entr(y|ies)\n", argc );
        for( i = 0; i < argc; ++i )
            fprintf( log, "           [%d] [%s]\n", i, argv[ i ] );
        fclose( log );
        }

    rc = main( argc, argv );

    if( log != 0 )
        {
        log = fopen( "winentry.log", "at" );
        if( log != 0 )
            {
            fprintf( log, "main returned %d\n", rc );
            fclose( log );
            }
        }
    return rc;
}
