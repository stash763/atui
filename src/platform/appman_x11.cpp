// X11 backend of the hands seam. See platform/appman.h.
//
// The X rule that shapes this file: a window is a record in the server,
// and the program that drew inside it is a client the server happens to
// know about.  That is why reading and writing a window's *name* works
// from outside and reading what a button says does not -- the name is on
// the wire, the label is not -- and it is why the acts here cannot wedge
// anything: they talk to the server, not to the target's code, so there
// is no "the window's thread is not pumping messages" here at all.
//
// What is refused, and why, in the order somebody will ask:
//
//   * No click.  X11 has no message-level press; the device door is
//     XTEST, and XTEST writes to the core pointer -- the pointer of the
//     session a person is using, which on a real :0 means their hand
//     moves.  Not a side effect to discover from a tool call.  Under a
//     nested server (Xvfb, Xephyr) it is the right door and this answer
//     changes; the measurement is what earns it, not the API's existence.
//   * No app_send_msg.  The value-only door here is a ClientMessage, and
//     the numbers the tool's other face posts (WM_CLOSE and its family)
//     mean nothing to a ClientMessage's message-type field.  A tool that
//     accepted them would be this name over a different act, which is the
//     one thing a capability answer may not do.
//   * No kill.  XKillClient destroys a whole connection, every window the
//     program owns, and any state it had not saved.  The polite door is
//     offered; the destructive one is not, and this file would rather the
//     model ask a person than find out from a comment.
//
// The display is opened per call, like screen_x11.cpp does it: a session
// can appear or go away between tool calls, and nothing in atui should
// depend on an X connection to exit cleanly.
//
// C++98, Xlib, standard library.
#include "platform/appman.h"

#if defined( ATUI_HAVE_X11 )

