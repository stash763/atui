#!/bin/bash
# win16.sh -- drive Borland C++ 5.02's 16-bit Windows target from this machine.
#
#   tools/bcc/win16.sh implib  winsock.lib /path/to/WINSOCK.DLL  # an import library
#   tools/bcc/win16.sh compile tools/bcc/probe_win16_net.cpp     # one file -> object
#   tools/bcc/win16.sh link    IMAGE OBJ [OBJ...]                # tlink named objects
#   tools/bcc/win16.sh probe   tools/bcc/probe_win16_net.cpp     # compile, link, show the image
#
# Objects accumulate in $WIN16_OUT across compiles and their names are shortened
# for DOS (see shorten), so `link` takes them by name once there is more than one
# in there.  With no objects named it links everything and says so.
#
# A Win16 build needs a WINSOCK.DLL where its loader can find one; on Windows 10
# that means beside the image (measured -- see the header of
# tools/bcc/probe_win16_net.cpp), and tools/bcc/probe_win16_start.cpp is the
# control that shows whether an image starts at all.
#
# One toolchain, two emulators, because the tools are not all the same kind of
# file (measured with `file`, which is the first thing to ask here):
#
#   bcc.exe    PE32 console, 32rtm DOS extender  -> runs under wine, stdout captured
#   implib.exe PE32 console                      -> runs under wine
#   tdump.exe  PE32 console                      -> runs under wine
#   tlink.exe  MS-DOS NE for Borland OS/2 Services -> wine hands it to DOSBox
#
# So compiles are wine processes and links are DOSBox ones.  DOSBox needs three
# things said out loud, each learned the hard way:
#
#   * its own screen is not readable from here, so the command's output goes to
#     a file on a mounted drive and that file is what this script prints;
#   * it writes 8.3 UPPER CASE names: after a link the log is TLINK.LOG, and a
#     lowercase `cat tlink.log` finds nothing and looks exactly like a link that
#     never ran;
#   * its shell has no `2>&1` -- with one, the redirect is silently lost.
#
# The 16-bit compiler is not the 32-bit one with a switch:
#
#   * `<windows.h>` dispatches on __FLAT__ to INCLUDE\WIN16\windows.h, which
#     calls itself "Version 3.10" with WINVER 0x030a, and there is no 16-bit
#     winsock header problem: INCLUDE\winsock.h is the Winsock 1.1 header, its
#     prototypes all `PASCAL FAR`.  What BC5 does not ship is a 16-bit winsock
#     IMPORT library -- which is why this script has an implib mode.
#   * WinMain is `int PASCAL` (near).  The Win32 habit of `int WINAPI WinMain`
#     is a redeclaration error, and a window procedure is `long CALLBACK`,
#     exported with Borland's `_export` to survive a discardable code segment.
#   * there is no `-o<object>` switch (measured: `-oZ:\out\x.obj` is "Incorrect
#     command line option"), so the object appears beside the source and this
#     script moves it to $WIN16_OUT.
#
# Memory model is a real choice here, and the startup object and the C library
# have to agree with it (all present in C:\BC5\LIB): small c0ws + cws, medium
# c0wm + cwm, large c0wl + cwl, compact c0wc + cwc.  Small is the default for
# probes; an application will want to be told otherwise.
set -u

PREFIX=${BCC_WINEPREFIX:-$HOME/.local/share/wineprefixes/Win32}
export WINEPREFIX="$PREFIX"
export WINEDEBUG=${WINEDEBUG:--all}
BCC16=${BCC16:-'C:\BC5\BIN\bcc.exe'}
IMPLIB=${IMPLIB:-'C:\BC5\BIN\implib.exe'}
TLINK=${TLINK:-'c:\bc5\bin\tlink.exe'}
BC5LIB=${BC5LIB:-'c:\bc5\lib'}

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${WIN16_OUT:-/tmp/win16obj}
MODEL=${WIN16_MODEL:-ms}
# import.lib is the 16-bit import library for KERNEL/USER/GDI; extra libraries
# (winsock.lib, generated) go after it via WIN16_LIBS.
LIBS=${WIN16_LIBS:-}
COPTS="-tW -$MODEL -Od -w- ${WIN16_FLAGS:-}"
STARTUP=$(case "$MODEL" in ms) echo c0ws;; mm) echo c0wm;; ml) echo c0wl;; mc) echo c0wc;;
                          *) echo "win16.sh: unknown model -$MODEL" >&2; exit 2;; esac)
CWS=$(case "$MODEL" in ms) echo cws;; mm) echo cwm;; ml) echo cwl;; mc) echo cwc;; esac)

mkdir -p "$OUT"

# The Windows path of a unix path, seen by wine: its Z: is the unix root.
wpath() { echo "Z:\\${1#/}" | sed 's#/#\\#g'; }

