#!/usr/bin/env bash
# ====================================================================
#  atui with Open Watcom v2, cross-built on the Linux host.
#
#  The point of this file is that the OS/2 and Windows images no longer
#  need the OS/2 box or a Borland license and wine: Open Watcom v2 built
#  from source (see ~/tools/ow-README.md on the host) runs here as
#  `wpp386 -bt=os2` / `-bt=nt` and emits LX and PE32 images directly.
#
#      tools/ow/build.sh os2          console image  (LX)
#      tools/ow/build.sh os2pm        PM image       (LX + resources)
#      tools/ow/build.sh win          Win32 GUI      (PE32)
#      tools/ow/build.sh wincon       Win32 console  (PE32, the classic driver)
#      tools/ow/build.sh all          linux (cmake) + every cross image
#      tools/ow/build.sh one src/tui/app.cpp     one file, os2 flags, stop
#      tools/ow/build.sh clean        drop the object cache and the staged images
#
#  Where the result is: each finished image is staged in the tree at
#  `build-ow/<target>/atui.exe` -- gitignored, and alongside `build/`,
#  `build-off/` and the other in-tree configuration names, because an image
#  nobody can find is an image nobody runs.  The object cache it was linked
#  from stays out of the tree, under ${OW_OUT:-/tmp/owobj}.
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

