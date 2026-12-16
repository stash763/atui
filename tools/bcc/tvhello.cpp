/* The first tvision program on a Windows window: what does the classic layer
   still need when the screen is a window?
   ---------------------------------------------------------------------------
   tools/os2/tvhello.cpp asked this question for OS/2 and the answer was a list
   of undefined symbols: the classic classes were compiled, but a program that
   uses them needs a console, and the bodies of THardwareInfo were only where
   the compiler that wrote them was.  This asks the same question of the Win32
   windowed front (tvision/source/winui/hardwwin.cpp), and it asks it the same
   way -- the whole path and nothing extra: construct an application, which
   brings the screen up through the driver; insert a dialog, which marks views
   exposed; draw the desktop, which hands cells to screenWrite; then take
   events, which is the input side.

   Two things make it a different file from the OS/2 one, and both are about the
   window rather than the classes.

   Entry.  A windowed image starts at WinMain, not main: -tW links the windowed
   startup object, which calls WinMain (measured with tools/bcc/probe_winui.cpp).
   So this file has one, and it does the little that main() would have done.
   atui's own GUI image will need the same shim in front of its main(), which is
   a thing to settle when the application is built this way rather than now.

   Mouth.  There is no console to write into, so progress goes to a file beside
   the image -- the driver's log is hardwwin.log and this app's is tvhello.log.
   The two together are the whole evidence: one says what the driver measured and
   painted, the other says what the application saw and received.  Log lines are
   the evidence rather than the exit code, which a GUI image does not give back to
   a caller that has no console either.

   What to look for in tvhello.log: the grid the driver reported and whether
   THardwareInfo::windowed() says True (the application stops drawing its own
   menu bar on that answer); that the desktop drew without the driver refusing;
   and then the events -- keys, including their translated keyCode, and mouse
   moves and clicks in cell coordinates.  Press Escape, or click the close box,
   to finish.

     tools/bcc/bcc-run.sh gui-build tools/bcc/tvhello.cpp
*/

#define Uses_TApplication
#define Uses_TDeskTop
#define Uses_TDialog
#define Uses_TEvent
#define Uses_TKeys
#define Uses_TProgram
#define Uses_THardwareInfo
#define Uses_TRect
#define Uses_TStaticText
#include <tvision/tv.h>

#include <stdio.h>
#include <stdarg.h>
#include <string.h>      // memcpy, strlen: the clipboard strings are this program's
#include <stdlib.h>      // getenv, for ATUI_IGNORE_QUIT

#include "tui/pmdialogs.h"

static FILE *logf = 0;

static void say( const char *fmt, ... )
{
    va_list ap;

    if( logf == 0 )
        {
        logf = fopen( "tvhello.log", "w" );
        if( logf == 0 )
            return;
        }
    va_start( ap, fmt );
    vfprintf( logf, fmt, ap );
    va_end( ap );
    fflush( logf );
}

/* The application's half of the native-dialog seam.  pmdialogs.h explains why it
 * is a pointer the application defines and a driver installs: the tvision link
 * must not grow an undefined symbol for a front it does not have.  A program that
 * uses a driver with dialogs in it therefore has to provide the pointer and the
 * few facts the dialogs show -- which is the same obligation atui takes in
 * src/tui/app.cpp, and the reason this harness is a real caller rather than a
 * stub that never asks. */
const PmDialogs *gPmDialogs = 0;

/* The driver's frame, for the one thing the harness cannot ask without it: repaint
   a window while a modal dialog owns the message loop (see pmThemeApply).
   Declared here rather than picked up from a header, because it is a measurement
   hook and not part of any interface this program should be depending on -- and the
   linker is what proves the driver it was built against has it. */
extern "C" HWND winuiFrameWindow( void );

/* What a kit answer means, spelled out because the number is easy to misread.  The
   kit fields answer "did a native dialog appear", not "did the user accept" -- see
   gDlgShown in dialogs.cpp -- and a 0 sends the application on to draw its tvision
   dialog for the same command.  Printing a bare 1 or 0 invites the first reading,
   which is the wrong one, and it is the wrong one that would go unnoticed. */
static const char *kitAnswer( int answered )
{
    return answered ? "the application stops here"
                    : "the application draws its own dialog next";
}

/* Text with bytes above 0x7f, which is the interesting case on this front and the
   reason these two strings exist.  The application's text is CP437 -- what the
   tvision buffer holds -- and a Win32 control filled through an A call reads those
   bytes as the machine's ANSI page instead: measured on the Windows 10 target,
   GetACP 1252 and GetOEMCP 437, byte 0x80 arrived in a list box as U+20AC, a euro
   sign, where the grid behind it and code page 437 both say U+00C7, a C-cedilla.  The
   driver's fix is to convert and call the W functions, so the two samples below are
   what proves the fix on two different calls: a row in a list box, and a line in a
   message box.

   The bytes are chosen to be unmistakable once the tables are read out, which the
   probe at tools/bcc/cprobe.cpp does: 0x80..0x82 are Ç, u-umlaut and e-acute in CP437
   and a euro sign, an undefined control slot and a low quotes in CP1252; 0xB0..0xDF is
   the shade and box-drawing range -- the range the driver's painting code gives as the
   whole reason the front is CP437 -- and CP1252 reads it as degrees, superscripts and a
   run of accented capitals where a frame corner belongs.

   Note what the samples also show, on the Wine run first: the block code points arrive
   correctly and still render as empty boxes in a dialog, because a dialog's font is the
   desktop's UI font and that font does not carry U+2580..U+2591.  A dialog is not the
   grid.  The string is right, which is what these checks measure, and no CP437
   box-drawing text should be expected to look like box drawing in one. */
static const char kAccentRow[] = "accent \x80 row";
static const char kAccentAbout[] =
    "accents \x80\x81\x82 and box \xb0\xb1\xb2\xdb\xdc\xdd\xde\xdf";

extern "C" const char *pmAboutText( void )
{
    static char withAccents[ 512 ];

    const char *plain =
        "tvhello on a Windows window.\n"
        "\n"
        "This text came from the application through pmAboutText(); the box\n"
        "around it is the driver's, and the OK button is the window manager's.";

    if( getenv( "ATUI_ACCENT" ) == 0 )
        return plain;

    /* Built rather than a single literal, so the sample line is the same bytes in
       both places it is shown and cannot drift from the list box's row. */
    strcpy( withAccents, plain );
    strcat( withAccents, "\n\n" );
    strcat( withAccents, kAccentAbout );
    return withAccents;
}

/* The theme, which in the real application is the palette the screen is painted
   with plus the saved setting (see pmThemeApply in src/tui/app.cpp).  All the
   dialog under test needs is that the facts live here: it asks which one is on, and
   it says when to change it.

   Applying one repaints here as it does there, and that is a front-side question
   worth its own measurement rather than an assumption: the kit call blocks, so the
   repaint happens with a modal dialog on the screen and the application's own event
   loop parked inside the call.  InvalidateRect and UpdateWindow are the shortest way
   to ask the driver whether it still paints under those conditions, and its paint
   counter in hardwwin.log answers.  What it does not measure is colour: the harness
   has no palette of any size to switch, only a repaint, so a theme that actually
   looks different is something only the atui image can confirm. */
static int gTheme = 0;

extern "C" {

int pmThemeCurrent( void )
{
    /* ATUI_THEME_START=1 opens the run with dark already on, which is the only way
       to tell "the dialog checked what the application said" from "the dialog
       always checks the first box" -- and the same for the accept direction, since
       clicking Classic from a dark start is the one transition a run that starts
       classic cannot see. */
    static int started = 0;

    if( !started )
        {
        const char *start = getenv( "ATUI_THEME_START" );
        started = 1;
        if( start != 0 )
            gTheme = atoi( start );
        }
    return gTheme;
}

void pmThemeApply( int which )
{
    say( "theme: applied %d [%s], was %d\n", which,
         which == 0 ? "classic" : "dark", gTheme );
    gTheme = which;
    InvalidateRect( winuiFrameWindow(), 0, TRUE );
    UpdateWindow( winuiFrameWindow() );
    say( "theme: asked the frame to repaint, see its paint counter\n" );
}

} /* extern "C" */

/* Settings: the form's values, which the real application keeps in its settings
   store and saves on OK (see pmSettingsApply in src/tui/app.cpp).  The ranges come
   along too, because the dialog writes them into its hint texts and a test that
   invented the ranges would not be testing that the hints show what the application
   actually accepts.

   What makes a settings dialog different from the two before it is that it has text
   fields, so the application's text travels out of a control as well as into one, and
   the outbound conversion can meet a character code page 437 has no byte for.  The
   applied line therefore prints the judging model's bytes as hex: "what the dialog
   handed back" is the thing under test, and a glyph in the log would leave the
   question of which byte it was open. */
static PmSettings gSettings;
static int gSettingsSeen = 0;

static void settingsDefaults( void )
{
    gSettings.wheelLines = 3;    gSettings.wheelMin = 1;    gSettings.wheelMax = 10;
    gSettings.requestMinutes = 5; gSettings.requestMin = 1; gSettings.requestMax = 60;
    gSettings.permissionMode = 1;
    gSettings.agentAvailable = getenv( "ATUI_SETTINGS_NOAGENT" ) == 0;
    gSettings.judgeSeconds = 30; gSettings.judgeMin = 5;   gSettings.judgeMax = 300;
    strcpy( gSettings.judgeModel, "judge-model-7b" );
    gSettings.commandTimeout = 120;
    gSettings.commandMin = 0;    gSettings.commandMax = 3600;
    gSettings.promptLines = 5;   gSettings.promptMin = 1;  gSettings.promptMax = 20;
}

extern "C" {

void pmSettingsSnapshot( PmSettings *out )
{
    if( !gSettingsSeen )
        {
        gSettingsSeen = 1;
        settingsDefaults();
        }
    *out = gSettings;
}

void pmSettingsApply( const PmSettings *in )
{
    char bytes[ 3 * sizeof( gSettings.judgeModel ) ];
    int i;

    bytes[ 0 ] = 0;
    for( i = 0; in->judgeModel[ i ] != '\0'; ++i )
        {
        char piece[ 4 ];
        sprintf( piece, "%s%02X", i ? " " : "", (unsigned char) in->judgeModel[ i ] );
        strcat( bytes, piece );
        }

    say( "settings: applied prompt %d, wheel %d, request %d, mode %d, judge %d,"
         " cmd %ld\n", in->promptLines, in->wheelLines, in->requestMinutes,
         in->permissionMode, in->judgeSeconds, (long) in->commandTimeout );
    say( "settings: model bytes: %s\n", bytes );

    gSettings = *in;
}

} /* extern "C" */

/* The model list, which in the real application is the provider store with the
   active model marked (see buildSwitchModelMenu_ in src/tui/app.cpp).  Here it is
   four labels and an index, because what is under test is the dialog's trip
   through the seam: the rows it is given, the row it marks active, and what it
   hands back when one is chosen.  The long last label is there to make horizontal
   scroll or truncation visible in a list box rather than hypothetical. */
static const char *kModels[ 4 ] =
    {
    "atui-primary",
    "atui-fast (256k)",
    "local-7b",
    "some-other-provider-with-a-longer-name"
    };
static int gActiveModel = 1;

extern "C" {

int pmModelCount( void )
{
    /* ATUI_MODEL_EMPTY takes the list away altogether, which is the state in which
       the kit is supposed to decline rather than show an empty box -- the behaviour
       the PM front has and a Windows front has to choose deliberately. */
    if( getenv( "ATUI_MODEL_EMPTY" ) != 0 )
        return 0;
    return (int) ( sizeof( kModels ) / sizeof( kModels[ 0 ] ) );
}

const char *pmModelLabel( int index )
{
    if( index < 0 || index >= pmModelCount() )
        return "";
    if( index == 1 && getenv( "ATUI_ACCENT" ) != 0 )
        return kAccentRow;
    return kModels[ index ];
}

int pmModelActive( void )
{
    /* ATUI_MODEL_NONE makes the application answer "nothing is active", which is
       the state in which the dialog's OK button has nothing to accept -- the one
       path in the dialog that is otherwise unreachable, since the list starts with
       a selection whenever the application has one. */
    if( getenv( "ATUI_MODEL_NONE" ) != 0 )
        return -1;
    return gActiveModel;
}

void pmModelChosen( int index )
{
    if( index < 0 || index >= pmModelCount() )
        {
        say( "model: refused index %d\n", index );
        return;
        }
    say( "model: chosen %d [%s], was %d\n", index, kModels[ index ], gActiveModel );
    gActiveModel = index;
}

} /* extern "C" */

/* ------------------------------------------------------------ providers ---- */

/* The provider store the editor reads and writes.  In the application it is a settings
   section per provider -- name, url, key, model, temperature, one flag -- plus a model
   list that a url can answer with (src/settings, src/net/models.cpp).  Here it is a
   table, because what is under test is a dialog reaching the store through the eleven
   functions of pmdialogs.h; but it is a table built in the shapes that make the
   interesting cases reachable, which is the whole art of this harness:

     * three providers by default, so the active mark is not the same fact as "first
       row" and switching rows is distinguishable from staying;
     * a fourth name long enough to make the list scroll (ATUI_PROV_COUNT);
     * an accented name under ATUI_ACCENT, which is the byte a control has to carry
       unchanged in both directions;
     * ATUI_PROV_STARNAME, which names one provider with a trailing " *" -- the case
       the PM front resolves by trimming the marker off the row's text and so cannot
       tell apart.  A front that identifies rows by position rather than by parsing
       what it painted does not care, and this is the run that shows which is which;
     * ATUI_PROV_TWINS, which goes one better: "local" active and "local *" next to it,
       so both rows are the same string and only the position can say which is which;
     * per-provider model lists of different lengths, because the model list is refilled
       whenever the provider changes: same-length lists hide an off-by-one there, and
       the failure is a dialog that lists one provider's models while editing another;
     * ATUI_PROV_REFRESH_FAIL, the only way to see the error path and to check that a
       failed refresh leaves the store's models where they were.

   ATUI_PROV_COUNT and ATUI_PROV_ACTIVE set how many and which is active; the defaults
   are three and the first. */
#define kProvMax 8
#define kProvModelMax 5

static PmProvider gProv[ kProvMax ];
static char gProvModels[ kProvMax ][ kProvModelMax ][ 56 ];
static int  gProvModelCount[ kProvMax ];
static int  gProvCount;
static int  gProvActive;
static int  gProvSeeded;
static int  gProvSaves;         /* pmProvSave() calls: the verbs' evidence */
static int  gProvRefreshes;

static void provSetModels( int which, const char *a, const char *b, const char *c )
{
    int n = 0;

    if( a != 0 )
        strcpy( gProvModels[ which ][ n++ ], a );
    if( b != 0 && n < kProvModelMax )
        strcpy( gProvModels[ which ][ n++ ], b );
    if( c != 0 && n < kProvModelMax )
        strcpy( gProvModels[ which ][ n++ ], c );
    gProvModelCount[ which ] = n;
}

