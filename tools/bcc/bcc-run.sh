#!/bin/bash
# bcc-run.sh -- drive Borland C++ 5.02 under wine against this tree.
#
#   tools/bcc/bcc-run.sh compile src/tui/theme.cpp      # one file, shows output
#   tools/bcc/bcc-run.sh sweep                            # everything, table + message counts
#   tools/bcc/bcc-run.sh probe t_stdmap.cpp               # one file, compiler+linker, run it
#   tools/bcc/bcc-run.sh probe $PWD/tools/bcc/cprobe.cpp  # what this machine's code pages say
#         (probe wants an absolute path: it hands the name straight to bcc32, and
#         wpath turns a relative one into Z:\name rather than resolving it here)
#   tools/bcc/bcc-run.sh gui-probe [tools/bcc/probe_winui.cpp]  # a Win32 GUI image: -tW, run, show its log
#   tools/bcc/bcc-run.sh res-probe [probe_res]        # .rc -> .res -> image -> live dialog
#   tools/bcc/bcc-run.sh gui-build [tools/bcc/tvhello.cpp]      # the classic layer + an app as a windowed image, run it
#   tools/bcc/bcc-run.sh gui-app                                # the same, with src/ in it: atui.exe in a window
#         (BCC_NET=1 also links src/net and ws32.lib; off by default, and see the
#         case for why the two images do not share an object cache)
#
# Two knobs say who runs and where:
#
#   BCC_NATIVE=1  run the tools directly instead of under wine, for a build ON a
#                 Windows box (Git for Windows' bash, BC5's own programs, paths
#                 through cygpath).  BCC_OUT defaults to $HOME/bccobj there.
#   BCC_RUN=0     build and stop: for the image that is going to be started,
#                 watched and stopped from outside this script.
#
# Why wine rather than the Windows box: bcc32 through the remote shell costs
# seconds per file and every measurement is a round trip; here the compiler is
# a local process and its headers are grep-able files.  Wine runs the *compiler*
# faithfully -- what it does NOT stand in for is a Windows 98/NT4/2000 console,
# so anything about behaviour still gets checked on real systems.
#
# Objects go to $OUT with `-o<file>`: bc5 has no object *directory* switch (the
# `-o<dir>` form is accepted and ignored -- measured: with -oZ:\out\ the object
# does not appear there), and the working directory of a compile is spoken for,
# because bc5 searches it for a quoted include and nothing else (see below).
# Hence `-o$OUT/<name>.obj` per file, which also keeps tvision's app.cpp and
# src/tui/app.cpp from both wanting to be app.obj, and keeps the tree clean.
set -u

PREFIX=${BCC_WINEPREFIX:-$HOME/.local/share/wineprefixes/Win32}
export WINEPREFIX="$PREFIX"
export WINEDEBUG=${WINEDEBUG:--all}
BCC32=${BCC32:-'C:\BC5\BIN\bcc32.exe'}
# The resource compiler and the linker, for the two modes that put a dialog
# template into an image (res-probe and gui-build).  The linker is named because
# bcc32 cannot take a .res: see the comment in res-probe.
BRCC32=${BRCC32:-'C:\BC5\BIN\brcc32.exe'}
TLINK32=${TLINK32:-'C:\BC5\BIN\tlink32.exe'}
# Where the installation keeps its headers, in Windows form: what a
# compat header needs to include the real <fstream.h>.
BCC_INCLUDE_WIN=${BCC_INCLUDE_WIN:-'C:\BC5\INCLUDE'}
# ...and its libraries, in the same form: tlink32 is not told where they are by
# anything else, and cw32.lib has to be named explicitly or the windowed startup
# object's own references (__startup, __ExceptInit) come out unresolved.
BCC_LIB_WIN=${BCC_LIB_WIN:-'C:\BC5\LIB'}

ROOT=$(cd "$(dirname "$0")/../.." && pwd)

# Two hosts, one build.  The default host runs the Windows tools under wine, and
# Z: is wine's view of the unix root, so the tree needs no copying.  The same
# script can also drive a build ON a Windows box: Git for Windows ships a bash,
# BC5's tools are native Win32 programs, and everything this script needs --
# find, cygpath, sha256sum, timeout -- is in that bash.  BCC_NATIVE=1 selects it.
#
# One script rather than a second file, because two descriptions of one build is
# how a target measurement stops being a measurement of what wine measured: every
# flag, every object-name rule and every "delete the object before the compiler
# runs" in here has a story, and a port written for the box would carry none of
# them and drift from the day it was copied.
NATIVE=${BCC_NATIVE:-0}
if [ "$NATIVE" = 1 ]; then
    WINE=                                   # no wine between bash and tlink32
    OUT=${BCC_OUT:-$HOME/bccobj}
    wpath() { cygpath -w "$1"; }
else
    WINE=wine
    OUT=${BCC_OUT:-/tmp/bccobj}
    wpath() { echo "Z:\\${1#/}" | sed 's#/#\\#g'; }
fi
mkdir -p "$OUT"

