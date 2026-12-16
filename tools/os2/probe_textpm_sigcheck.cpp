/* Compile-only companion to probe_textpm.cpp: proves the probe's function-pointer
   types match the PM prototypes of the headers it is compiled with, which is the
   only moment either file can learn it.

   Why a separate file.  probe_textpm.cpp must not name a PM function it is not
   calling through a pointer -- naming one by reference is what would put it in the
   import table, and the probe's whole design is that the image asks PM for nothing
   at load time (see its header).  Checking a signature means writing the name, so
   the checking lives here, and wpp386 compiles without linking (that is what
   separates it from wcl386), so this file cannot accidentally become part of an
   image:

       wpp386 -bt=os2 -5 -od -w3 -xs -xr \
              -i=%OWINC_OS2% -i=%OWINC_COMMON% -i=src \
              probe_textpm_sigcheck.cpp -fo=obj\txt\sigcheck.obj

   An error here is not the probe being fussy: DosQueryProcAddr hands back an
   address with no shape attached, so a typedef with one argument too few is a
   corrupt stack on a machine that was only asked to answer questions.  Writing
   this file caught two: WinQueryWindowPos takes a PSWP in these headers rather
   than a rectangle, and WinGetFocus is not in them at all.

   The third typedef in the probe, PFN_WinGetFocus, is deliberately not checked
   here: the header would have to declare the function for the comparison to
   happen, and its absence is the finding -- WinGetFocus is Warp 4 and later, which
   is exactly why src/platform/screen_os2.cpp says a PM listing carries no ACTIVE
   marker.  What cannot be checked, the probe does not call by default.

   The typedefs are duplicated from probe_textpm.cpp rather than shared in a header,
   which is the kind of thing that goes stale.  What keeps them together is that
   this file stops compiling when they disagree with the toolkit: three-way
   agreement, checked by the compiler, on the one property that matters.
*/

#define INCL_DOS
#define INCL_WIN

#include <os2.h>

typedef HAB (APIENTRY *PFN_WinInitialize)( ULONG );
typedef BOOL (APIENTRY *PFN_WinQueryWindowPos)( HWND, PSWP );

namespace sigcheck {

// One parameter per type: passing &RealName is what compares the toolkit's own
// type against the typedef, and C++ has no implicit conversion between
// function-pointer types that differ, so a mismatch is an error rather than a
// warning somebody scrolls past.
void expect_init( PFN_WinInitialize );
void expect_pos( PFN_WinQueryWindowPos );

void check_all()
{
    expect_init( &WinInitialize );
    expect_pos( &WinQueryWindowPos );
}

} // namespace sigcheck