static void provSeed( void )
{
    int i;

    if( gProvSeeded )
        return;
    gProvSeeded = 1;

    gProvCount = getenv( "ATUI_PROV_COUNT" ) != 0
                     ? atoi( getenv( "ATUI_PROV_COUNT" ) ) : 3;
    if( gProvCount < 0 )
        gProvCount = 0;
    if( gProvCount > kProvMax )
        gProvCount = kProvMax;
    gProvActive = getenv( "ATUI_PROV_ACTIVE" ) != 0
                      ? atoi( getenv( "ATUI_PROV_ACTIVE" ) ) : 0;
    if( gProvActive < 0 || gProvActive >= gProvCount )
        gProvActive = gProvCount > 0 ? 0 : -1;     /* no providers, no active one */

    for( i = 0; i < kProvMax; ++i )
        {
        memset( &gProv[ i ], 0, sizeof( gProv[ i ] ) );
        gProvModelCount[ i ] = 0;
        }

    /* Distinct names, none of them a prefix of another, because the front under test
       may resolve a row by reading its text and comparing: two names that differ only
       in the marker this dialog appends would let a wrong answer look right. */
    strcpy( gProv[ 0 ].name, "default" );
    strcpy( gProv[ 1 ].name, getenv( "ATUI_ACCENT" ) != 0 ? kAccentRow : "lab" );
    strcpy( gProv[ 2 ].name, "local" );
    strcpy( gProv[ 3 ].name,
            "a-provider-with-a-name-long-enough-to-scroll-the-list" );
    strcpy( gProv[ 4 ].name, "staging" );
    strcpy( gProv[ 5 ].name, "archive" );
    strcpy( gProv[ 6 ].name, "spare" );
    strcpy( gProv[ 7 ].name, "other" );
    if( getenv( "ATUI_PROV_STARNAME" ) != 0 && gProvCount > 1 )
        {
        /* The name itself ends with what the dialog uses as its mark.  The row then
           reads the same whether the marker is on this row or in the name, and a
           front that parses rows cannot tell them apart. */
        strcat( gProv[ gProvCount - 1 ].name, " *" );
        }
    if( getenv( "ATUI_PROV_TWINS" ) != 0 && gProvCount > 1 )
        {
        /* The sharpest form of the same case, and the one that cannot be argued about:
           provider 0 is named "local" and is the active one, and provider 1 is named
           "local *", so the two rows are the *same string* -- "local *" twice.  A front
           that recovers a name from a row has two rows saying one name and no way to
           pick; a front that uses the row's position edits provider 1, which is what
           `providers: set [1]` in the log says it did.  pmdlg.cpp's lookup trims both
           rows to "local" and answers with whichever provider is named that, which is a
           reading of its code rather than a measurement of this run. */
        strcpy( gProv[ 0 ].name, "local" );
        strcpy( gProv[ 1 ].name, "local *" );
        gProvActive = 0;
        }

    strcpy( gProv[ 0 ].baseUrl, "http://10.0.0.1:10001/v1" );
    strcpy( gProv[ 0 ].apiKey, "key-default" );
    strcpy( gProv[ 0 ].model, "llama" );
    strcpy( gProv[ 0 ].temperature, "0.70" );
    gProv[ 0 ].resendThinking = 0;

    strcpy( gProv[ 1 ].baseUrl, "http://127.0.0.1:8080/v1" );
    strcpy( gProv[ 1 ].apiKey, "" );
    strcpy( gProv[ 1 ].model, "ternary-27b" );
    strcpy( gProv[ 1 ].temperature, "0.20" );
    gProv[ 1 ].resendThinking = 1;

    strcpy( gProv[ 2 ].baseUrl, "http://example.test:1234/v1" );
    strcpy( gProv[ 2 ].apiKey, "key-local" );
    strcpy( gProv[ 2 ].model, "a-7b" );
    strcpy( gProv[ 2 ].temperature, "" );      /* never set: the "empty keeps it" case */
    gProv[ 2 ].resendThinking = 0;

    for( i = 3; i < kProvMax; ++i )
        {
        sprintf( gProv[ i ].baseUrl, "http://10.0.3.%d:10001/v1", i );
        strcpy( gProv[ i ].apiKey, "" );
        sprintf( gProv[ i ].model, "model-%d", i );
        strcpy( gProv[ i ].temperature, "0.50" );
        }

    /* Deliberately uneven: two, one, three.  See the comment above. */
    provSetModels( 0, "llama", "llama-code", 0 );
    provSetModels( 1, "ternary-27b", 0, 0 );
    provSetModels( 2, "a-7b", "b-7b-instruct", "c-coder-with-a-longer-model-name" );
    for( i = 3; i < kProvMax; ++i )
        provSetModels( i, gProv[ i ].model, 0, 0 );
}

/* The one thing a run may do to the store from the watch loop: rename a provider
   behind the dialog's back.  It is here because the providers dialog compares a row's
   text against the store before it acts on the row, and a check nobody has seen fire
   is the same as no check.  Renaming through the store's own array is what a second
   writer to the settings file would amount to: the list box keeps showing the old
   name, the store has a new one, and the row is now a claim about something that is no
   longer true. */
static void provRenameForWatch( int index )
{
    provSeed();
    if( index < 0 || index >= gProvCount )
        {
        say( "providers: rename refused, no index %d\n", index );
        return;
        }
    say( "providers: [%s] renamed from outside the dialog\n", gProv[ index ].name );
    strcpy( gProv[ index ].name, "renamed-while-open" );
}

extern "C" {

int pmProvCount( void )
{
    provSeed();
    return gProvCount;
}

int pmProvActive( void )
{
    provSeed();
    return gProvActive;
}

const char *pmProvName( int index )
{
    provSeed();
    if( index < 0 || index >= gProvCount )
        return "";
    return gProv[ index ].name;
}

void pmProvGet( int index, PmProvider *out )
{
    provSeed();
    if( index < 0 || index >= gProvCount || out == 0 )
        return;
    *out = gProv[ index ];
}

void pmProvSet( int index, const PmProvider *in )
{
    provSeed();
    if( index < 0 || index >= gProvCount || in == 0 )
        {
        say( "providers: set refused for index %d\n", index );
        return;
        }
    /* What the store was told, in the two forms that matter: the identity, and whether
       the value actually moved.  A dialog that commits the wrong row is the bug this
       table exists to catch, so the line names the row it wrote as well as the name it
       was given. */
    say( "providers: set [%d] name [%s] url [%s] model [%s] temp [%s] resend %d"
         " (was name [%s] url [%s])\n", index, in->name, in->baseUrl, in->model,
         in->temperature, in->resendThinking, gProv[ index ].name,
         gProv[ index ].baseUrl );
    gProv[ index ] = *in;
}

void pmProvSave( void )
{
    provSeed();
    ++gProvSaves;
    say( "providers: save #%d, %d provider(s), active [%d] [%s]\n", gProvSaves,
         gProvCount, gProvActive, pmProvName( gProvActive ) );
}

int pmProvAdd( void )
{
    char name[ 64 ];
    int i;

    provSeed();
    if( gProvCount >= kProvMax )
        {
        say( "providers: add refused, the table holds %d\n", kProvMax );
        return -1;
        }
    i = gProvCount;
    sprintf( name, "new-%d", i + 1 );
    memset( &gProv[ i ], 0, sizeof( gProv[ i ] ) );
    strcpy( gProv[ i ].name, name );
    strcpy( gProv[ i ].temperature, "0.70" );
    provSetModels( i, name, 0, 0 );
    ++gProvCount;
    /* Saved by the caller's own rule (a verb persists), counted here so a run can see
       the add and the save as two facts. */
    pmProvSave();
    say( "providers: added [%d] [%s]\n", i, name );
    return i;
}

int pmProvDelete( int index )
{
    int i;

    provSeed();
    if( index < 0 || index >= gProvCount )
        {
        say( "providers: delete refused, no index %d\n", index );
        return 0;
        }
    if( gProvCount <= 1 )
        {
        say( "providers: delete of [%s] refused, the only provider\n",
             gProv[ index ].name );
        return 0;
        }
    say( "providers: deleting [%d] [%s]\n", index, gProv[ index ].name );
    for( i = index; i + 1 < gProvCount; ++i )
        {
        int m;

        gProv[ i ] = gProv[ i + 1 ];
        for( m = 0; m < kProvModelMax; ++m )
            {
            strcpy( gProvModels[ i ][ m ], gProvModels[ i + 1 ][ m ] );
            gProvModels[ i ][ m ][ sizeof( gProvModels[ i ][ m ] ) - 1 ] = '\0';
            }
        gProvModelCount[ i ] = gProvModelCount[ i + 1 ];
        }
    --gProvCount;
    if( gProvActive >= gProvCount )
        gProvActive = 0;
    else if( gProvActive > index )
        --gProvActive;
    pmProvSave();
    return 1;
}

void pmProvSetActive( int index )
{
    provSeed();
    if( index < 0 || index >= gProvCount )
        {
        say( "providers: make active refused, no index %d\n", index );
        return;
        }
    say( "providers: active %d [%s], was %d\n", index, gProv[ index ].name,
         gProvActive );
    gProvActive = index;
    pmProvSave();
}

int pmProvModelCount( int index )
{
    provSeed();
    if( index < 0 || index >= gProvCount )
        return 0;
    return gProvModelCount[ index ];
}

const char *pmProvModelName( int index, int model )
{
    provSeed();
    if( index < 0 || index >= gProvCount || model < 0
        || model >= gProvModelCount[ index ] )
        return "";
    return gProvModels[ index ][ model ];
}

void pmProvPickModel( int index, const char *model )
{
    provSeed();
    if( index < 0 || index >= gProvCount || model == 0 )
        {
        say( "providers: pick refused, no index %d\n", index );
        return;
        }
    say( "providers: [%s] model [%s], was [%s]\n", gProv[ index ].name, model,
         gProv[ index ].model );
    strncpy( gProv[ index ].model, model, sizeof( gProv[ index ].model ) - 1 );
    gProv[ index ].model[ sizeof( gProv[ index ].model ) - 1 ] = '\0';
    pmProvSave();
}

int pmProvRefresh( int index, const char *url, const char *key,
                   const char *modelWant, char *err, int errLen )
{
    int keep = -1, m;
    const char *wanted = modelWant != 0 ? modelWant : "";

    provSeed();
    if( index < 0 || index >= gProvCount )
        return -1;
    ++gProvRefreshes;

    /* The two urls, side by side, because that comparison is the measurement: a dialog
       that refreshed the stored url when the field said otherwise would answer about a
       machine the person was not pointing at, and only this line distinguishes the two
       after the fact.  The key is counted rather than printed, since printing keys is
       not a habit worth starting in a harness that writes a log file. */
    say( "providers: refresh #%d of [%s]: typed url [%s], stored url [%s],"
         " key %d byte(s), wanted model [%s]\n", gProvRefreshes,
         gProv[ index ].name, url != 0 ? url : "", gProv[ index ].baseUrl,
         key != 0 ? (int) strlen( key ) : 0, wanted );

    if( getenv( "ATUI_PROV_REFRESH_FAIL" ) != 0 )
        {
        /* Long on purpose: the status static is 286 dialog units and the front is
           expected to ellipsize it, so a short message would not test that the whole
           error still reaches somewhere readable. */
        sprintf( err, "GET %s/models failed: no route to host (checked the url,"
                 " the key and that the server is up; nothing was changed)",
                 url != 0 ? url : "?" );
        say( "providers: refresh failed, models left at %d row(s)\n",
             gProvModelCount[ index ] );
        return -1;
        }

    for( m = 0; m < gProvModelCount[ index ]; ++m )
        {
        if( strcmp( gProvModels[ index ][ m ], wanted ) == 0 )
            keep = m;
        }
    provSetModels( index, "fresh-1", "fresh-2", "fresh-3" );
    if( keep >= 0 )
        {
        /* The model list came from elsewhere; the chosen model is kept as the chosen
           model even when the new list does not contain it, which is what the
           application's refresh does and why the field has to be repainted. */
        say( "providers: refresh kept the wanted model [%s]\n", wanted );
        }
    else
        {
        strcpy( gProv[ index ].model, gProvModels[ index ][ 0 ] );
        }
    say( "providers: refresh answered %d model(s), model now [%s]\n",
         gProvModelCount[ index ], gProv[ index ].model );
    return gProvModelCount[ index ];
}

} /* extern "C" */

/* --------------------------------------------------------------- undo ------ */

/* The journal the undo box lists.  In the application these are entries read from
   atui's own journal directory, ordered the way the application orders them (an
   interrupted write first, then newest first), and a row carries an ordinal, a path
   and the clock of the saved copy.  Here they are a table, because what is under
   test is the dialog and the seam rather than the file format -- but it is a table
   built in the shapes that make the interesting cases possible: more than nine
   rows, so an ordinal in double digits has to come from the row's own digits rather
   than from its position; a path longer than the dialog, which is what the
   horizontal scroll bar's extent is measured against; and one entry whose restore
   needs a person and one whose does not, which is the permission policy arriving in
   a native box.  ATUI_UNDO_ROWS and ATUI_UNDO_NOASK set those; the defaults are
   three rows, the first one needing a yes. */
#define kUndoMax 16

static int  gUndoSeen;
static int  gUndoCount;
static char gUndoTarget[ kUndoMax ][ 96 ];
static char gUndoClock[ kUndoMax ][ 16 ];
static char gUndoStamp[ kUndoMax ][ 32 ];
static int  gUndoAsks[ kUndoMax ];

static void undoDefaults( void )
{
    /* A journal that is switched off holds nothing, and its header says so in the
       application's words; rows alongside that header would be a state the real
       application cannot be in. */
    if( getenv( "ATUI_UNDO_OFF" ) != 0 )
        {
        gUndoCount = 0;
        gUndoSeen = 1;
        return;
        }

    const char *rows[] = {
        "src\\main.cpp",
        "src\\tui\\app.cpp",
        "docs\\notes\\a-relative-path-long-enough-to-need-the-scroll-bar\\restoring.md",
        "src\\core\\journal.cpp",
        "tests\\core\\test_journal.cpp",
        "src\\tui\\pmdialogs.h",
        "docs\\README.md",
        "src\\tui\\keys.cpp",
        "tools\\bcc\\tvhello.cpp",
        "src\\core\\config.cpp",
        "include\\atui\\core\\format.h"
    };
    const int want = getenv( "ATUI_UNDO_ROWS" ) != 0
                         ? atoi( getenv( "ATUI_UNDO_ROWS" ) ) : 3;
    int i, n = want;

    if( n < 0 )
        n = 0;
    if( n > (int) ( sizeof( rows ) / sizeof( rows[ 0 ] ) ) )
        n = (int) ( sizeof( rows ) / sizeof( rows[ 0 ] ) );

    for( i = 0; i < n; ++i )
        {
        strcpy( gUndoTarget[ i ], rows[ i ] );
        if( i == 1 && getenv( "ATUI_ACCENT" ) != 0 )
            strcpy( gUndoTarget[ i ], "src\\accent \x80 file.cpp" );
        /* MM-DD HH:MM, which is what the application's row shows, and a full stamp
           for the questions to name. */
        sprintf( gUndoClock[ i ], "12-%02d %02d:%02d", 4 + i / 24, 9 + i, 7 + 3 * i );
        sprintf( gUndoStamp[ i ], "2026-12-%02d %02d:%02d:%02d", 4 + i / 24,
                 9 + i, 7 + 3 * i, i );
        /* The permission policy, asked once per row: the first row is the one whose
           file atui's rules would not overwrite without a person, unless the run
           says nothing should ask. */
        gUndoAsks[ i ] = getenv( "ATUI_UNDO_NOASK" ) == 0 && i == 0;
        }

    gUndoCount = n;
    gUndoSeen = 1;
}