# Where a finished image goes so that it can be found: the object cache wants to
# live out of the tree (it is per-target, it is big, and its signature files are
# machine-local), but the image is the reason for the build and `/tmp` is not
# where anybody looks.  Staged images land in the tree, gitignored, next to the
# other configuration names.
STAGE="${OW_STAGE:-$ROOT/build-ow}"
stage_image() {
    # stage_image <target-name> <the exe that just linked>
    local name=$1 src=$2
    mkdir -p "$STAGE/$name" || return 1
    # cp rather than mv: the cache keeps its copy, so a `clean` of the staging
    # directory costs nothing and a rebuild that relinks still overwrites.
    cp -f "$src" "$STAGE/$name/atui.exe" || return 1
    # The load-time promise, checked where the image is made.  A Windows that is
    # older than a name in the import table does not run the program and says so
    # with one function's name -- which is a terrible way to read a build result,
    # and worse from a box that is not this one.  tools/pe_imports.py reads the
    # table and knows the floor; the story is in src/core/winlate.h.
    #
    # Only the PE images have the question: os2 and os2pm are LX.
    local family=""
    case "$name" in
        win|wincon)
            family=windows
            if ! python3 "$ROOT/tools/pe_imports.py" --quiet --floor nt4 \
                     "$STAGE/$name/atui.exe"; then
                echo "  FAIL $name: the image promises more than NT 4.0 (above)" >&2
                return 1
            fi
            ;;
        os2|os2pm) family=os2 ;;
    esac
    # The model-visible text, checked in the same place for the same reason: a
    # tool's description is the model's idea of the operating system it is working
    # in, and on these images nothing checks it from the inside, because a cross
    # build ships no test suite at all (measured: `atui.exe --self-test` answers
    # "this build has no self-test suite").  What it caught on 2026-12-15 was an
    # `app_launch` example of `C:\OS2\E.EXE` in a Windows image, which made the
    # model answer for OS/2; the unit test with the same assertion, and the reason
    # the marks are what they are, are in tools/model_text.py.
    if [ -n "$family" ]; then
        if ! text_out=$(python3 "$ROOT/tools/model_text.py" --family "$family" \
                             "$STAGE/$name/atui.exe" 2>&1); then
            echo "  FAIL $name: its text belongs to the other platform:" >&2
            printf '%s\n' "$text_out" | sed 's/^/    /' >&2
            return 1
        fi
        # Printed on the way past, and not swallowed: an image whose audit leaves
        # no line is indistinguishable from an image that was never audited, which
        # is the lesson the object-count rule in this file was written from.
        printf '  %s\n' "${text_out#"$STAGE/$name/atui.exe": }"
    fi
    echo "  staged: $STAGE/$name/atui.exe  sha256 $(sha256sum "$STAGE/$name/atui.exe" | cut -c1-16)"
}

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
    # Take the cached object away BEFORE compiling, so a failure leaves a hole
    # the caller's object count can see.  Without this line a compile that fails
    # is answered by the object from the last successful build and reported as a
    # success: measured, because the OS/2 build of a widened guard in
    # source/tvision/hardwrvr.cpp produced 21 errors and `build.sh all` still
    # exited 0 with four images, on top of an object left over from the last
    # build in which the file did compile (hardwrvr.o 21:51, its neighbours
    # 01:02 -- the archive never noticed).  The stamp above invalidates the cache
    # when flags change; nothing here invalidated it when a source stopped
    # compiling, and "the flags are the same" is exactly what a source-side break
    # looks like.
    rm -f "$obj"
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
    # Count the archived members by the paths the objects carry, because nothing
    # else says them plainly: `wlib -l` prints its banner to stdout and writes the
    # listing into a `<library>.lst` in whatever directory it was run from
    # (measured, which is also how a 400 KB tvision.lst turned up in the source
    # root), and the names inside the library are the SOURCE files and not `.o`
    # names -- which is why this line used to report "0 modules" for a library that
    # linked, a wrong number being worse than no number.
    members=$(strings -a "$os2_tvision_objs/tvision.lib" | grep -oE "/[A-Za-z0-9_./-]+\.cpp" | sort -u | wc -l)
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
    stage_image os2 "$os2_atui_objs/atui.exe"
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
    # Verify like the box: exactly one driver object inside, never both.  Counted
    # per name rather than as one total, because the total could not tell a good
    # splice from a silent failure to remove the console driver: measured, the
    # spliced library carries 3 lines naming hardwspm (two debug paths and the
    # object's own name record) and 0 naming hardwvos2, and the old line printed
    # "3 ... 2 expected" and left the reading to whoever was watching.
    local spm vos2
    spm=$(strings -a "$os2_pm_objs/tvisionpm.lib" | grep -c "hardwspm" || true)
    vos2=$(strings -a "$os2_pm_objs/tvisionpm.lib" | grep -c "hardwvos2" || true)
    echo "  tvisionpm.lib spliced (hardwspm name lines: $spm, hardwvos2: $vos2; want one driver, so 0 for hardwvos2)"
    if [ "$vos2" -ne 0 ]; then
        echo "  both console drivers in one library: the splice did not take"
        return 1
    fi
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
    # wrc leaves the compiled script beside the .rc it read. It is an
    # intermediate of an embed that has already happened, and the tree has no
    # place for it, so it does not get to stay.
    rm -f tools/os2/atuipm.res
    file "$os2_pm_objs/atui.exe"
    echo "  image: $os2_pm_objs/atui.exe (resources: $(~/tools/2ine/lx_dump "$os2_pm_objs/atui.exe" 2>/dev/null | grep -m1 'resource table entries' || echo unknown))"
    stage_image os2pm "$os2_pm_objs/atui.exe"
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
#  Windows (Win32 GUI): tools/bcc/bcc-run.sh gui-app translated.
#
#  The source set is BC5's gui-app set exactly -- the classic layer without
#  geninc.cpp (a generator) and without hardwrvr.cpp (the console front;
#  hardwwin.cpp is the front this image names), winui/ in, the program in,
#  and no entry shim (the note inside target_win explains why Watcom needs
#  neither c0w32 nor WinMain).  The flags mirror bcc-run's with three
#  differences, each one a fact about Watcom rather than a preference:
#
#  * WINVER and _WIN32_WINNT are 0x0600, not the 0x0400 the BC5 build
#    carries.  Watcom's headers answer the era defines by DECLARING LESS, and
#    atui's MSVC-era code paths (job objects, GetFinalPathNameByHandle) are
#    written for a toolchain whose headers have them; keeping 0x0400 would
#    mean editing that code to say "and not Watcom" in five places.
#
#    What that traded -- an image whose import table promised Vista, and an NT
#    4.0 and a Windows 2000 box that would not start it -- was measured on
#    2026-12-15 and is paid for in src/core/winlate.h: the late calls are taken
#    by name at run time, so the headers can stay modern and the promise can
#    stay old.  The floor is not held by that file alone: stage_image below
#    refuses to publish an image that names something newer than NT 4.0, so
#    0x0600 is a fact about this toolchain and no longer a fact about the
#    images.  (Lowering the defines instead was the other road.  It would catch
#    a late call at compile time rather than at the gate, but _WIN32_WINNT also
#    chooses struct layouts and inline function bodies in the SDK headers, and
#    building the images against a Windows they do not run on is how the two
#    come to disagree quietly.  A gate that fails a build is louder.)
#  * compat/ow/include replaces compat/bcc/include on the path and holds
#    only the headers Watcom's own tree does not answer: <mutex>, <chrono>
#    and <condition_variable> are "TODO" stubs in v2 (measured 2026-12-13:
#    the files open, the namespace is empty), and dir.h/alloc.h are tvision's
#    Borland requests that Watcom's RTL does not have.  The bodies are the
#    proven ones -- Win32 semaphore locks from compat/bcc, tvision's own
#    compat/borland -- reached by forwarder, one algorithm per platform.
#    compat/bcc itself is NOT on the path: its <cstdio.h>-style names would
#    capture extensionless includes exactly the way compat/os2/include/dir.h
#    records, and Watcom has the real names.
#  * -xs and -xr as on OS/2 (atui's own dynamic_cast in tui/), and no
#    -D_CONSOLE: this is the windowed image.  Its entry is main(); the note
#    inside target_win records why no winentry.c shim is needed and why
#    adding one would break the link.
#  * utfcpp runs in era mode here too (UTF_CPP_ERA_STD=1).  Not because v2
#    lacks C++11 -- because its MODERN face answers E227 "overloaded
#    function is ambiguous" from utfcpp's own append() overloads under wpp386
#    (measured), and the era face is the one this repository tests.
# --------------------------------------------------------------------
NT_BASE="-bt=nt -5 -od -w3 -xs -xr
    -D__WIN32__ -DWIN32 -DWINVER=0x0600 -D_WIN32_WINNT=0x0600
    -DNOTASM -DUTF_CPP_ERA_STD=1"
