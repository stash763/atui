#!/usr/bin/env python3
"""What a PE32 image promises the operating system, listed rather than assumed.

An old Windows answers a promise newer than itself with a message box naming one
function, and then stops: NT 4.0 said `AssignProcessToJobObject` and Windows 2000
said `GetFinalPathNameByHandleA`, one per boot, one at a time.  The loader is not
obligated to tell you about the rest of the table, so the table has to be read --
that is this file.  It reads two things a PE image makes no choice about hiding:

  * the version fields in the optional header, which decide which Windows will
    try to load the image at all, and
  * the import directory, which decides which DLLs it will pull in and which
    names it will ask each of them for.

Nothing here judges whether a name exists on a given Windows: that is
tools/pe_api_floor.py, kept separate because the table is the part that has to be
right and the walking is not.

    python3 tools/pe_imports.py build-ow/win/atui.exe [more.exe ...]
    python3 tools/pe_imports.py --only kernel32 a.exe
    python3 tools/pe_imports.py --quiet a.exe        # header lines and totals only
    python3 tools/pe_imports.py --floor nt4 build-ow/win/atui.exe   # the gate
"""
import struct
import sys


# ----------------------------------------------------------------------
# The floor: the oldest Windows the image has to start on, and the names
# that are newer than it.
#
# This table is a net and not the NT 4.0 export list: a name that is not in
# it is not thereby proven old.  What it proves is the thing that keeps
# breaking -- that the late APIs this project has actually reached for, and
# the obvious next ones, are not in the image.  Each entry says where its
# floor came from:
#
#   measured   a box refused the name, and it is in the TESTING.md record
#   MSDN       the function page's requirement table, read 2026-12-15
#   memory     not verified; keep it because a false alarm here is one line
#              of reading, and a miss is a box that will not boot
#
# Rank is the NT line's own order, which is what the reported failures come
# from.  Windows 9x is a different line and not a target here.
RANK = {"nt4": 40, "win2000": 50, "xp": 51, "vista": 60, "win7": 61,
        "win8": 62, "win81": 63, "win10": 100}
FLOORS = {"nt4": 40, "win2000": 50, "xp": 51, "vista": 60, "win7": 61,
          "win8": 62, "win10": 100}

LATE = {
    "KERNEL32.DLL": {
        # Job objects: the whole family, Windows 2000.  NT 4.0 has no job
        # objects at all, and reported this family by name on 2026-12-15.
        "AssignProcessToJobObject": ("win2000", "measured: NT 4.0 named it"),
        "CreateJobObjectA": ("win2000", "measured behind Assign.., same family"),
        "CreateJobObjectW": ("win2000", "memory"),
        "OpenJobObjectA": ("win2000", "memory"),
        "SetInformationJobObject": ("win2000", "memory"),
        "GetInformationJobObject": ("win2000", "memory"),
        "TerminateJobObject": ("win2000", "memory"),
        "IsProcessInJob": ("win2000", "memory"),
        # Handle inheritance flag, Windows 2000 -- the third name neither box
        # reported, because both stopped at an earlier letter.
        "SetHandleInformation": ("win2000", "MSDN; unverified on the box"),
        "GetHandleInformation": ("win2000", "MSDN"),
        # Paths and locales, Vista.
        "GetFinalPathNameByHandleA": ("vista", "measured: 2000 named it"),
        "GetFinalPathNameByHandleW": ("vista", "MSDN"),
        "GetFileInformationByHandleEx": ("vista", "MSDN"),
        "SetFileInformationByHandle": ("vista", "MSDN"),
        "QueryFullProcessImageNameA": ("vista", "MSDN"),
        "QueryFullProcessImageNameW": ("vista", "MSDN"),
        "GetUserDefaultLocaleName": ("vista", "MSDN"),
        "GetSystemDefaultLocaleName": ("vista", "MSDN"),
        # Clocks and condition variables: the ones a threading layer reaches
        # for without anyone deciding to, which is why they are here.
        "GetTickCount64": ("vista", "MSDN"),
        "InitializeConditionVariable": ("vista", "memory"),
        "WakeConditionVariable": ("vista", "memory"),
        "WakeAllConditionVariable": ("vista", "memory"),
        "SleepConditionVariableCS": ("vista", "memory"),
        "SleepConditionVariableSRW": ("vista", "memory"),
        "InitOnceExecuteOnce": ("vista", "memory"),
        "CreateWaitableTimerExA": ("vista", "memory"),
        # Pointers scrambled by the CRT: XP SP1 and 2000 SP4, so above an NT 4
        # floor either way, and a classic accident because a CRT can reach for
        # them by itself.
        "EncodePointer": ("xp", "memory: XP SP1, backported to 2000 SP4"),
        "DecodePointer": ("xp", "memory: XP SP1, backported to 2000 SP4"),
        "GetNativeSystemInfo": ("xp", "memory"),
        # 2000-era one-offs that show up in code that did not mean to date itself.
        "GlobalMemoryStatusEx": ("win2000", "MSDN"),
        "GetSystemTimes": ("win2000", "MSDN"),
        "IsDebuggerPresent": ("win2000", "MSDN"),
        "GetProcessAffinityMask": ("win2000", "memory"),
        "SetProcessAffinityMask": ("win2000", "memory"),
        "CreateToolhelp32Snapshot": ("win2000", "memory: on NT before that it "
                                                 "lived in versionhelper.dll"),
        "GetUserDefaultUILanguage": ("win2000", "memory"),
        "SetDefaultDllDirectories": ("win8", "MSDN"),
        "AddDllDirectory": ("win8", "MSDN"),
        "WaitOnAddress": ("win8", "memory"),
    },
    "USER32.DLL": {
        "SetLayeredWindowAttributes": ("win2000", "memory"),
        "GetLayeredWindowAttributes": ("win2000", "memory"),
        "UpdateLayeredWindow": ("win2000", "memory"),
        "AnimateWindow": ("win2000", "memory"),
        "PrintWindow": ("xp", "memory"),
        "SetProcessDPIAware": ("vista", "MSDN"),
        "GetSystemMetricsForDpi": ("win10", "MSDN"),
        "GetDpiForWindow": ("win10", "MSDN"),
        "GetDpiForSystem": ("win10", "MSDN"),
        "SetProcessDpiAwarenessContext": ("win10", "MSDN"),
    },
    "SHELL32.DLL": {
        # Not an NT 4 thing exactly: SHGetFolderPath needs IE4 or later on an
        # NT 4 box that has it at all, which is the DLL question below.
        "SHGetFolderPathA": ("win2000", "MSDN: 98/2000, IE4 on older"),
        "SHGetFolderPathW": ("win2000", "MSDN: 98/2000, IE4 on older"),
        "SHGetKnownFolderPath": ("vista", "MSDN"),
        # On XP this exists in shell32 at ordinal 224 and is not exported by
        # name until Vista, so an import by name dates the image to Vista.
        "CommandLineToArgvW": ("vista", "memory: ordinal 224 before Vista"),
    },
    "ADVAPI32.DLL": {
        "CryptAcquireContext": ("win2000", "memory"),
    },
}