extern "C" {

int pmUndoCount( void )
{
    if( !gUndoSeen )
        undoDefaults();
    return gUndoCount;
}

const char *pmUndoLabel( int index )
{
    static char label[ 192 ];

    if( index < 0 || index >= gUndoCount )
        return "";
    sprintf( label, "%d. %s   %s", index + 1, gUndoTarget[ index ],
             gUndoClock[ index ] );
    return label;
}

const char *pmUndoTarget( int index )
{
    return index >= 0 && index < gUndoCount ? gUndoTarget[ index ] : "";
}

const char *pmUndoStamp( int index )
{
    return index >= 0 && index < gUndoCount ? gUndoStamp[ index ] : "";
}

const char *pmUndoHeader( void )
{
    static char text[ 192 ];

    if( getenv( "ATUI_UNDO_OFF" ) != 0 )
        return "The undo journal is switched off ([undo] enabled), so atui holds "
               "no copies of anything.";
    /* The application's own shape: directory, how much is kept, and a word about
       interrupted writes.  Long enough to be worth measuring against the width of
       the static it lands in. */
    sprintf( text, "%s - %d saved, %d.%03d KiB of 512.0 KiB%s",
             getenv( "ATUI_UNDO_DIR" ) != 0 ? getenv( "ATUI_UNDO_DIR" )
                                            : "C:\\Users\\stash\\.atui\\journal",
             gUndoCount, 12 + gUndoCount, 340 + 11 * gUndoCount,
             getenv( "ATUI_UNDO_PENDING" ) != 0 ? ", 1 interrupted" : "" );
    return text;
}

int pmUndoNeedsConfirm( int index )
{
    return index >= 0 && index < gUndoCount ? gUndoAsks[ index ] : 0;
}

void pmUndoQuestion( int index, char *buf, int bufLen )
{
    if( buf == 0 || bufLen <= 0 )
        return;
    buf[ 0 ] = '\0';
    if( index < 0 || index >= gUndoCount )
        return;
    /* The application's words, because the front shows what it is handed and a
       harness that wrote friendlier ones would be measuring its own text. */
    sprintf( buf,
             "Restore '%s'?\n\nIt held these bytes on %s, and atui's rules would "
             "not overwrite the file without asking a person:\n\n  outside the "
             "project, exact mode\n\nPut the saved copy back?",
             gUndoTarget[ index ], gUndoStamp[ index ] );
}

void pmUndoRestore( int index, char *msg, int msgLen )
{
    if( msg != 0 && msgLen > 0 )
        msg[ 0 ] = '\0';
    if( index < 0 || index >= gUndoCount )
        return;
    say( "undo: restored %s\n", gUndoTarget[ index ] );
    if( msg != 0 && msgLen > 0 )
        sprintf( msg, "restored %s", gUndoTarget[ index ] );
}

void pmUndoDiscard( int index, char *msg, int msgLen )
{
    int i;

    if( msg != 0 && msgLen > 0 )
        msg[ 0 ] = '\0';
    if( index < 0 || index >= gUndoCount )
        return;
    say( "undo: discarded %s\n", gUndoTarget[ index ] );
    if( msg != 0 && msgLen > 0 )
        sprintf( msg, "Discarded the copy of %s", gUndoTarget[ index ] );

    /* The entry really goes away, which is the point: the dialog refills from the
       journal after acting, and "one row fewer, and the rows renumbered" is the
       measurement that the refill is the journal rather than a repaint. */
    for( i = index; i + 1 < gUndoCount; ++i )
        {
        strcpy( gUndoTarget[ i ], gUndoTarget[ i + 1 ] );
        strcpy( gUndoClock[ i ], gUndoClock[ i + 1 ] );
        strcpy( gUndoStamp[ i ], gUndoStamp[ i + 1 ] );
        gUndoAsks[ i ] = gUndoAsks[ i + 1 ];
        }
    --gUndoCount;
}

/* ------------------------------------------------------------ prompts -----
 *
 * The instruction file this dialog reads, kept as real bytes in a real file in the
 * run's directory.  A file rather than a table in this program, and that is the whole
 * point of the dialog: pmPromptsView() promises to report what the file holds at the
 * moment it is called, and the only honest way to measure a front that keeps that
 * promise is to let something else change the file while the dialog is up.  So the
 * file is seeded by ATUI_PROMPT_LINES, ATUI_PROMPT_TOUCH appends a line at that many
 * milliseconds into a run to stand for an editor saving, and "Edit in editor..." runs
 * ATUI_PROMPT_EDITOR through system() exactly as the application's own
 * openPromptsEditor() does.
 *
 * One seeded line is longer than the kit's preview field, so what reaches the dialog
 * is a fitted line and the dialog's width measurement is made on the text a real
 * prompt file would produce rather than on a line chosen to fit. */
static const char *kPromptLines[] =
    {
    "When you change a file, say which file it was and why in one line.",
    "Prefer the smallest edit that fixes the bug over the one that reads better.",
    "Do not add a dependency without asking first, and do not remove one just to make a build pass, because a build that passes for the wrong reason is the more expensive of the two failures.",
    "Run the tests you are told to run, and only those.",
    "If a command fails twice, stop and say what you learned from it.",
    "Keep answers short unless somebody asked for a long one.",
    "Never push without a person saying to push.",
    "A file you have not read is a file you must not edit.",
    "Report the version of any tool you ran, in the same message.",
    "When a test disagrees with a comment, believe the test."
    };
static const int kPromptLineCount = (int) ( sizeof( kPromptLines )
                                            / sizeof( kPromptLines[ 0 ] ) );

/* The kit says the preview rows arrive "already fitted to the dialog's width", and
 * the application fits them at 119.  Fitting here too is the honest copy: a harness
 * that handed over an unfitted 190-character line would be measuring the front's
 * reaction to a state the application never produces. */
static const int kPromptFit = 119;

static int gPromptBrief = -1;         // the setting, not the file's: OK writes this

static const char *promptFileName( void )
{
    const char *name = getenv( "ATUI_PROMPT_FILE" );

    return name != 0 ? name : "prompts.txt";
}

static const char *promptEditorName( void )
{
    const char *name = getenv( "ATUI_PROMPT_EDITOR" );

    return name != 0 ? name : "notepad";
}

static void promptFullPath( char *out, int maxBytes )
{
    char *full = _fullpath( out, promptFileName(), maxBytes );

    if( full == 0 )
        {
        strncpy( out, promptFileName(), maxBytes - 1 );
        out[ maxBytes - 1 ] = '\0';
        }
}

static void copyPromptField( char *dst, int maxBytes, const char *src )
{
    strncpy( dst, src, maxBytes - 1 );
    dst[ maxBytes - 1 ] = '\0';
}

static void promptsFileWrite( int lines )
{
    FILE *f = fopen( promptFileName(), "wb" );
    int i;

    if( f == 0 )
        {
        say( "prompts: could not create the seeded file %s\n", promptFileName() );
        return;
        }
    if( lines < 0 )
        lines = 0;
    if( lines > kPromptLineCount )
        lines = kPromptLineCount;
    for( i = 0; i < lines; ++i )
        fprintf( f, "%s\n", kPromptLines[ i ] );
    fclose( f );
}

/* An editor saving while the dialog is open, which is the state the Reload button
 * exists for and the state a dialog that cached its view would get wrong. */
static void promptsFileAppend( const char *line )
{
    FILE *f = fopen( promptFileName(), "ab" );

    if( f == 0 )
        return;
    fprintf( f, "%s\n", line );
    fclose( f );
}

void pmPromptsView( PmPromptsView *out )
{
    FILE *f;
    char line[ 256 ];
    int n = 0;

    if( out == 0 )
        return;

    out->hostBrief = 0;
    out->lineCount = 0;
    out->filePath[ 0 ] = '\0';
    out->editorName[ 0 ] = '\0';
    out->preview[ 0 ][ 0 ] = '\0';
    out->preview[ 1 ][ 0 ] = '\0';
    out->preview[ 2 ][ 0 ] = '\0';

    /* Opened, read and closed on every call: a view built from a cached copy would
     * make Reload a repaint and this whole rig would pass. */
    f = fopen( promptFileName(), "rb" );
    if( f != 0 )
        {
        while( fgets( line, (int) sizeof( line ), f ) != 0 )
            {
            int len = (int) strlen( line );

            while( len > 0 && (line[ len - 1 ] == '\n' || line[ len - 1 ] == '\r') )
                line[ --len ] = '\0';
            if( n < 3 )
                {
                /* fitPreviewLine()'s rule, mark and all: cut to width-1 and put a
                 * tilde where the cut was.  Cloning the application's marker matters
                 * here more than most, because the mark sits at the end of the line
                 * this dialog cannot show whole -- a harness that handed over a
                 * tidier line would be hiding the bug this row is looking for. */
                if( len > kPromptFit )
                    {
                    line[ kPromptFit - 1 ] = '~';
                    line[ kPromptFit ] = '\0';
                    }
                copyPromptField( out->preview[ n ],
                                 (int) sizeof( out->preview[ n ] ), line );
                }
            ++n;
            }
        fclose( f );
        }

    out->lineCount = n;
    promptFullPath( out->filePath, (int) sizeof( out->filePath ) );
    copyPromptField( out->editorName, (int) sizeof( out->editorName),
                     promptEditorName() );
    /* The stored setting, defaulted on first sight so that a run which never opens
     * the dialog cannot be confused by a value this program wrote earlier. */
    if( gPromptBrief < 0 )
        gPromptBrief = getenv( "ATUI_PROMPT_BRIEF" ) != 0
                           ? atoi( getenv( "ATUI_PROMPT_BRIEF" ) ) : 1;
    out->hostBrief = gPromptBrief;

    say( "prompts: view taken, %d line(s), brief %d, file [%s]\n",
         out->lineCount, out->hostBrief, out->filePath );
}

void pmPromptsEdit( void )
{
    char path[ 260 ];
    char cmd[ 512 ];
    int rc;

    promptFullPath( path, (int) sizeof( path ) );
    /* The application's own shape: editor, a space, the quoted path, through
     * system().  Which is to say through cmd, which waits for a console program and
     * not for a GUI one -- so this is where the dialog's two very different editors
     * part company, and the return value is the only evidence of which one this was. */
    sprintf( cmd, "%s \"%s\"", promptEditorName(), path );
    say( "prompts: starting the editor [%s]\n", cmd );
    rc = system( cmd );
    say( "prompts: the editor command returned %d\n", rc );
}

void pmPromptsOk( int hostBrief )
{
    PmPromptsView after;

    pmPromptsView( &after );
    /* Both halves of the promise: the checkbox is taken, and the file is left where
     * it was.  The line count is re-read from the file rather than remembered, which
     * is the only way this line could show that no save happened here. */
    say( "prompts: OK applied brief %d; file still %d line(s)\n",
         hostBrief, after.lineCount );
    gPromptBrief = hostBrief;
}

} /* extern "C" */

/* ------------------------------------------------------------ sessions ---- */

/* The conversation list the Sessions box reads and changes.  In the application that
   is SessionStore (src/tui/sessions.cpp): up to sixteen seats, each holding a title
   and a transcript, one of them active.  The transcript half is nothing a dialog test
   can see and there is no screen here to move, so this is the titles and the active
   index -- with the store's *rules* rather than approximations of them, because those
   rules are exactly what a dialog can find out:

     * a row's text is "N. title" with "   <- here" on the active one, copied from
       sessionLabel_() rather than paraphrased, so a run comparing this front with the
       PM one is comparing one grammar;
     * a blank title on New is not refused: it gets the next generated "Session N"
       from a counter that never reuses a number (add(), autoTitleFor());
     * a blank title on Rename *is* refused -- the one row in a list of names that
       would name nothing -- and blanks around a title are trimmed while blanks inside
       it stay, because titles are sentences sometimes (trim_());
     * sixteen is the ceiling and the answer at it is pmSessFull, which is why there is
       no ATUI_SESS_FULL: set the count to sixteen and press New;
     * the store is never empty.  Deleting the last conversation resets the seat to a
       fresh auto-titled one, which a dialog sees as a list that refuses to go away;
     * deleting before the active seat shifts the active seat down, deleting the active
       one leaves it on what was next, and deleting the last row lands it on the new
       last -- remove()'s three cases;
     * a reply in flight refuses New, Switch and Delete, and does NOT refuse Rename,
       because a rename touches nothing the turn reads (sessionRename_ carries no
       guard).  That asymmetry is a fact about the seam and gets its own run.

   ATUI_SESS_COUNT and ATUI_SESS_ACTIVE set the starting shape -- the count cannot go
   below one, which is not a shortcut but the store's own invariant.  ATUI_SESS_BUSY
   stands for the turn that is running.  ATUI_SESS_CUT=N removes session N from the
   store at ATUI_CUT_MS milliseconds into the run, from outside the dialog: that is the
   state a stale row ordinal is made of, and it is the cost of identity that travels in
   a label measured rather than argued about. */
#define kSessMax 16         /* SessionStore::kMaxSessions; the ceiling is reachable,
                               so it does not need a flag to stand for it */

static char gSess[ kSessMax ][ 96 ];
static int  gSessCount;
static int  gSessActive;
static int  gSessSeeded;
static int  gSessBusy;
static int  gSessMoves;         /* switches that actually changed the seat */
static unsigned long gSessNextAuto = 1;
static char gSessLabel[ 200 ];  /* pmSessionsLabel's reused static, as the app's is */
static char gSessMenu[ 200 ];
static char gSessEcho[ 200 ];   /* a label copied out of the reused static, for prints */

/* The store's trim_: surrounding blanks and tabs go, inside ones stay. */
static void sessTrim( const char *in, char *out )
{
    int a = 0, b = (int) strlen( in );

    while( a != b && ( in[ a ] == ' ' || in[ a ] == '\t' ) )
        ++a;
    while( b != a && ( in[ b - 1 ] == ' ' || in[ b - 1 ] == '\t' ) )
        --b;
    memcpy( out, in + a, (size_t) ( b - a ) );
    out[ b - a ] = '\0';
}

static void sessSeed( void )
{
    int i, want;

    if( gSessSeeded )
        return;
    gSessSeeded = 1;
    gSessBusy = getenv( "ATUI_SESS_BUSY" ) != 0;

    want = getenv( "ATUI_SESS_COUNT" ) != 0
               ? atoi( getenv( "ATUI_SESS_COUNT" ) ) : 3;
    if( want < 1 )
        want = 1;                   /* never empty: the store's rule, so this rig's */
    if( want > kSessMax )
        want = kSessMax;

    /* Three shapes of title, because the rows differ in ways this dialog has to
       survive: one short, one long enough to run past the list's width (the header
       line and the horizontal extent are both measured against that), and one whose
       only interesting property is the byte no console in this chain carries.  None
       is a prefix of another, and none is another with the active marker appended, so
       a row's text cannot stand for two conversations. */
    strcpy( gSess[ 0 ], "first greeting" );
    strcpy( gSess[ 1 ], getenv( "ATUI_ACCENT" ) != 0
                            ? kAccentRow : "refactor the parser and its tests" );
    strcpy( gSess[ 2 ], "quit" );
    for( i = 3; i < kSessMax; ++i )
        sprintf( gSess[ i ], "seed %d", i + 1 );

    gSessCount = want;
    gSessActive = getenv( "ATUI_SESS_ACTIVE" ) != 0
                      ? atoi( getenv( "ATUI_SESS_ACTIVE" ) ) : 0;
    if( gSessActive < 0 || gSessActive >= gSessCount )
        gSessActive = 0;

    /* Past the seeded rows, so a generated title cannot collide with a seeded one --
       next_ in the real store is the number the next auto title carries. */
    gSessNextAuto = (unsigned long) ( gSessCount + 1 );
}

/* The one thing a run may do from the watch loop: take a conversation out of the
   store while the dialog is looking at it.  The rows are rebuilt only after a verb,
   so the list keeps showing the numbers it read at the last refill -- which is the
   only way to see what the ordinal-in-the-label identity costs. */
static void sessCutForWatch( int index )
{
    sessSeed();
    if( index < 0 || index >= gSessCount )
        {
        say( "sessions: cut refused, no index %d\n", index );
        return;
        }
    say( "sessions: [%s] cut from outside the dialog\n", gSess[ index ] );
    memmove( &gSess[ index ], &gSess[ index + 1 ],
             (size_t) ( gSessCount - index - 1 ) * sizeof( gSess[ 0 ] ) );
    --gSessCount;
    if( gSessCount < 1 )
        {
        strcpy( gSess[ 0 ], "Session 99" );
        gSessCount = 1;
        gSessActive = 0;
        return;
        }
    if( index < gSessActive )
        --gSessActive;
    else if( gSessActive >= gSessCount )
        gSessActive = gSessCount - 1;
}