# tlink runs in DOSBox, which sees two drives: c = the BC5 installation, w =
# $OUT.  Objects therefore have to be in $OUT before a link, and the answer
# comes back in TLINK.LOG.
dosbox_link() {
    local name=$1 objs=$2 def=$3 conf="$OUT/db.conf"
    {
        echo '[autoexec]'
        echo "mount c $PREFIX/drive_c"
        echo "mount w $OUT"
        echo 'w:'
        echo "path c:\\bc5\\bin"
        echo "$TLINK /v /s /x /li $BC5LIB\\$STARTUP $objs, $name.exe, $name.map," \
             "$BC5LIB\\$CWS.lib import.lib$LIBS, $def > TLINK.LOG"
        echo 'exit'
    } > "$conf"
    rm -f "$OUT/TLINK.LOG" "$OUT/${name^^}.EXE" "$OUT/${name^^}.MAP"
    timeout "${DOSBOX_TIMEOUT:-240}" dosbox -conf "$conf" >/dev/null 2>&1
    if [ ! -f "$OUT/TLINK.LOG" ]; then
        echo "win16.sh: no TLINK.LOG -- DOSBox did not run (is dosbox installed?)"
        return 1
    fi
    tr -d '\r' < "$OUT/TLINK.LOG"
    # An image is NOT the proof of a link here.  Measured: a link with twelve
    # undefined symbols still writes PROBE_01.EXE, 46041 bytes, whose module
    # reference table simply leaves WINSOCK out -- a load image that cannot work.
    # So the answer is read from the log: a clean link is one whose log holds no
    # error line, not one whose file exists.
    if grep -qE '^(Error|Fatal):' "$OUT/TLINK.LOG"; then
        echo "win16.sh: link FAILED (see above).  tlink wrote" \
             "$OUT/${name^^}.EXE anyway; that file is not a link."
        return 1
    fi
}

# A module definition for a Windows image.  CRLF, because this is a DOS tool;
# and Borland's own C:\BC5\LIB\default.def, which tlink reads when no .def is
# named, has no NAME line, so a name is the one thing worth stating.
#
# The name has to be short for a reason that is not DOS: tlink reads the module
# definition through an 11-character buffer.  Measured with the same file under
# three names in one DOSBox session -- p01.def (7) links, prob01.def (10) links,
# probe_1.def (11) links, and probe_01.def (12) is answered
# "Fatal: Unable to open file 'probe_01.de'", with the name it looked for cut to
# eleven.  Objects and images are not affected (probe_01.obj and PROBE_01.EXE
# are both 12 and both open), so this is the def field alone.
# One link runs at a time in $OUT, so the definition file is scratch with a
# fixed short name; which image it describes is the NAME line inside it, not the
# file's own name.  Deriving the file name from the image is what collides --
# seven characters is not enough to keep prefix-and-sequence names apart.
def_name() { printf 'link.def'; }

write_def() {
    printf 'NAME            %s\r\nEXETYPE         WINDOWS\r\n' \
           "${1^^}" > "$OUT/$2"
    printf 'CODE            PRELOAD MOVEABLE DISCARDABLE\r\n' >> "$OUT/$2"
    printf 'DATA            PRELOAD MOVEABLE\r\n' >> "$OUT/$2"
    printf 'HEAPSIZE        8192\r\nSTACKSIZE       16384\r\n' >> "$OUT/$2"
}

