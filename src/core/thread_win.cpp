// Windows threads: `_beginthreadex` for the thread and the thread handle for the
// join, which is the pair that keeps the C runtime happy.
//
// This path is not unmeasured any more.  `thread.h` selects it for every
// `_WIN32` build, and the images built that way have run on wine and on the
// Windows 10 x86 box since the first gui-app turn: the streaming reader of a
// live chat turn is a thread from this file, and TESTING.md keeps the runs
// where such a turn arrived delta by delta on both hosts (the live-endpoint
// turns on the box, and the cross-machine streaming turn recorded under the
// network journal).  What was owed here — whether `_beginthreadex` and
// `WaitForSingleObject` do what the header says under Borland 5.02's C
// runtime on a real Windows — is what those turns paid: a thread that never
// started, or a join that never returned, would have left the transcript
// without an answer, and there were answers.  The shape (`CreateThread`
// would create a thread whose C runtime state is missing, the same trap as
// `DosCreateThread` on OS/2 and for the same reason) is unchanged from when
// it was the guess; it is now also the observed one.
#include "thread_platform.h"

#if defined( ATUI_HAVE_THREADS ) && defined( _WIN32 )

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <process.h>

#include <cstddef>    // std::size_t, for the thread handle below

namespace atui {
namespace core {

namespace {

unsigned __stdcall entry( void *self )
{
    Thread::runFor( self );
    // `_endthreadex` rather than a bare return: it is what lets the CRT release the
    // per-thread block it allocated for this thread.
    _endthreadex( 0 );
    return 0;
}

} // anonymous namespace

bool threadPlatformStart( Thread &self, void **handle, std::string *reason )
{
    unsigned tid = 0;
    // std::size_t rather than uintptr_t, which is what this value is: an integer
    // wide enough to hold a handle on its way back into a void*.  uintptr_t needs
    // <cstdint> or <stdint.h> and Borland 5.02 has neither name in any header it
    // owns (measured: the line comes back "Constant variable 'uintptr_t' must be
    // initialized", the compiler reading the type as a variable with none).
    // size_t is the width the library itself promises for exactly this, and
    // reinterpret_cast below is what it is for.
    const std::size_t h = _beginthreadex( 0, 0, &entry, &self, 0, &tid );
    if( h == 0 )
    {
        if( reason )
            *reason = "cannot start a thread";
        return false;
    }

    handle[ 0 ] = reinterpret_cast< void * >( h );
    handle[ 1 ] = 0;
    return true;
}

void threadPlatformJoin( void **handle )
{
    if( handle[ 0 ] == 0 )
        return;
    const HANDLE h = reinterpret_cast< HANDLE >( handle[ 0 ] );

    WaitForSingleObject( h, INFINITE );
    CloseHandle( h );
    handle[ 0 ] = 0;
}

} // namespace atui::core
} // namespace atui

#endif // ATUI_HAVE_THREADS && _WIN32