extern "C" {

int pmSessionsCount( void )
{
    sessSeed();
    return gSessCount;
}

int pmSessionsActive( void )
{
    sessSeed();
    return gSessActive;
}

const char *pmSessionsLabel( int i )
{
    sessSeed();
    gSessLabel[ 0 ] = '\0';
    if( i < 0 || i >= gSessCount )
        return gSessLabel;
    sprintf( gSessLabel, "%d. %s", i + 1, gSess[ i ] );
    if( i == gSessActive )
        strcat( gSessLabel, "   <- here" );
    return gSessLabel;
}

const char *pmSessionsMenuLabel( int i )
{
    int c;

    sessSeed();
    gSessMenu[ 0 ] = '\0';
    if( i < 0 || i >= gSessCount )
        return gSessMenu;
    sprintf( gSessMenu, "%d. %s", i + 1, gSess[ i ] );
    /* pmSessionsMenuLabel flattens tildes because a menu engine eats them; this
       front has no native menu, so the function exists to be answered rather than
       called -- but it answers the same way, since the harness is what a future
       front would be measured against. */
    for( c = 0; gSessMenu[ c ] != '\0'; ++c )
        if( gSessMenu[ c ] == '~' )
            gSessMenu[ c ] = '-';
    return gSessMenu;
}

void pmMenuSessionChosen( unsigned index )
{
    /* No native menu on this front, so nothing should ever arrive here.  It answers
       anyway -- loudly -- because "nothing calls it" is a claim about a driver that a
       log line can keep honest. */
    say( "sessions: menu pick %u, which this front has no menu to make\n",
         (unsigned) index );
}

int pmSessionsNew( const char *title )
{
    char given[ 96 ];

    sessSeed();
    if( gSessBusy )
        {
        say( "sessions: new refused, a reply is in flight\n" );
        return pmSessBusy;
        }
    if( gSessCount >= kSessMax )
        {
        say( "sessions: new refused, %d is what this keeps\n", kSessMax );
        return pmSessFull;
        }
    sessTrim( title != 0 ? title : "", given );
    if( given[ 0 ] == '\0' )
        {
        sprintf( gSess[ gSessCount ], "Session %lu", gSessNextAuto );
        ++gSessNextAuto;
        }
    else
        strcpy( gSess[ gSessCount ], given );
    /* New means "and I want to be in it": the switch is part of the verb here too,
       because a new conversation nobody moved into is the bug users blame the app for. */
    say( "sessions: added [%d] [%s], was %d seat(s)\n",
         gSessCount, gSess[ gSessCount ], gSessCount );
    ++gSessCount;
    gSessActive = gSessCount - 1;
    return pmSessOK;
}

int pmSessionsRename( int i, const char *title )
{
    char given[ 96 ];

    sessSeed();
    if( i < 0 || i >= gSessCount )
        {
        say( "sessions: rename refused, no index %d\n", i );
        return pmSessNoRow;
        }
    sessTrim( title != 0 ? title : "", given );
    if( given[ 0 ] == '\0' )
        {
        say( "sessions: rename %d refused, the title is blank\n", i );
        return pmSessNoTitle;
        }
    say( "sessions: renamed [%d] [%s] -> [%s]\n", i, gSess[ i ], given );
    strcpy( gSess[ i ], given );
    return pmSessOK;
}

int pmSessionsDelete( int i )
{
    sessSeed();
    if( gSessBusy )
        {
        say( "sessions: delete refused, a reply is in flight\n" );
        return pmSessBusy;
        }
    if( i < 0 || i >= gSessCount )
        {
        say( "sessions: delete refused, no index %d\n", i );
        return pmSessNoRow;
        }
    say( "sessions: deleting [%d] [%s] of %d\n", i, gSess[ i ], gSessCount );
    memmove( &gSess[ i ], &gSess[ i + 1 ],
             (size_t) ( gSessCount - i - 1 ) * sizeof( gSess[ 0 ] ) );
    --gSessCount;
    if( gSessCount < 1 )
        {
        /* Never empty: the seat resets to a fresh auto-titled conversation. */
        sprintf( gSess[ 0 ], "Session %lu", gSessNextAuto );
        ++gSessNextAuto;
        gSessCount = 1;
        gSessActive = 0;
        say( "sessions: the last one went, the seat reset to [%s]\n", gSess[ 0 ] );
        return pmSessOK;
        }
    if( i < gSessActive )
        --gSessActive;
    else if( gSessActive >= gSessCount )
        gSessActive = gSessCount - 1;
    say( "sessions: %d seat(s) left, active %d [%s]\n",
         gSessCount, gSessActive, gSess[ gSessActive ] );
    return pmSessOK;
}

int pmSessionsSwitch( int i )
{
    sessSeed();
    if( i < 0 || i >= gSessCount )
        {
        say( "sessions: switch refused, no index %d\n", i );
        return pmSessNoRow;
        }
    if( gSessBusy )
        {
        say( "sessions: switch to %d refused, a reply is in flight\n", i );
        return pmSessBusy;
        }
    if( i == gSessActive )
        {
        say( "sessions: switch to the session already looked at (%d)\n", i );
        return pmSessOK;
        }
    say( "sessions: switch %d [%s], was %d [%s]\n",
         i, gSess[ i ], gSessActive, gSess[ gSessActive ] );
    gSessActive = i;
    ++gSessMoves;
    return pmSessOK;
}

} /* extern "C" */

/* The store printed on both sides of a run.  Every verb here changes the store where
   it stands -- New, Rename, Delete all persist on the spot, and Switch is the one that
   only moves the seat -- so the store is the evidence, and the pair of prints is what
   tells a verb that worked from a button that only repainted. */
static void saySessions( const char *when )
{
    int i, count, active;

    /* Every number is taken into a local before the line is printed, because Borland
       pushes arguments right-to-left and `say(..., pmSessionsCount(), gSessNextAuto)`
       reads the global *before* the call that seeds the store has run: the first print
       of a run then reported next-auto as 1, the static initializer's value, while the
       second reported the truth.  A log line that changes between the two sides of a
       run that changed nothing is the exact thing this rig exists not to produce. */
    sessSeed();
    count = gSessCount;
    active = gSessActive;
    say( "sessions: %s -- %d seat(s), active %d [%s], %d move(s), next auto %lu\n",
         when, count, active, active >= 0 ? gSess[ active ] : "",
         gSessMoves, gSessNextAuto );
    for( i = 0; i < count; ++i )
        {
        /* The label as well as the title: the front reads the label, so a run should
           be able to see the number and the marker it read, not just the title it was
           derived from. */
        strcpy( gSessEcho, pmSessionsLabel( i ) );
        say( "sessions: %s [%d] title [%s] label [%s]\n", when, i, gSess[ i ],
             gSessEcho );
        }
}

/* ------------------------------------------------------------ the entry field --- */

/* The four questions the driver asks the application on its own account.  In the
   program they live in src/tui/app.cpp: pmKitPromptLines() is the settings value
   that caps how tall the prompt strip may grow, and the other three are what the
   entry field's Enter, PgUp/PgDn and Ctrl-T mean.  Here they are the same
   questions, logged -- plus one line of the window that shows what arrived,
   because "the driver's Enter reached the application" is a claim about two
   layers of plumbing and a screenshot holding the same words in the strip and in
   the grid is the shape of proof that does not depend on a log being believed. */

static int  gSubmits  = 0;
static int  gPages    = 0;
static int  gExtents  = 0;      // how often the bar asked the app for its range
static int  gJumps    = 0;
static int  gThinking = 0;
static char gLastSubmit[ 256 ] = "(none yet)";

/* A static line the application can rewrite while the window is up.  TStaticText
   owns the text it is given and frees it, and offers no setter, so the buffer is
   allocated once here and written in place: one allocation, one free, and no
   second free waiting at the desktop's destruction. */
class LiveText : public TStaticText
{
public:
    char *buf;

    LiveText( const TRect& bounds, const char *t )
        : TStaticText( bounds, t ), buf( 0 ) {}

    void show( const char *t )
        {
        if( buf == 0 )
            {
            delete[] (char *) text;
            buf = new char[ 128 ];
            buf[ 0 ] = 0;
            text = buf;
            }
        strncpy( buf, t, 127 );
        buf[ 127 ] = 0;
        drawView();
        }
};

static LiveText *gEcho = 0;

/* One log line per submit.  The strip can hold a hard newline, and a log line
   that runs over is a line whose count cannot be compared between two hosts, so
   the newlines are written as \\n and the byte count goes on the line too. */
static void sayOneLine( const char *what, const char *text )
{
    char flat[ 3 * 80 ];
    size_t w = 0, i;
    int bytes = 0;

    if( text == 0 )
        {
        say( "%s: (null)\n", what );
        return;
        }
    for( i = 0; text[ i ] != '\0'; ++i )
        ++bytes;
    for( i = 0; text[ i ] != '\0' && w < sizeof flat - 5; ++i )
        {
        if( text[ i ] == '\n' )
            {
            flat[ w++ ] = '\\';
            flat[ w++ ] = 'n';
            }
        else if( text[ i ] == '\r' )
            {
            flat[ w++ ] = '\\';
            flat[ w++ ] = 'r';
            }
        else
            flat[ w++ ] = text[ i ];
        }
    flat[ w ] = 0;
    say( "%s: %d byte(s) [%s]\n", what, bytes, flat );
}

extern "C" {

int pmKitPromptLines( void )
{
    /* ATUI_PROMPT_LINES is the settings dialog's answer for a run, and the
       number the strip's growth is measured against: 1 says never grow, 3 and 5
       say where it stops.  The clamps are the application's own (its
       pmKitPromptLines is the raw setting); the driver clamps again, which is
       the point of measuring a cap rather than trusting one. */
    const char *env = getenv( "ATUI_PROMPT_LINES" );
    int n = env != 0 ? atoi( env ) : 5;

    if( n < 1 )
        n = 1;
    if( n > 40 )
        n = 40;
    return n;
}

void pmPromptSubmit( const char *text )
{
    ++gSubmits;
    sayOneLine( "submit", text );
    if( text != 0 )
        {
        strncpy( gLastSubmit, text, sizeof gLastSubmit - 1 );
        gLastSubmit[ sizeof gLastSubmit - 1 ] = 0;
        }
    if( gEcho != 0 )
        {
        char line[ 128 ];
        sprintf( line, "submit #%d: %.60s", gSubmits, gLastSubmit );
        gEcho->show( line );
        }
}

void pmTranscriptPage( int direction )
{
    ++gPages;
    say( "page: %+d (%s), #%d\n", direction,
         direction < 0 ? "up" : "down", gPages );
}

/* The other two questions the windowed driver's scrollbar asks (hardwwin.cpp's
   extern block names all three).  A harness has no transcript, so the honest
   extent is the one app.cpp returns before a transcript exists: no lines, one
   line of page, nothing scrolled -- the bar reads "fits" and stays out of the
   way.  Without these two the windowed image links against the real app but not
   against this harness, which is the difference between the era route building
   a window and not building one. */
void pmTranscriptExtent( int *total, int *view, int *pos )
{
    ++gExtents;
    *total = 0;
    *view  = 1;
    *pos   = 0;
}

void pmTranscriptJump( int line )
{
    ++gJumps;
    say( "jump: to line %d (the bar asked for its extent %d times before this)\n",
            line, gExtents );
}

void pmToggleThinking( void )
{
    ++gThinking;
    say( "thinking: toggle, #%d\n", gThinking );
}

} /* extern "C" */

class TvHello : public TApplication
{

public:

    // TProgInit is a virtual base, so the most derived class has to name it:
    // the three create-functions are TProgram's own statics, which is what
    // TApplication passes too.  Forgetting it is E390 "cannot generate default
    // constructor to initialize 'TProgInit'" rather than anything clearer.
    TvHello() :
        TProgInit( &TProgram::initStatusLine,
                   &TProgram::initMenuBar,
                   &TProgram::initDeskTop ),
        TApplication()
    {
    }

};

/* Where the driver's clipboard callback puts its text, and how much of it.  The
 * accept function of requestClipboardText is called with a view that only lives
 * for the call, so anything that outlives it has to be copied here. */
static char gotText[ 256 ];
static int  gotLen;

static void noteClipboard( TStringView text )
{
    gotLen = (int) text.size();
    if( gotLen > (int) sizeof( gotText ) - 1 )
        gotLen = (int) sizeof( gotText ) - 1;
    memcpy( gotText, text.data(), gotLen );
    gotText[ gotLen ] = '\0';
}

/* The dialog helper: after ATUI_DISMISS_MS milliseconds it acts on whatever dialog
 * the run just opened, and ATUI_DISMISS_ACTION says what that is -- `close` (the
 * default: the message the close box posts, which every dialog here treats as a
 * refusal), `ok` (the message the default button posts), or `none`, which leaves
 * the dialog alone for a click made from outside.  `ok` is what this front's own
 * dialogs see when their OK is clicked and it dismisses them; measured, it does
 * nothing to a system MessageBox, whose procedure does not take a posted command the
 * way a dialog built from a template does -- so use `close` with the About box, which
 * for a one-button message box returns IDOK anyway and still measures "shown and
 * dismissed".  With ATUI_DISMISS_ROW=N it selects that row before acting, the message
 * a click on a row posts, so a list dialog's accept path can be walked end to end.
 * With ATUI_READBACK=N it reads row N out of the list box when the dialog appears and
 * writes the code points it finds (see readBackRow); reading and acting are separate,
 * so a run can measure the control and still leave the click to somebody else.
 *
 * A modal dialog needs somebody to dismiss it and there is nobody here: without
 * this, a run that opens one never ends and so proves nothing about what happened
 * after.  Messages rather than clicks are the mechanism because a message does not
 * need a mouse, a window position or a display, which makes the same test runnable
 * on Wine and repeatable on a machine with no remote driver pointed at it.  The
 * target runs the real clicks, with this helper in watch mode.  Either way it keeps
 * a diary, because a dialog that closes on its own is the failure worth catching:
 * every change of state goes into dismiss.log with the time, so a box that vanished
 * early has a timestamp next to the driver's lines rather than being a rumour.  A
 * separate file, because a second thread writing to the application's log through
 * the same FILE* is a race dressed up as a diagnostic.
 *
 * A thread rather than a SetTimer, though a timer is the smaller mechanism: a
 * timer belongs to the message loop that would have to dispatch it, and a system
 * dialog runs a loop of its own, whose interest in another window's timers is not
 * something this file should assume.  And CreateThread rather than _beginthreadex,
 * because this image is built against the single-threaded runtime and only the
 * kernel call is honest about what it is. */

/* What the helper does when its moment comes, and to which dialog.  Posting
 * messages is what the controls do when they are clicked -- the same WM_COMMAND a
 * real click puts in the dialog's queue, so the dialog procedure cannot tell the
 * difference and the test does not need a mouse.  That is what makes the accept
 * path measurable on a host with no way to move a pointer.
 *
 * `close` is the refuse path (the close box, Escape and Cancel all end a dialog
 * without a choice), `ok` posts the same command the default button posts, and
 * `watch` says to record and never act: used when the one dismissing the dialog is
 * a click made from outside the process, as on the target.  Without a watch mode a
 * measured click has to beat the helper, and a result that depends on which of two
 * actors was faster is not a measurement; the first real-click run on the target
 * lost its dialog to exactly that race, ninety seconds in.
 *
 * Before acting it can also put the dialog into a state worth acting on:
 * ATUI_DISMISS_ROW selects a list row, ATUI_DISMISS_RADIO clicks a radio button,
 * ATUI_CLEAR empties an edit control (which is how "the user left this alone" arrives
 * from a native box), and ATUI_TYPE writes a list of hex code points into the edit
 * control named by ATUI_TYPE_FIELD.  Hex rather than text because the interesting
 * characters are the ones no console in this chain can carry -- U+4E2D is what proves
 * the front's outbound conversion substitutes and says so -- and because a shell is
 * then not part of what the test depends on.  ATUI_PUSH presses the n-th push button
 * and ATUI_ANSWER=yes|no answers the question box that a verb asks, which is the only
 * way to reach the second modal layer from outside.  ATUI_CLICK_CHECK ticks the n-th
 * checkbox, which is how a run shows that OK applies what the control says rather than
 * what the file said.  ATUI_PROMPT_TOUCH appends a line to the instruction file at
 * that many milliseconds into a run, standing for an editor saving while the dialog is
 * open -- the state the Reload button exists to notice.  ATUI_DISMISS_LIST says which of
 * a dialog's list boxes a row means, counted in template order (the providers editor has
 * two, and their models are the second), and ATUI_PUSH2 presses a second verb after the
 * first, which is how a run reaches a state made of two clicks.  ATUI_PROV_RENAME
 * renames a provider from outside while the dialog is open -- the only way to show that
 * a front's row check can fire.  ATUI_TYPE takes hex code points, or "fill:N" for N
 * copies of 'x' when what matters is length rather than content.  All of these address
 * controls by class and style, never by the driver's ids. */
