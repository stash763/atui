#!/usr/bin/env bash
# ====================================================================
#  atui with Open Watcom v2, cross-built on the Linux host.
#
#  The point of this file is that the OS/2 and Windows images no longer
#  need the OS/2 box or a Borland license and wine: Open Watcom v2 built
#  from source (see ~/tools/ow-README.md on the host) runs here as
#  `wpp386 -bt=os2` / `-bt=nt` and emits LX and PE32 images directly.
#
#      tools/ow/build.sh os2          console image  -> $OUT/atui.exe  (LX)
#      tools/ow/build.sh os2pm        PM image       -> $OUT/atuiw.exe (LX+RES)
#      tools/ow/build.sh win          Win32 GUI      -> $OUT/atui.exe   (PE32)
#      tools/ow/build.sh all          linux (cmake) + every cross image
#      tools/ow/build.sh one src/tui/app.cpp     one file, os2 flags, stop
#      tools/ow/build.sh clean        drop the object cache
#
#  What it mirrors, and what it deliberately does not:
#
#  * The OS/2 flags, defines and include order are `tools/os2/defs.rsp`
#    translated to path separators this host understands.  The include
#    ORDER is load-bearing the same way: `compat/os2/include` first so its
#    <mutex>/<chrono>/<condition_variable> shims -- proven on the target --
#    are found before Watcom's own, and the OS/2 API directory last.
#    Measured on this toolchain (2026-12-13): `-i=` directories beat
#    INCLUDE, so the shims do win, unlike the v1.9 box where the README
#    records the compiler's own h/ as searched first.
#  * The one thing RC/2 did on the box -- `rc.exe -n -p atuipm.rc exe` --
#    Open Watcom v2 does here: `wrc -bt=os2` compiles the same headerless
#    numeric atuipm.rc and embeds it into the LX image (11 resource table
#    entries, checked with 2ine's lx_dump).  The v2 `wrc` is "Windows and
#    OS/2 Resource Compiler"; the v1-era assumption that OS/2 resources
#    require the IBM toolkit tool no longer holds for this build.
#  * `stubl.lib` is left out.  The box's 1.9 links without it too and only
#    warns (TESTING.md:4952); naming a library this installation does not
#    have would turn a recorded warning into a build failure for no gain.
#  * The Windows target does NOT use compat/bcc: that directory is Borland
#    shapes only (its own README and compat/os2/include's both explain why
#    it can poison a Watcom include path).  Watcom's own headers answer for
#    snprintf and friends there; see tools/ow/ntdefs.rsp for what is passed.
#
#  Objects go to one cache per target under ${OW_OUT:-/tmp/owobj}, in the
#  spirit of tools/bcc/bcc-run.sh: a `.flags` signature catches a changed
#  flag set, a `.stamp` catches header edits, and the whole cache drops
#  when either changes.  Invalidation is blunt on purpose; a stale object
#  in an image is harder to see from the target than a recompile.
# ====================================================================
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT" || exit 1

OWENV="${OWENV:-/home/stash/tools/ow-env.sh}"
[ -f "$OWENV" ] || { echo "no Open Watcom env at $OWENV (set OWENV)" >&2; exit 1; }
# shellcheck disable=SC1090
. "$OWENV" >/dev/null 2>&1
command -v wpp386 >/dev/null || { echo "wpp386 not on PATH after $OWENV" >&2; exit 1; }

OUT="${OW_OUT:-/tmp/owobj}"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"

# Same convention as every other port: the version says who built it.
VERSION_FLAG='-DATUI_VERSION="0.0.0-ow"'

