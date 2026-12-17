// The answer for platforms with no hands yet. See platform/appman.h.
//
// Every capability says no, every call fails with the same quiet
// sentence, and the registry then never tells the model it has hands
// on this machine. X11 has its own answer now (appman_x11.cpp: start a
// program, ask a window to close, read and set its name) and takes the
// whole set when ATUI_HAVE_X11 is defined, which is why that mark is in
// the guard below rather than leaving two files defining one symbol.
#include "platform/appman.h"

#if !defined( ATUI_HAVE_OS2_PM ) && !defined( ATUI_HAVE_WIN_DESKTOP ) \
    && !defined( ATUI_HAVE_X11 )

#if defined( __OS2__ )
#define INCL_DOSPROCESS
#include <os2.h>
#elif defined( _WIN32 )
#include <windows.h>
#else
#include <sys/select.h>
#include <unistd.h>
#endif

namespace atui {
namespace platform {

namespace {

const char *const kNoHands =
    "no application control is available on this platform";

} // anonymous namespace

bool appLaunchAvailable()
{
    return false;
}

bool appPostAvailable()
{
    return false;
}

bool appClickAvailable()
{
    return false;
}

bool appSendMsgAvailable()
{
    return false;
}

const char *appCloseDoorName()
{
    // No act prints this -- the tool is never registered here -- but the
    // seam answers a question rather than an empty string, so that a build
    // which grows a hand gets a sentence and not a placeholder.
    return "the desktop's close request";
}

const char *appTextNoun()
{
    return "text";
}

WindowTextReach windowTextReach()
{
    return kTextReachWindowsAndControls;
}

bool appLaunch( const std::string &program,
                std::string &how,
                unsigned long &pid,
                std::string &error )
{
    ( void ) program; ( void ) how; ( void ) pid;
    error = kNoHands;
    return false;
}

bool appCloseWindow( const std::string &handle, std::string &error )
{
    ( void ) handle;
    error = kNoHands;
    return false;
}

bool appClickWindow( const std::string &handle, std::string &error )
{
    ( void ) handle;
    error = kNoHands;
    return false;
}

bool appSetWindowText( const std::string &handle,
                       const std::string &text,
                       std::string &error )
{
    ( void ) handle; ( void ) text;
    error = kNoHands;
    return false;
}

bool appPostMessage( const std::string &handle,
                     unsigned long msg,
                     unsigned long mp1,
                     unsigned long mp2,
                     std::string &error )
{
    ( void ) handle; ( void ) msg; ( void ) mp1; ( void ) mp2;
    error = kNoHands;
    return false;
}

bool appQueryWindowText( const std::string &handle,
                         std::string &text,
                         bool &truncated,
                         std::string &error )
{
    ( void ) handle; ( void ) text; ( void ) truncated;
    error = kNoHands;
    return false;
}

bool appQueryTextBounded()
{
    return false;
}

void appSleepMs( int ms )
{
    if ( ms < 0 )
        ms = 0;
#if defined( __OS2__ )
    DosSleep( (ULONG)ms );
#elif defined( _WIN32 )
    Sleep( (DWORD)ms );
#else
    // select() on no fds: portable to the C99s this tree meets, and
    // it takes milliseconds without the one-second granularity of
    // sleep().
    struct timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = ( ms % 1000 ) * 1000;
    select( 0, 0, 0, 0, &tv );
#endif
}

} // namespace atui::platform
} // namespace atui

#endif // !ATUI_HAVE_OS2_PM
