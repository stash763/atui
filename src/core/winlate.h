#ifndef ATUI_CORE_WINLATE_H
#define ATUI_CORE_WINLATE_H
/* ====================================================================
 *  Calls newer than the oldest Windows this image has to start on, taken
 *  by name at run time so that the import table never mentions them.
 *
 *  A PE image's import table is a promise, and it is the part of the
 *  promise a program cannot renegotiate at run time: the loader resolves
 *  every name in that table before the first instruction of the program
 *  runs, and on a Windows that does not export one of them the program
 *  does not start.  Not "starts and degrades" -- does not start, with one
 *  dialog naming one function as the whole diagnostic.  Measured on two
 *  boxes on 2026-12-15: NT 4.0 named `AssignProcessToJobObject` and
 *  Windows 2000 named `GetFinalPathNameByHandleA`.  They named different
 *  functions because the loader stops at the first name it cannot resolve
 *  and this toolchain writes the table alphabetically, so each box was
 *  reporting the earliest letter of its own missing set -- which is how a
 *  third one (`SetHandleInformation`, also newer than NT 4.0) went
 *  unmentioned by both.
 *
 *  The header that declares a function is not the thing being asked about,
 *  and that is the trap: Borland's and Watcom's import libraries contain a
 *  stub for every name the SDK knows, so a direct call compiles and links
 *  without a word of warning and the failure waits for a machine.  tvision
 *  says the same thing about one of its own late calls, in the file that
 *  first did this dance (source/tvision/hardwrvr.cpp, on
 *  GetNumberOfConsoleMouseButtons): "Borland's own import library has a
 *  stub for it, so calling it directly links cleanly here and stops the
 *  program in the loader on Windows 98 and NT 4".
 *
 *  What is asked for instead is `GetModuleHandleA`, `GetProcAddress` and
 *  `LoadLibraryA`, which every kernel32 ever shipped has had, so the
 *  promise the image makes shrinks to something NT 3.1 can keep.
 *
 *  What this is not: permission to call anything.  Every caller still owes
 *  the answer to "and when the call is not there?", and that answer is the
 *  feature rather than the fallback -- a command run outside a job object
 *  on NT 4.0, a path whose reparse points are not followed before Vista.
 *  Those answers live at the call sites.
 *
 *  Two things keep this true, one per end of the pipe:
 *
 *    tools/pe_imports.py --floor nt4 reads an image's import table and fails
 *      the build over any name newer than the floor; tools/ow/build.sh runs it
 *      as it stages every PE image.  It is the gate that stops a later direct
 *      call quietly raising the promise again.
 *    tools/win/api_floor_probe.cpp asks a running Windows what it has, which
 *      is the half a static reader cannot know -- including whether the
 *      pre-2000 handle technique below really keeps a handle from a child.
 *
 *  Both images this repository builds for Windows go through the door: the
 *  Watcom images and the Borland era image (measured 2026-12-15, all three of
 *  them import no name newer than NT 4.0, and the era image's own floor is NT
 *  3.1).  The era image needed this just as much: its call site called
 *  `SetHandleInformation` unconditionally, and its linker answered with a
 *  stub rather than an objection.
 * ==================================================================== */
#if defined( _WIN32 )

#include <windows.h>

namespace atui {
namespace core {
namespace late {

// One entry point out of kernel32, or 0 when this Windows does not have it.
// kernel32 is loaded by the loader for every process there is -- a process
// without it does not reach user code to ask -- so the handle is taken rather
// than loaded, with LoadLibraryA as the belt for the case where the name the
// loader knows it by is not the name asked for.
inline void* kernel32( const char* name )
{
    HMODULE k = ::GetModuleHandleA( "kernel32" );
    if( k == 0 )
        k = ::LoadLibraryA( "kernel32" );
    return k == 0 ? 0 : (void*) ::GetProcAddress( k, name );
}

// A cache for one resolved entry point, so a call made more than once pays
// for the lookup once.  `state` is the cache and has three values: 0 has
// never been asked, (void*)-1 has been asked and is not there, and anything
// else is the address.  Remembering the absence is the point -- the systems
// that do not have these calls are the ones that would otherwise re-ask on
// every call, and they are the slow ones.
//
// No lock, and no intention of one: whichever thread gets here first writes
// the address, every thread that gets here writes the same address, and a
// pointer store is one instruction on every x86 this runs on.  A mutex would
// be the only thing this could possibly disagree with.
inline void* cached( void*& state, const char* name )
{
    if( state == 0 )
        state = kernel32( name );
    if( state == 0 )
        state = (void*) (long) -1;
    return state == (void*) (long) -1 ? 0 : state;
}


// ---- the calls, with the Windows that introduced each ----------------
//
// Declared here rather than taken from the SDK headers, because the
// question this file answers is about the running system and not about the
// header's version floor: the era headers do not name some of these at all
// (BC5 has no job API -- "Call to undefined function 'CreateJobObjectA'"),
// and a call made by name does not care.
//
//   SetHandleInformation        Windows 2000  (MSDN's requirement table;
//                              unverified on the NT 4.0 box, which stopped
//                              at a name earlier in the alphabet)
//   GetFinalPathNameByHandle    Windows Vista (measured: Windows 2000 names
//                              it when it refuses the image, 2026-12-15)
//   the job object family       Windows 2000  (measured: NT 4.0 names
//                              AssignProcessToJobObject; Windows 2000 got as
//                              far as the Vista-era name above)

typedef BOOL  (WINAPI *SetHandleInformationFn)( HANDLE hObject, DWORD mask, DWORD flags );
typedef DWORD (WINAPI *GetFinalPathNameByHandleFn)( HANDLE hFile, LPSTR buf,
                                                    DWORD size, DWORD flags );

#ifndef HANDLE_FLAG_INHERIT
#define HANDLE_FLAG_INHERIT 0x00000001
#endif

// Make `h` something a child process will not inherit, and return the handle
// to use from here on.
//
// `SetHandleInformation` is the direct way and it is Windows 2000.  Before
// that the way is to duplicate the handle into the same process asking for a
// non-inheritable copy, and close the original: inheritance is a property of
// the handle rather than of the object behind it, which is the only reason
// there is a way to do this at all, and `DuplicateHandle` is as old as NT.
// The handle changes, which is why this returns one -- the caller's old value
// refers to a closed handle.
//
// If both ways fail, `h` comes back unchanged and still inheritable, which is
// what a failed SetHandleInformation used to leave behind here too: the
// consequence is a child that can read a pipe it has no business reading,
// and not a command that fails to start.
inline HANDLE makeNonInheritable( HANDLE h )
{
    static void* slot = 0;
    SetHandleInformationFn setInfo =
        (SetHandleInformationFn) cached( slot, "SetHandleInformation" );
    if( setInfo != 0 )
    {
        if( setInfo( h, HANDLE_FLAG_INHERIT, 0 ) )
            return h;
    }

    HANDLE dup = 0;
    if( ::DuplicateHandle( ::GetCurrentProcess(), h, ::GetCurrentProcess(), &dup,
                           0, FALSE, DUPLICATE_SAME_ACCESS ) )
        {
        ::CloseHandle( h );
        return dup;
        }
    return h;
}

}   // namespace late
}   // namespace core
}   // namespace atui

#endif  // _WIN32
#endif  // ATUI_CORE_WINLATE_H