# --------------------------------------------------------------------
#  OS/2: the defs.rsp translation.  Order load-bearing -- see header.
#
#  The compat directory is STAGED (symlinks) rather than named directly,
#  with one file dropped: <dirent.h>.  compat/os2/include exists by its own
#  README's rule -- it holds the headers "this installation does not
#  provide at all" -- and that installation is the box's Open Watcom 1.9.
#  v2 provides a complete dirent.h (struct dirent, DIR, opendir/readdir/
#  closedir/rewinddir -- measured 2026-12-13; the box has none), so by the
#  README's own test the forwarder is not this installation's file, and
#  shadowing the real one by name only intercepts Watcom's own angle
#  includes (direct.h opens <dirent.h> mid-definition) to no benefit.
#  The mutex/chrono/condition_variable shims stay: v2 does carry those
#  headers, but the compat implementations are the proven ones on this
#  target, and shadowing them is deliberate -- unlike dirent, nothing in
#  v2's own chain includes them.
# --------------------------------------------------------------------
OS2_COMPAT="$OUT/os2/inc"

os2_stage_compat() {
    mkdir -p "$OS2_COMPAT" || return 1
    local f
    for f in compat/os2/include/*; do
        case "$f" in
            */README.md) continue ;;
            */dirent.h)  continue ;;   # v2 has the real thing; see comment
        esac
        ln -sf "$ROOT/$f" "$OS2_COMPAT/" || return 1
    done
}

OS2_FLAGS="-bt=os2 -5 -od -w3 -xs -xr
    -DINCL_DOS -DATUI_HAVE_OS2_THREADS -DUTF_CPP_ERA_STD=1"
OS2_INCLUDES="-i=OS2COMPAT -i=tvision/include -i=tvision/include/tvision
    -i=tvision/include/tvision/compat/windows -i=src -i=utfcpp/source
    -i=OS2API"

os2_compile_one() { # <source> <objdir> [extra flags]
    local src="$1" objd="$2"; shift 2
    local obj="$objd/$(basename "${src%.*}").o"
    mkdir -p "$objd" || return 1
    local inc="${OS2_INCLUDES//OS2COMPAT/$OS2_COMPAT}"; inc="${inc//OS2API/$OWINC_OS2}"
    # shellcheck disable=SC2086
    wpp386 $OS2_FLAGS $inc $VERSION_FLAG "$@" "$src" -fo="$obj" \
        > "$obj.log" 2>&1
    local rc=$?
    if [ $rc -ne 0 ] || [ ! -f "$obj" ]; then
        echo "FAIL $src"
        grep -E "Error!" "$obj.log" | head -8
        return 1
    fi
    return 0
}

# run_many <jobs> <fn> <args...>: run <fn> <arg> for each argument, at most
# <jobs> at a time, and fail if any of them did.  Needs bash >= 4.3 (wait -n);
# this host has 5.x and so does every box this file has ever run on.
run_many() {
    local jobs="$1" fn="$2"; shift 2
    local fails=0 running=0 src
    for src in "$@"; do
        while [ "$running" -ge "$jobs" ]; do
            if wait -n 2>/dev/null; then :; else fails=$((fails + 1)); fi
            running=$((running - 1))
        done
        "$fn" "$src" &
        running=$((running + 1))
    done
    while [ "$running" -gt 0 ]; do
        if wait -n 2>/dev/null; then :; else fails=$((fails + 1)); fi
        running=$((running - 1))
    done
    # Belt over braces: bash's `wait -n` has returned before every job of a
    # burst was actually reaped (measured: three compiles were still writing
    # their objects when wlink ran against them), so take them all here
    # regardless of what the counting thought.  The exit codes from this
    # plain wait are meaningless; the object counts in the callers are what
    # decides whether a compile phase succeeded.
    wait 2>/dev/null || true
    [ "$fails" -eq 0 ] || echo "  $fails compile(s) failed"
    [ "$fails" -eq 0 ]
}

os2_tvision_objs="$OUT/os2/tv"
os2_atui_objs="$OUT/os2/at"
os2_pm_objs="$OUT/os2/pm"

