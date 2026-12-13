/* alloc.h -- <alloc.h> for the Open Watcom Windows build.

   The same forwarder as compat/os2/include/alloc.h and for the same reason --
   Watcom has no alloc.h, tvision's layer includes it, and tvision's own
   compat/borland/alloc.h is the answer, reached by forwarder rather than by
   putting that directory on the include path (see compat/ow/include/dir.h for
   the filename-rule argument, and compat/os2/include/alloc.h for what the
   far-heap declarations are used for).
*/

#ifndef ATUI_OW_COMPAT_ALLOC_H
#define ATUI_OW_COMPAT_ALLOC_H

#include <tvision/compat/borland/alloc.h>

#endif /* ATUI_OW_COMPAT_ALLOC_H */
