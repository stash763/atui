/* What this Windows will actually answer, measured on the box that has to run the
   image.  Companion to tools/pe_imports.py, and the reason it exists is the gap
   that tool cannot cross: pe_imports reads what an image promises, and this reads
   what a given Windows provides, which is the other half of "will it start".

   It came out of the 2026-12-15 load failures.  An NT 4.0 box named
   `AssignProcessToJobObject` and a Windows 2000 box named
   `GetFinalPathNameByHandleA` -- one name each, because a loader stops at the
   first name it cannot resolve -- and each name was the earliest letter of its own
   missing set, so neither box had said what else it was missing.  Each boot to
   find out costs a person, so this asks every question in one run:

     1. Which of the API sets atui reaches for exist here, asked through the same
        resolver the application uses, so the answer is about the call that gets
        made and not about a table someone hopes is right.
     2. Whether ws2_32.dll is on the box at all -- the question an NT 4.0 image
        cannot answer about itself, since there the DLL is the promise rather than
        a name inside it.
     3. Whether the pre-2000 way of clearing handle inheritance really clears it.
        That is the technique src/core/winlate.h falls back on, and it is the one
        thing in the change no documented call guarantees by itself: a handle
        duplicated non-inheritable into the same process is a different handle, and
        the claim "the child does not get it" needs a child to say so.  This asks
        one, by re-running itself with the handle value on its command line, which
        works because an inherited handle keeps its value in the child.

   Build and run it under the conditions the image runs in:

       wpp386 -bt=nt -5 -D__WIN32__ -DWIN32 -DWINVER=0x0600 \
              -D_WIN32_WINNT=0x0600 -i=src -i="$OWINC_NT" -i="$OWINC_COMMON" \
              tools/win/api_floor_probe.cpp -fo=floorprobe.obj
       wlink system nt name api_floor_probe.exe file floorprobe.obj
       api_floor_probe.exe                      # on the box; no arguments

   and on this Linux host, for the wine half of the picture:

       WINEDEBUG=-all wine api_floor_probe.exe

   WHAT IT ANSWERED here (wine-9.0, 2026-12-15) -- written into the record in
   TESTING.md rather than here, and read with the standing caveat that wine is an
   instrument and not the box.

   WHAT IT SHOULD ANSWER on an old Windows, and what atui does about each:
     job objects absent (before 2000)   -- the command is killed alone; a
                                            `start /b` grandchild can outlive it.
     SetHandleInformation absent (NT 4) -- the duplicate-and-close path below,
                                            which is what test 3 is for.
     GetFinalPathNameByHandle absent (before Vista)
                                        -- a junction between the project and a
                                           file is not seen through, and
                                           containment is decided on the path
                                           that was written.
     ws2_32 absent                      -- not a case atui caters for: every
                                            32-bit target has Winsock 2 (decided
                                            2026-12-15), so this box is out of
                                            scope and the answer is not to build
                                            without network.  Winsock 1.1 belongs
                                            to the 16-bit release.  Printed
                                            anyway, because "ws2_32.dll not
                                            found" is a real dialog and this is
                                            where a person reading this file
                                            would look.  The era image asks the
                                            same 14 names of wsock32.dll, which
                                            is present wherever Winsock 2 is, as
                                            the compatibility layer.
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined( _WIN32 )
#include <windows.h>
// No <vector> and no <string> here, which is why the command line below is a
// fixed buffer: <vector> pulls <limits>, and windef.h's min/max macros are
// function-like, so including both is "not enough parameters for macro 'min'"
// (measured, this file, 2026-12-15).  NOMINMAX would also fix it; needing 512
// bytes of command line and nothing else fixes it more cheaply.
#endif

#include "core/winlate.h"       // the resolver the application uses, not a copy

namespace {

// The names worth asking about: the ones this project has used, the ones its
// threading and path code would reach for next, and the ones whose floor in
// tools/pe_imports.py is a memory rather than a measurement.  Keeping the list
// here rather than reading it from that tool is deliberate: this asks the system
// and that reads the image, and the two disagreeing is the finding.
const char* const kQuestions[] = {
    "SetHandleInformation", "GetHandleInformation",
    "CreateJobObjectA", "SetInformationJobObject", "AssignProcessToJobObject",
    "TerminateJobObject", "IsProcessInJob",
    "GetFinalPathNameByHandleA", "GetFileInformationByHandleEx",
    "QueryFullProcessImageNameA",
    "GetTickCount64", "InitializeConditionVariable", "SleepConditionVariableCS",
    "InitOnceExecuteOnce", "EncodePointer", "DecodePointer",
    "GetNativeSystemInfo", "GlobalMemoryStatusEx", "GetSystemTimes",
    "IsDebuggerPresent", "CreateToolhelp32Snapshot", "GetUserDefaultUILanguage",
    "VerSetConditionMask", "VerifyVersionInfoA",
    // A name that cannot exist: exercises the resolver's "asked, and not there"
    // answer, which every caller depends on.
    "AtuiNoSuchFunctionEver"
};

// HANDLE to text and back: the way a handle crosses into the child, and the way
// it comes back as an answer.  32-bit throughout, which is what the images are.
unsigned long asNumber( HANDLE h ) { return (unsigned long) (unsigned) h; }
HANDLE asHandle( const char* text ) { return (HANDLE) (unsigned) strtoul( text, 0, 0 ); }

void printVersion( void )
{
    // GetVersion is the oldest thing there is for this question and needs no
    // manifest.  GetVersionExA is printed beside it because on Windows 8.1 and
    // later an unmanifested image is told it is Windows 8 -- worth seeing rather
    // than explaining afterwards, and the reason this program's output says which
    // of the two it got the number from.
    const DWORD v = ::GetVersion();
    printf( "  GetVersion    %u.%u build %u, platform %u\n",
            (unsigned) (v & 0xFF), (unsigned) ( (v >> 8) & 0xFF ),
            (unsigned) (v >> 16), ( (unsigned) (v >> 24) ) & 0x7FFFFFFF );

    // OSVERSIONINFOA and not OSVERSIONINFOEXA: the EX struct is answered on
    // 2000 and later and *refused* on NT 4.0 -- asking with its size fails with
    // ERROR_INVALID_USER_BUFFER, which is a real answer but the wrong question
    // here -- and the service pack is in szCSDVersion ("Service Pack 6a") in the
    // struct every Windows answers.  wServicePackMajor is an EX-only field, which
    // is the error the compiler gave for this line.
    OSVERSIONINFOA ev;
    memset( &ev, 0, sizeof ev );
    ev.dwOSVersionInfoSize = sizeof ev;
    if( ::GetVersionExA( &ev ) )
        printf( "  GetVersionExA %u.%u build %u, %s\n",
                (unsigned) ev.dwMajorVersion, (unsigned) ev.dwMinorVersion,
                (unsigned) ev.dwBuildNumber,
                ev.szCSDVersion[0] != '\0' ? ev.szCSDVersion : "no service pack" );
    else
        printf( "  GetVersionExA failed, error %lu\n",
                (unsigned long) ::GetLastError() );
}

// What this process can say about one DLL.  LoadLibrary rather than
// GetModuleHandle: the question is "can this be loaded", which is what an import
// table asks, and a DLL already mapped would answer the weaker question.
void reportDll( const char* name )
{
    HMODULE m = ::LoadLibraryA( name );
    if( m == 0 )
        printf( "  %-10s absent, error %lu\n", name, (unsigned long) ::GetLastError() );
    else
        printf( "  %-10s present at 0x%lx\n", name, (unsigned long) (unsigned) m );
}

// The child half of the inheritance test: report what this handle value is.
// "Is" means GetFileType plus the error it leaves, because GetFileType answers
// FILE_TYPE_UNKNOWN both for "not a file" and for "not a handle at all", and the
// error is what tells them apart.  The exit code is the machine-readable answer:
// 1 not there, 0 there, 2 some other kind of handle.
int reportHandle( const char* asText )
{
    const HANDLE h = asHandle( asText );
    ::SetLastError( 0 );
    const DWORD type = ::GetFileType( h );
    const DWORD err = ::GetLastError();
    fprintf( stderr, "      child: %s is type %lu, error %lu%s\n",
             asText, (unsigned long) type, (unsigned long) err,
             err == ERROR_INVALID_HANDLE ? "  -- not inherited"
                                         : "  -- it is a real handle" );
    if( err == ERROR_INVALID_HANDLE ) return 1;
    return type == FILE_TYPE_PIPE ? 0 : 2;
}

// Run this same program again with the child inheriting the parent's handles, and
// report the child's exit code.  The answer travels as an exit code rather than
// as text because a child that inherits a pipe would have to inherit it to write
// text, which is exactly the thing under test.
int spawnSelfFor( HANDLE h )
{
    char exe[MAX_PATH];
    if( ::GetModuleFileNameA( 0, exe, sizeof exe ) == 0 )
        {
        printf( "  cannot find my own path, error %lu\n",
                (unsigned long) ::GetLastError() );
        return -1;
        }
    // "<exe>" --handle <n>.  CreateProcessA writes to the command line, so it has
    // to be a buffer this function owns.  512 covers MAX_PATH plus the argument
    // with room to spare, and the sprintf is checked rather than trusted: a path
    // long enough to overflow it is a path that would have been truncated anyway,
    // and a truncated command line in a diagnostic tool is a wrong answer about
    // the box rather than a crash.
    char cmd[ 512 ];
    const int len = sprintf( cmd, "\"%s\" --handle %lu", exe, asNumber( h ) );
    if( len < 0 || len >= (int) sizeof cmd )
        {
        printf( "  the command line does not fit (%d bytes): the path is too long\n",
                len );
        return -1;
        }

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset( &si, 0, sizeof si );
    si.cb = sizeof si;
    memset( &pi, 0, sizeof pi );
    if( !::CreateProcessA( 0, &cmd[0], 0, 0, TRUE, 0, 0, 0, &si, &pi ) )
        {
        printf( "  CreateProcess failed, error %lu\n",
                (unsigned long) ::GetLastError() );
        return -1;
        }
    if( ::WaitForSingleObject( pi.hProcess, 10000 ) != WAIT_OBJECT_0 )
        {
        printf( "  the child did not finish in 10s\n" );
        ::TerminateProcess( pi.hProcess, 9 );
        }
    DWORD code = 0;
    ::GetExitCodeProcess( pi.hProcess, &code );
    ::CloseHandle( pi.hThread );
    ::CloseHandle( pi.hProcess );
    return (int) code;
}

}   // namespace

int main( int argc, char** argv )
{
    if( argc == 3 && strcmp( argv[ 1 ], "--handle" ) == 0 )
        return reportHandle( argv[ 2 ] );

    printf( "api_floor_probe: what this Windows provides, and what atui does when "
            "it does not\n" );
    printVersion();

    printf( "kernel32 entry points, asked the way atui asks (GetModuleHandleA and "
            "GetProcAddress):\n" );
    int missing = 0;
    for( unsigned i = 0; i < sizeof kQuestions / sizeof kQuestions[0]; ++i )
        {
        void* slot = 0;
        void* fn = atui::core::late::cached( slot, kQuestions[ i ] );
        if( fn == 0 ) ++missing;
        printf( "  %-30s %s\n", kQuestions[ i ], fn != 0 ? "present" : "absent" );
        }
    // The sentinel asked twice through one cache: on a box that does not have it,
    // a resolver that forgets would ask again on every call, and the only sign is
    // a loop that is slower than it should be.
    {
        void* slot = 0;
        (void) atui::core::late::cached( slot, "AtuiNoSuchFunctionEver" );
        void* again = atui::core::late::cached( slot, "AtuiNoSuchFunctionEver" );
        printf( "  %-30s %s, asked twice through one cache\n",
                "AtuiNoSuchFunctionEver",
                again == 0 ? "still absent" : "PRESENT -- resolver is wrong" );
    }

    // ws2_32 is on this list as a diagnostic, not as an open question: Winsock 2 is
    // required of every 32-bit target, so "absent" means the box is out of scope.
    printf( "the DLLs an old box may not have (ws2_32 absent means out of scope):\n" );
    reportDll( "ws2_32" );
    reportDll( "shlwapi" );
    reportDll( "comctl32" );

    printf( "handle inheritance, and the pre-2000 way of clearing it:\n" );
    SECURITY_ATTRIBUTES sa;
    memset( &sa, 0, sizeof sa );
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;

    HANDLE r = 0, w = 0;
    if( !::CreatePipe( &r, &w, &sa, 0 ) )
        {
        printf( "  CreatePipe failed, error %lu -- nothing below proves anything\n",
                (unsigned long) ::GetLastError() );
        return 1;
        }

    // 1. The control.  Without this the three answers below are indistinguishable
    //    from a box where inheritance does not work at all.
    const int seen = spawnSelfFor( w );
    printf( "  control, an inheritable write end:      %s\n",
            seen == 0 ? "the child sees it (as it must)"
                      : seen == 1 ? "THE CHILD DOES NOT SEE IT -- inheritance is "
                                    "broken on this box, so nothing below means "
                                    "anything"
                                  : "the child did not run" );

    // 2. The technique itself, by hand, so that a box that *has*
    //    SetHandleInformation still exercises the fallback.  The inheritable
    //    original is closed before the child is spawned: leaving it open would
    //    leave a second handle in the child, and a value the child does not know
    //    is a weaker answer than one it was told about.
    HANDLE dup = 0;
    if( ::DuplicateHandle( ::GetCurrentProcess(), w, ::GetCurrentProcess(),
                           &dup, 0, FALSE, DUPLICATE_SAME_ACCESS ) )
        {
        ::CloseHandle( w );
        w = 0;
        const int dseen = spawnSelfFor( dup );
        printf( "  a non-inheritable duplicate:         %s\n",
                dseen == 1 ? "the child does not see it (the technique works)"
                           : dseen == 0 ? "THE CHILD SEES IT -- the duplicate "
                                          "inherited anyway"
                                        : "the child did not run" );
        ::CloseHandle( dup );
        }
    else
        printf( "  DuplicateHandle failed, error %lu\n",
                (unsigned long) ::GetLastError() );

    // 3. What the application calls, which takes the direct route where the box
    //    has it and the route above where it does not.
    const HANDLE cleared = atui::core::late::makeNonInheritable( r );
    const int rseen = spawnSelfFor( cleared );
    printf( "  makeNonInheritable(read end):         %s\n",
            rseen == 1 ? "the child does not see it (the read end is safe)"
                       : rseen == 0 ? "THE CHILD SEES IT -- a child could read "
                                      "the pipe"
                                    : "the child did not run" );
    if( cleared != 0 ) ::CloseHandle( cleared );
    if( w != 0 ) ::CloseHandle( w );

    printf( "%d of %u names absent\n", missing,
            (unsigned) (sizeof kQuestions / sizeof kQuestions[0]) );
    return 0;
}