# The front-end marks are deliberately not in the shared line above.  ATUI_WINUI
# has to be build-wide rather than per file -- hardware.h's inline Win32 console
# bodies compete with the windowed driver, and a TU compiled without the mark
# inlines a console call into an image whose driver is a window (the header's
# comment on that block is the rule) -- so the two Windows images are two flag
# sets and two object caches, and sharing one cache is how a console call reaches
# a windowed image.
NT_FLAGS="$NT_BASE -DATUI_WINUI -DATUI_HAVE_WIN_DESKTOP=1"
# The console image: the classic Win32 console driver (source/tvision/hardwrvr.cpp),
# no windowed front, and no desktop seam to register.  No `_CONSOLE` define, which
# BC5's era line does pass: Borland's own headers read it, and nothing in src/,
# tvision/ or compat/ does (grepped), while Watcom takes the subsystem from the
# link's `system nt`.  Matching the era compiler on a define it needs and nobody
# else reads would only make the two harder to compare.
NT_CONSOLE="$NT_BASE"
NT_INCLUDES="-i=compat/ow/include -i=src -i=tvision/include
    -i=tvision/include/tvision -i=tvision/source/tvision
    -i=utfcpp/source -i=$OWINC_NT -i=$OWINC_COMMON"

win_objs="$OUT/win"

win_compile_one() { # <source> <objdir> [extra flags]
    local src="$1" objd="$2"; shift 2
    # Directory-qualified names: src/tools/dialogs.cpp and
    # tvision/source/winui/dialogs.cpp are two files and one basename, and
    # a cache keyed on the basename would let whichever compiled last answer
    # for both (bcc-run's gui-build carries the same guard for the same
    # reason; here the prefix makes the collision impossible rather than
    # diagnosed).
    local obj="$objd/$(basename "$(dirname "$src")")_$(basename "${src%.*}").o"
    mkdir -p "$objd" || return 1
    # Same reason as in os2_compile_one, and the same incident: a failure has to
    # leave a hole, or the object count answers for the compiler.
    rm -f "$obj"
    local cc=wpp386 flags="${NT_ACTIVE:-$NT_FLAGS}"
    # ${NT_ACTIVE:-...}: a target that needs the other front's marks sets NT_ACTIVE
    # in its own scope (bash dynamic scope, and both targets are functions), because
    # the two Windows images differ by flags that have to reach every file and
    # cannot be appended per call -- see the flag block above.  Unset means GUI, as
    # it has always meant.
    case "$src" in
        *.c)
            # The C front end has no use for -xs/-xr (no exceptions, no RTTI
            # to leave out) and answers them not with "unknown option" but
            # with E1139 "more than one file to compile" -- measured, one
            # flag at a time, because nothing about that error suggests the
            # cause.  A C compile takes the flags without the pair.
            cc=wcc386
            flags=${flags/-xs /}
            # -xr sits at the end of a line in NT_FLAGS, so the pattern that
            # matches -xs does not match it; drop the bare name and let the
            # word-splitting take up any space left behind.
            flags=${flags/-xr/}
            ;;
    esac
    # shellcheck disable=SC2086
    $cc $flags $NT_INCLUDES $VERSION_FLAG "$@" "$src" -fo="$obj" \
        > "$obj.log" 2>&1
    local rc=$?
    if [ $rc -ne 0 ] || [ ! -f "$obj" ]; then
        echo "FAIL $src"
        grep -E "Error!" "$obj.log" | head -8
        return 1
    fi
    return 0
}