# DLLs whose presence is the question rather than any name inside them.  These
# are printed as questions and do not fail the gate, because the answer is a
# property of the box and not of the image.
#
# ws2_32.dll is NOT one of them, by decision rather than by measurement: every
# 32-bit target this project supports has Winsock 2 (stated 2026-12-15), so the
# import is a requirement and not a question -- a 32-bit box without it is out of
# scope, and Winsock 1.1 is a 16-bit release's problem.  Note that the two
# Windows images ask for it differently and both are right: the Watcom images
# import the 14 socket names from WS2_32.DLL, and the Borland era image imports
# the same 14 from WSOCK32.DLL, because BC5's import32.lib binds those names to
# wsock32 before the linker reaches ws2_32.lib (measured, and recorded in
# tools/bcc/bcc-run.sh's BCC_NET note).  wsock32.dll is present wherever Winsock
# 2 is, as the compatibility layer, so the era image starts on the same boxes --
# it just asks the older question.
DLL_QUESTIONS = {
    "SHLWAPI.DLL": ("nt4", "comes with IE4; not in a vanilla NT 4.0"),
    "COMCTL32.DLL": ("nt4", "version 4.71+ comes with IE4/DirectX; a vanilla NT "
                            "4.0 has comctl32 3.0, which is a different set of "
                            "controls rather than a missing DLL"),
}

# IMAGE_DIRECTORY_ENTRY_IMPORT, and the two version fields worth reading, at the
# offsets the PE/COFF spec gives for an optional header (magic 0x10b, PE32).  The
# first mistake made here was reading SizeOfOptionalHeader from pe+8; it is at
# pe+20, and reading the wrong half of the time stamp shifts the section table by
# twelve bytes and every RVA translation after it, which looks like a corrupt
# binary rather than like a wrong offset.
DIR_IMPORT = 1
MAGIC_PE32 = 0x10B


def header(data):
    """The few optional-header fields that decide whether Windows will load this."""
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("no PE signature at 0x%x" % pe)
    machine, nsec, _ts, _sym, _nsym, sizeopt, _chars = \
        struct.unpack_from("<HHIIIHH", data, pe + 4)
    opt = pe + 24
    magic = struct.unpack_from("<H", data, opt)[0]
    if magic != MAGIC_PE32:
        raise ValueError("PE32+ (magic 0x%x) is not what this tool was written for"
                         % magic)
    # The spec lays these out in this order and this order only.
    os_major, os_minor, _img_major, _img_minor, sub_major, sub_minor = \
        struct.unpack_from("<HHHHHH", data, opt + 40)
    subsystem = struct.unpack_from("<H", data, opt + 68)[0]
    dd = opt + 96
    return {
        "machine": machine, "nsec": nsec, "sizeopt": sizeopt,
        "os": "%d.%d" % (os_major, os_minor),
        "subsystem": subsystem,
        "subsystem_version": "%d.%d" % (sub_major, sub_minor),
        "dd": dd,
    }