enum { kDismissClose = 0, kDismissOK = 1, kDismissWatch = 2 };

struct DismissWhat
    {
    const char *title;
    int ms;
    int row;          // list box row to select before acting
    int readRow;      // list box row to read back as code points when it appears
    int radio;        // radio button to click (BM_CLICK) before acting
    const char *type; // code points to write into an edit control, in hex
    int typeField;    // which edit control (by order), when type is set
    int clear;        // edit control to empty (-1 for none): the "left alone" case
    int push;         // push button to press (posted BM_CLICK), -1 for none
    int ask;          // question box after a push: 1 answers Yes, 0 answers No, -1 none
    int note;         // non-zero: write out the dialog's static texts before closing
    int tab;          // >= 0: write the controls' tab stops, after posting this many Tabs
    int check;        // checkbox to tick (posted BM_CLICK), -1 for none
    int touch;        // >= 0: append a line to the instruction file at this many ms
    int list;         // which list box a row or a read-back means (0 = the first)
    int push2;        // second push button, pressed after the first: a verb on a verb
    int rename;       // provider index the harness renames mid-run
    int renameAt;     // ...at this many ms (-1: never)
    int cut;          // session index the harness removes mid-run: a stale row ordinal
    int cutAt;        // ...at this many ms (-1: never)
    int row2;         // row selected again between the two verbs (-1: keep none)
    int action;
    };

/* How long a watch-only helper stays interested.  Generous on purpose: the thing
 * it is waiting for is somebody else, and a helper that gave up before the click
 * would report the dialog as having vanished by itself. */
static const int kWatchMs = 5 * 60 * 1000;

static DismissWhat watchWhat =
    { "atui - About", 3000, -1, -1, -1, 0, -1, -1, -1, -1, 0, -1, -1, -1, 0, -1,
      -1, -1, -1, -1, -1, kDismissClose };
static FILE *watchLog = 0;

static void watchNote( const char *what, int elapsed )
{
    if( watchLog == 0 )
        /* Append, with the file removed at startup: a run that shows two dialogs
         * should have both of them in the diary rather than the second erasing
         * the first. */
        watchLog = fopen( "dismiss.log", "a" );
    if( watchLog != 0 )
        {
        fprintf( watchLog, "[%s] %6d ms: %s\n", watchWhat.title, elapsed, what );
        fflush( watchLog );
        }
}

/* What a control actually stored, written as code points.
 *
 * This lives on this side of the seam on purpose.  A screenshot is a claim about a
 * font as much as about a string -- a correct conversion into a code point the
 * dialog's font does not carry arrives as an empty box, which looks like a bug in
 * the conversion and is not one.  Reading the row back out of the list box with
 * LB_GETTEXT is the string itself, and it is the same read that the accessibility
 * interface does, so the numbers here and the text a screen reader reports should
 * agree.
 *
 * The read is a wide one, which is what makes it able to see the conversion this
 * harness exists to check: the driver converts its CP437 bytes and fills the control
 * through a W call, and the answer comes back as U+00C7 for byte 0x80 -- code page
 * 437's C-cedilla -- where an A call would have stored whatever the machine's ANSI page
 * makes of it, which on a CP1252 desktop is U+20AC, a euro sign.  It is done from this
 * thread rather than from the driver because it is a measurement of the driver, and a
 * front that reports on its own conversion is a front that can pass a test it should
 * fail. */
static void readBackRow( HWND dlg, int row, int elapsed )
{
    HWND list = FindWindowEx( dlg, 0, "LISTBOX", 0 );
    WCHAR wide[ 64 ];
    char piece[ 8 ];
    char text[ 320 ];
    int n, i;

    if( list == 0 )
        {
        watchNote( "readback: no list box in this dialog", elapsed );
        return;
        }

    for( i = 0; i < 64; ++i )
        wide[ i ] = 0;
    n = (int) SendMessageW( list, LB_GETTEXT, (WPARAM) row, (LPARAM) wide );
    if( n == LB_ERR || n < 0 )
        {
        watchNote( "readback: no such row", elapsed );
        return;
        }

    text[ 0 ] = 0;
    for( i = 0; i + 12 < (int) sizeof( text ) && i < 32 && wide[ i ] != 0; ++i )
        {
        sprintf( piece, "%s%04X", i ? " " : "", (unsigned) wide[ i ] );
        strcat( text, piece );
        }
    if( wide[ i ] != 0 )
        strcat( text, " ..." );
    watchNote( text[ 0 ] != 0 ? text : "readback: row is empty", elapsed );
}

/* Which of a dialog's radio buttons is which, by style rather than by control
 * number: the harness has no copy of the driver's ids, and a rig that has to be kept
 * in step with numbers inside the unit it is testing can quietly agree with an old
 * version of it.  BS_AUTORADIOBUTTON is 0x0009 and the button-type field is the low
 * four bits; both are spelled out, because BC5's headers name BS_AUTORADIOBUTTON but
 * not the mask, and inventing a mask is a quieter bug than writing the number. */
static int isRadioButton( HWND ctl )
{
    return ((int) GetWindowLong( ctl, GWL_STYLE ) & 0x000f) == 0x0009;
}

/* The n-th radio button, counted in the order the template lists them, which is the
 * order the user sees them. */
static HWND nthRadioButton( HWND dlg, int n )
{
    HWND ctl = 0;
    int seen = 0;

    for(;;)
        {
        ctl = FindWindowEx( dlg, ctl, "BUTTON", 0 );
        if( ctl == 0 )
            return 0;
        if( isRadioButton( ctl ) )
            {
            if( seen == n )
                return ctl;
            ++seen;
            }
        }
}

/* The n-th list box of a dialog, counted in template order.
 *
 * Needed by a dialog with two of them -- the providers editor has the providers and
 * their models -- where "select row 2" is ambiguous and picking the first list box
 * found would mean a run cannot reach the second.  It is the same rule as every other
 * control in this rig: counted by window class, in the order the template lists them,
 * which is the order the person sees. */
static HWND nthListBox( HWND dlg, int n )
{
    HWND ctl = 0;
    int seen = 0;

    for(;;)
        {
        ctl = FindWindowEx( dlg, ctl, "LISTBOX", 0 );
        if( ctl == 0 )
            return 0;
        if( seen == n )
            return ctl;
        ++seen;
        }
}

/* Click a radio button, and record what the group says afterwards.
 *
 * BM_CLICK rather than BM_SETCHECK, because it is what a click is: the button sends
 * its parent BN_CLICKED and the dialog manager performs the either/or, so the group's
 * exclusivity is exercised instead of stepped around.  Reading both back is the
 * measurement worth having -- a group that reports two checked boxes has its buttons
 * in two groups, which is the mistake the WS_GROUP marks in dialogs.rc exist to stop,
 * and a template edit that drops one would otherwise show up as a theme that can be
 * set to two things at once. */
static void clickRadio( HWND dlg, int which, int elapsed )
{
    char piece[ 24 ];
    char text[ 200 ];
    WCHAR label[ 32 ];
    HWND radio = nthRadioButton( dlg, which );
    HWND scan = 0;
    int i;

    if( radio == 0 )
        {
        watchNote( "radio: no such radio button in this dialog", elapsed );
        return;
        }

    /* Named by its own caption rather than by an index a reader has to look up:
     * "which one did it click" should be answerable from this line alone. */
    for( i = 0; i < 32; ++i )
        label[ i ] = 0;
    GetWindowTextW( radio, label, 31 );
    text[ 0 ] = 0;
    for( i = 0; i + 16 < (int) sizeof( text ) && i < 16 && label[ i ] != 0; ++i )
        {
        sprintf( piece, "%s%04X", i ? " " : "", (unsigned) label[ i ] );
        strcat( text, piece );
        }
    strcat( text, " clicked" );
    watchNote( text, elapsed );

    SendMessage( radio, BM_CLICK, 0, 0 );

    text[ 0 ] = 0;
    for( i = 0; i < 4; ++i )
        {
        scan = nthRadioButton( dlg, i );
        if( scan == 0 )
            break;
        sprintf( piece, "%s%d=%s", i ? " " : "group: ", i,
                 (int) SendMessage( scan, BM_GETCHECK, 0, 0 ) == BST_CHECKED
                     ? "checked" : "clear" );
        strcat( text, piece );
        }
    watchNote( text, elapsed );
}

/* The n-th edit control of a dialog, by window class rather than by control id --
 * the same reason as the radios: the ids belong to the template and this rig should
 * not be keeping step with them.  A field's own contents, logged before anything is
 * written to it, are what identify it: the judging-model field says so by holding the
 * model name. */
static HWND nthEdit( HWND dlg, int n )
{
    HWND ctl = 0;
    int seen = 0;

    for(;;)
        {
        ctl = FindWindowEx( dlg, ctl, "EDIT", 0 );
        if( ctl == 0 )
            return 0;
        if( seen == n )
            return ctl;
        ++seen;
        }
}

/* What a control holds, as code points. */
static void noteControlText( HWND ctl, const char *prefix, int elapsed )
{
    WCHAR wide[ 64 ];
    char piece[ 8 ];
    char text[ 220 ];
    int i;

    for( i = 0; i < 64; ++i )
        wide[ i ] = 0;
    GetWindowTextW( ctl, wide, 63 );

    strcpy( text, prefix );
    for( i = 0; i + (int) strlen( text ) + 8 < (int) sizeof( text ) && i < 24
             && wide[ i ] != 0; ++i )
        {
        sprintf( piece, "%s%04X", i ? " " : "= ", (unsigned) wide[ i ] );
        strcat( text, piece );
        }
    if( wide[ i ] != 0 )
        strcat( text, " ..." );
    watchNote( text, elapsed );
}

/* Type into a field from a list of code points in hex -- "4a,75,64" is three
 * characters and "4E2D" is one the front's code page has no byte for.
 *
 * SetWindowTextW rather than keystrokes: what matters is what the control holds when
 * OK runs, and naming a code point is the only way to ask for one that does not
 * depend on a keyboard layout, an input method, or a console that can display it.
 * Hex is how you write a character that no shell in this chain can represent.
 *
 * The field's previous contents go into the diary first, so the log says which field
 * took the text instead of trusting an index a reader has to look up somewhere. */
static void typeInto( HWND dlg, int field, const char *codePoints, int elapsed )
{
    WCHAR wide[ 192 ];
    char note[ 80 ];
    HWND ctl = nthEdit( dlg, field );
    const char *p = codePoints;
    int n = 0;

    if( ctl == 0 )
        {
        watchNote( "type: no such edit control", elapsed );
        return;
        }

    sprintf( note, "type: field %d held", field );
    noteControlText( ctl, note, elapsed );

    if( strncmp( codePoints, "fill:", 5 ) == 0 )
        {
        /* N copies of 'x', because a length is what a field's limit is about and 140
         * hex code points in an environment variable is not a thing anyone should
         * type.  This is the knob that measures how much an edit really takes. */
        const int want = atoi( codePoints + 5 );
        int have = 0;

        while( have + 1 < (int) ( sizeof( wide ) / sizeof( wide[ 0 ] ) )
               && have < want )
            wide[ have++ ] = L'x';
        wide[ have ] = 0;
        SetWindowTextW( ctl, wide );
        sprintf( note, "type: %d 'x' written to field %d, control now holds %d",
                 have, field, (int) SendMessage( ctl, WM_GETTEXTLENGTH, 0, 0 ) );
        watchNote( note, elapsed );
        return;
        }

    for(;;)
        {
        unsigned value = 0;
        int digits = 0;

        while( *p == ' ' || *p == ',' )
            ++p;
        while( *p != '\0' && digits < 4
               && ( ( *p >= '0' && *p <= '9' ) || ( *p >= 'a' && *p <= 'f' )
                    || ( *p >= 'A' && *p <= 'F' ) ) )
            {
            const unsigned digit = ( *p >= '0' && *p <= '9' )
                                     ? (unsigned) (*p - '0')
                                     : (unsigned) ((*p | 0x20) - 'a') + 10u;
            value = value * 16 + digit;
            ++p;
            ++digits;
            }
        if( digits == 0 || n + 1 >= (int) ( sizeof( wide ) / sizeof( wide[ 0 ] ) ) )
            break;
        wide[ n++ ] = (WCHAR) value;
        }
    wide[ n ] = 0;

    SetWindowTextW( ctl, wide );
    sprintf( note, "type: %d code point(s) written to field %d", n, field );
    watchNote( note, elapsed );
}

/* Empty a field.  This is how "the user left this alone" arrives from a native box,
 * and the tvision rule is that an empty numeric field keeps the value it had -- so
 * the measurement here is of the rule, not of the widget. */
static void clearField( HWND dlg, int field, int elapsed )
{
    HWND ctl = nthEdit( dlg, field );

    if( ctl == 0 )
        {
        watchNote( "clear: no such edit control", elapsed );
        return;
        }
    watchNote( "clear: field emptied", elapsed );
    SetWindowTextW( ctl, L"" );
}

/* The n-th push button of a dialog, again by class and style: BS_PUSHBUTTON is 0
 * and BS_DEFPUSHBUTTON is 1 in the low four bits of the style, and the other button
 * classes -- the check box's 2 and 3, the radios' 9 -- are not what this is looking
 * for.  Written out rather than by name because BC5 has no mask for the button type
 * field, and inventing one is a quieter bug than writing the number. */
static HWND nthPushButton( HWND dlg, int n )
{
    HWND ctl = 0;
    int seen = 0;

    for(;;)
        {
        ctl = FindWindowEx( dlg, ctl, "BUTTON", 0 );
        if( ctl == 0 )
            return 0;
        if( ((int) GetWindowLong( ctl, GWL_STYLE ) & 0x000f) <= 0x0001 )
            {
            if( seen == n )
                return ctl;
            ++seen;
            }
        }
}

/* Press a button by its position among the dialog's push buttons, and name it by
 * the caption it carries.
 *
 * Posted, not sent, and that is the difference between this and the radio buttons
 * above.  A verb on this dialog can open a second modal box, and a SendMessage
 * would not come back until that box was gone -- leaving this thread parked in the
 * window manager with the question unanswered and the test looking like a hang.
 * BM_CLICK still posts BN_CLICKED to the parent, so the dialog manager does its
 * usual work; what it does not do is wait to be told how it went, which is why the
 * diary lines come from reading the dialog afterwards rather than from a return. */
static void clickPushButton( HWND dlg, int which, int elapsed )
{
    char piece[ 24 ];
    char text[ 220 ];
    WCHAR label[ 32 ];
    HWND ctl = nthPushButton( dlg, which );
    int i;

    if( ctl == 0 )
        {
        watchNote( "push: no such push button in this dialog", elapsed );
        return;
        }

    for( i = 0; i < 32; ++i )
        label[ i ] = 0;
    GetWindowTextW( ctl, label, 31 );
    text[ 0 ] = 0;
    for( i = 0; i + 16 < (int) sizeof( text ) && i < 16 && label[ i ] != 0; ++i )
        {
        sprintf( piece, "%s%04X", i ? " " : "", (unsigned) label[ i ] );
        strcat( text, piece );
        }
    strcat( text, " pressed" );
    watchNote( text, elapsed );

    PostMessage( ctl, BM_CLICK, 0, 0 );
}

/* Select a list row again, between two verbs.  Same two messages the first selection
 * posts -- LB_SETCURSEL plus the LBN_SELCHANGE a click would have sent, with the id
 * read off the window -- for all the reasons recorded at the first selection, and a
 * reason of its own for existing separately: a dialog that rebuilds its rows after a
 * verb has no selection to carry into the next one, so "delete this row, then switch
 * to what that row became" needs the row chosen twice.  That sequence is the only way
 * to see whether a refill renumbered the rows the way the store did. */