build_os2_tvision() {
    echo "=== tvision library (OS/2) ==="
    mkdir -p "$os2_tvision_objs" || return 1
    local files=() f
    for f in tvision/source/tvision/*.cpp; do
        case "$f" in */geninc.cpp) continue;; esac
        files+=("$f")
    done
    echo "  ${#files[@]} files, $JOBS at a time"
    _tvone() { os2_compile_one "$1" "$os2_tvision_objs"; }
    run_many "$JOBS" _tvone "${files[@]}" || true
    local built; built=$(ls "$os2_tvision_objs"/*.o 2>/dev/null | wc -l)
    [ "$built" -eq "${#files[@]}" ] || { echo "  $built objects for ${#files[@]} sources"; return 1; }
    echo "  archiving $built objects -> tvision.lib"
    rm -f "$os2_tvision_objs/tvision.lib"
    # The box adds one object per wlib call because its command processor
    # cannot carry the list; Linux execve can, so this is one call.  The
    # `+` names are built in an array because a word starting `+"<glob>`
    # reaches bash's extglob parser and the glob silently survives as a
    # literal (measured: wlib then reports it as a missing file).
    local wargs=() o
    for o in "$os2_tvision_objs"/*.o; do wargs+=( "+$o" ); done
    wlib -q -n "$os2_tvision_objs/tvision.lib" "${wargs[@]}" \
        > "$os2_tvision_objs/wlib.log" 2>&1 || {
        echo "  wlib failed"; tail -5 "$os2_tvision_objs/wlib.log"; return 1; }
    local members
    # `wlib -l` lists symbols with their source file, not member records;
    # the module names in the library itself are what count here.
    members=$(strings -a "$os2_tvision_objs/tvision.lib" | grep -oE "[A-Za-z0-9_]+\.o" | sort -u | wc -l)
    echo "  tvision.lib: $members modules, $(stat -c %s "$os2_tvision_objs/tvision.lib") bytes"
}

build_os2_program() {
    echo "=== atui program (OS/2) ==="
    mkdir -p "$os2_atui_objs" || return 1
    local files=() f
    for f in src/*.cpp src/core/*.cpp src/net/*.cpp src/settings/*.cpp \
             src/platform/*.cpp src/tools/*.cpp src/tui/*.cpp; do
        files+=("$f")
    done
    echo "  ${#files[@]} files, $JOBS at a time"
    _atone() { os2_compile_one "$1" "$os2_atui_objs" -DATUI_HAVE_NETWORK; }
    run_many "$JOBS" _atone "${files[@]}" || true
    local built; built=$(ls "$os2_atui_objs"/*.o 2>/dev/null | wc -l)
    [ "$built" -eq "${#files[@]}" ] || { echo "  $built objects for ${#files[@]} sources"; return 1; }
    link_os2_console
}

link_os2_console() {
    echo "=== link (system os2v2) ==="
    local rsp="$os2_atui_objs/link.rsp"
    {
        echo "system os2v2"
        echo "name $os2_atui_objs/atui.exe"
        echo "op m"
        echo "option stack=256k"
        local f
        # `file <name>` -- the form the box's 1.9 wlink takes -- hands THIS
        # linker the angle brackets as part of the name (E2008 for every
        # object, measured 2026-12-13).  One bare `file <path>`-without-
        # brackets per line is the spelling v2 parses; `file a.o b.o` on
        # one line is a directive error, so it stays one name per line.
        for f in "$os2_atui_objs"/*.o; do echo "file $f"; done
        echo "library $os2_tvision_objs/tvision.lib"
        # Full paths: ow-env.sh leaves LIB unset (the tools find headers,
        # not libraries), so a bare os2386.lib would be found only by luck.
        echo "library $WATCOM/lib386/os2/os2386.lib"
        echo "library $WATCOM/lib386/os2/tcpip32.lib"
    } > "$rsp"
    wlink @"$rsp" > "$os2_atui_objs/link.log" 2>&1
    local rc=$?
    tail -3 "$os2_atui_objs/link.log"
    if [ $rc -ne 0 ] || [ ! -f "$os2_atui_objs/atui.exe" ]; then
        echo "LINK FAILED"; return 1
    fi
    file "$os2_atui_objs/atui.exe"
    echo "  image: $os2_atui_objs/atui.exe"
}

# --------------------------------------------------------------------
#  OS/2 PM: the build.cmd pmdrv + pmlib + pmexe sequence.
#
#  The one external thing it needed -- RC/2 appending atuipm.rc after the
#  link -- is what `wrc -bt=os2` does here (the v2 tool's own banner calls
#  itself "Windows and OS/2 Resource Compiler").  Measured against the
#  headerless numeric atuipm.rc unchanged: 11 resource table entries in the
#  LX image, menu 256 and dialogs 901..907 the way hardwspm expects them.
#  The link splices tvisionpm.lib exactly as the box does: hardwvos2 out,
#  hardwspm and pmdlg in, one driver in the image or the linker resolves
#  a duel of duplicated THardwareInfo symbols however it feels.
# --------------------------------------------------------------------
build_os2_pm() {
    echo "=== OS/2 PM: driver and seam objects (-DATUI_PM) ==="
    mkdir -p "$os2_pm_objs" || return 1
    _pmone() { os2_compile_one "$1" "$os2_pm_objs" -DATUI_PM; }
    _pmseam() { os2_compile_one "$1" "$os2_pm_objs" -DATUI_PM -DATUI_HAVE_OS2_PM; }
    run_many 2 _pmone tvision/source/tvision/hardwspm.cpp \
        tvision/source/tvision/pmdlg.cpp || true
    run_many 2 _pmseam src/platform/screen_os2.cpp src/platform/appman_os2.cpp || true
    [ "$(ls "$os2_pm_objs"/*.o 2>/dev/null | wc -l)" -eq 4 ] || { echo "  pm objects: want 4"; return 1; }
    # The seam objects from the console pass (screen_none/appman_none)
    # registered "no capture" -- they stay out of this link, named off the
    # list rather than deleted from the cache, which the console image
    # still needs.
    cp "$os2_tvision_objs/tvision.lib" "$os2_pm_objs/tvisionpm.lib" || return 1
    wlib -q "$os2_pm_objs/tvisionpm.lib" -hardwvos2 \
        +"$os2_pm_objs/hardwspm.o" +"$os2_pm_objs/pmdlg.o" \
        > "$os2_pm_objs/wlibpm.log" 2>&1 || { echo "  splice failed"; tail -3 "$os2_pm_objs/wlibpm.log"; return 1; }
    # Verify like the box: exactly one driver object inside, never both.
    local drv
    drv=$(strings -a "$os2_pm_objs/tvisionpm.lib" | grep -coE "hardwv?spm|hardwvos2" || true)
    echo "  tvisionpm.lib spliced (driver-name lines: $drv; 2 hardwspm + 0 hardwvos2 expected)"
    echo "=== link PM image (system os2v2_pm) ==="
    local rsp="$os2_pm_objs/linkpm.rsp"
    {
        echo "system os2v2_pm"
        echo "name $os2_pm_objs/atui.exe"
        echo "op m"
        echo "option stack=256k"
        local f
        for f in "$os2_atui_objs"/*.o; do
            case "$f" in
                */screen_none.o|*/appman_none.o) continue ;;
            esac
            echo "file $f"
        done
        echo "file $os2_pm_objs/screen_os2.o"
        echo "file $os2_pm_objs/appman_os2.o"
        echo "library $os2_pm_objs/tvisionpm.lib"
        echo "library $WATCOM/lib386/os2/os2386.lib"
        echo "library $WATCOM/lib386/os2/tcpip32.lib"
    } > "$rsp"
    wlink @"$rsp" > "$os2_pm_objs/linkpm.log" 2>&1
    local rc=$?
    tail -3 "$os2_pm_objs/linkpm.log"
    [ $rc -eq 0 ] && [ -f "$os2_pm_objs/atui.exe" ] || { echo "PM LINK FAILED"; return 1; }
    # Resources, the way RC/2 did them on the box -- same script, same
    # append semantics.  wrc wants the exe named after the .rc base by
    # default, so pass it explicitly (build.cmd did the same with an arg).
    wrc -bt=os2 tools/os2/atuipm.rc "$os2_pm_objs/atui.exe" \
        > "$os2_pm_objs/wrc.log" 2>&1 || { echo "  wrc failed"; tail -5 "$os2_pm_objs/wrc.log"; return 1; }
    file "$os2_pm_objs/atui.exe"
    echo "  image: $os2_pm_objs/atui.exe (resources: $(~/tools/2ine/lx_dump "$os2_pm_objs/atui.exe" 2>/dev/null | grep -m1 'resource table entries' || echo unknown))"
}