#include <X11/Xlib.h>
#include <X11/Xatom.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <signal.h>
#include <sys/select.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace atui {
namespace platform {

namespace {

// The same silent error handler screen_x11.cpp installs, for the same
// reason: a window that dies between the listing and the act raises
// BadWindow on the connection, and the default handler exits the process.
// Two files installing the same function is not a fight -- the last one
// wins and they do the same thing -- and the return values below are what
// the calls are actually judged by.
int xerrorSilently( Display *, XErrorEvent * )
{
    return 0;
}

Display *openDisplay( std::string &err )
{
    static bool installed = false;
    if( !installed )
    {
        XSetErrorHandler( xerrorSilently );
        installed = true;
    }
    Display *dpy = XOpenDisplay( 0 );
    if( dpy == 0 )
        err = "cannot open the X display (is DISPLAY set and a session "
              "running?); under Wayland without XWayland this tool has "
              "no purchase";
    return dpy;
}

// Every text act starts the same way: a handle this process can name, a
// display it can talk to, and a window the server still has.
bool openAndResolve( const std::string &handle, Display *&dpy, Window &win,
                     std::string &error )
{
    unsigned long raw = 0;
    if( !parseWindowHandle( handle, raw ) )
    {
        error = "not a window handle (list windows first)";
        return false;
    }
    dpy = openDisplay( error );
    if( dpy == 0 )
        return false;
    win = (Window)raw;
    XWindowAttributes att;
    if( XGetWindowAttributes( dpy, win, &att ) == 0 )
    {
        error = "no such window (it may have closed since it was listed)";
        XCloseDisplay( dpy );
        return false;
    }
    return true;
}

// One text property, up to `cap` bytes, with the "there was more" flag the
// server answers with.  Unlike the Windows arm of the same question this
// needs no guess about truncation: XGetWindowProperty says whether bytes
// were left behind.
bool readTextProperty( Display *dpy, Window win, Atom prop,
                       std::string &out, bool &truncated )
{
    Atom actualType = 0;
    int actualFormat = 0;
    unsigned long nItems = 0, bytesAfter = 0;
    unsigned char *data = 0;
    truncated = false;
    if( XGetWindowProperty( dpy, win, prop, 0, (long)( kMaxWindowText - 1 ),
                            False, AnyPropertyType, &actualType,
                            &actualFormat, &nItems, &bytesAfter,
                            &data ) != Success )
        return false;
    if( data == 0 )
        return false;
    if( actualFormat == 8 && nItems > 0 )
    {
        out.assign( (const char *)data, (size_t)nItems );
        const std::string::size_type nul = out.find( '\0' );
        if( nul != std::string::npos )
            out.erase( nul );
    }
    truncated = ( bytesAfter > 0 );
    XFree( data );
    return true;
}

// The pids this process started and has not yet collected, so a long chat
// session does not accumulate a zombie per launch.  Only these pids are
// ever waited on: run_command_tool waits on its own children and a blind
// waitpid here would steal their exits.
std::vector<pid_t> launched;

void reapFinishedLaunches()
{
    for( std::size_t i = 0; i != launched.size(); )
    {
        if( waitpid( launched[ i ], 0, WNOHANG ) == 0 )
        {
            ++i;
            continue;
        }
        launched[ i ] = launched.back();
        launched.pop_back();
    }
}

} // anonymous namespace

// --- Capabilities. ----------------------------------------------------

bool appLaunchAvailable()
{
    // Asked of the display rather than answered from the platform.  Fork
    // and exec work in a headless shell, but a program started there
    // draws on nothing: the desktop tools are a family, and a launch the
    // eyes cannot see is a launch the model cannot check.
    std::string err;
    Display *dpy = openDisplay( err );
    if( dpy == 0 )
        return false;
    XCloseDisplay( dpy );
    return true;
}

bool appPostAvailable()
{
    std::string err;
    Display *dpy = openDisplay( err );
    if( dpy == 0 )
        return false;
    XCloseDisplay( dpy );
    return true;
}

bool appClickAvailable()
{
    // See the header: XTEST is the door, and it moves the real pointer.
    return false;
}

bool appSendMsgAvailable()
{
    // See the header: a ClientMessage is not a WM_* message.
    return false;
}

const char *appCloseDoorName()
{
    return "WM_DELETE_WINDOW";
}

const char *appTextNoun()
{
    // The one text there is on this desktop's wire.
    return "name";
}

WindowTextReach windowTextReach()
{
    return kTextReachWindowNamesOnly;
}

// --- The acts. --------------------------------------------------------

bool appLaunch( const std::string &program,
                std::string &how,
                unsigned long &pid,
                std::string &error )
{
    reapFinishedLaunches();

    Display *dpy = openDisplay( error );
    if( dpy == 0 )
        return false;
    XCloseDisplay( dpy );

    const pid_t child = fork();
    if( child < 0 )
    {
        error = "fork failed";
        return false;
    }
    if( child == 0 )
    {
        // Its own session: atui's exit must not take a program the model
        // started with it, and there is nobody here to wait for it.
        ::setsid();
        // DISPLAY and the rest of the environment are inherited, which is
        // what makes the child's window appear on the display atui is
        // looking at.  No shell, so no quoting rules: the path is the
        // program, as the seam promises.
        ::execl( program.c_str(), program.c_str(), (char *)0 );
        ::_exit( 127 );   // _exit: atui's atexit handlers are not this child's
    }
    launched.push_back( child );
    pid = (unsigned long)child;
    // X11 has no session that owns the screen the way PM's do: whoever
    // maps a window puts it on the display, and whether that happens, and
    // when, is a question the listing answers later.
    how = "started; it maps its own window when it maps one, and this call "
          "does not wait for that";
    return true;
}

bool appCloseWindow( const std::string &handle, std::string &error )
{
    Display *dpy = 0;
    Window win = 0;
    if( !openAndResolve( handle, dpy, win, error ) )
        return false;

    // Only offer the door the window actually accepts.  A ClientMessage
    // with a message type the client never registered is not ignored
    // loudly -- it is ignored, which reads as a tool that does not work.
    const Atom protocols = XInternAtom( dpy, "WM_PROTOCOLS", False );
    const Atom deleteWindow = XInternAtom( dpy, "WM_DELETE_WINDOW", False );
    bool accepts = false;
    {
        Atom actualType = 0;
        int actualFormat = 0;
        unsigned long nItems = 0, bytesAfter = 0;
        unsigned char *data = 0;
        if( XGetWindowProperty( dpy, win, protocols, 0, 64, False, XA_ATOM,
                                &actualType, &actualFormat, &nItems,
                                &bytesAfter, &data ) == Success
            && data != 0 )
        {
            if( actualFormat == 32 )
            {
                const Atom *list = (const Atom *)data;
                for( unsigned long i = 0; i < nItems; ++i )
                    if( list[ i ] == deleteWindow )
                        accepts = true;
            }
            XFree( data );
        }
    }
    if( !accepts )
    {
        error = "the window does not accept WM_DELETE_WINDOW (it declares no "
                "such WM_PROTOCOL); nothing gentler than killing its client "
                "exists here, and that is not offered";
        XCloseDisplay( dpy );
        return false;
    }

    XEvent ev;
    std::memset( &ev, 0, sizeof ev );
    ev.xclient.type = ClientMessage;
    ev.xclient.window = win;
    ev.xclient.message_type = protocols;
    ev.xclient.format = 32;
    ev.xclient.data.l[ 0 ] = (long)deleteWindow;
    const Status sent = XSendEvent( dpy, win, False, NoEventMask, &ev );
    XFlush( dpy );
    XCloseDisplay( dpy );
    if( sent == 0 )
    {
        error = "XSendEvent refused";
        return false;
    }
    return true;
}

bool appClickWindow( const std::string &handle, std::string &error )
{
    // Unreachable in a built image -- appClickAvailable() says no, so the tool
    // is never registered -- and kept so the seam stays a total function.  What
    // it would have to do is XTEST's fake button press, and that moves the
    // pointer of the session a person is using.
    ( void ) handle;
    error = "this desktop has no message-level press; its device door (XTEST) "
            "moves the pointer the user is holding";
    return false;
}

bool appSetWindowText( const std::string &handle,
                       const std::string &text,
                       std::string &error )
{
    Display *dpy = 0;
    Window win = 0;
    if( !openAndResolve( handle, dpy, win, error ) )
        return false;

    // Both names, because both are read: WM_NAME is the property the
    // window manager and the listing fall back to, _NET_WM_NAME the one a
    // modern session shows.  Setting only one leaves a desktop where this
    // call appears to have done nothing.
    XStoreName( dpy, win, text.c_str() );
    const Atom netName = XInternAtom( dpy, "_NET_WM_NAME", False );
    const Atom utf8 = XInternAtom( dpy, "UTF8_STRING", False );
    XChangeProperty( dpy, win, netName, utf8, 8, PropModeReplace,
                     (const unsigned char *)text.c_str(), (int)text.size() );
    XFlush( dpy );

    // Checked by reading it back: Xlib's property calls report nothing to
    // the caller, and the question a caller actually has is whether the
    // name is now what was asked for.  A program may rename itself again
    // afterwards -- that is the target's decision and the listing will
    // show it, which is why the tool text says a successful call means the
    // door answered.
    std::string back;
    bool truncated = false;
    if( !readTextProperty( dpy, win, XA_WM_NAME, back, truncated )
        && !readTextProperty( dpy, win, netName, back, truncated ) )
    {
        error = "the name was set and could not be read back";
        XCloseDisplay( dpy );
        return false;
    }
    XCloseDisplay( dpy );
    if( back != text )
    {
        error = "the window's name did not become what was asked for (it now "
                "reads \"" + back + "\")";
        return false;
    }
    return true;
}

bool appQueryWindowText( const std::string &handle,
                         std::string &text,
                         bool &truncated,
                         std::string &error )
{
    truncated = false;
    Display *dpy = 0;
    Window win = 0;
    if( !openAndResolve( handle, dpy, win, error ) )
        return false;

    // _NET_WM_NAME first, WM_NAME as the fallback: the same order the
    // listing reads them in, so the two tools cannot disagree about what a
    // window is called.
    const Atom netName = XInternAtom( dpy, "_NET_WM_NAME", False );
    bool have = readTextProperty( dpy, win, netName, text, truncated );
    if( !have || text.empty() )
    {
        std::string legacy;
        bool legacyCut = false;
        if( readTextProperty( dpy, win, XA_WM_NAME, legacy, legacyCut )
            && !legacy.empty() )
        {
            text = legacy;
            truncated = legacyCut;
            have = true;
        }
    }
    XCloseDisplay( dpy );
    if( !have )
    {
        // Not an error: the window answered with no name, which is the
        // empty text the tool describes.
        text.erase();
        truncated = false;
    }
    return true;
}

bool appQueryTextBounded()
{
    // Bounded in the strongest sense available: the server answers a
    // property read from its own tables, so a wedged client cannot hold
    // this the way WM_GETTEXT waits on a wedged window procedure.  The
    // only wait is for the socket.
    return true;
}

bool appPostMessage( const std::string &handle,
                     unsigned long msg,
                     unsigned long mp1,
                     unsigned long mp2,
                     std::string &error )
{
    // Unreachable in a built image -- appSendMsgAvailable() says no, so
    // the tool is never registered -- and kept so the seam stays a total
    // function for anything that links against it.
    ( void ) handle; ( void ) msg; ( void ) mp1; ( void ) mp2;
    error = "this desktop has no message-number door: its value-only "
            "message is a ClientMessage, and WM_* numbers are not that";
    return false;
}

void appSleepMs( int ms )
{
    if( ms < 0 )
        ms = 0;
    // select() on no fds: milliseconds without the one-second granularity
    // of sleep(), and no dependency on a threading library.
    struct timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = ( ms % 1000 ) * 1000;
    select( 0, 0, 0, 0, &tv );
}

} // namespace atui::platform
} // namespace atui

#endif // ATUI_HAVE_X11