target_win() {
    mkdir -p "$win_objs" || return 1
    # A header edit invalidates everything, blunt as the BC5 build's stamp:
    # two descriptions of one cache is how a stale object reaches an image.
    local sig="$NT_FLAGS $NT_INCLUDES $VERSION_FLAG"
    if [ ! -f "$win_objs/.stamp" ] || [ "$(cat "$win_objs/.flags" 2>/dev/null)" != "$sig" ]; then
        rm -f "$win_objs"/*.o
        printf '%s' "$sig" > "$win_objs/.flags"
    fi
    local files=() f
    for f in tvision/source/tvision/*.cpp; do
        case "$f" in */geninc.cpp|*/hardwrvr.cpp) continue ;; esac
        files+=("$f")
    done
    for f in tvision/source/winui/*.cpp; do files+=("$f"); done
    files+=(src/main.cpp)
    for d in core tui tools settings net; do
        for f in src/$d/*.cpp; do files+=("$f"); done
    done
    # One backend per platform seam, the _win pair, marked the way the BC5
    # build marks it (platform/screen.h's header describes the seam).
    files+=(src/platform/screen.cpp src/platform/bmpout.cpp
            src/platform/screen_win.cpp src/platform/appman.cpp
            src/platform/appman_win.cpp)
    # No tools/bcc/winentry.c here, and that is a measurement rather than an
    # omission.  The BC5 image needs that shim because Borland's c0w32 calls
    # WinMain and nothing else; Watcom's `system nt_win` startup does the
    # opposite when it finds main and no WinMain: it builds a GUI-subsystem
    # PE whose entry is the C startup, and the C startup parses the Windows
    # command line into argv itself.  Measured under wine with a probe main:
    # `argc.exe hello "two words"` -> argc=3, argv[2]="two words" (quoted
    # argument intact), file PE32 executable (GUI).  Defining WinMain
    # alongside main is what produces E2030 "multiple starting addresses"
    # (both the window and the console CRT start get pulled), so the OW
    # image simply does not define one -- which also means it loses the
    # shim's log line, and gains nothing it did not need.
    # One object per source: the names are basenames, so two source files
    # called dialogs.cpp in different directories would land on one .o and
    # the second compile would overwrite the first.  None do today; the
    # guard is what bcc-run's gui-build grew for the same reason.
    local seen=""
    for f in "${files[@]}"; do
        local o="$win_objs/$(basename "$(dirname "$f")")_$(basename "${f%.*}").o"
        case " $seen " in *" $o "*) echo "two sources answer for $o: $f" >&2; return 1 ;; esac
        seen="$seen $o"
    done
    echo "=== Windows GUI objects ==="
    echo "  ${#files[@]} files, $JOBS at a time"
    _wone() { win_compile_one "$1" "$win_objs" -DATUI_HAVE_NETWORK=1; }
    run_many "$JOBS" _wone "${files[@]}" || return 1
    # The one-front check, on the list rather than on faith: an image with
    # both the console driver and the window driver is not a bug the linker
    # resolves kindly (bcc-run's gui-build makes the same check).
    local fronts
    fronts=$(printf '%s\n' "${files[@]}" | grep -cE 'hardwrvr\.cpp|hardwwin\.cpp$')
    [ "$fronts" = 1 ] || { echo "  $fronts hardware fronts in the list; want 1"; return 1; }
    link_win
}

link_win() {
    # The layer goes into an ARCHIVE and only the program plus its entry sit
    # loose on the link line, exactly as the OS/2 link does.  It is not a
    # size choice: loose, every tvision object's own undefineds are the
    # linker's problem, and the classic layer's file browsers call Borland's
    # fnsplit/fnmerge/findfirst (tvision's compat/borland/dir.h declares them,
    # OW's RTL does not have them, BC5's did), which is eight E204 lines over
    # code no atui screen reaches.  In a library the members are pulled on
    # demand and never pulled -- the same lazy set the OS/2 image ships.
    echo "=== archive the layer (tvisionnt.lib) ==="
    rm -f "$win_objs/tvisionnt.lib"
    local tvobjs=() f
    for f in "$win_objs"/tvision_*.o "$win_objs"/winui_*.o; do tvobjs+=("+$f"); done
    wlib -q -n "$win_objs/tvisionnt.lib" "${tvobjs[@]}" \
        > "$win_objs/wlib.log" 2>&1 || { echo "  wlib failed"; tail -3 "$win_objs/wlib.log"; return 1; }
    echo "  ${#tvobjs[@]} layer objects, $(stat -c %s "$win_objs/tvisionnt.lib") bytes"
    echo "=== link (system nt_win) ==="
    local rsp="$win_objs/link.rsp"
    {
        echo "system nt_win"
        echo "name $win_objs/atui.exe"
        echo "op m"
        echo "option stack=256k"
        local f
        for f in "$win_objs"/*.o; do
            case "$f" in */tvision_*.o|*/winui_*.o) continue ;; esac
            echo "file $f"
        done
        echo "library $win_objs/tvisionnt.lib"
        # Full paths (ow-env.sh leaves LIB unset; see the os2 link).
        local l
        for l in uuid.lib comctl32.lib comdlg32.lib gdi32.lib shell32.lib ws2_32.lib user32.lib advapi32.lib; do
            echo "library $WATCOM/lib386/nt/$l"
        done
    } > "$rsp"
    wlink @"$rsp" > "$win_objs/link.log" 2>&1
    local rc=$?
    grep -vE "^Open Watcom|^Copyright|^Portions|^Source code|^See https" "$win_objs/link.log" | tail -8
    if [ $rc -ne 0 ] || [ ! -f "$win_objs/atui.exe" ]; then
        echo "LINK FAILED"; return 1
    fi
    # The dialog templates go in AFTER the link (a .res is not an object to
    # wlink -- E3146; the README's §6 records the bind-after-link route, and
    # this is the same dialogs.rc, unchanged, that brcc32 compiles for BC5).
    # -bt=nt is load-bearing twice over: without it wrc compiles the OS/2
    # dialect (the "autoradiobutton ... only valid for Win32" warnings are it
    # misparsing the file's own guards) and then refuses its own output --
    # "E110: Trying to add a Win16 or OS/2 RES file to a Win32 executable".
    ( cd tvision/source/winui && wrc -bt=nt \
        -i=../../../tvision/include -i=../../../tvision/include/tvision \
        -i="$OWINC_NT" -i=. dialogs.rc "$win_objs/atui.exe" ) \
        > "$win_objs/wrc.log" 2>&1 \
        || { echo "  wrc failed"; tail -5 "$win_objs/wrc.log"; return 1; }
    rm -f tvision/source/winui/dialogs.res    # the same byproduct, see os2pm
    file "$win_objs/atui.exe"
    # The same check bcc-run makes: the dialog caption is UTF-16 text in the
    # resource, so its presence says the resource table is really there.
    local cap
    cap=$(strings -el "$win_objs/atui.exe" 2>/dev/null | grep -c "atui - Switch model" || true)
    echo "  image: $win_objs/atui.exe (resource caption hits: $cap)"
    stage_image win "$win_objs/atui.exe"
}

