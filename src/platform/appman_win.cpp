// Windows backend of the hands seam. See platform/appman.h.
//
// Same rule as the OS/2 file this mirrors: nothing lives here that a
// live measurement has not earned, and the errors say what the machine
// actually refused.  The difference in what the two machines allow is
// worth naming: PM's landmine was pointer marshalling and a killer
// WM_CHAR; Windows' door is wider -- PostMessage across processes with
// value-only parameters is what the OS itself does for accelerators,
// and the dialog-pass probes (entrydrive, tools/win/realinput.ps1)
// drove this front's own dialogs through it.  The seam keeps the shape
// PM taught: post, never send, so a wedged target cannot wedge the
// chat client; and no typing tool, even though keybd_event (declared
// in BC5's headers, measured present) could type -- message-level
// typing into a foreign control is a door this port agreed not to open
// with a tool.  realinput.ps1 stays what it is: an operator's hand
// outside the model's reach.
//
// C++98, standard library plus <windows.h>.
#include "platform/appman.h"

#if defined( ATUI_HAVE_WIN_DESKTOP )

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace atui {
namespace platform {

namespace {

std::string lastErrorText( const char *what )
{
    char buf[ 64 ];
    std::snprintf( buf, sizeof buf, "%s failed (err %lu)",
                   what, (unsigned long)GetLastError() );
    return std::string( buf );
}

// The shared body of the window acts: a handle string, a live check,
// and a posted message.  Posting, never sending -- the reason
// appman_os2.cpp states and Win32 agrees with: PostMessage queues and
// returns; SendMessage waits for a target thread that may be none of
// this process's business.
bool postTo( const std::string &handle, UINT msg, WPARAM wp, LPARAM lp,
             const char *what, std::string &error )
{
    unsigned long raw = 0;
    if ( !parseWindowHandle( handle, raw ) )
    {
        error = "not a window handle (list windows first)";
        return false;
    }
    const HWND hwnd = (HWND)( size_t )raw;
    if ( !IsWindow( hwnd ) )
    {
        error = "no such window (it may have closed since it was listed)";
        return false;
    }
    if ( !PostMessageA( hwnd, msg, wp, lp ) )
    {
        error = lastErrorText( what );
        return false;
    }
    return true;
}

} // anonymous namespace

bool appLaunchAvailable()
{
    return true;
}

bool appPostAvailable()
{
    return true;
}

bool appLaunch( const std::string &program,
                std::string &how,
                unsigned long &pid,
                std::string &error )
{
    STARTUPINFOA si;
    std::memset( &si, 0, sizeof si );
    si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    std::memset( &pi, 0, sizeof pi );

    // No command line: the seam promises the program only, and
    // lpApplicationName takes the path as given, spaces and all -- no
    // quoting rules for the model to get wrong.
    if ( !CreateProcessA( program.c_str(), NULL, NULL, NULL, FALSE,
                          0, NULL, NULL, &si, &pi ) )
    {
        error = lastErrorText( "CreateProcess" );
        return false;
    }
    // Both handles closed: this process has no business holding a
    // child open, and the tools never wait on it.  The pid it carries
    // outlives the handles.
    CloseHandle( pi.hThread );
    CloseHandle( pi.hProcess );
    pid = (unsigned long)pi.dwProcessId;
    // Windows has no session that owns the display and hides the rest
    // the way PM's background sessions do: a started GUI program
    // appears on this desktop.  (A program that creates no window is
    // not a window question; the answer says what this call knows.)
    how = "foreground";
    return true;
}

bool appCloseWindow( const std::string &handle, std::string &error )
{
    return postTo( handle, WM_CLOSE, 0, 0, "close", error );
}

bool appClickWindow( const std::string &handle, std::string &error )
{
    unsigned long raw = 0;
    if ( !parseWindowHandle( handle, raw ) )
    {
        error = "not a window handle (list windows first)";
        return false;
    }
    const HWND hwnd = (HWND)( size_t )raw;
    if ( !IsWindow( hwnd ) )
    {
        error = "no such window (it may have closed since it was listed)";
        return false;
    }
    const int id = GetDlgCtrlID( hwnd );
    if ( id == 0 )
    {
        error = "control has no command id (frames and self-driving "
                "windows take app_send_msg instead)";
        return false;
    }
    // WM_COMMAND goes to the control's parent, which is what a real
    // click does; the notification is BN_CLICKED -- 0 under Windows'
    // names, where PM announced the same press as 0x0100.
    HWND parent = GetParent( hwnd );
    if ( parent == NULL )
        parent = GetWindow( hwnd, GW_OWNER );
    if ( parent == NULL )
    {
        error = "control has no parent to notify";
        return false;
    }
    if ( !PostMessageA( parent, WM_COMMAND,
                        MAKELPARAM( (WORD)id, BN_CLICKED ),
                        (LPARAM)( size_t )hwnd ) )
    {
        error = lastErrorText( "click" );
        return false;
    }
    return true;
}

bool appSetWindowText( const std::string &handle,
                       const std::string &text,
                       std::string &error )
{
    unsigned long raw = 0;
    if ( !parseWindowHandle( handle, raw ) )
    {
        error = "not a window handle (list windows first)";
        return false;
    }
    const HWND hwnd = (HWND)( size_t )raw;
    if ( !IsWindow( hwnd ) )
    {
        error = "no such window (it may have closed since it was listed)";
        return false;
    }
    // The marshaled door: the system copies the string across the
    // address-space boundary for WM_SETTEXT.  Code-page bytes in,
    // exactly as GetWindowTextA reads them back out.
    if ( !SetWindowTextA( hwnd, text.c_str() ) )
    {
        error = "set_text: SetWindowText refused";
        return false;
    }
    return true;
}

bool appPostMessage( const std::string &handle,
                     unsigned long msg,
                     unsigned long mp1,
                     unsigned long mp2,
                     std::string &error )
{
    return postTo( handle, (UINT)msg, (WPARAM)mp1, (LPARAM)mp2,
                   "send_msg", error );
}

void appSleepMs( int ms )
{
    if ( ms < 0 )
        ms = 0;
    Sleep( (DWORD)ms );
}

} // namespace atui::platform
} // namespace atui

#endif // ATUI_HAVE_WIN_DESKTOP