def sections(data, h):
    base = h["dd"] - 96 + h["sizeopt"]
    secs = []
    for i in range(h["nsec"]):
        s = base + i * 40
        name = data[s:s + 8].rstrip(b"\0").decode("latin1")
        vsize, va, raw, praw = struct.unpack_from("<IIII", data, s + 8)
        secs.append((name, va, vsize, raw, praw))
    return secs


def translate(secs, rva):
    for _name, va, _vsize, raw, praw in secs:
        # A section's mapped size is the larger of the two: .bss-shaped sections
        # carry virtual size with no file bytes, and an RVA can land in either.
        span = max(raw, _vsize)
        if va <= rva < va + span:
            if raw == 0 or rva - va >= raw:
                return None         # mapped but not stored: no bytes to read
            return praw + (rva - va)
    return None


def imports(data):
    h = header(data)
    imp_rva, imp_size = struct.unpack_from("<II", data, h["dd"] + 8 * DIR_IMPORT)
    secs = sections(data, h)
    table = {}
    p = translate(secs, imp_rva)
    if p is None:
        raise ValueError("import directory rva 0x%x is not stored in the file" % imp_rva)
    for _desc in range(256):        # a bound on the walk, not an expected count
        orig, _ts, _fc, name_rva, first = struct.unpack_from("<IIIII", data, p)
        if name_rva == 0 and first == 0 and orig == 0:
            break
        # OriginalFirstThunk is the lookup table and FirstThunk the one the loader
        # overwrites; a linker may write either, and OW writes both.
        thunk = translate(secs, orig or first)
        np = translate(secs, name_rva)
        if thunk is None or np is None:
            break
        dll = data[np:data.index(b"\0", np)].decode("latin1")
        names = table.setdefault(dll.upper(), set())
        t = thunk
        while True:
            word = struct.unpack_from("<I", data, t)[0]
            if word == 0:
                break
            if word & 0x80000000:
                names.add("#%d" % (word & 0xFFFF))
            else:
                b = translate(secs, word)
                if b is None:
                    break
                end = data.index(b"\0", b + 2)
                names.add(data[b + 2:end].decode("latin1"))
            t += 4
        p += 20
    return h, table, imp_size


def floor_report(path, table, floor):
    """Every promise newer than `floor`.  Returns the offenders, for the exit code."""
    limit = FLOORS[floor]
    bad = []
    for dll in sorted(table):
        known = LATE.get(dll, {})
        for name in sorted(table[dll]):
            entry = known.get(name)
            if entry and RANK[entry[0]] > limit:
                bad.append((dll, name, entry))
        rank = DLL_QUESTIONS.get(dll)
        # The question is dated "the last Windows where this DLL is in doubt",
        # and it applies to every floor at or before that one: ws2_32.dll is a
        # question on NT 4.0 and not a question on Windows 2000.
        if rank and RANK[rank[0]] >= limit:
            print("  question, %s: %s" % (dll, DLL_QUESTIONS[dll][1]))
    if bad:
        print("  PROMISES MORE THAN %s (%d names):" % (floor, len(bad)))
        for dll, name, entry in bad:
            print("      %s %s -- %s (%s)" % (dll, name, entry[0], entry[1]))
    else:
        print("  nothing in the table is newer than %s: every promise the image "
              "makes is one %s can keep" % (floor, floor))
    return bad


def main(argv):
    only, quiet, paths, floor = [], False, [], None
    while argv:
        if argv[0] == "--only":
            only = [a.upper() for a in argv[1].split(",")]
            argv = argv[2:]
        elif argv[0] == "--quiet":
            quiet, argv = True, argv[1:]
        elif argv[0] == "--floor":
            floor, argv = argv[1].lower(), argv[2:]
            if floor not in FLOORS:
                print("unknown floor %r: %s" % (floor, " ".join(sorted(FLOORS))))
                return 2
        else:
            paths, argv = paths + argv[:1], argv[1:]
    offenders = 0
    for path in paths:
        data = open(path, "rb").read()
        try:
            h, table, imp_size = imports(data)
        except ValueError as e:
            print("%s: %s" % (path, e))
            return 1
        total = sum(len(v) for v in table.values())
        print("%s: machine 0x%x  subsystem %d  os %s  subsystem version %s"
              % (path, h["machine"], h["subsystem"], h["os"], h["subsystem_version"]))
        print("  import directory: %d bytes, %d names from %d dlls"
              % (imp_size, total, len(table)))
        if floor:
            offenders += len(floor_report(path, table, floor))
        if quiet:
            continue
        for dll in sorted(table):
            # Match with or without the extension: the names a person copies out of
            # the table above are "ws2_32" and the keys in the image are
            # "WS2_32.DLL", and a filter that silently matches nothing is worse than
            # one that complains (measured: `--only wsock32' printed no DLL section
            # at all, which reads like an image with no sockets).
            base = dll.split( "." )[0]
            if only and dll not in only and base not in only:
                continue
            print("  %s (%d)" % (dll, len(table[dll])))
            names = sorted(table[dll])
            for i in range(0, len(names), 5):
                print("      " + "  ".join(names[i:i + 5]))
    return 1 if offenders else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