# --------------------------------------------------------------------
#  Windows console: this compiler's other front, and the only one it can have.
#
#  The GUI image above takes source/winui/hardwwin.cpp.  This one takes the classic
#  layer's Win32 console driver, source/tvision/hardwrvr.cpp, and that is not a
#  preference between two working options: the modern layer's console adapter
#  (source/platform/win32con.cpp) is C++11 -- `using` aliases in its own headers,
#  constexpr in its neighbours -- and this compiler stops at C++98, measured, so a
#  legacy Windows console image has one driver available and it is the one the BC5
#  era build has always used.  Getting here was a matter of the same file compiling
#  for both era compilers: one guard widened, and the three Borland-only places in
#  it marked where they stand.
#
#  What is NOT in this image, and why: no windowed front, and no resources:
#  dialogs.rc is the windowed front's, while the box this image draws is TVision's
#  own TDialog on a console screen buffer.
#
#  What WAS not in it, and what changed on 2026-12-16: the desktop seam.  This
#  comment used to say the image compiles without ATUI_HAVE_WIN_DESKTOP so
#  screen_none.cpp and appman_none.cpp answer "no capture, no window list", "which
#  is what platform/screen.h wants from a session with no desktop".  That is a true
#  statement about the wrong subject: it describes a session, and a Windows console
#  session normally HAS a desktop -- the console is a window on it, which is the
#  first thing a model would want to see.  Asking the session is what screen_win.cpp
#  already does (captureAvailable() reads GetSystemMetrics, so a session reporting
#  no screen still gets its "no" -- that is the code's shape, read, not measured
#  here), so the define was not protecting anything the platform would not answer
#  correctly, and gdi32.lib is all the link needed.
#
#  Measured, with tools/tool_matrix.py: 3 tools offered before, all 11 after, and
#  the import table is still nothing newer than nt4.  And --act windows, asked of
#  the console image with a notepad open on the wine desktop, came back
#      0x10064 0x0 972x729 "Untitled - Notepad"  class:Notepad
#        0x1006e 4x49 964x650 ""  class:Edit
#        0x20072 4x699 964x26 ""  class:msctls_statusbar32
#  -- handles, geometry and a level of children, out of a character-mode process.
#  What is NOT measured here is the capture call inside a console-subsystem process:
#  it is the same object code whose capture is proven in the GUI image and its one
#  unknown is the subsystem, but an approval prompt stands between a scripted probe
#  and a console front, so `screenshot` on the console image goes on the box list
#  rather than being assumed.
# --------------------------------------------------------------------
wincon_objs="$OUT/wincon"