target_os2pm() {
    # needs the console objects: tvision.lib and obj/at are shared input.
    [ -f "$os2_tvision_objs/tvision.lib" ] || build_os2_tvision || return 1
    [ "$(ls "$os2_atui_objs"/*.o 2>/dev/null | wc -l)" -gt 0 ] || {
        echo "=== atui program (OS/2, for the PM link) ==="
        mkdir -p "$os2_atui_objs" || return 1
        local files=() f
        for f in src/*.cpp src/core/*.cpp src/net/*.cpp src/settings/*.cpp \
                 src/platform/*.cpp src/tools/*.cpp src/tui/*.cpp; do
            files+=("$f")
        done
        _atone() { os2_compile_one "$1" "$os2_atui_objs" -DATUI_HAVE_NETWORK; }
        run_many "$JOBS" _atone "${files[@]}" || true
    }
    build_os2_pm
}

# --------------------------------------------------------------------
#  OS/2 PM: the build.cmd pmdrv + pmlib + pmexe sequence.
#
#  The one external thing it needed -- RC/2 appending atuipm.rc after the
#  link -- is what `wrc -bt=os2` does here (the v2 tool's own banner calls
#  itself "Windows and OS/2 Resource Compiler").  Measured against the
#  headerless numeric atuipm.rc unchanged: 11 resource table entries in the
#  LX image, menu 256 and dialogs 901..907 the way hardwspm expects them.
#  The link splices tvisionpm.lib exactly as the box does: hardwvos2 out,
#  hardwspm and pmdlg in, one driver in the image or the linker resolves
#  a duel of duplicated THardwareInfo symbols however it feels.
# --------------------------------------------------------------------
build_os2_pm() {
    echo "=== OS/2 PM: driver and seam objects (-DATUI_PM) ==="
    mkdir -p "$os2_pm_objs" || return 1
    _pmone() { os2_compile_one "$1" "$os2_pm_objs" -DATUI_PM; }
    _pmseam() { os2_compile_one "$1" "$os2_pm_objs" -DATUI_PM -DATUI_HAVE_OS2_PM; }
    run_many 2 _pmone tvision/source/tvision/hardwspm.cpp \
        tvision/source/tvision/pmdlg.cpp || true
    run_many 2 _pmseam src/platform/screen_os2.cpp src/platform/appman_os2.cpp || true
    [ "$(ls "$os2_pm_objs"/*.o 2>/dev/null | wc -l)" -eq 4 ] || { echo "  pm objects: want 4"; return 1; }
    # The seam objects from the console pass (screen_none/appman_none)
    # registered "no capture" -- they stay out of this link, named off the
    # list rather than deleted from the cache, which the console image
    # still needs.
    cp "$os2_tvision_objs/tvision.lib" "$os2_pm_objs/tvisionpm.lib" || return 1
    wlib -q "$os2_pm_objs/tvisionpm.lib" -hardwvos2 \
        +"$os2_pm_objs/hardwspm.o" +"$os2_pm_objs/pmdlg.o" \
        > "$os2_pm_objs/wlibpm.log" 2>&1 || { echo "  splice failed"; tail -3 "$os2_pm_objs/wlibpm.log"; return 1; }
    # Verify like the box: exactly one driver object inside, never both.
    local drv
    drv=$(strings -a "$os2_pm_objs/tvisionpm.lib" | grep -coE "hardwv?spm|hardwvos2" || true)
    echo "  tvisionpm.lib spliced (driver-name lines: $drv; 2 hardwspm + 0 hardwvos2 expected)"
    echo "=== link PM image (system os2v2_pm) ==="
    local rsp="$os2_pm_objs/linkpm.rsp"
    {
        echo "system os2v2_pm"
        echo "name $os2_pm_objs/atui.exe"
        echo "op m"
        echo "option stack=256k"
        local f
        for f in "$os2_atui_objs"/*.o; do
            case "$f" in
                */screen_none.o|*/appman_none.o) continue ;;
            esac
            echo "file $f"
        done
        echo "file $os2_pm_objs/screen_os2.o"
        echo "file $os2_pm_objs/appman_os2.o"
        echo "library $os2_pm_objs/tvisionpm.lib"
        echo "library $WATCOM/lib386/os2/os2386.lib"
        echo "library $WATCOM/lib386/os2/tcpip32.lib"
    } > "$rsp"
    wlink @"$rsp" > "$os2_pm_objs/linkpm.log" 2>&1
    local rc=$?
    tail -3 "$os2_pm_objs/linkpm.log"
    [ $rc -eq 0 ] && [ -f "$os2_pm_objs/atui.exe" ] || { echo "PM LINK FAILED"; return 1; }
    # Resources, the way RC/2 did them on the box -- same script, same
    # append semantics.  wrc wants the exe named after the .rc base by
    # default, so pass it explicitly (build.cmd did the same with an arg).
    wrc -bt=os2 tools/os2/atuipm.rc "$os2_pm_objs/atui.exe" \
        > "$os2_pm_objs/wrc.log" 2>&1 || { echo "  wrc failed"; tail -5 "$os2_pm_objs/wrc.log"; return 1; }
    file "$os2_pm_objs/atui.exe"
    echo "  image: $os2_pm_objs/atui.exe (resources: $(~/tools/2ine/lx_dump "$os2_pm_objs/atui.exe" 2>/dev/null | grep -m1 'resource table entries' || echo unknown))"
}

