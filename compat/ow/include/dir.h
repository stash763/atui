/* dir.h -- <dir.h> for the Open Watcom Windows build.

   Same hole, same filler as compat/os2/include/dir.h: tvision's classic layer
   asks for Borland's <dir.h> (findfirst/findnext/fnmerge, struct ffblk) and
   Watcom's RTL does not have one, so this forwarder points at tvision's own
   emulation in tvision/compat/borland/dir.h, and compat/borland stays OFF the
   include path for the reason that file's note gives -- Watcom tries an -i
   directory's names with .h appended, which would let that directory hijack
   <iostream> and friends.  Nothing about that argument is OS/2-specific, and
   rather than duplicate the argument this file gives its conclusion: read the
   OS/2 one.

   It is a real forwarder, not a symlink, because the include path this build
   passes must not also contain compat/os2/include: that directory's <mutex>,
   <chrono> and <condition_variable> are DosRequestMutexSem bodies, and NT
   wants the ones in this directory.  Names are per-file here on purpose.
*/

#ifndef ATUI_OW_COMPAT_DIR_H
#define ATUI_OW_COMPAT_DIR_H

#include <tvision/compat/borland/dir.h>

#endif /* ATUI_OW_COMPAT_DIR_H */