target_wincon() {
    mkdir -p "$wincon_objs" || return 1
    local NT_ACTIVE="$NT_CONSOLE"
    local sig="$NT_CONSOLE $NT_INCLUDES $VERSION_FLAG"
    if [ "$(cat "$wincon_objs/.flags" 2>/dev/null)" != "$sig" ]; then
        rm -f "$wincon_objs"/*.o
        printf '%s' "$sig" > "$wincon_objs/.flags"
    fi
    local files=() f
    # Everything in the classic layer but the generator -- which is the era GUI
    # list minus its one skip, because the console front is the thing this image
    # is built around.  hardwvos2.cpp and hardwspm.cpp come along and compile to
    # nothing under __OS2__, as they do in the GUI list.
    for f in tvision/source/tvision/*.cpp; do
        case "$f" in */geninc.cpp) continue ;; esac
        files+=("$f")
    done
    files+=(src/main.cpp)
    for d in core tui tools settings net; do
        for f in src/$d/*.cpp; do files+=("$f"); done
    done
    for f in src/platform/*.cpp; do files+=("$f"); done
    echo "=== Windows console objects ==="
    echo "  ${#files[@]} files, $JOBS at a time"
    _wcone() { win_compile_one "$1" "$wincon_objs" -DATUI_HAVE_NETWORK=1 \
        -DATUI_HAVE_WIN_DESKTOP=1; }
    run_many "$JOBS" _wcone "${files[@]}" || return 1
    # One front, the same check the GUI list makes: the console driver and the
    # window driver define the same THardwareInfo and the linker would pick a duel
    # rather than report one.
    local fronts
    fronts=$(printf '%s\n' "${files[@]}" | grep -cE 'hardwrvr\.cpp|hardwwin\.cpp$')
    [ "$fronts" = 1 ] || { echo "  $fronts hardware fronts in the list; want 1"; return 1; }
    link_wincon
}

link_wincon() {
    # Archived layer, loose program objects: the GUI link's shape for the GUI
    # link's reason -- loose, the classic layer's file browsers ask the linker for
    # Borland's fnsplit/findfirst, and members of a library no atui screen reaches
    # are never pulled.
    echo "=== archive the layer (wincon/tvisionnt.lib) ==="
    rm -f "$wincon_objs/tvisionnt.lib"
    local tvobjs=() f
    for f in "$wincon_objs"/tvision_*.o; do tvobjs+=("+$f"); done
    wlib -q -n "$wincon_objs/tvisionnt.lib" "${tvobjs[@]}" \
        > "$wincon_objs/wlib.log" 2>&1 \
        || { echo "  wlib failed"; tail -3 "$wincon_objs/wlib.log"; return 1; }
    echo "  ${#tvobjs[@]} layer objects, $(stat -c %s "$wincon_objs/tvisionnt.lib") bytes"
    echo "=== link (system nt: the console subsystem, not nt_win) ==="
    local rsp="$wincon_objs/link.rsp"
    {
        echo "system nt"
        echo "name $wincon_objs/atui.exe"
        echo "op m"
        echo "option stack=256k"
        local f
        for f in "$wincon_objs"/*.o; do
            case "$f" in */tvision_*.o) continue ;; esac
            echo "file $f"
        done
        echo "library $wincon_objs/tvisionnt.lib"
        # The GUI image's gdi32/comctl32/comdlg32/uuid are window-manager libraries
        # and this image asks for none of them but gdi32: the desktop seam's capture
        # path (screen_win.cpp: CreateCompatibleDC/Bitmap, BitBlt, GetDIBits) lives
        # there, and the seam is compiled in now that this image registers it.  The
        # other three belong to the windowed front's dialogs, which this image does
        # not have.  These three are what the network seam and the
        # process/environment calls reach.
        local l
        for l in ws2_32.lib user32.lib gdi32.lib advapi32.lib; do
            echo "library $WATCOM/lib386/nt/$l"
        done
    } > "$rsp"
    wlink @"$rsp" > "$wincon_objs/link.log" 2>&1
    local rc=$?
    grep -vE "^Open Watcom|^Copyright|^Portions|^Source code|^See https" "$wincon_objs/link.log" | tail -8
    if [ $rc -ne 0 ] || [ ! -f "$wincon_objs/atui.exe" ]; then
        echo "LINK FAILED"; return 1
    fi
    file "$wincon_objs/atui.exe"
    echo "  image: $wincon_objs/atui.exe (console subsystem: $(file -b "$wincon_objs/atui.exe" | grep -c "console" || true))"
    stage_image wincon "$wincon_objs/atui.exe"
}