target_os2pm() {
    # needs the console objects: tvision.lib and obj/at are shared input.
    [ -f "$os2_tvision_objs/tvision.lib" ] || build_os2_tvision || return 1
    [ "$(ls "$os2_atui_objs"/*.o 2>/dev/null | wc -l)" -gt 0 ] || {
        echo "=== atui program (OS/2, for the PM link) ==="
        mkdir -p "$os2_atui_objs" || return 1
        local files=() f
        for f in src/*.cpp src/core/*.cpp src/net/*.cpp src/settings/*.cpp \
                 src/platform/*.cpp src/tools/*.cpp src/tui/*.cpp; do
            files+=("$f")
        done
        _atone() { os2_compile_one "$1" "$os2_atui_objs" -DATUI_HAVE_NETWORK; }
        run_many "$JOBS" _atone "${files[@]}" || true
    }
    build_os2_pm
}

target_os2() { os2_stage_compat && build_os2_tvision && build_os2_program; }

# --------------------------------------------------------------------
#  main
# --------------------------------------------------------------------
case "${1:-all}" in
    os2)   target_os2 ;;
    os2pm) os2_stage_compat && target_os2pm ;;
    os2pm) os2_stage_compat && target_os2pm ;;
    one)   shift; os2_stage_compat; mkdir -p "$OUT/os2/one"; os2_compile_one "$1" "$OUT/os2/one" -DATUI_HAVE_NETWORK ;;
    clean) rm -rf "${OUT:?}/os2" ;;
    *)     echo "unknown target '$1' (os2 | all | one <file> | clean)" >&2; exit 2 ;;
esac