static void selectRowAgain( HWND dlg, int list, int row, int elapsed )
{
    HWND box = nthListBox( dlg, list );
    char text[ 80 ];

    if( box == 0 )
        {
        watchNote( "row2: no such list box", elapsed );
        return;
        }
    SendMessage( box, LB_SETCURSEL, (WPARAM) row, 0 );
    PostMessage( dlg, WM_COMMAND,
                 MAKEWPARAM( (int) GetWindowLong( box, GWL_ID ), LBN_SELCHANGE ),
                 (LPARAM) box );
    sprintf( text, "list %d row %d selected again, LBN_SELCHANGE posted", list, row );
    watchNote( text, elapsed );
}
static HWND nthCheckBox( HWND dlg, int n )
{
    HWND ctl = 0;
    int seen = 0;

    for(;;)
        {
        ctl = FindWindowEx( dlg, ctl, "BUTTON", 0 );
        if( ctl == 0 )
            return 0;
        if( ((int) GetWindowLong( ctl, GWL_STYLE ) & 0x000f) == 0x0003 )
            {
            if( seen == n )
                return ctl;
            ++seen;
            }
        }
}

/* Tick a checkbox the way a pointer does -- one BM_CLICK, which flips it -- and write
 * down what it said before and after, read from the control rather than from the
 * driver.
 *
 * This exists for one question, and it is the question this dialog is built around:
 * does OK apply the state of the checkbox, or the state of the file the dialog was
 * opened from?  A run that opens the dialog and accepts it cannot tell, because the
 * two agree.  Changing the control first and accepting is the only way to make them
 * disagree, and disagreement is what an answer means.  Posted rather than sent for the
 * same reason as the buttons: BM_CLICK on a checkbox whose handler opened something
 * would park this thread until that something was gone. */
static void clickCheckBox( HWND dlg, int which, int elapsed )
{
    char text[ 128 ];
    HWND ctl = nthCheckBox( dlg, which );

    if( ctl == 0 )
        {
        watchNote( "check: no such checkbox in this dialog", elapsed );
        return;
        }

    sprintf( text, "checkbox %d: was %s", which,
             (int) SendMessage( ctl, BM_GETCHECK, 0, 0 ) == BST_CHECKED
                 ? "checked" : "clear" );
    PostMessage( ctl, BM_CLICK, 0, 0 );
    /* Read afterwards from the queue being empty rather than from a sleep: the click
     * was posted to this dialog's thread, so by the time a message this thread sends
     * to the same control comes back, the click has been handled. */
    SendMessage( dlg, WM_NULL, 0, 0 );
    strcat( text, (int) SendMessage( ctl, BM_GETCHECK, 0, 0 ) == BST_CHECKED
                      ? ", now checked" : ", now clear" );
    watchNote( text, elapsed );
}

/* The question box a dialog has just asked: the second #32770, owned by the dialog
 * rather than being it.  FindWindowEx with no parent walks the top-level windows,
 * which is where both live. */
static HWND questionBox( HWND dlg )
{
    HWND wnd = 0;

    for(;;)
        {
        wnd = FindWindowEx( 0, wnd, "#32770", 0 );
        if( wnd == 0 )
            return 0;
        if( wnd != dlg && (HWND) GetWindow( wnd, GW_OWNER ) == dlg )
            return wnd;
        }
}

/* Answer a question box, recording the state of the windows underneath it first.
 *
 * The state is the reason this exists.  A message box disables the window that owns
 * it, and this dialog is already disabled by the modal loop it was built in, with
 * the application's frame disabled underneath that.  If the box restored what it
 * "disabled" the way a naive owner does, the frame would be clickable while a modal
 * dialog was still up -- a state the driver's own event loop would then have to
 * survive.  IsWindowEnabled at the three points, from outside the driver, is how
 * that is known rather than hoped.  The owner is read from the dialog rather than
 * named, so that this says something about the front's window relationships without
 * knowing the frame's title. */
static void answerQuestionBox( HWND dlg, int sayYes, int elapsed )
{
    char text[ 200 ];
    HWND box = 0;
    HWND owner = (HWND) GetWindow( dlg, GW_OWNER );
    HWND button;
    int i;

    for( i = 0; i < 40 && box == 0; ++i )
        {
        Sleep( 50 );
        box = questionBox( dlg );
        }
    if( box == 0 )
        {
        watchNote( "question: no box appeared", elapsed );
        return;
        }

    sprintf( text, "question box up: dialog %s, frame %s",
             IsWindowEnabled( dlg ) ? "enabled" : "disabled",
             owner == 0 ? "none"
                        : (IsWindowEnabled( owner ) ? "enabled" : "disabled") );
    watchNote( text, elapsed );
    noteControlText( box, "question caption", elapsed );

    /* Yes is the first button and No the second: the order the box writes them in,
     * which is also the order the user reads them. */
    button = nthPushButton( box, sayYes ? 0 : 1 );
    if( button == 0 )
        {
        watchNote( "question: no button to press", elapsed );
        return;
        }
    sprintf( text, "question answered %s", sayYes ? "yes" : "no" );
    watchNote( text, elapsed );
    PostMessage( button, BM_CLICK, 0, 0 );

    /* And afterwards the same two readings again.  The box is allowed to have
     * closed; the dialog underneath is supposed to still be there and still
     * disabled, and the frame is not supposed to have become clickable on the box's
     * way out. */
    for( i = 0; i < 40 && IsWindow( box ); ++i )
        Sleep( 50 );
    sprintf( text, "question gone after %d ms: dialog %s, frame %s",
             i * 50,
             IsWindow( dlg )
                 ? (IsWindowEnabled( dlg ) ? "enabled" : "disabled") : "gone",
             owner == 0 ? "none"
                        : (IsWindowEnabled( owner ) ? "enabled" : "disabled") );
    watchNote( text, elapsed );
}

/* What a dialog's static texts say, which is where this kind of dialog answers:
 * "Pick a row first." and "restored src\main.cpp" are the only visible difference
 * between a verb that did something and a verb that did not, and a driver's own log
 * of what it wrote is the front marking its own homework.  Read from here, it is
 * what is on the screen when the dialog closes.
 *
 * Printed as text with anything outside printable ASCII shown as its code point, so
 * a line that needs the hex is still readable and a line that does not is not turned
 * into a wall of numbers. */
static void noteDialogText( HWND dlg, int elapsed )
{
    WCHAR wide[ 128 ];
    char piece[ 24 ];
    char text[ 320 ];
    HWND ctl = 0;
    int which = 0, i;

    for(;;)
        {
        ctl = FindWindowEx( dlg, ctl, "Static", 0 );
        if( ctl == 0 )
            break;
        for( i = 0; i < 128; ++i )
            wide[ i ] = 0;
        GetWindowTextW( ctl, wide, 127 );

        text[ 0 ] = 0;
        sprintf( text, "static %d: ", which );
        for( i = 0; i < 128 && wide[ i ] != 0; ++i )
            {
            if( strlen( text ) + 12 >= (int) sizeof( text ) )
                break;
            if( wide[ i ] >= 0x20 && wide[ i ] < 0x7f )
                {
                piece[ 0 ] = (char) wide[ i ];
                piece[ 1 ] = 0;
                }
            else
                sprintf( piece, "\\u%04X", (unsigned) wide[ i ] );
            strcat( text, piece );
            }
        if( wide[ i ] != 0 )
            strcat( text, " ..." );
        if( i == 0 )
            strcat( text, "(empty)" );
        watchNote( text, elapsed );
        ++which;
        }
    if( which == 0 )
        watchNote( "note: no static text in this dialog", elapsed );
}

/* What Tab can reach, and where it goes.
 *
 * The style bit is read from the live controls rather than from dialogs.rc, because
 * that is the only version of the template that runs: RC puts defaults on controls
 * that do not spell their styles out, and whether those defaults include the tab
 * stop is exactly the kind of thing a template author believes and does not check.
 * A control without WS_TABSTOP is one a keyboard user cannot reach, which is a
 * complaint that arrives weeks later as "the dialog is awkward" and never as a crash.
 *
 * Then the key itself: VK_TAB posted to the dialog goes through the modal loop's
 * IsDialogMessage, which is what a keystroke becomes after TranslateMessage, so the
 * traversal being measured is the dialog manager's own.  It is not a keyboard: no
 * scan code, no layout.  Where a real key would differ is the same place it differs
 * for every posted message in this rig.
 *
 * The focus answer is deliberately missing.  The only call that reports another
 * thread's focus is GetGUIThreadInfo, which BC5's headers have never heard of because
 * it arrived with Windows 2000 -- newer than the Windows 98 this port is aimed at, so
 * importing it would be the kind of thing that links fine and fails to load on the
 * target.  What is measured here is the property that decides reachability, read from
 * the controls the resource compiler actually built; where the Tab key then walks is
 * the template's order.  This used to end by saying a real keystroke had to wait for
 * a machine that could take one.  It does not: real keys arrive on both hosts now --
 * a real Alt+P opens a dialog and a real Escape closes it, on the box and under wine,
 * read out of the window list rather than believed -- so what is left owed is the
 * smaller thing, walking this template's order with real Tab keys, which the rig can
 * now do and has not yet. */
/* A control's text, printed as characters where they are printable and as code
 * points where they are not: the template's own captions are ASCII and reading
 * "0052 0065 0073 0074 006F 0072 0065" out of a log to find out that a button says
 * Restore is a tax on the reader that the instrument can easily pay itself. */
static void wideToReadable( const WCHAR *wide, char *out, int maxBytes )
{
    char piece[ 24 ];
    int i;

    out[ 0 ] = '\0';
    for( i = 0; wide[ i ] != 0; ++i )
        {
        if( strlen( out ) + 12 >= (size_t) maxBytes )
            break;
        if( wide[ i ] >= 0x20 && wide[ i ] < 0x7f )
            {
            piece[ 0 ] = (char) wide[ i ];
            piece[ 1 ] = 0;
            }
        else
            sprintf( piece, "\\u%04X", (unsigned) wide[ i ] );
        strcat( out, piece );
        }
}

static void noteTabStops( HWND dlg, int tabs, int elapsed )
{
    char text[ 220 ];
    HWND ctl = 0;
    int reached = 0, total = 0;

    if( tabs > 0 )
        {
        int i;

        for( i = 0; i < tabs; ++i )
            {
            PostMessage( dlg, WM_KEYDOWN, VK_TAB, 1 );
            PostMessage( dlg, WM_KEYUP, VK_TAB, 0xC0000001 );
            Sleep( 60 );
            }
        sprintf( text, "posted %d Tab key message(s)", tabs );
        watchNote( text, elapsed );
        }

    /* FindWindowEx rather than GetWindow(GW_HWNDNEXT): the z-order flags are not
     * reliable for child windows, and a first attempt using them walked out of the
     * dialog and kept walking -- 260,000 lines of log before the run ended, which is
     * the measurement that told me the enumeration was wrong.  A cap goes in for the
     * same reason: an instrument that cannot stop is an instrument that hides the
     * next one.  Each line names the control by class and caption, because a survey
     * that reports positions makes the reader reconstruct which control was meant. */
    for(;;)
        {
        DWORD style;
        char class_ename[ 32 ];
        WCHAR wide[ 96 ];
        char label[ 128 ];

        ctl = FindWindowEx( dlg, ctl, 0, 0 );
        if( ctl == 0 || ++total > 40 )
            break;
        style = (DWORD) GetWindowLong( ctl, GWL_STYLE );
        if( style & WS_TABSTOP )
            ++reached;

        GetClassNameA( ctl, class_ename, sizeof( class_ename ) );
        GetWindowTextW( ctl, wide, (int) ( sizeof( wide ) / sizeof( wide[ 0 ] ) ) - 1 );
        wide[ (sizeof( wide ) / sizeof( wide[ 0 ] )) - 1 ] = 0;
        wideToReadable( wide, label, sizeof( label ) );

        sprintf( text, "%s \"%s\" -- %s", class_ename, label,
                 (style & WS_TABSTOP) ? "in the tab order"
                                      : (style & WS_DISABLED)
                                            ? "not, and disabled"
                                            : "NOT in the tab order" );
        watchNote( text, elapsed );
        }
    if( total > 40 )
        {
        sprintf( text, "keyboard: stopped after %d controls", total );
        watchNote( text, elapsed );
        total = 40;
        }
    sprintf( text, "keyboard: %d of %d control(s) in the tab order", reached, total );
    watchNote( text, elapsed );
}