# compat/bcc/include goes first: it owns header names this installation does
# not have (<cstdio>, <mutex>) and replaces the two it has but which declare
# nothing (<cstring>).  The generated root header (below) is what lets
# compat's <fstream> reach the installation's own.
# src/net and src/tui are the only two source directories on -I, and that list
# is not a matter of taste.  A compile runs from the .cpp's own directory, which
# covers an unprefixed include of a sibling; what it does not cover is a header
# in another directory doing one -- net/chat_request.h includes "oai_body.h", and
# compiling src/main.cpp from src/ cannot see it.  Those two are the whole set
# (measured over the include graph: they are the only directories whose headers
# are reached from a .cpp elsewhere and whose headers name a sibling).  The
# others stay off because -I answers angle includes too: put src/core on it and
# src/core/string.h BECOMES <string> for the whole build, which is 63 files of
# "'string' is not a member of 'std'".  Anything added here has to be checked
# against the installation's header names for the same reason.
INC="-I$(wpath "$ROOT/compat/bcc/include") -I$(wpath "$ROOT/src") -I$(wpath "$ROOT/src/net") -I$(wpath "$ROOT/src/tui") -I$(wpath "$ROOT/tvision/include") -I$(wpath "$ROOT/tvision/include/tvision")"
# bc5 searches neither the directory of the file being compiled nor the directory
# of the header that is doing the including -- only the working directory and -I
# (measured both ways: "journal.h" beside journal.cpp is "Unable to open include
# file" with the cwd elsewhere, and dirB/sib.h included from dirB/h.h is not
# found with the cwd in dirA).  Every unprefixed quoted include in src/ names a
# sibling or one of the two directories above, so a compile runs from the source
# file's own directory.
#
# utfcpp/source goes on -I twice, and the second is that same quirk
# rather than tidiness: utf8/checked.h includes "core.h" unprefixed, so with only
# the parent on the path every compile that touches the library dies on
# "Unable to open include file 'core.h'" (measured).  The check the paragraph
# above asks for has been done: none of the seven names the directory and its
# subdirectory put on the angle-include path -- utf8.h, core.h, checked.h,
# unchecked.h, cpp11.h, cpp17.h, cpp20.h -- is named by anything in the
# installation's 336 headers, in src/, in compat/, or in tvision.
INC="$INC -I$(wpath "$ROOT/utfcpp/source")"
INC="$INC -I$(wpath "$ROOT/utfcpp/source/utf8")"

# One generated file, one line, because the quoting of an absolute include path
# does not survive a bc5 response file (measured) and this is the only way to
# give compat/bcc/include/fstream.h the path it needs.
mkdir -p "$OUT/gen"
cat > "$OUT/gen/atui_bcc_root.h" <<ROOT
/* generated by tools/bcc/bcc-run.sh -- the installation's own headers, by path */
#ifndef ATUI_BCC_ROOT_H
#define ATUI_BCC_ROOT_H
#define ATUI_BCC_INCLUDE_FSTREAM "$BCC_INCLUDE_WIN\\fstream.h"
#define ATUI_BCC_INCLUDE_IOSTREAM "$BCC_INCLUDE_WIN\\iostream.h"
#endif
ROOT
INC="$INC -I$(wpath "$OUT/gen")"
DEF="-D__WIN32__ -DWIN32 -D_CONSOLE -DNOTASM -DATUI_VERSION=\"0.0.0-bcc\""
# The era face of the UTF-8 library: Borland has no std::iterator_traits, no push_back for
# std::back_insert_iterator<std::string> to call (and it instantiates that from a definition
# the program never calls), and it identifies a function template by signature alone, so
# utfcpp's two internal append() overloads are one function to it.  All three measured, and
# all three are in the utfcpp submodule's branch commit message, alongside the digest that
# says the era face answers what the modern face answers.
DEF="$DEF -DUTF_CPP_ERA_STD=1"
NET=${BCC_NET:-1}
[ "$NET" = 1 ] && DEF="$DEF -DATUI_HAVE_NETWORK=1"
COPTS="-3 -Od -w- $INC $DEF ${BCC_FLAGS:-}"
FLAGS="-c $COPTS"

# Wine prints one line about Z: having no volume serial on every start; it is
# noise from the mapping, not from the compiler, and the toolchain is fine.
noise() { grep -v 'Read access denied for device' ; }

# compile_one <abs-source> <object-name>; compiles from the source file's own
# directory (bc5's only search path for an unprefixed quoted include besides -I
# is the working directory), writes the object to $OUT, leaves the output in
# $OUT/cur.log, prints it, and returns the compiler's own status (a pipeline
# would replace it with grep's, which is how a first version of this reported
# clean builds).
compile_one() {
    local dir name
    dir=$(dirname "$1"); name=$(basename "$1")
    # As in gui-build: an object left by an earlier run makes "the object exists"
    # a statement about the past.  Delete it so the check below means this
    # compile produced it.
    rm -f "$OUT/$2"
    ( cd "$dir" && $WINE "$BCC32" $FLAGS "-o$(wpath "$OUT/$2")" "$name" > "$OUT/cur.log" 2>&1 )
    local rc=$?
    # The positive check is the object.  A compiler that was never found -- wrong
    # WINEPREFIX, and the default ~/.wine has no Borland in it -- prints no Error
    # line, and "no Error line" is exactly what a clean compile looks like from
    # here.  No object with no error is not a clean compile, it did not happen.
    if [ "$rc" = 0 ] && [ ! -f "$OUT/$2" ]; then
        echo "bcc-run: no object produced: $BCC32 did not run (prefix $PREFIX?)" >&2
        rc=72
    fi
    noise < "$OUT/cur.log"
    return $rc
}

