// probe_res.cpp -- does a dialog template compiled by brcc32 survive into a BC5
// Win32 image, and does the system build controls from it?
// ---------------------------------------------------------------------------
// The windowed front's first dialog was a MessageBox, because a message box needs
// no template.  Every dialog after that does -- a list, fields, a form -- and so
// the port needs to know three things before it grows one: that BC5's resource
// compiler runs and accepts this spelling of a template, that the linker takes the
// .res it produces, and that DialogBoxParam finds the template at run time and
// makes a working dialog out of it.  A dialog with a listbox is the smallest thing
// that answers all three, because a listbox has to be populated by code to prove
// the control identifiers are the ones the template says.
//
// It also dismisses itself (WM_TIMER, 1200 ms), because a probe nobody can click
// would need a second program to close it, which is a mechanism this file is not
// here to test.
//
//   tools/bcc/bcc-run.sh res-probe
//
// What to look for in probe_res.log: the resource found and its size (not found is
// the linker's doing, not the compiler's), the items the listbox accepted, and
// IDOK as the return -- which is this probe's own EndDialog, not a user's.

#include <windows.h>
#include <stdio.h>
#include <stdarg.h>

#define DLG_PROBE   1400
#define IDC_LIST    1401

static FILE *logf = 0;

static void say( const char *fmt, ... )
{
    va_list ap;

    if( logf == 0 )
        logf = fopen( "probe_res.log", "w" );
    if( logf == 0 )
        return;
    va_start( ap, fmt );
    vfprintf( logf, fmt, ap );
    va_end( ap );
    fflush( logf );
}

/* The dialog procedure's declared type is BC5's, not the modern SDK's: these
 * headers predate INT_PTR and the Win32 dialog proc they describe returns BOOL.
 * The mismatch is a compile error rather than a subtle one, which is the good
 * kind, but it is the kind that says "check the other callback types too" --
 * see hardwwin.cpp, whose window procedure takes LONG for its lParam. */
static BOOL CALLBACK proc( HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam )
{
    switch( msg )
        {
    case WM_INITDIALOG:
        {
        // The controls exist at this point, and their identifiers come from the
        // template: if the numbers in the .rc did not survive the trip, these
        // calls find nothing and the counts say so.
        HWND list = GetDlgItem( hDlg, IDC_LIST );
        say( "WM_INITDIALOG: listbox handle %ld\n", (long) list );
        if( list != 0 )
            {
            int count, sel;
            char item[ 32 ];

            SendMessage( list, LB_ADDSTRING, 0, (LONG) "first item" );
            SendMessage( list, LB_ADDSTRING, 0, (LONG) "second item" );
            SendMessage( list, LB_SELECTSTRING, (WPARAM) -1, (LONG) "second" );
            count = (int) SendMessage( list, LB_GETCOUNT, 0, 0 );
            sel = (int) SendMessage( list, LB_GETCURSEL, 0, 0 );
            // Ask the control what it holds rather than repeating what was put
            // in: the point of the exercise is that the identifier in the .rc
            // found the listbox the code is talking to, and the way to see that
            // is to read a string back out of it.
            item[ 0 ] = '\0';
            if( sel >= 0 )
                SendMessage( list, LB_GETTEXT, (WPARAM) sel, (LONG) item );
            say( "WM_INITDIALOG: %d item(s), selection %d, text [%s]\n",
                 count, sel, item );
            }
        SetTimer( hDlg, 1, 1200, 0 );
        return TRUE;
        }

    case WM_TIMER:
        KillTimer( hDlg, 1 );
        EndDialog( hDlg, IDOK );
        return TRUE;

    case WM_CLOSE:
        EndDialog( hDlg, IDCANCEL );
        return TRUE;
        }
    return FALSE;
}

extern "C" int APIENTRY WinMain( HINSTANCE hInst, HINSTANCE hPrev,
                                 LPSTR lpCmd, int nShow )
{
    HRSRC found;
    HGLOBAL loaded;
    DWORD answer;

    (void) hPrev; (void) lpCmd; (void) nShow;

    say( "probe_res: looking for dialog resource %d\n", DLG_PROBE );
    found = FindResourceA( hInst, MAKEINTRESOURCE( DLG_PROBE ), RT_DIALOG );
    say( "FindResource: %s, error %lu\n", found != 0 ? "found" : "not found",
         (unsigned long) GetLastError() );
    if( found == 0 )
        return 1;

    loaded = LoadResource( hInst, found );
    say( "LoadResource: %s, %lu bytes, dialog template %dx%d units\n",
         loaded != 0 ? "loaded" : "failed", (unsigned long) SizeofResource( hInst, found ),
         loaded != 0 ? (int) ((DLGTEMPLATE *) LockResource( loaded ))->cx : -1,
         loaded != 0 ? (int) ((DLGTEMPLATE *) LockResource( loaded ))->cy : -1 );

    /* The cast is not decoration: BC5 declares DLGPROC as `int (WINAPI *)()`,
     * which in C++ means a function of no arguments, and a five-argument dialog
     * procedure is therefore a type error rather than a compatible pointer. */
    answer = (DWORD) DialogBoxParamA( hInst, MAKEINTRESOURCE( DLG_PROBE ), 0,
                                      (DLGPROC) proc, 0 );
    say( "DialogBoxParam returned %lu (IDOK is 1)\n", answer );
    if( logf != 0 )
        fclose( logf );
    return answer == IDOK ? 0 : 2;
}