static DWORD WINAPI dismissThread( void *argp )
{
    const DismissWhat what = *(DismissWhat *) argp;
    /* A question box is a second thing to wait for after the dialog: it has to
     * appear, be read, and be answered before this helper has any business closing
     * the dialog underneath it, so the budget grows when the run asks for one. */
    const int until = what.action == kDismissWatch
                          ? kWatchMs
                          : what.ms + 2000 + (what.ask >= 0 ? 6000 : 0);
    int seen = 0, done = 0, gone = 0;
    int touched = 0;
    int renamed = 0;
    int cut = 0;
    HWND lastDlg = 0;

    for( int elapsed = 0; elapsed < until && !done; elapsed += 50 )
        {
        Sleep( 50 );
        HWND dlg = FindWindow( 0, what.title );

        if( dlg != 0 && !seen )
            {
            seen = 1;
            watchNote( "dialog present", elapsed );
            if( what.readRow >= 0 )
                readBackRow( dlg, what.readRow, elapsed );
            }
        else if( dlg == 0 && seen )
            {
            watchNote( done ? "dialog gone after our doing"
                            : "dialog gone by itself", elapsed );
            gone = 1;
            break;
            }
        if( dlg != 0 )
            lastDlg = dlg;

        /* The file changes while the dialog is up, and this is on the loop rather
         * than at the moment of acting because that is the point: the change has to
         * arrive before whatever the run presses next, so the press can be seen to
         * notice it or not.  Nothing else in the run touches the file, so the dialog
         * has no way to know about it except by reading it again. */
        if( dlg != 0 && what.touch >= 0 && !touched && elapsed >= what.touch )
            {
            touched = 1;
            promptsFileAppend( "A line an editor saved while the dialog was open." );
            watchNote( "the instruction file gained a line from outside", elapsed );
            }

        /* The other way to change something under a dialog: the store itself.  The
         * providers dialog checks a row's text against the string it painted there
         * before it acts on the row, and the only way to show that the check can fire
         * is to move the store out from under the display -- here by renaming a
         * provider behind the dialog's back, which is what any second writer to the
         * settings would amount to. */
        if( dlg != 0 && what.renameAt >= 0 && !renamed && elapsed >= what.renameAt )
            {
            renamed = 1;
            provRenameForWatch( what.rename );
            watchNote( "the store's provider was renamed from outside", elapsed );
            }

        /* The same trick for a store whose rows carry their own identity: removing a
         * conversation from underneath the Sessions list leaves every later row
         * quoting a number the store no longer means, and the dialog cannot see it
         * until it refills -- which it does only after a verb. */
        if( dlg != 0 && what.cutAt >= 0 && !cut && elapsed >= what.cutAt )
            {
            cut = 1;
            sessCutForWatch( what.cut );
            watchNote( "a session was cut from outside the dialog", elapsed );
            }

        if( dlg != 0 && what.action != kDismissWatch && elapsed >= what.ms )
            {
            if( what.clear >= 0 )
                clearField( dlg, what.clear, elapsed );
            if( what.type != 0 )
                typeInto( dlg, what.typeField, what.type, elapsed );
            if( what.radio >= 0 )
                clickRadio( dlg, what.radio, elapsed );
            if( what.check >= 0 )
                clickCheckBox( dlg, what.check, elapsed );
            if( what.row >= 0 )
                {
                /* The list box is found by its window class rather than by its
                 * control id: the id belongs to the driver's template, and a test
                 * harness that reaches in through the window manager should not
                 * need to know it.  It is also what a user does -- they see a list
                 * and click a row, they do not know what number it was built with.
                 * Which list is the n-th one is the only extra knowledge a dialog
                 * with two of them needs, and it is a count of what is on the screen
                 * rather than a number out of the template.
                 *
                 * The SendMessage crosses threads, which the system runs in the
                 * dialog's own thread.
                 *
                 * LB_SETCURSEL alone is not a click, and this is the one place in
                 * this rig where that shows: a programmatic selection moves the
                 * highlight and sends the parent nothing, so a dialog that acts on
                 * LBN_SELCHANGE -- which is every dialog here that switches anything
                 * on a row -- sits untouched.  Measured before this line was written:
                 * the row highlighted, the diary said so, and the application was
                 * never told.  So the harness posts what the click posts.  The control
                 * id comes from the window itself, which keeps the promise above: the
                 * rig asks the control what it is called rather than reading the
                 * template. */
                HWND list = nthListBox( dlg, what.list );
                if( list != 0 )
                    {
                    const int id = (int) GetWindowLong( list, GWL_ID );

                    SendMessage( list, LB_SETCURSEL, (WPARAM) what.row, 0 );
                    PostMessage( dlg, WM_COMMAND,
                                 MAKEWPARAM( id, LBN_SELCHANGE ), (LPARAM) list );
                    char text[ 64 ];
                    sprintf( text, "list %d row %d selected, LBN_SELCHANGE posted",
                             what.list, what.row );
                    watchNote( text, elapsed );
                    }
                else
                    watchNote( "no list box to select in", elapsed );
                }
            /* A verb after a row, not before: what the button does is decided by
             * which row is selected at the moment it is pressed, and a helper that
             * pressed first would be measuring the dialog's answer to no row at
             * all.  A question box comes after the verb for the same reason -- it is
             * the verb that asks it. */
            if( what.push >= 0 )
                clickPushButton( dlg, what.push, elapsed );
            /* A second verb, in the same run and after the first, because the
             * providers dialog's interesting states are made of two: create a provider
             * and then make it active, refresh and then accept what came back, delete
             * the one that was active and see which row the dialog lands on.  Two runs
             * cannot say those, since a run starts from the seeded store. */
            if( what.row2 >= 0 )
                selectRowAgain( dlg, what.list, what.row2, elapsed );
            if( what.push2 >= 0 )
                clickPushButton( dlg, what.push2, elapsed );
            if( what.ask >= 0 )
                answerQuestionBox( dlg, what.ask, elapsed );
            if( what.note != 0 )
                noteDialogText( dlg, elapsed );
            if( what.tab >= 0 )
                noteTabStops( dlg, what.tab, elapsed );
            if( what.action == kDismissOK )
                {
                watchNote( "posting WM_COMMAND/IDOK", elapsed );
                PostMessage( dlg, WM_COMMAND, MAKEWPARAM( IDOK, BN_CLICKED ), 0 );
                }
            else
                {
                watchNote( "posting WM_CLOSE", elapsed );
                PostMessage( dlg, WM_CLOSE, 0, 0 );
                }
            done = 1;
            }
        }

    /* What to do about a window that is still there depends on whether this helper
     * asked it to go, and the loop never gets to see the answer: acting sets `done`,
     * and `done` ends the loop, so `gone` is only ever set by a dialog that closed on
     * its own.  Asking once more, with a moment to answer, is what makes the diary say
     * which of the three happened -- gone after our doing, still open because this
     * dialog refuses (accepting with nothing selected stays put, which for two of these
     * fronts is the correct answer), or never acted on at all because the budget ran
     * out.  Leaving it open was never an option: the run would end only when a timer
     * killed the process, so the guard's own line was the last thing written and the
     * kit's answer never was, and measuring a refusal by hanging is not measuring it. */
    if( seen && !gone && lastDlg != 0 )
        {
        int waited = 0;

        while( waited < 1000 && IsWindow( lastDlg ) )
            {
            Sleep( 50 );
            waited += 50;
            }
        if( !IsWindow( lastDlg ) )
            watchNote( "dialog gone after our doing", waited );
        else
            {
            watchNote( done
                           ? "still open after we acted, so this dialog refuses: "
                             "closing it here"
                           : "still open at the end of the budget: closing it here",
                       waited );
            PostMessage( lastDlg, WM_CLOSE, 0, 0 );
            }
        }
    return 0;
}

/* One slot, filled before the thread starts: the dialogs this harness opens are
 * modal and sequential, so no two of these are ever in flight, and a static keeps
 * the helper off the heap entirely.  That matters more here than it looks: this
 * image is built against the single-threaded runtime, so two threads allocating
 * from one CRT heap is exactly the thing the runtime does not protect.  The
 * allocation would be one small block per dialog; the reason not to take it is
 * that the free has no honest owner -- the main thread cannot reclaim a block the
 * helper might still be reading, and the helper cannot free what its caller's
 * stack frame described. */
static DismissWhat pendingDismiss;

static void dismissDialogLater( const DismissWhat &what )
{
    pendingDismiss = what;
    watchWhat = what;           // the diary labels what is about to happen

    DWORD id;
    HANDLE h = CreateThread( 0, 0, dismissThread, &pendingDismiss, 0, &id );

    if( h == 0 )
        say( "dismiss: CreateThread failed, error %lu\n",
             (unsigned long) GetLastError() );
    else
        CloseHandle( h );   // detached: it either acts or dies trying
}

/* The environment says what the helper does: how long to wait, whether to choose a
 * row first, and whether to accept or refuse.  The window to look for comes from
 * the caller, as does everything else about the dialog: an environment variable
 * that could name a title would also be able to point the helper at an unrelated
 * window in the same process. */
static DismissWhat dismissFromEnv( const char *title )
{
    DismissWhat what;
    const char *ms = getenv( "ATUI_DISMISS_MS" );
    const char *action = getenv( "ATUI_DISMISS_ACTION" );
    const char *row = getenv( "ATUI_DISMISS_ROW" );
    const char *readRow = getenv( "ATUI_READBACK" );
    const char *radio = getenv( "ATUI_DISMISS_RADIO" );
    const char *type = getenv( "ATUI_TYPE" );
    const char *typeField = getenv( "ATUI_TYPE_FIELD" );
    const char *clear = getenv( "ATUI_CLEAR" );
    const char *push = getenv( "ATUI_PUSH" );
    const char *answer = getenv( "ATUI_ANSWER" );

    what.title = title;
    what.ms = ms != 0 ? atoi( ms ) : 3000;
    what.row = row != 0 ? atoi( row ) : -1;
    what.readRow = readRow != 0 ? atoi( readRow ) : -1;
    what.radio = radio != 0 ? atoi( radio ) : -1;
    what.type = type;
    what.typeField = typeField != 0 ? atoi( typeField ) : 0;
    what.clear = clear != 0 ? atoi( clear ) : -1;
    what.push = push != 0 ? atoi( push ) : -1;
    what.ask = answer == 0 ? -1
             : strcmp( answer, "yes" ) == 0 ? 1
             : strcmp( answer, "no" ) == 0 ? 0 : -1;
    what.note = getenv( "ATUI_NOTE" ) != 0 ? 1 : 0;
    what.tab = getenv( "ATUI_TAB" ) != 0 ? atoi( getenv( "ATUI_TAB" ) ) : -1;
    what.check = getenv( "ATUI_CLICK_CHECK" ) != 0
                     ? atoi( getenv( "ATUI_CLICK_CHECK" ) ) : -1;
    what.touch = getenv( "ATUI_PROMPT_TOUCH" ) != 0
                     ? atoi( getenv( "ATUI_PROMPT_TOUCH" ) ) : -1;
    /* Which of a dialog's list boxes a row means (the providers editor has two, and
       the models list is the second), and the verb pressed after the first verb. */
    what.list = getenv( "ATUI_DISMISS_LIST" ) != 0
                    ? atoi( getenv( "ATUI_DISMISS_LIST" ) ) : 0;
    what.push2 = getenv( "ATUI_PUSH2" ) != 0
                     ? atoi( getenv( "ATUI_PUSH2" ) ) : -1;
    /* Rename a provider mid-run (the guard-measurement for the providers dialog).  The
       moment defaults to half a second in, which is "while the box is open and before
       the press at what.ms"; ATUI_RENAME_MS moves it. */
    what.rename = getenv( "ATUI_PROV_RENAME" ) != 0
                      ? atoi( getenv( "ATUI_PROV_RENAME" ) ) : -1;
    what.renameAt = getenv( "ATUI_RENAME_MS" ) != 0
                        ? atoi( getenv( "ATUI_RENAME_MS" ) )
                        : (what.rename >= 0 ? 500 : -1);
    /* Take a session out of the store mid-run.  The rows of the Sessions list are
       rebuilt only after a verb, so this is how a row whose ordinal has gone stale is
       made: the list still says "3." while the store has three fewer rows than that
       claim needs.  ATUI_CUT_MS defaults to half a second in, which is after the
       dialog has filled itself and before the press at what.ms. */
    what.cut = getenv( "ATUI_SESS_CUT" ) != 0
                   ? atoi( getenv( "ATUI_SESS_CUT" ) ) : -1;
    what.cutAt = getenv( "ATUI_CUT_MS" ) != 0
                     ? atoi( getenv( "ATUI_CUT_MS" ) )
                     : (what.cut >= 0 ? 500 : -1);
    /* A row chosen again between the two verbs.  Needed for any dialog that drops its
       selection when a verb rebuilds the rows -- which the Sessions box does, its
       PM twin does, and the tvision one does -- because the interesting question is
       what the *renumbered* row now means, and a run that never selects twice cannot
       ask it. */
    what.row2 = getenv( "ATUI_DISMISS_ROW2" ) != 0
                    ? atoi( getenv( "ATUI_DISMISS_ROW2" ) ) : -1;
    what.action = action == 0                             ? kDismissClose
                : strcmp( action, "ok" ) == 0             ? kDismissOK
                : strcmp( action, "none" ) == 0           ? kDismissWatch
                                                          : kDismissClose;
    return what;
}

/* The provider store, written out.  The providers dialog persists its verbs where they
 * stand, so the only evidence that a verb reached the store is the store itself, printed
 * on both sides of the run. */
static void sayProviders( const char *when )
{
    PmProvider p;
    int i;

    say( "providers: %s -- %d provider(s), active %d [%s]\n", when, pmProvCount(),
         pmProvActive(), pmProvName( pmProvActive() ) );
    for( i = 0; i < pmProvCount(); ++i )
        {
        pmProvGet( i, &p );
        say( "providers: %s [%d] name [%s] url [%s] key %d byte(s) model [%s]"
             " temp [%s] resend %d, %d model(s)\n", when, i, p.name, p.baseUrl,
             (int) strlen( p.apiKey ), p.model, p.temperature, p.resendThinking,
             pmProvModelCount( i ) );
        }
}