case "${1:-}" in
  compile)
    shift
    src=$1
    [ -f "$ROOT/$src" ] || { echo "not in tree: $src"; exit 2; }
    compile_one "$ROOT/$src" o.obj
    ;;
  probe)
    # compile, link and run one self-contained probe from /tmp.  COPTS, not
    # FLAGS: -c would stop before the link, and a probe that never linked is
    # how one round of this "measured" things that had never been built.
    shift
    f=$1
    base=$(basename "$f" .cpp)
    ( cd "$OUT" && $WINE "$BCC32" -e"$base.exe" $COPTS "$(wpath "$f")" > cur.log 2>&1 ); rc=$?
    noise < "$OUT/cur.log"
    # "./" because a native run has bash's rule that the current directory is
    # not on PATH; under wine the slash prefix reads the same either way.
    if [ "$rc" = 0 ] && [ -f "$OUT/$base.exe" ]; then
        ( cd "$OUT" && $WINE "./$base.exe" 2>&1 )
    fi
    exit $rc
    ;;
  gui-probe)
    # Compile, link and run a Win32 GUI probe.  -tW does the three things a
    # windowed image needs that a console one does not: the window startup
    # object, the windowing subsystem, and the RTL matched to that startup.
    # Measured, because the hand-written link is a trap: ilink32 with
    # c0w32.obj and import32.lib+cw32.lib leaves the RTL's own names --
    # __turboFloat, __setargv__, __setenvp__, __GetExceptDLLinfoInternal --
    # unresolved, and (a second finding) its options need a leading '-', since
    # bare `ap v s x` is read as four object files.
    #
    # A GUI image has no console to talk into, exactly like atuipm, so a probe
    # writes a log file beside itself.  Run with $OUT as the working directory
    # and print that afterwards; the timeout is because the probe then sits in
    # a message loop until a key arrives, and nobody is typing here.
    shift
    f=${1:-tools/bcc/probe_winui.cpp}
    base=$(basename "$f" .cpp)
    rm -f "$OUT/$base.exe" "$OUT/$base.log"
    ( cd "$OUT" && $WINE "$BCC32" -tW -e"$base.exe" $COPTS \
          "$(wpath "$ROOT/$f")" > cur.log 2>&1 ); rc=$?
    noise < "$OUT/cur.log"
    # The positive check is the image, same rule as a compile: no errors and no
    # image is not a clean link, it is a link that did not happen.
    if [ ! -f "$OUT/$base.exe" ]; then
        echo "bcc-run: no executable produced (rc $rc)" >&2
        exit 1
    fi
    echo "linked $OUT/$base.exe ($(wc -c < "$OUT/$base.exe") bytes)"
    ( cd "$OUT" && timeout "${GUI_PROBE_SECONDS:-8}" $WINE "./$base.exe" >/dev/null 2>&1 )
    echo "--- $base.log:"
    if [ -f "$OUT/$base.log" ]; then
        tr -d '\r' < "$OUT/$base.log"
    else
        echo "(the probe wrote nothing -- it did not reach WinMain)"
    fi
    ;;
  res-probe)
    # A dialog template's whole route: .rc -> .res -> image -> live dialog.
    #
    # Four things had to be found out, and all four are things this script got
    # wrong before it got right, which is why they are written here:
    #
    #   brcc32 runs under wine and accepts the Microsoft RC dialect with named
    #   constants (`#include <windows.h>`, DS_MODALFRAME | WS_POPUP ...) -- unlike
    #   the box's RC/2, which was only ever shown bare numbers.  Its -fo must be a
    #   name, not a path: given `-foZ:\dir\out.res` it wrote a file called
    #   `tmpdirout.res` in the working directory, the separators eaten.
    #
    #   bcc32 does not want the .res.  On the command line it goes to the
    #   *compiler* ("Illegal character '' (0x0)", twenty-six of them), and after
    #   `-L` it reaches the linker in a place where the resource is quietly dropped:
    #   the image linked, ran, and FindResource answered 1812
    #   (ERROR_RESOURCE_DATA_NOT_FOUND).  A clean link that contains nothing is a
    #   result worth remembering next to the rule this port already has about
    #   objects from the last build.
    #
    #   The resource belongs in tlink32's sixth group -- objects, exe, dll, libs,
    #   stats, resources -- which is how Borland's own EXAMPLES/DLLMIX/makebc.mak
    #   spells it: `tlink32 -c -Tpe -aa c0w32.obj app.obj, app.exe, , $(LIBS), ,
    #   app.res`.
    #
    #   ...and that name list has to reach tlink32 as a raw command tail.  Under
    #   wine, an argv element containing spaces is passed quoted, and tlink32 then
    #   takes the whole quoted string for one file name -- measured with six
    #   spellings.  A .bat run by cmd gives it the tail it expects, which is also
    #   exactly how a make on the era box would hand it over.
    shift
    base=${1:-probe_res}
    GUO=${BCC_GUI_OUT:-$OUT/guio}
    mkdir -p "$GUO"
    rm -f "$GUO/$base.res" "$GUO/$base.exe" "$GUO/probe_res.log"

    ( cd "$GUO" && $WINE "$BRCC32" -i "$BCC_INCLUDE_WIN" -i "$BCC_INCLUDE_WIN\\WIN32" \
          -fo"$base.res" "$(wpath "$ROOT/tools/bcc/$base.rc")" > "rc_$base.log" 2>&1 )
    [ -f "$GUO/$base.res" ] || { echo "res-probe: brcc32 produced no .res:"; tr -d '\r' < "$GUO/rc_$base.log" | tail -8; exit 1; }
    echo "brcc32: $base.res ($(wc -c < "$GUO/$base.res") bytes)"

    # The object, in the same directory as everything else this mode touches, and
    # deleted first for the reason gui-build states: an object from a previous run
    # makes "the object exists" a statement about the past.
    rm -f "$GUO/$base.obj"
    ( cd "$ROOT/tools/bcc" && $WINE "$BCC32" -c -3 -Od -w- $INC \
          "-o$(wpath "$GUO/$base.obj")" "$base.cpp" > "$GUO/cc_$base.log" 2>&1 )
    if [ ! -f "$GUO/$base.obj" ]; then
        echo "res-probe: no object; compiler said:"
        tr -d '\r' < "$GUO/cc_$base.log" | tail -8
        exit 1
    fi

    # One file, one link, in the makefile's spelling.  The RTL has to be the one
    # -tW would have picked (cw32.lib, single threaded) or the startup object's
    # own references -- __startup, __ExceptInit -- come out unresolved.
    printf '@echo off\r\n"%s" -c -Tpe -aa -L%s %s\\c0w32.obj %s.obj, %s.exe, , cw32.lib import32.lib, , %s.res\r\n' \
        "$TLINK32" "$BCC_LIB_WIN" "$BCC_LIB_WIN" "$base" "$base" "$base" > "$GUO/link_$base.bat"
    ( cd "$GUO"  && $WINE cmd /c "link_$base.bat" > "link_$base.log" 2>&1 )
    noise < "$GUO/link_$base.log"
    [ -f "$GUO/$base.exe" ] || { echo "res-probe: no image; linker said:"; tr -d '\r' < "$GUO/link_$base.log" | head -12; exit 1; }
    # The positive check that the resource is in there, before running anything:
    # the dialog's caption is a UTF-16 string in the image.
    if strings -el "$GUO/$base.exe" 2>/dev/null | grep -qi "resource probe"; then
        echo "image: $base.exe ($(wc -c < "$GUO/$base.exe") bytes), template string present"
    else
        echo "res-probe: linked, but the caption string is not in the image" >&2
    fi

    ( cd "$GUO" && timeout "${GUI_PROBE_SECONDS:-8}" $WINE "$base.exe" >/dev/null 2>&1 )
    echo "--- probe_res.log:"
    if [ -f "$GUO/probe_res.log" ]; then
        tr -d '\r' < "$GUO/probe_res.log"
    else
        echo "(the probe wrote nothing -- it did not reach WinMain)"
    fi
    ;;
  gui-app)
    # atui itself in a window: everything gui-build assembles, with the program in
    # the link instead of the harness.  On OS/2 this shape is old news -- build.cmd's
    # pmexe links the same application objects its console image does, with the
    # driver-swapped library, because THardwareInfo is the seam and the program does
    # not know which front it is under.  On Windows every image this project has
    # built so far has been the front without the program (tvhello), so this target
    # exists to find out what that costs.
    #
    # Two images, two object caches, and not for speed.  The layer is compiled into
    # both under different defines -- ATUI_HAVE_NETWORK among them -- and a cache
    # keyed by file name would happily answer one image's request with an object
    # compiled for the other.  $OUT/appo is the program's; $OUT/guio stays the
    # harness's.
    #
    # Network on by default, which is not how this started.  The default was off
    # because "no Borland image has ever linked src/net", and that reason expired:
    # with BCC_NET=1 the image links (2629632 bytes, 213 import names from 4 dlls),
    # it sends its first request, it offers all 11 tools, --act windows asked of it
    # lists the desktop ("atui" ACTIVE with its Static/Edit/ScrollBar children, plus
    # a notepad), and tools/pe_imports.py still says nothing in the table is newer
    # than nt4 -- the 14 WSOCK32 names are Winsock 1.1, which is what Windows 98
    # ships.  An image that cannot reach a model is a demo, so the default is the
    # thing you would run.  BCC_NET=0 stays one word away for the front-only
    # questions -- grid, keys, status line -- which is what it was written for.
    #
    # "Network off" is not "no src/net".  providers(), the settings singleton that the
    # settings file, the Providers dialog and the model list all read, lives in
    # src/net/provider.cpp and has no transport in it: the linker said so in eight
    # lines the first time this target left that directory out of the link.  So the net
    # objects go in either way, and ATUI_HAVE_NETWORK decides only what the program
    # asks of them.
    #
    # The CRT is the static multithreaded one, for two reasons the linker gave rather
    # than two this comment could have invented: __beginthreadNT and __endthread, which
    # src/core/thread_win.cpp calls, and __stl_tree_mutex, which src/settings/ini.cpp
    # needs, are in cw32mt.lib and not in cw32.lib (grep of C:\BC5\LIB for all three
    # names).  A side effect is that the image carries its C runtime rather than asking
    # for Borland's DLL, which is the friendlier shape for an era target -- stated as a
    # shape, not as a Win98 claim, since that one is a target measurement.
    shift
    entry=${1:-tools/bcc/winentry.c}
    [ -z "${BCC_NET:-}" ] && export BCC_NET=1
    export BCC_GUI_OUT=${BCC_GUI_OUT:-$OUT/appo}
    export BCC_EXE_NAME=${BCC_EXE_NAME:-atui}
    export BCC_CRT=${BCC_CRT:-cw32mt.lib}
    # The program plus exactly one backend for each of the two platform
    # seams (screen.h's capture and appman.h's hands): the _win ones,
    # marked by ATUI_HAVE_WIN_DESKTOP so the _none files compile away and
    # exactly one answers -- the arrangement platform/screen.h's header
    # describes.  (The mark is in BCC_FLAGS, which is part of the object
    # cache's signature, so switching backends cannot be answered by a
    # stale object.)
    export BCC_EXTRA_SRCS=${BCC_EXTRA_SRCS:-'src/main.cpp src/core/*.cpp src/tui/*.cpp src/tools/*.cpp src/settings/*.cpp src/net/*.cpp src/platform/screen.cpp src/platform/bmpout.cpp src/platform/screen_win.cpp src/platform/appman.cpp src/platform/appman_win.cpp'}
    export BCC_FLAGS="${BCC_FLAGS:-} -DATUI_HAVE_WIN_DESKTOP=1"
    if [ "$BCC_NET" = 1 ]; then
        # Ask for the socket library by the only name this installation has --
        # C:\BC5\LIB holds ws2_32.lib and mswsock.lib and no wsock32.lib -- and
        # keep asking for it even though the measurement says it changes nothing:
        # `tdump' of the linked image reports its sockets under WSOCK32.dll,
        # because import32.lib carries 74 entries bound to that DLL and the
        # linker resolves socket symbols there before it reaches ws2_32.lib.
        # Deleting ws2_32.lib from the response file yields a byte-identical
        # 2596864-byte image that still answers a live model (measured: it said
        # `NU'), and the network-off image imports the same fourteen Winsock 1
        # functions, since src/net is linked either way.  So the line is a
        # statement of intent that the SDK happens to satisfy from a different
        # DLL -- which is the friendlier of the two answers for an era target,
        # because wsock32.dll is what Windows 98 ships and ws2_32.dll is an
        # optional supplement there.  What it is not is a thing to discover the
        # first time an older machine refuses to load something.
        export BCC_LINK_LIBS="${BCC_LINK_LIBS:-} ws2_32.lib"
    fi
    echo "gui-app: network $([ "$BCC_NET" = 1 ] && echo on || echo off), objects in $BCC_GUI_OUT, entry $entry"
    exec "$0" gui-build "$entry"
    ;;
  gui-build)
    # Compile and link a Win32 GUI image: the classic tvision layer plus one
    # application file, every translation unit marked ATUI_WINUI.  hardware.h
    # explains why that mark has to be build-wide rather than the driver's own;
    # what it buys here is that no translation unit can inline a console call
    # into an image whose front is a window.
    #
    # hardwrvr.cpp -- the console front -- is left out of the list rather than
    # ifdef'd away: two hardware fronts in one link is a duel of duplicated
    # symbols the linker resolves in whichever order it likes, and the only sign
    # is a windowed image making console calls.  Same argument as
    # tools/os2/build.cmd :pmlib, and same check after it: exactly one.
    #
    # Objects are cached in $GUO by mtime, and the whole cache is dropped when
    # any header is newer than the stamp.  That is deliberately blunt: the bug
    # this port keeps being bitten by is running something older than the source
    # it is claimed to be built from, and a header change that leaves stale
    # objects behind is that bug with the build system's blessing.  The layer is
    # 179 files, so a cold pass costs minutes and an interesting question about
    # a window costs seconds.
    shift
    app=${1:-tools/bcc/tvhello.cpp}
    [ -f "$ROOT/$app" ] || { echo "not in tree: $app"; exit 2; }
    # Not `basename $app .cpp`: the entry of a GUI image is a .c file (winentry.c,
    # whose whole job needs C), and a strip that misses the extension names the exe
    # "winentry.c.exe".  The name is then overridable, because the entry file and the
    # program are not the same thing: the entry of the application image is a shim and
    # the program is atui.
    base=$(basename "$app"); base=${base%.*}
    [ -n "${BCC_EXE_NAME:-}" ] && base=$BCC_EXE_NAME
    GUO=${BCC_GUI_OUT:-$OUT/guio}
    mkdir -p "$GUO" "$GUO/run"

    # An image can be more than the layer plus one file: gui-app passes the program
    # here, as repo-relative globs, and they go through the same compile-and-cache
    # loop as the layer.  Globs rather than a file list because the set is a
    # directory's contents plus two named exceptions, and naming forty files in a
    # shell script is forty ways to be out of date against CMakeLists.txt.
    extra=${BCC_EXTRA_SRCS:-}

    # A windowed image is not a console program: no _CONSOLE, and the mark that
    # picks the front.
    GDEF=$(printf '%s' "$DEF" | sed 's/-D_CONSOLE //')
    GDEF="$GDEF -DATUI_WINUI"
    # The extra -I is for keycvt.h: the two fronts share it and it belongs to
    # classic/hardwrvr.cpp's directory, and bc5 looks for a quoted include in the
    # including file's own directory first -- which for hardwwin.cpp is winui.
    GCOPTS="-3 -Od -w- $INC -I$(wpath "$ROOT/tvision/source/tvision") $GDEF ${BCC_FLAGS:-}"

    # Any header newer than the stamp invalidates every object.  src/ joins the watch
    # list only for an image that compiles src/: the harness pays nothing for the
    # program's headers, and the program's objects are never served from a cache that
    # has not seen them.
    stampdirs="$ROOT/tvision/include $ROOT/tvision/source $ROOT/compat/bcc/include $ROOT/utfcpp/source $ROOT/tools/bcc"
    [ -n "$extra" ] && stampdirs="$stampdirs $ROOT/src"
    # The defines are part of the stamp, because they are not part of any file's
    # mtime and BCC_NET is one of them.  Measured the hard way: an appo cache
    # filled by the network-off build answered a `BCC_NET=1' link with its own
    # objects -- the link reported success, the image ran, and a submitted prompt
    # came back "This build of atui has no network transport" from
    # src/core/ai.cpp, which is the ATUI_HAVE_NETWORK=0 answer.  Two words in the
    # environment were the only difference between the two images and the cache
    # could not see either, so the flags this cache was filled under are recorded
    # beside it and a mismatch drops the objects.
    flagsig="$GCOPTS|${BCC_NET:-}|${BCC_CRT:-}|${BCC_EXTRA_SRCS:-}|${BCC_LINK_LIBS:-}"
    if [ ! -f "$GUO/.stamp" ] \
       || [ "$(cat "$GUO/.flags" 2>/dev/null)" != "$flagsig" ] \
       || [ -n "$(find $stampdirs -name '*.h' -newer "$GUO/.stamp" 2>/dev/null | head -1)" ]; then
        echo "gui-build: header change, different flags, or no stamp: compiling the whole layer"
        rm -f "$GUO"/*.obj
        printf '%s' "$flagsig" > "$GUO/.flags"
        touch "$GUO/.stamp"
    fi

    srcs=""
    for f in "$ROOT"/tvision/source/tvision/*.cpp; do
        case "$(basename "$f")" in
            geninc.cpp) continue ;;       # a generator, not part of an image
            hardwrvr.cpp) continue ;;     # the console front: see above
        esac
        srcs="$srcs $f"
    done
    # The windowed front, which lives outside that directory precisely so that a
    # console build globbing it cannot link two fronts (the file's own header says
    # why), so a windowed build has to name it.
    for f in "$ROOT"/tvision/source/winui/*.cpp; do
        srcs="$srcs $f"
    done
    # The program, when this image is the program.  Expanded from $ROOT so the
    # globs are the same set on every host, and dropped with a word if a glob
    # matches nothing -- a silently missing directory is how an image ends up
    # without a feature and still links (the linker only takes what it needs, and
    # "needs" is generous when nothing references it).
    if [ -n "$extra" ]; then
        extrapaths=""
        for f in $(cd "$ROOT" && ls $extra 2>/dev/null); do
            extrapaths="$extrapaths $ROOT/$f"
        done
        # The count is printed rather than trusted: a glob that matches nothing
        # because a directory was renamed is otherwise indistinguishable from a
        # build that decided not to include it, and this image is the one place
        # "it linked anyway" means nothing.
        echo "extra sources: $(echo $extrapaths | wc -w)"
        srcs="$srcs$extrapaths"
    fi
    srcs="$srcs $ROOT/$app"

    n=0; ok=0; objs=""; appobj=""; objnames=""
    for f in $srcs; do
        obj="g_$(basename "$(dirname "$f")")_$(basename "$f" .cpp).obj"
        if [ "$f" = "$ROOT/$app" ]; then obj="app_$base.obj"; fi
        # One object name to one source file.  The names are a directory and a base
        # name, so two source directories with the same last element would land on one
        # .obj and the second compile would overwrite the first -- and with a cache in
        # the way, which one wins depends on what was compiled when.  None of the eight
        # directories this image draws from collide today (tvision, winui, src, core,
        # tui, tools, settings, platform); the guard is there so that the ninth is a
        # message rather than a heisenbug, and it cost nothing once the file list
        # stopped being one directory and one file.
        case " $objnames " in *" $obj "*)
            echo "gui-build: two sources both answer for $obj: $f" >&2
            exit 1 ;;
        esac
        objnames="$objnames $obj"
        if [ -f "$GUO/$obj" ] && [ -z "$(find "$f" -newer "$GUO/$obj")" ]; then
            ok=$((ok+1))
        else
            # The object is deleted before the compiler runs.  A failed compile
            # leaves whatever was there before, and the check below asks whether
            # the object exists -- so without this line a build can "succeed" by
            # linking yesterday's code.  Measured: one Error in the driver, a
            # note two lines up, a clean link, and a window still printing the
            # message from the version that had not compiled.
            rm -f "$GUO/$obj"
            ( cd "$(dirname "$f")" && $WINE "$BCC32" -c $GCOPTS \
                  "-o$(wpath "$GUO/$obj")" "$(basename "$f")" > "$GUO/log_$obj" 2>&1 )
            rc=$?
            noise < "$GUO/log_$obj" > "$GUO/log2_$obj.txt"
            errs=$(grep -cE '^ ?(Error|Fatal) ' "$GUO/log2_$obj.txt")
            if [ ! -f "$GUO/$obj" ] || [ "$errs" != 0 ]; then
                echo "FAILED to compile $f (rc $rc, $errs messages):"
                head -12 "$GUO/log2_$obj.txt"
                exit 1
            fi
            ok=$((ok+1))
        fi
        n=$((n+1))
        # The app object goes first on the link line, so it is not in $objs:
        # passing it twice is worse than pointless -- the link answers "Public
        # symbol 'WinMain' defined in both module tvhello.cpp and tvhello.cpp".
        if [ "$obj" = "app_$base.obj" ]; then appobj=$(wpath "$GUO/$obj"); else
            objs="$objs $(wpath "$GUO/$obj")"; fi
        [ $((n % 40)) = 0 ] && echo "  .. $n of $(echo "$srcs" | wc -w) objects"
    done
    echo "=== $ok of $n sources ready in $GUO"

    # The one-front check, in the object list rather than the image: a link that
    # carries both drivers is not a windowed image that happens to be big.
    both=$(printf '%s\n' $srcs | grep -cE 'hardwrvr\.cpp|hardwwin\.cpp$')
    if [ "$both" != 1 ]; then
        echo "gui-build: $both hardware fronts in the list; expected exactly one" >&2
        exit 1
    fi

    # The dialog templates.  brcc32 runs from here rather than from the directory
    # of the .rc, because -fo is relative to the working directory and a build
    # artifact has no business landing in the tree; the winui directory therefore
    # goes on the include path, for dlgres.h, which the .rc and dialogs.cpp share
    # so that a control id cannot disagree with itself.
    rm -f "$GUO/dialogs.res"
    ( cd "$GUO" && $WINE "$BRCC32" -i "$BCC_INCLUDE_WIN" -i "$BCC_INCLUDE_WIN\\WIN32" \
          -i "$(wpath "$ROOT/tvision/source/winui")" \
          -fodialogs.res "$(wpath "$ROOT/tvision/source/winui/dialogs.rc")" \
          > "$GUO/rc.log" 2>&1 )
    if [ ! -s "$GUO/dialogs.res" ]; then
        echo "gui-build: brcc32 produced no resource:"
        tr -d '\r' < "$GUO/rc.log" | tail -10
        exit 1
    fi
    echo "resource: dialogs.res ($(wc -c < "$GUO/dialogs.res") bytes)"

    # The link, by tlink32 with a response file, in the spelling Borland's own
    # EXAMPLES/DLLMIX/makebc.mak uses (objects, exe, dll, libs, stats, resources).
    # Two measured reasons not to use bcc32 -tW for this step, which is what this
    # script did until the resource was needed: bcc32 hands a .res to the compiler
    # (twenty-six "Illegal character '' (0x0)"), and after -L it is dropped without
    # a word -- the image links and runs and FindResource answers 1812.  And two
    # reasons for a response file rather than a command line: 182 object names are
    # more command line than anybody wants to reason about, and under wine an
    # argument containing spaces arrives quoted, which tlink32 reads as one file
    # name.  Inside the response file the whole thing has to be ONE line: options
    # on one line and the name list on the next makes it answer "Too many EXE file
    # names", the groups being positional.
    rm -f "$GUO/$base.exe" "$GUO/run/$base.log" "$GUO/run/hardwwin.log"
    {
        printf -- '-c -Tpe -aa -L%s %s\\c0w32.obj' "$BCC_LIB_WIN" "$BCC_LIB_WIN"
        printf ' %s' "$appobj"
        for obj in $objs; do printf ' %s' "$obj"; done
        printf ', %s, , %s import32.lib%s, , %s\r\n' \
               "$(wpath "$GUO/$base.exe")" "${BCC_CRT:-cw32.lib}" "${BCC_LINK_LIBS:-}" \
               "$(wpath "$GUO/dialogs.res")"
    } > "$GUO/link_$base.rsp"
    ( cd "$GUO" && $WINE "$TLINK32" "@link_$base.rsp" > "$GUO/link.log" 2>&1 ); rc=$?
    noise < "$GUO/link.log"
    # Existence is not success, and this is the check that used to be missing.
    # Measured: with seven pmSessions* functions absent from the image, tlink32
    # printed seven "Unresolved external" lines, exited non-zero, AND wrote a
    # 380928-byte .exe -- which is the worst shape a build step can have, because a
    # test on the result runs, looks normal, and dies only when the missing thing is
    # reached.  So the linker's own report decides, not its output file.
    if grep -qE '^ ?(Error|Fatal) ' "$GUO/link.log"; then
        echo "gui-build: the link reported errors (rc $rc); the image is not usable" >&2
        exit 1
    fi
    [ "$rc" != 0 ] && { echo "gui-build: tlink32 exited $rc with no message"; exit 1; }
    [ ! -f "$GUO/$base.exe" ] && { echo "gui-build: no image produced (rc $rc)"; exit 1; }
    echo "linked $GUO/$base.exe ($(wc -c < "$GUO/$base.exe") bytes)"
    # The load-time promise, checked on the era image too, because this is the image
    # whose whole purpose is old boxes.  It is the same check tools/ow/build.sh runs,
    # and the era build needed it just as badly: until 2026-12-15 this image imported
    # `SetHandleInformation` (Windows 2000) from a call site that had no era branch at
    # all, and bc5's import library answered with a stub rather than an objection --
    # so the file compiled, the image linked, and NT 4.0 refused to start it.
    # src/core/winlate.h is the story; tools/pe_imports.py --floor nt4 is the gate.
    #
    # A host with no python gets a skipped check rather than a failed build: this
    # route is also run natively from Git for Windows' bash (BCC_NATIVE=1), which is
    # not guaranteed to have a python on PATH, and "the gate did not run here" has to
    # be a different message from "the gate passed".
    py=""; for p in python3 python; do command -v "$p" >/dev/null 2>&1 && { py="$p"; break; }; done
    if [ -n "$py" ]; then
        if ! "$py" "$ROOT/tools/pe_imports.py" --quiet --floor nt4 "$GUO/$base.exe"; then
            echo "gui-build: the image promises more than NT 4.0 (names above)" >&2
            exit 1
        fi
        # And its model-visible text: this route builds a Windows image, and the
        # bug that check exists for was a Windows image whose tool text named OS/2.
        # The era image is the one a person carries to the oldest box, which is
        # exactly when an answer that has been describing the wrong system for
        # forty messages stops being amusing.  It prints what it found on the way
        # past, for the same reason the floor check above does: a check that leaves
        # no line cannot be told apart from a check that did not run.
        if ! text_out=$("$py" "$ROOT/tools/model_text.py" --family windows \
                            "$GUO/$base.exe" 2>&1); then
            echo "gui-build: the image's text belongs to the other platform:" >&2
            printf '%s\n' "$text_out" | sed 's/^/    /' >&2
            exit 1
        fi
        printf '  %s\n' "${text_out#"$GUO/$base.exe": }"
    else
        echo "image: floor and model-text checks skipped (no python on this host)"
    fi
    # The resource is in there: the dialog caption is a UTF-16 string in the image,
    # which is a cheaper and more direct check than trusting the linker's silence.
    # `strings -el` is the precise way to say that, and Git for Windows' bash -- the
    # one a native build runs in -- does not carry it, so the fallback asks for the
    # same caption with one byte between every character, which is what UTF-16 looks
    # like to grep.  Coarser (a wildcard is not an assertion) and it says which of the
    # two searched, because "the check passed" should name the check that passed.
    if command -v strings >/dev/null 2>&1; then
        found=$(strings -el "$GUO/$base.exe" 2>/dev/null | grep -c "atui - Switch model")
        how="strings -el"
    else
        found=$(LC_ALL=C grep -ac 'a.t.u.i. .-. .S.w.i.t.c.h. .m.o.d.e.l.' \
                    "$GUO/$base.exe" 2>/dev/null)
        how="the wildcard search, no strings on this host"
    fi
    if [ -z "$found" ] || [ "$found" = 0 ]; then
        echo "gui-build: linked, but the template's caption is not in the image (looked with $how)" >&2
        exit 1
    fi
    echo "image: dialog template resource present ($how)"
    # The image's fingerprint, with a warning attached because it invites a
    # comparison.  Two links of the SAME objects, seconds apart, differ in ten bytes of
    # this file (measured with cmp -l after a second no-change gui-build): one at 0x10a,
    # inside the PE header's TimeDateStamp at 0x108, and nine more at a 24-byte pitch
    # from 378885 on, all of them the same byte going from 0x5a to 0x89 -- which is what
    # a time-derived value looks like where the linker repeats it.  Size matched, and
    # everything else matched, so a mismatch between two shas of one source means
    # nothing at all, and neither does a match.  What identifies an image's source here
    # is the set of objects it was linked from and the log it produces; this number
    # identifies the link, which is why the dialog measurements are compared by log
    # bytes rather than by image bytes, and why "wine's image and the target's have
    # different shas" was never the evidence it looked like.
    echo "sha256: $(sha256sum "$GUO/$base.exe" | cut -d' ' -f1)  (of this link, not of its source)"

    # Run it in a directory of its own: a GUI image's logs land in its working
    # directory, and the timeout is because it sits in the window's message loop
    # until somebody presses Escape -- and nobody is typing here.  The image is
    # given by path and the working directory is the run directory, so the logs
    # are not written next to the image: what ran and where it wrote are two
    # different things and the script should not blur them.
    #
    # stdout and stderr go to a file rather than to /dev/null, because an image that
    # is the program rather than the harness says things through them -- the usage
    # text, a settings complaint, a self-test that is not in this build -- and in a
    # GUI subsystem image nobody is sure those writes land anywhere at all until
    # somebody looks, which is the point of looking here.
    #
    # Somebody has to run it, and on a Windows box that somebody is not this script:
    # a GUI image on the target is started with Start-Process, watched through the
    # remote desktop and stopped from outside, so BCC_RUN=0 stops the script here and
    # says where the image is.  Under wine the default run stays, because there is
    # nothing else to read the window's log with.
    if [ "${BCC_RUN:-1}" != 1 ]; then
        echo "gui-build: BCC_RUN=0, not running it; the image is $GUO/$base.exe"
        exit 0
    fi
    ( cd "$GUO/run" && timeout "${GUI_SECONDS:-10}" $WINE "$(wpath "$GUO/$base.exe")" \
          > run.out 2>&1 )
    for lg in winentry.log "$base.log" hardwwin.log; do
        echo "--- $lg:"
        if [ -f "$GUO/run/$lg" ]; then
            tr -d '\r' < "$GUO/run/$lg"
        else
            echo "(none)"
        fi
    done
    echo "--- stdout and stderr:"
    if [ -s "$GUO/run/run.out" ]; then
        tr -d '\r' < "$GUO/run/run.out" | head -40
    else
        echo "(nothing, which for a GUI image is normal and says nothing about the window)"
    fi
    ;;
  sweep)
    # source/platform is not swept, because it is not built: that tree is the
    # C++14 terminal layer, and an era compiler does not compile it and does not
    # need it -- the classic layer carries its own complete console driver for
    # Borland in hardwrvr.cpp, which is why this target exists at all.  Measured:
    # hardwrvr.cpp compiles clean; win32con.cpp, the modern one, does not get
    # compiled on any target older than a C++14 standard library.
    files=$(cd "$ROOT" && ls src/*.cpp src/core/*.cpp src/tui/*.cpp src/net/*.cpp src/tools/*.cpp src/settings/*.cpp src/platform/*.cpp 2>/dev/null)
    tv=$(cd "$ROOT" && ls tvision/source/tvision/*.cpp 2>/dev/null | grep -v geninc.cpp)
    echo "=== sweeping $(echo "$files $tv" | wc -w) files with $(basename "$BCC32")$( [ "$NATIVE" = 1 ] && echo " (native)" || echo " under wine" ) ==="
    : > "$OUT/results.txt"
    : > "$OUT/todo"
    for f in $tv;   do echo "tv  $f" >> "$OUT/todo"; done
    for f in $files; do echo "at  $f" >> "$OUT/todo"; done
    n=0; ok=0
    while read -r grp rel; do
      n=$((n+1))
      obj="${grp}_$(basename "$(dirname "$rel")")_$(basename "$rel" .cpp).obj"
      ( cd "$ROOT/$(dirname "$rel")" && $WINE "$BCC32" $FLAGS \
            "-o$(wpath "$OUT/$obj")" "$(basename "$rel")" > "$OUT/raw_$obj.log" 2>&1 )
      rc=$?
      noise < "$OUT/raw_$obj.log" > "$OUT/log_$obj.txt"
      # bc5 writes "Error <file> <line>: ..." with no leading space; a pattern
      # that expects one counts zero and every file looks clean.
      errs=$(grep -cE '^ ?(Error|Fatal) ' "$OUT/log_$obj.txt")
      # The object is the evidence; the exit code alone would call a compiler that
      # never started a clean compile, and sweep results are what claims about this
      # target are made from.
      st=OK
      if [ "$rc" != 0 ]; then
          st=FAIL
      elif [ ! -f "$OUT/$obj" ]; then
          st=NOOBJ
          echo "bcc-run: no object for $rel: the compiler did not run (prefix $PREFIX?)" >&2
      fi
      if [ "$st" = OK ]; then ok=$((ok+1)); fi
      echo "$st $grp $rel $errs" >> "$OUT/results.txt"
      [ $((n % 20)) = 0 ] && echo "  .. $n done ($ok clean)"
    done < "$OUT/todo"
    echo
    echo "=== $ok of $n compile clean ==="
    for g in tv tp at; do
      printf '%s: %s clean of %s\n' "$g" "$(awk -v g=$g '$2==g && $1=="OK"' "$OUT/results.txt" | wc -l)" "$(awk -v g=$g '$2==g' "$OUT/results.txt" | wc -l)"
    done
    echo
    echo '=== the compiler messages, most frequent first ==='
    # lines look like "Error Z:\home\...\theme.cpp 8: Unable to open include
    # file 'cstddef.h'"; the interesting part is after the line number.
    for f in "$OUT"/log_*.txt; do grep -hE '^ ?(Error|Fatal) ' "$f"; done |
      sed -E 's/^ ?(Error|Fatal) [^ ]+ [0-9]+: //; s/ in function .*$//; s/in function .*$//' |
      sort | uniq -c | sort -rn | head -25
    ;;
  *)
    sed -n '3,12p' "$0"
    ;;
esac