# tlink is a 16-bit program in an 8.3 world.  Measured: an object sitting in the
# mounted directory, named probe_win16_net.obj, is answered "Fatal: Unable to
# open file" -- DOSBox's long-name support is an API a program has to ask for,
# and tlink does not ask.  So everything the link touches gets a name DOS can
# see.  Short stems keep theirs, which is why probe names stay readable; longer
# ones get six characters plus a sequence, recorded in names.map so that a
# linker error about OBJ_023 can be traced back to a source file.  A real Win16
# build of this tree has to do the same for its 246 objects; the era 32-bit
# build does not, which is worth remembering before anyone reads this as taste.
shorten() {
    local stem=$1 short cand i prefix
    if [ ${#stem} -le 8 ]; then
        echo "$stem"
        return
    fi
    [ -f "$OUT/names.map" ] || : > "$OUT/names.map"
    short=$(awk -F'\t' -v s="$stem" '$1==s {print $2; exit}' "$OUT/names.map")
    if [ -n "$short" ]; then
        echo "$short"
        return
    fi
    prefix=$(printf '%.6s' "$stem")
    i=0
    while : ; do
        i=$((i + 1))
        cand=$(printf '%.6s%02d' "$prefix" "$i")
        awk -F'\t' -v c="$cand" '$2==c {found=1} END {exit !found}' \
            "$OUT/names.map" || break
        if [ "$i" -ge 99 ]; then
            echo "win16.sh: no free short name for $stem" >&2
            exit 2
        fi
    done
    printf '%s\t%s\n' "$stem" "$cand" >> "$OUT/names.map"
    echo "$cand"
}

compile_one() {
    local src=$1 dir name obj short
    dir=$(dirname "$src"); name=$(basename "$src"); obj="${name%.*}.obj"
    short=$(shorten "${name%.*}")
    rm -f "$dir/$obj"
    # From the source's own directory, because that is where the object lands
    # (no -o), and it matches how the 32-bit sweep reads the tree.
    ( cd "$dir" && timeout 300 wine "$BCC16" $COPTS -c "$name" > "$OUT/cur.log" 2>&1 )
    tr -d '\r' < "$OUT/cur.log" | grep -v 'Read access denied for device' | tail -12
    if [ ! -f "$dir/$obj" ]; then
        echo "win16.sh: no object produced from $src"
        return 1
    fi
    mv -f "$dir/$obj" "$OUT/$short.obj"
    echo "compiled $src -> $OUT/$short.obj ($(wc -c < "$OUT/$short.obj") bytes)"
}

case "${1:-}" in
  compile)
    shift; f=$1
    [ -f "$ROOT/$f" ] || [ -f "$f" ] || { echo "not found: $f"; exit 2; }
    compile_one "$f"
    ;;
  link)
    # Which objects is the caller's business: $OUT accumulates across compiles,
    # so "link everything in $OUT" silently drags in an earlier probe and reports
    # its unresolved symbols.  Objects may be named after the image; if none are,
    # everything is used and the line says so.
    shift; name=$(shorten "$1"); shift
    if [ $# -gt 0 ]; then
        objs=""
        for o in "$@"; do
            s=$(shorten "$(basename "$o" .obj)")
            [ -f "$OUT/$s.obj" ] || { echo "no object $OUT/$s.obj -- compile it first"; exit 2; }
            objs="$objs $s.obj"
        done
        objs=$(echo $objs)
    else
        objs=$(cd "$OUT" && ls *.obj 2>/dev/null | tr '\n' ' ' | sed 's/ $//')
        [ -n "$objs" ] || { echo "no objects in $OUT -- run compile first"; exit 2; }
        echo "linking every object in $OUT: $objs"
    fi
    dfile=$(def_name)
    write_def "$name" "$dfile"
    dosbox_link "$name" "$objs" "$dfile" || exit 1
    exe="$OUT/${name^^}.EXE"
    [ -f "$exe" ] || { echo "no image produced"; exit 1; }
    echo "linked $exe ($(wc -c < "$exe") bytes): $(file -b "$exe")"
    ;;
  implib)
    # BC5 ships no 16-bit import library for third-party Windows 3.x DLLs, and
    # does not need to: implib builds one from the DLL.  It runs under wine and
    # reads the DLL from inside the prefix, so the source is copied to C:\tmp
    # first -- with sha256 of both sides printed, because an import library is
    # only as honest as the DLL it was read from.
    shift; lib=$1 dll=$2
    [ -f "$dll" ] || { echo "no such DLL: $dll"; exit 2; }
    mkdir -p "$PREFIX/drive_c/tmp"
    cp -f "$dll" "$PREFIX/drive_c/tmp/$(basename "$dll" | tr 'a-z' 'A-Z')"
    srcwin="C:\\tmp\\$(basename "$dll" | tr 'a-z' 'A-Z')"
    echo "source: $(sha256sum "$dll" | cut -c1-16) $(basename "$dll")"
    timeout 200 wine "$IMPLIB" -o "C:\\tmp\\$(basename "$lib")" "$srcwin" 2>&1 |
        tr -d '\r' | grep -v 'Read access denied for device'
    cp -f "$PREFIX/drive_c/tmp/$(basename "$lib")" "$OUT/$(basename "$lib")"
    libfile="$OUT/$(basename "$lib")"
    modname=$(basename "$dll" .dll | tr 'a-z' 'A-Z')
    nentries=$(strings -n 4 "$libfile" | grep -E '^[A-Z]{4,}$' |
                   grep -vw "$modname" | sort -u | wc -l)
    echo "wrote $libfile ($(wc -c < "$libfile") bytes), $nentries distinct entry names"
    echo "(counted with strings, so the module name and the ordinal byte that trails"
    echo " each name inflate it: the number is a shape, the link below is the proof)"
    echo "add it to a link with WIN16_LIBS=\" $(basename "$lib")\""
    ;;
  probe)
    shift; f=${1:-tools/bcc/probe_win16_net.cpp}
    compile_one "$f" || exit 1
    base=$(shorten "$(basename "$f" .cpp)")
    dfile=$(def_name)
    write_def "$base" "$dfile"
    dosbox_link "$base" "$base.obj" "$dfile" || exit 1
    exe="$OUT/${base^^}.EXE"
    [ -f "$exe" ] || { echo "no image produced"; exit 1; }
    echo "image: $exe ($(wc -c < "$exe") bytes) -- $(file -b "$exe")"
    # The hash travels with the image.  This is not ceremony: a run of a stale
    # image, checked against a log name the build had renamed, is what produced a
    # wrong conclusion in this file's history.  Hash it here, hash it after the
    # transfer, and the thing you ran is the thing you built.
    echo "sha256: $(sha256sum "$exe" | cut -d' ' -f1)"
    # The module reference table is the proof of what the image will ask the
    # loader for: KERNEL and USER always, plus whatever third-party import
    # library was on the link line.
    echo "--- modules this image imports:"
    timeout 120 wine 'C:\BC5\BIN\tdump.exe' "$(wpath "$exe")" 2>&1 |
        tr -d '\r' | sed -n '/Module Reference Table/,/^$/p' | head -12
    ;;
  *)
    sed -n '3,8p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
    ;;
esac