# The three Linux configurations the gates keep, so that `all` is every
# platform this program builds on and not three images plus a promise.
target_linux() { mkdir -p "$OUT" || return 1
    local cfg
    for cfg in build build-nothreads build-off; do
        echo "=== linux: $cfg ==="
        cmake --build "$ROOT/$cfg" > "$OUT/linux-$cfg.log" 2>&1 \
            || { echo "  build failed (log: $OUT/linux-$cfg.log)"; tail -5 "$OUT/linux-$cfg.log"; return 1; }
        ( cd "$ROOT/$cfg" && ctest ) > "$OUT/linux-$cfg-test.log" 2>&1 \
            || { echo "  ctest failed (log: $OUT/linux-$cfg-test.log)"; tail -5 "$OUT/linux-$cfg-test.log"; return 1; }
    done
    echo "  linux: three configurations, ctest green"
}

# --------------------------------------------------------------------
#  main
# --------------------------------------------------------------------
case "${1:-all}" in
    os2)   target_os2 ;;
    os2pm) os2_stage_compat && target_os2pm ;;
    win)   target_win ;;
    wincon) target_wincon ;;
    all)   target_os2 && os2_stage_compat && target_os2pm && target_win \
               && target_wincon && target_linux ;;
    one)   shift; os2_stage_compat; mkdir -p "$OUT/os2/one"; os2_compile_one "$1" "$OUT/os2/one" -DATUI_HAVE_NETWORK ;;
    clean) rm -rf "$OUT/os2" "$OUT/win" "$OUT/wincon" "$STAGE" ;;
    *)     echo "unknown target '$1' (os2 | os2pm | win | wincon | all | one <file> | clean)" >&2; exit 2 ;;
esac