static void runApp()
{
    TvHello app;
    TRect area( 10, 4, 66, 14 );
    TDialog *dialog = new TDialog( area, "atui on a Windows window" );
    char line[ 128 ];

    /* What the driver answered, before anything is drawn: the grid, and the one
     * question that decides how the application lays itself out. */
    say( "driver: grid %dx%d, windowed=%d, buttons=%lu\n",
         (int) THardwareInfo::getScreenCols(), (int) THardwareInfo::getScreenRows(),
         (int) THardwareInfo::windowed(),
         (unsigned long) THardwareInfo::getButtonCount() );
    say( "desktop: %dx%d\n", TProgram::deskTop->size.x, TProgram::deskTop->size.y );
    /* The knob the strip's growth is measured against, stated at the top of the
     * log the same way the grid is: a run that does not say what ATUI_PROMPT_LINES
     * reads cannot be compared with another run about where the strip stopped. */
    say( "entry: the application's cap reads %d line(s)\n", pmKitPromptLines() );

    sprintf( line, "A %dx%d cell window: type, click, drag.",
             (int) THardwareInfo::getScreenCols(), (int) THardwareInfo::getScreenRows() );
    dialog->insert( new TStaticText( TRect( 2, 1, 52, 2 ), line ) );
    dialog->insert( new TStaticText( TRect( 2, 3, 52, 4 ),
        "Escape quits.  The close box quits by sending Alt-X." ) );
    dialog->insert( new TStaticText( TRect( 2, 5, 52, 6 ),
        "Every event goes to tvhello.log." ) );
    /* The entry field's evidence line: what the last Enter the driver caught
       delivered to the application.  The strip is drawn by the driver and this is
       drawn by the application, so the pair is the whole path -- words in the
       field, the same words in the grid -- without a log having to be believed. */
    gEcho = new LiveText( TRect( 2, 8, 62, 9 ), "submit: nothing yet" );
    dialog->insert( gEcho );
    TProgram::deskTop->insert( dialog );
    TProgram::deskTop->draw();
    say( "drawn: the desktop and one dialog; now taking events\n" );

    /* The clipboard, when asked for.  Two environment variables, because the two
     * directions need different things to be believed.  Reading is only evidence
     * if the text was put there by somebody else -- so the test seeds the host
     * clipboard from outside this process and this program reports what it finds.
     * Writing is only evidence if somebody else can read it back -- so this
     * program writes, leaves the window up, and the text is fetched afterwards
     * from another process.
     *
     * Both go through THardwareInfo rather than the Win32 calls directly, because
     * that is the seam the application uses: an answer of False here is the
     * driver saying it cannot, which is the thing that used to be permanently
     * true of this front. */
    const char *clipWrite = getenv( "ATUI_CLIP_WRITE" );
    const char *clipRead = getenv( "ATUI_CLIP_READ" );

    if( clipWrite != 0 )
        say( "clipboard: write answered %d for [%s]\n",
             (int) THardwareInfo::setClipboardText( TStringView( clipWrite,
                                                                 strlen( clipWrite ) ) ),
             clipWrite );
    if( clipRead != 0 )
        {
        gotLen = 0;
        Boolean got = THardwareInfo::requestClipboardText( &noteClipboard );
        say( "clipboard: read answered %d, %d byte(s) [%.*s]\n", (int) got, gotLen,
             gotLen, gotText );
        }

    /* ATUI_ABOUT asks for the native About box and reports what the kit said.
     * The answer is the interesting part: 1 means a native dialog was shown and
     * the tvision path would be skipped, 0 means the kit has nothing for it --
     * which is what every front without this file answers.  It blocks, like any
     * modal dialog, so the event log above it is what had happened before the
     * box appeared and the lines below are what happens after it is dismissed. */
    if( getenv( "ATUI_ABOUT" ) != 0 )
        {
        say( "kit: gPmDialogs=%s, about=%s\n", gPmDialogs != 0 ? "installed" : "null",
             gPmDialogs != 0 && gPmDialogs->about != 0 ? "yes" : "no" );
        if( gPmDialogs != 0 && gPmDialogs->about != 0 )
            {
            dismissDialogLater( dismissFromEnv( "atui - About" ) );
            unsigned long before = GetTickCount();
            int answered = gPmDialogs->about();
            say( "kit: about() answered %d (%s) after %lu ms\n", answered,
                 kitAnswer( answered ), (unsigned long) (GetTickCount() - before) );
            }
        }

    /* ATUI_THEME asks for the native theme picker, and it is the first dialog here
     * that changes something the application owns: the radio that is checked on the
     * way in is pmThemeCurrent() and OK is pmThemeApply(), so the log says which one
     * was on before and which after, the driver's log says whether the frame
     * repainted while the box was still up, and a Cancel run is the proof that
     * refusing does neither. */
    if( getenv( "ATUI_THEME" ) != 0 )
        {
        say( "kit: theme=%s, current %d [%s]\n",
             gPmDialogs != 0 && gPmDialogs->theme != 0 ? "yes" : "no",
             pmThemeCurrent(), pmThemeCurrent() == 0 ? "classic" : "dark" );
        if( gPmDialogs != 0 && gPmDialogs->theme != 0 )
            {
            dismissDialogLater( dismissFromEnv( "atui - Theme" ) );
            unsigned long before = GetTickCount();
            int answered = gPmDialogs->theme();
            say( "kit: theme() answered %d (%s) after %lu ms, current now %d [%s]\n",
                 answered, kitAnswer( answered ),
                 (unsigned long) (GetTickCount() - before),
                 pmThemeCurrent(), pmThemeCurrent() == 0 ? "classic" : "dark" );
            }
        }

    /* ATUI_SWITCH asks for the native switch-model dialog.  Same shape as the
     * About box, different evidence: the rows the dialog shows and the row it
     * marks active come from the application through pmModelCount, pmModelLabel
     * and pmModelActive, and what it hands back goes to pmModelChosen -- so a run
     * that reports the active index before and after has exercised the whole
     * round trip rather than one direction of it. */
    if( getenv( "ATUI_SWITCH" ) != 0 )
        {
        say( "kit: switchModel=%s, active %d [%s]\n",
             gPmDialogs != 0 && gPmDialogs->switchModel != 0 ? "yes" : "no",
             pmModelActive(), pmModelLabel( pmModelActive() ) );
        for( int i = 0; i < pmModelCount(); ++i )
            say( "kit: row %d [%s]\n", i, pmModelLabel( i ) );
        if( gPmDialogs != 0 && gPmDialogs->switchModel != 0 )
            {
            dismissDialogLater( dismissFromEnv( "atui - Switch model" ) );
            unsigned long before = GetTickCount();
            int answered = gPmDialogs->switchModel();
            say( "kit: switchModel() answered %d after %lu ms, active now %d [%s]\n",
                 answered, (unsigned long) (GetTickCount() - before),
                 pmModelActive(), pmModelLabel( pmModelActive() ) );
            }
        }

    /* ATUI_SETTINGS asks for the native settings form.  It is the first dialog here
     * with editable text, and therefore the first that can fail in the direction the
     * others never travelled: text out of a control and back into the application's
     * own bytes.  The values are printed before the box and after it, which is the
     * only way to tell an "unchanged" answer from a wrong one. */
    if( getenv( "ATUI_SETTINGS" ) != 0 )
        {
        PmSettings shown;
        pmSettingsSnapshot( &shown );
        say( "kit: settings=%s, shown prompt %d, wheel %d, request %d, mode %d,"
             " agent %d, judge %d [%s], cmd %ld\n",
             gPmDialogs != 0 && gPmDialogs->settings != 0 ? "yes" : "no",
             shown.promptLines, shown.wheelLines, shown.requestMinutes,
             shown.permissionMode, shown.agentAvailable, shown.judgeSeconds,
             shown.judgeModel, (long) shown.commandTimeout );
        if( gPmDialogs != 0 && gPmDialogs->settings != 0 )
            {
            dismissDialogLater( dismissFromEnv( "atui - Settings" ) );
            const int answered = gPmDialogs->settings();
            PmSettings now;
            pmSettingsSnapshot( &now );
            say( "kit: settings() answered %d (%s); now prompt %d, wheel %d,"
                 " request %d, mode %d, judge %d [%s], cmd %ld\n",
                 answered, kitAnswer( answered ),
                 now.promptLines, now.wheelLines, now.requestMinutes,
                 now.permissionMode, now.judgeSeconds, now.judgeModel,
                 (long) now.commandTimeout );
            }
        }

    /* ATUI_UNDO asks for the native undo list.  Two things make this dialog unlike
     * the three before it: its rows name files that a verb then overwrites, so the
     * row that is selected when a button is pressed is the whole meaning of the
     * click; and its verbs can ask a second question before they act, which puts a
     * modal box above a modal box above the driver's window.  The journal is printed
     * before and after, because "one row fewer" is the only visible proof that the
     * list was rebuilt from the journal rather than merely redrawn. */
    if( getenv( "ATUI_UNDO" ) != 0 )
        {
        say( "kit: undo=%s, %d entry(ies) in the journal\n",
             gPmDialogs != 0 && gPmDialogs->undo != 0 ? "yes" : "no",
             pmUndoCount() );
        for( int i = 0; i < pmUndoCount(); ++i )
            say( "kit: row %d [%s] confirm %d\n", i, pmUndoLabel( i ),
                 pmUndoNeedsConfirm( i ) );
        say( "kit: header [%s]\n", pmUndoHeader() );
        if( gPmDialogs != 0 && gPmDialogs->undo != 0 )
            {
            dismissDialogLater( dismissFromEnv( "atui - Undo a file change" ) );
            const int answered = gPmDialogs->undo();
            say( "kit: undo() answered %d (%s); %d entry(ies) left, first [%s]\n",
                 answered, kitAnswer( answered ), pmUndoCount(),
                 pmUndoCount() > 0 ? pmUndoLabel( 0 ) : "(none)" );
            }
        }

    /* The instruction file's dialog.  Seeded here rather than assumed: what this run
     * claims is that the front read the file it was pointed at, so the file has to be
     * something other than the front's own idea of one. */
    if( getenv( "ATUI_PROMPTS" ) != 0 )
        {
        PmPromptsView view;
        const int want = getenv( "ATUI_PROMPT_LINES" ) != 0
                             ? atoi( getenv( "ATUI_PROMPT_LINES" ) ) : 3;

        promptsFileWrite( want );
        pmPromptsView( &view );
        say( "kit: prompts=%s, seeded %d line(s), read %d\n",
             gPmDialogs != 0 && gPmDialogs->prompts != 0 ? "yes" : "no",
             want, view.lineCount );
        for( int i = 0; i < 3; ++i )
            say( "kit: preview %d [%s]\n", i, view.preview[ i ] );
        if( gPmDialogs != 0 && gPmDialogs->prompts != 0 )
            {
            dismissDialogLater( dismissFromEnv( "atui - Prompts" ) );
            const int answered = gPmDialogs->prompts();
            pmPromptsView( &view );
            say( "kit: prompts() answered %d (%s); brief now %d, file %d line(s)\n",
                 answered, kitAnswer( answered ), view.hostBrief, view.lineCount );
            }
        }

    /* The provider store's editor.  The store is printed on both sides of the run
     * because this dialog's verbs persist where they stand: three providers before and
     * four after is New reaching the store, and the same count with a different active
     * name is Make active having done something other than repaint.  OK is the one
     * thing that does not persist on its own -- it commits the fields and saves -- so
     * the pair of prints is also the difference between the two kinds of button.
     *
     * For a run command, the dialog's push buttons in template order: New 0, Delete 1,
     * Make active 2, Refresh 3, OK 4, Cancel 5.  The checkbox is not a push button and
     * is not counted, so the numbering is the template's and not the screen's.
     * ATUI_DISMISS_LIST says which list box a row means (providers 0, models 1), and
     * ATUI_PUSH2 presses a second verb in the same run, because the states worth
     * measuring here are made of two -- create then activate, refresh then accept,
     * delete the active one and see where the selection lands. */
    if( getenv( "ATUI_PROVIDERS" ) != 0 )
        {
        say( "kit: providers=%s\n",
             gPmDialogs != 0 && gPmDialogs->providers != 0 ? "yes" : "no" );
        sayProviders( "before" );
        if( gPmDialogs != 0 && gPmDialogs->providers != 0 )
            {
            dismissDialogLater( dismissFromEnv( "atui - Providers" ) );
            const int answered = gPmDialogs->providers();
            say( "kit: providers() answered %d (%s)\n", answered,
                 kitAnswer( answered ) );
            sayProviders( "after" );
            }
        }

    /* The Sessions box, over the table above.  Its verbs persist or move things where
     * they stand and only a refusal leaves nothing, so the store is printed on both
     * sides of the run; and unlike the providers editor its default button is a verb
     * with a refusal path -- Switch says no while the box stays open, which is the one
     * shape a kit return value cannot describe (the box was shown either way) and the
     * store print is what shows whether the seat moved.
     *
     * For a run command, the push buttons in template order: New 0, Rename 1, Delete
     * 2, Switch 3, Cancel 4.  Switch is also what ATUI_DISMISS_ACTION=ok posts, and
     * saying it twice on purpose is the difference between "the button worked" and
     * "the default button worked". */
    if( getenv( "ATUI_SESSIONS" ) != 0 )
        {
        say( "kit: sessions=%s\n",
             gPmDialogs != 0 && gPmDialogs->sessions != 0 ? "yes" : "no" );
        saySessions( "before" );
        if( gPmDialogs != 0 && gPmDialogs->sessions != 0 )
            {
            dismissDialogLater( dismissFromEnv( "atui - Sessions" ) );
            const int answered = gPmDialogs->sessions();
            say( "kit: sessions() answered %d (%s)\n", answered,
                 kitAnswer( answered ) );
            saySessions( "after" );
            }
        }

    /* Twelve real events, because a run that only proves the first key arrives
     * proves the first key arrives.  TProgram::getEvent is a poll: it waits
     * eventWaitTimeout() -- 20 ms -- and returns evNothing when nothing came, so
     * the loop counts the events that are not nothing and stops when an
     * unattended run has gone quiet.
     *
     * Two minutes of the clock, not a count of polls, for two reasons learned the
     * slow way.  A lifetime bound is what made the first two target runs report
     * that no input had arrived: the harness across a network is slower than a
     * minute, and then slower than five, and both times the process had left
     * before the keystrokes did -- a test that times out before the input does is
     * a test of the clock.  And a poll is only 20 ms when the driver is actually
     * waiting: with its window destroyed, one version of this loop went through
     * 6000 polls in under a second, which measures a CPU rather than a timeout.
     * The heartbeat is there so a log says which of the two it is looking at. */
    /* Two minutes for the dialog-free case.  ATUI_IDLE_SECONDS shortens it for a run
     * that has nobody to wait for -- every dialog case, which opens its dialog, acts
     * on it from the helper thread and then would otherwise sit out the full two
     * minutes being interesting to nobody.  A matrix whose every run ends in SIGTERM
     * cannot claim the application carried on afterwards, which is one of the things
     * these runs are for; the default stays two minutes because the runs that wait for
     * a real keystroke across a network are the ones that needed it. */
    const char *idleSeconds = getenv( "ATUI_IDLE_SECONDS" );
    const unsigned long kIdleMsToGiveUp = idleSeconds != 0
                                             ? (unsigned long) atoi( idleSeconds ) * 1000UL
                                             : 120000UL;
    int taken = 0;
    unsigned long idleSince = GetTickCount();
    int shownCols = (int) THardwareInfo::getScreenCols();
    int shownRows = (int) THardwareInfo::getScreenRows();

    /* A third of the point of this application is to be deaf on purpose.  The
     * driver injects Alt-X when the window closes and gives the application
     * five seconds to act before it ends the process itself; that grace can only
     * be measured against something that ignores the injected key. */
    const Boolean ignoreQuit = getenv( "ATUI_IGNORE_QUIT" ) != 0;

    /* ATUI_RESIZE_TO=WxH asks for a window of that size at a fixed moment, and a
     * smaller one a little later.  A resize is otherwise unmeasurable except by
     * somebody dragging a title bar, and a path that can only be reached by hand
     * is a path that quietly stops working.  It is done from here, the
     * application's thread, with the ordinary Win32 call, because that is what
     * the window manager would do: the window procedure receives WM_SIZE like any
     * other, and the driver's resize path is not written for a special case. */
    int resizeW = 0, resizeH = 0;
    const char *want = getenv( "ATUI_RESIZE_TO" );

    if( want != 0 && sscanf( want, "%dx%d", &resizeW, &resizeH ) != 2 )
        resizeW = resizeH = 0;
    /* The grow lands about 200 ms in and the shrink about three seconds later:
     * far enough apart that a screenshot can catch the window in each size, which
     * is the only way to see whether what came back after the resize is the
     * application or the debris of the screen it had before. */
    int growPoll = 10, shrinkPoll = 150;
    const char *shrinkAt = getenv( "ATUI_RESIZE_SHRINK_AT" );

    if( shrinkAt != 0 )
        shrinkPoll = atoi( shrinkAt );  // a huge value holds the grown state for
                                        // a photograph: a screenshot across a
                                        // network is slower than three seconds

    for( int poll = 0; taken < 12; ++poll )
        {
        if( poll == growPoll || poll == shrinkPoll )
            {
            const int w = poll == growPoll ? resizeW : resizeW / 2;
            const int h = poll == growPoll ? resizeH : resizeH / 2;
            HWND wnd = FindWindow( "atui", "atui" );

            if( w > 0 && wnd != 0 )
                {
                say( "MoveWindow to %dx%d: %d\n", w, h,
                     (int) MoveWindow( wnd, 40, 30, w, h, TRUE ) );
                }
            }
        if( poll % 500 == 499 )
            say( "alive: %d poll(s), %d event(s), %lu s idle\n", poll + 1, taken,
                 (unsigned long) (GetTickCount() - idleSince) / 1000 );

        /* A resize is not an event this program has to wait for: the driver
         * retells tvision from inside its own window procedure, so the way to see
         * it from an application is to ask what the screen is now and compare.
         * The desktop's size is the number that matters -- it is what the
         * application's layout is built against -- so a resize that changed the
         * driver but not the desktop would show up here as one line and no
         * second. */
        const int cols = (int) THardwareInfo::getScreenCols();
        const int rows = (int) THardwareInfo::getScreenRows();
        if( cols != shownCols || rows != shownRows )
            {
            say( "grid now %dx%d, desktop %dx%d\n", cols, rows,
                 TProgram::deskTop->size.x, TProgram::deskTop->size.y );
            shownCols = cols;
            shownRows = rows;
            }
        TEvent event;

        app.getEvent( event );
        if( event.what == evNothing )
            {
            if( GetTickCount() - idleSince >= kIdleMsToGiveUp )
                {
                say( "two minutes with nothing: giving up\n" );
                break;
                }
            continue;
            }
        ++taken;
        idleSince = GetTickCount();

        if( (event.what & evKeyDown) != 0 )
            say( "event %d: key what=%04X keyCode=%04X char=%02X state=%04X\n", taken,
                 event.what, event.keyDown.keyCode, event.keyDown.charScan.charCode,
                 event.keyDown.controlKeyState );
        else if( (event.what & evMouse) != 0 )
            say( "event %d: mouse what=%04X at %d,%d buttons=%02X flags=%02X wheel=%d\n",
                 taken, event.what, event.mouse.where.x, event.mouse.where.y,
                 event.mouse.buttons, event.mouse.eventFlags, event.mouse.wheel );
        else
            say( "event %d: what=%04X command=%04X\n", taken, event.what,
                 event.message.command );

        /* Two ways a tvision application is told to leave: the key the driver
         * injects when the window closes, and the command that key becomes once
         * the hotkey table has had it (what the close box really delivers is
         * evCommand/cmQuit, seen as `what=0100 command=0001' on the target).
         * Treating only the key as a quit is how a closed window left this
         * program running for its whole timeout with its window gone. */
        const Boolean quitAsked =
            ((event.what & evKeyDown) != 0
             && (event.keyDown.keyCode == kbEsc
                 || event.keyDown.keyCode == kbAltX
                 || event.keyDown.keyCode == kbCtrlQ))
            || ((event.what & evCommand) != 0 && event.message.command == cmQuit);
        if( quitAsked )
            {
            say( "quit seen%s\n", ignoreQuit ? " (ignored: ATUI_IGNORE_QUIT)" : "" );
            if( !ignoreQuit )
                break;
            }
        }
    say( "exiting after %d event(s): the driver's destructor gets the last words\n",
         taken );
}

/* A windowed image's entry point.  -tW's startup object calls this; the arguments
 * arrive as one command-tail string, which this program has no use for beyond
 * saying that it arrived. */
extern "C" int APIENTRY WinMain( HINSTANCE hInst, HINSTANCE hPrev,
                                 LPSTR lpCmd, int nShow )
{
    (void) hInst; (void) hPrev; (void) nShow;

    remove( "dismiss.log" );   // the dialog diary is per run: a stale one is worse
                               // than none, since it looks like this run's evidence
    say( "tvhello: starting, command line [%s]\n", lpCmd != 0 ? lpCmd : "(none)" );
    /* The machine's two code pages, in the log next to everything else this run
       proves, because they are the variables the text conversions are judged
       against: the front's bytes are CP437, a control filled through an A call reads
       them as the ANSI page, and a run that reports U+00C7 without saying which page
       the machine has is a number without a question. */
    say( "machine: ANSI code page %u, OEM code page %u\n",
         (unsigned) GetACP(), (unsigned) GetOEMCP() );
    runApp();
    if( logf != 0 )
        fclose( logf );
    return 0;
}
