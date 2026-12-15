# Windows Port Plan

How atui gets built and tested on Windows, and what it takes to keep the other
targets whole while doing it. This is the plan; `PORTING.md` is the contract the
code has to keep, and `TESTING.md` is where the measurements go.

Scope, in order: **VS2017 / Win32 / Windows 10 first**, then the older Windows
targets. Nothing here changes what the OS/2, DOS, Linux or FreeBSD builds do.

Status: P0-P3 done on the target, W1-W8 finished, W9 tried on the target and withdrawn
(it had nothing to catch -- see the gap table), and **P4 -- the TUI on a real Windows
screen -- measured**. That phase found one real defect in atui rather than in Windows,
display cells counted as bytes, and it is now fixed (`W8`): the transcript, the tables and
the input line are measured in columns on every platform that does not fold. atui.exe
builds and links for Win32 with the network compiled in, and on the current target the
self-test is **216 passed, 0 failed, 2 skipped** headless and **220 / 0 / 2** against the
live model on the LAN. Neither
skip is a surprise: one is the missing console control handler (`P5`), the other is
symbolic-link coverage this project declines on Windows. The measurements are in
`TESTING.md`; the target machine changed on 24 Nov 2026 and the table below is its facts,
re-measured.

## The rules for this work

These are the constraints that make the rest of the plan safe.

1. **macOS is the source of truth.** Every edit happens in `/Users/stash/code/atui`
   on the Mac and is committed there. The Windows tree is a build-and-run copy and
   is disposable at any moment. Nothing is edited on Windows, so nothing can only
   exist on Windows.
2. **Sync is one-way**, Mac → Windows. There is no merge, no pull of source back.
   Build outputs and logs come back the other way, into gitignored paths.
3. **Out-of-source builds only** (`build-msvc/` on Windows, as `build/` and
   `build-off/` are on the Mac). The source tree stays clean on both hosts.
4. **Nothing is claimed until it is measured.** A Windows capability is worth
   nothing until this box has answered it. Everything below marked *measured* was
   run on the target; anything marked *assumed* is a thing to probe, not to believe.
5. **Platform differences stay in the seams atui already uses** -- one header, one
   `.cpp` per platform, every variant listed unconditionally in the source list, a
   capability query that answers honestly, and link failure as the loudest answer.
   `PORTING.md` states this; a Windows port that scatters `#ifdef _WIN32` through
   shared code has failed even if it compiles.
6. **Text put behind a `#if` is text every platform sends.** The host-brief commit split
   one tool description into three arms so each could name its own shell, lost a closing
   brace in the process, and from that commit forward every build on every platform sent
   an invalid chat request -- which no test caught, because every test that looked at the
   request searched it and none parsed it. Two things follow, and both are now enforced.
   **A document atui builds is a document atui parses**: the schema and the request body
   go through a strict parser that shares no code with the thing under test (`W7`). And a
   change made for one platform is measured on the others, since the `#if` is what makes
   an edit local and a string literal is what makes it global.
7. **A measurement is only as honest as the instrument that made it.** P4 found four
   defects in its own tools before it found anything about Windows, and each one was
   capable of producing a plausible result about the subject: printing non-ASCII through a
   console code page turns an em dash into `-` and an accented letter into `?`; setting an
   output encoding inside a reader changes the console of the program being read; a failed
   type cast in the reader left it reading row 0 forty-three times and printing forty-three
   rows of "data"; and once a process gives up its console, its warnings have nowhere to
   go, so the reason for a failure is replaced by a handle error. So: **print what was
   read**, in a form no code page can improve on; **never mutate the subject** to make the
   reading easier; and prefer an instrument that fails loudly to one that returns
   something. The corollary applies to fixes as much as to tools -- a change built on a
   likely-looking diagnosis that was never tested against an alternative gets taken back
   out, which is what happened to the buffer share mode this month.

## Scope: the display language is English

Decided 25 Nov 2026, after `P4` measured what a Windows console can and cannot show.
**atui supports English.** Rendering Chinese, Japanese or Korean well is a non-goal, and
with it goes the East Asian console mode that any CJK display on this platform would have
needed: detecting code page 932/936/949/950, laying ideographs out at the *one* cell per
character that console was measured to advance (not the two CP 437 advances), folding line
drawing to ASCII because an East Asian console misdecodes CP 437 box glyphs, and tuning
`W8`'s table per console on top. Three measurements are why this is a decision rather than
an oversight: the glyphs are not in the font, so no code atui writes can supply them; an
East Asian console that does have them breaks atui's line drawing; and it advances an
ideograph differently again. Writing that mode here would mean choosing console behaviour
from a box that shows only boxes.

Four things the decision does **not** relax, because none of them is about displaying
another language:

- **UTF-8 stays the internal form.** An English product still meets accented names,
  foreign place names and an em dash in nearly every paragraph a model writes.
- **The boundary stays correct.** `W8`'s cell measure and the fold are what make `café`,
  `—` and `╭──╯` line up. Neither is CJK-specific and neither is being walked back.
- **Nothing stored is folded.** Every fold call site is in the draw path in
  `src/tui/app.cpp`; the journal and session writers keep the bytes the model sent, so an
  answer in an undisplayable language survives and can be copied out of the session file.
- **Text atui cannot render is still measured correctly.** A Han ideograph costs two cells
  in `core/cells.h` even where its glyph is a box, because the console advances it two and
  everything after it on that line has to know.

Two known limits are accepted under this scope rather than queued: the Indic combining
marks absent from `core/cells.h`, which over-count by one cell and so wrap a row early --
the safe direction -- and the `?` that stands in for a character the terminal cannot spell,
which reads as what it is and does not pretend to be a transcription.

## The machine (measured)

**The target changed on 24 Nov 2026.** The old box (`10.196.88.64`) was replaced by
`10.196.88.95`, hostname `WIN10TEST32B`. It was not abandoned in frustration: the old
machine vanished from the network twice, the first time ending in a *logged, planned*
Windows-Update restart (`svchost … Service pack (Planned)`, exit `0x80020010`, no
`Kernel-Power` 41 and no bugcheck), the second time with **no reboot, no sleep and no
crash event at all** -- same `LastBootUpTime` before and after -- which is a hypervisor
pausing the guest rather than Windows doing anything. Nothing in either episode involved
atui: it was idle at its prompt, and the capture endpoint had no request in flight. The
history of that machine is still useful context, so it is kept below the table and
marked as such. **Everything in the table was re-measured on the new box**, and the
Windows tree was rebuilt there from a commit rather than copied (see *The sync loop*).

| | |
|---|---|
| Host | `10.196.88.95`, `WIN10TEST32B`, Windows 10 Pro 10.0.19045 |
| Bitness | **32-bit** (`X86-based PC`, no `PROCESSOR_ARCHITEW6432`) |
| CPU / RAM | 2 logical CPUs, 3.9 GB |
| Disk | 86.6 GB free on C: |
| Display | 1366x768 at 96 dpi, one display -- P4's window sizes follow from this |
| Long paths | enabled (`LongPathsEnabled=1`) |
| Code pages | OEM 437, ANSI 1252; a new console starts at 437 |
| Console | conhost (no default-terminal delegation set), TrueType face by default; `C:\Windows\Fonts\simsun.ttc` exists but is not the console face |
| PowerShell | 5.1.19041.2673, `FullLanguage`, session 1 (the interactive one) |
| VS2017 | Community, `C:\Program Files\Microsoft Visual Studio\2017\Community` |
| MSVC | 14.16.27023 -- the same compiler the old box used |
| CMake | **3.31.12** at `C:\cmake\bin\cmake.exe` |
| Ninja | **1.13.2 win32** from `py -m pip install ninja`, landing at `C:\Python\Scripts\ninja.exe`, which is where `tools/win/env.bat` already looks. The wheel is `py3-none-win32` and runs; VS2017's bundled Ninja is 64-bit and could not |
| Borland | `C:\BC5` exists; its contents are **not re-measured on this box** |
| Other | git, `tar.exe` (bsdtar), `py` = Python 3.14.10 |
| Not re-measured | `v141_xp`, VS2019, the SDK list, the BC5 tool list, `__cplusplus` defaults. These were facts about the old box; they are checked when `P6` needs them, not carried over as assumptions |

The compile path was proven end to end on the old box: `vcvarsall x86` + `cl hello.cpp`
produced an exe that ran and returned its exit code, and `__cplusplus` defaulted to
`199711L` -- the honest C++98 answer, friendlier to the `gate98` rule than clang's
`gnu++14`. On this box the equivalent proof is the whole tree building and its own
self-test passing, which is a stronger test than `hello.cpp` and was done instead.

One more consequence of the box showed up that is about the shell rather than the
compiler: **Windows PowerShell 5.1 has no `[short]` type accelerator** -- `[int16]`
works. Spelled wrong it does not fail loudly: the assignment throws, the field keeps
what it had, and `tools/win/console_buffer.ps1` went on to read row 0 forty-three times
and print it as forty-three rows of the measurement. A script that measures something
has to print what it read, not just that it read.

Two consequences of 32 bits worth stating early. Only `Hostx86` compilers can run,
so **x86 is the working target**; `x86_amd64` preprocessed successfully, but no
x64 binary can run on this box, so x64 buys nothing here and is out of scope. And
32-bit Windows 10 still has NTVDM, which may make the Win16 target testable on
this same machine rather than needing real 3.x hardware -- an assumption to check
in the Borland phase, not a reason to plan around it.

## Transport: two channels, different jobs

Both are working and measured.

**SSH** (OpenSSH on the target, user `stash`) carries files and non-interactive
commands: `scp -r`, `sftp`, `tar` and direct `cmd`/`PowerShell` 5.1 execution.
Transfers are byte-identical -- SHA-256 verified in both directions, including a
CRLF file and a 2 MB binary -- at ~26 MB/s.

**The windows-mcp desktop** carries anything with a screen. `Screenshot`,
`Snapshot` with the UIA tree, and real mouse/keyboard input all worked when this section was written,
which is the tense the sentence needs now: on the box the WinUI passes use, the desktop channel had
stopped answering days before 2026-12-10 -- no `Screenshot`, no `Snapshot`, the control indicator
unable to find a cursor -- and its two jobs went to PowerShell running in the interactive session the
application's windows live in. `System.Drawing`'s `CopyFromScreen` does the picture; user32's
`SetCursorPos`, `mouse_event` and `keybd_event` do the hand, measured on both hosts: a real click
opening a popup, a real thumb dragged in fourteen steps, a real Enter submitting a prompt
(`TESTING.md`, 2026-12-10).

The division is not a preference, it is a limit: an SSH session on Windows has no
usable console for a TUI, so `atui.exe`'s interface cannot be exercised over SSH.
Build and self-test over SSH; **run and look at the TUI through the desktop**, by launching a window
on it and taking the screen -- whichever of the two ways the desktop is answering that week.

Two notes on the SSH setup. Password auth is driven by an `expect` wrapper today,
which is fine but clumsy -- `sftp -b` batch mode cannot use it at all, because
batch mode disables password prompts. Key auth would clean this up, but `stash` is
in the local Administrators group, so it means writing
`C:\ProgramData\ssh\administrators_authorized_keys`, which grants key-based admin
access from any machine holding the key. That is a deliberate decision for you to
make, not a convenience to take quietly.

## What Windows support already exists

More than expected. What this line said when the survey was taken -- *and none of it
has ever been compiled* -- stopped being true at `P1` for MSVC, and stopped again at
`P10` for the era toolchain; the survey stays because the phases cite it row by row.

- `src/net/sock_win.cpp` -- 227 lines, complete Winsock2 socket backend.
- `src/core/thread_win.cpp` -- `_beginthreadex` backend, matching the seam in
  `src/core/thread_platform.h`.
- Both are **already in the source list** -- `thread_win.cpp` unconditionally at
  `CMakeLists.txt:125`, `sock_win.cpp` at `CMakeLists.txt:144` inside the
  `ATUI_HAVE_NETWORK` block -- and `ws2_32` is already linked for `WIN32`
  (`CMakeLists.txt:212-219`), so they go live the moment `_WIN32` is defined. No
  source-list change is needed. The corollary is that a network-OFF build never
  compiles the Winsock backend, which is why P1 compiles without it and P3 is the
  phase that actually tests it.
- `_WIN32` branches already exist in ~15 shared files: `paths.cpp`, `journal.cpp`,
  `childenv.cpp`, `hostenv.cpp`, `promptfile.cpp`, `ini.cpp`, `permissions.cpp`,
  `main.cpp`, `sock.h`, `run_command_tool.cpp`, and in `tests/selftest.cpp`.
- tvision has a real Win32 console adapter (`tvision/source/platform/win32con.cpp`,
  selected at `platform.cpp:40`), and its `ncursesw not found` fatal error sits
  inside `if(NOT WIN32)`, so it is unreachable here. *Update from `P10`:* it is
  unreachable for a different reason than build wiring -- it is C++11, and the era
  compilers stop at C++98, so an era Windows console image takes the classic driver
  (`tvision/source/tvision/hardwrvr.cpp`) instead, and the platform has two console
  drivers chosen by the vintage of the compiler.
- **Third-party dependencies beyond tvision: none.** No curl, no OpenSSL, no zlib.
  atui does plain HTTP over sockets and rejects `https` deliberately
  (`src/net/url.cpp:44-53`), so there is no TLS dependency to hunt for. The whole
  Windows link surface is tvision, `ws2_32` and the CRT.
- tvision builds no examples and no tests as a subproject, and it already carries
  the MSVC options atui would want (`/permissive- /Zc:__cplusplus`, `/MT` via
  `TV_USE_STATIC_RTL`).
- `ATUI_HAVE_THREADS` is already `1` on `_WIN32` (`src/core/thread.h:84-90`), and
  `appman_none.cpp` already has a `Sleep()` path, so the "no capability" backends
  already compile here.

## What is missing, or silently wrong

Ordered by how much it matters.

| What | Where | Why it matters |
|---|---|---|
| **A UTF-8 file name is not the same file** | `src/core/paths.cpp`, the A-family file calls | `_access`, `CreateFileA` and `FindFirstFileA` read the bytes they are handed as the **ANSI** code page, not UTF-8. Measured on the target: a file whose real name is `caf\u00e9.txt` is *not found* by atui's UTF-8 bytes; a Japanese name comes back from a listing as `p3_??.txt`, irrecoverably; and creating a file with UTF-8 bytes **succeeds** (`err=0`) by making `caf\u00c3\u00a9.txt` -- a file nobody asked for, with no complaint. So the policy decides about one name and the filesystem receives another, and a lossy mapping can also collapse two names onto one file, which is the 8.3-alias problem from `W5` through a wider door. The fix is the wide API behind the seam in `paths.cpp`, with the boundary rule from `PORTING.md`: refuse a name that cannot survive the round trip rather than accepting a near-miss. Nothing about DOS, OS/2 or the Win16/Win32s builds changes to accommodate it. |
| **A string's display width was its byte count** -- fixed, `W8` | `src/core/cells.{h,cpp}`, nine call sites | The wrapping rule said so out loud: *"One byte is one display column (the app never measured cells)"*. That holds on an 8-bit screen, and OS/2's fold to ASCII hides it anyway; on a Unicode console it does not. Measured on the target with a probe whose rows line up only if widths are charged right: prose drew `A—B` with two blank cells after the dash, `é` gained one, arrows and curly quotes two, and an ideograph was charged three columns against the two the console draws it in -- while the very same characters looked right inside a fence, because a short fenced line is never padded and so is never measured. Fixing the wrapper would have moved the drift rather than removing it: nine places measured a row their own way, and two were worse than ragged -- markdown's long-word split and the input line's `rewrap()` both cut a character in half at a byte boundary, so half a character reached the screen and anything exported from the transcript, and the transcript's draw cursor advanced by bytes, which drew every span after non-ASCII too far right. Now one measure, `core/cells.h`, answers for the whole app: table-driven, so a headless self-test can check it, and erring towards more columns so the failure mode is a row that wraps early rather than text drawn over the column it does not own. Nothing about OS/2 or DOS changes, because folding leaves them where byte equals cell anyway. Nine tests, each seen failing first -- and one of them was vacuous the first time (it compared each table row against itself), so it was only believed after the byte count was put back and it failed again. |
| **Console encoding: measured on the box, and the console is not the suspect** | `tvision/source/platform/win32con.cpp` | The Win32 adapter converts UTF-8 to UTF-16 and writes with `WriteConsoleOutputW`, reads with `ReadConsoleInputW`, and sets the console's code pages. Watched happening on Windows 10 19045 with conhost: an em dash, Latin-1 (`café naïve über Señor São`), box drawing (`╭─╮ ┌─┬─┐ ├─┤ ╰──╯ ─│─`), shades (`░▒▓█`), arrows and curly quotes all render as themselves, and typed non-ASCII reaches the request body byte-exactly (`U+00E9`, `U+2014`, `U+65E5` in the captured JSON). **CJK draws as empty boxes, and that is the font, not atui**: the same code points written by PowerShell into the same console produced the same empty boxes and the same cursor advance, which is the control experiment that makes the accusation unnecessary. The console's own arithmetic was measured too -- `x日本y` advances **6 cells**, `x—y` advances **3**, `xcéf y` advances **5** -- which is what `W8` has to match. Legacy raster-font console is still unmeasured, and measuring it is declined: it means changing the console font in the box's own settings, which is not this project's to change. |
| **The TUI's screen cannot be read by another process** | `tvision/source/platform/conctl.cpp:251` | atui draws on a screen buffer it created and made active. Measured across eight console operations (`tools/win/attach_probe.c`): a program that calls `SetConsoleActiveScreenBuffer` cannot have its console read by any other process -- `AttachConsole` fails with `ERROR_SHARING_VIOLATION`, and **the buffer's share mode makes no difference**, which is worth recording because the first fix tried was changing that share mode, on a plausible story, and measured no difference at all. So no external tool, and no screen reader, can read what atui drew. It makes `P5`'s capture slot load-bearing rather than nice: on Windows, measuring the TUI means asking atui itself. |
| **No screen capture on Windows** | `screen_none.cpp:10` claims the slot | Needs a new `src/platform/screen_win.cpp` (`EnumWindows`/`GetWindowRect`/`GetWindowText`, GDI `BitBlt`). `screen.h:13` already anticipates hex HWNDs. CMake needs an `if(WIN32)` block setting `ATUI_HAVE_WIN_CAPTURE`; none exists -- only APPLE/UNIX branches do. |
| **A command's stderr was lost on Windows** -- fixed, W3 | `run_command_tool.cpp` | `_popen` captured nothing when the command redirected for itself, and `type nosuchfile` came back as `rc=1` with **empty output**: a failed command told the model it failed and never said why, while the message went to the console underneath the TUI. One pipe handed to both of the child's output handles fixes it, because merging is a handle question and not a shell-syntax one -- appending `2>&1` was worse than nothing (measured both; `TESTING.md`). |
| **`commandTimeoutIsEnforced()` was false on Windows** -- fixed, W3 | `run_command_tool.cpp` | The timeout was a message with no behaviour behind it, because `_popen` hands back nothing to hold on to. `CreateProcess` returns a handle and a job object is the process group, so the limit now stops the command *and* everything it started -- asserted by a test that was checked to fail without the job (`rc=-8`, a surviving `ping.exe`). *Update from `P12`:* job objects are Windows 2000, and the calls are resolved at run time now, so the timeout still stops the command on an older box and it is "everything it started" that a box without jobs cannot promise. |
| **Symlink containment did not exist on Windows** -- fixed, W5 | `permissions.cpp` | `realpath` was used only where `pathAnchor() == "/"`, so every drive-anchored path came back unresolved and a link inside the project pointing out of it counted as inside. Windows asks a different question -- open the path and ask the handle what it turned out to be -- which follows the whole class of reparse point, junction included, and a junction needs no privilege to create (`mklink /J`), which is what made this a hole rather than a limitation. Measured; see `TESTING.md`. *Update from `P12`:* the handle only answers on Vista and later, and the call is resolved at run time now, so a box before Vista falls back to the written path -- the weaker answer this row is about, and worth remembering as a security property rather than a performance one. |
| **The decision log did not rotate on Windows** -- fixed, W2 | `permissions.cpp:1390` | The body of `rotateIfNeeded()` was inside `#if !defined(_WIN32)`, so `permissions.log` grew without bound and the 1 MiB / one-generation rule at `PERMISSIONS.md:416` silently did not happen. Not a platform limitation being worked around -- nobody had compiled it there. The remove-then-rename order the OS/2 comment explains was already the only order that works on Windows too; the guard was the whole bug. `permission: decision log rotates` now covers it, and was checked to cover it: the same test fails `rc=-3` against the previous file. |
| `clock.cpp` takes the non-reentrant path | `clock.cpp:9-11` | `gmtime_r`/`localtime_r` are gated on `__unix__`/`__APPLE__`; MSVC wants `_gmtime64_s`/`_localtime64_s`. Compiles, silently worse and thread-unsafe. |
| **Console control events: installed, measured, withdrawn** | `src/core/signals.{h,cpp}` | `signals.cpp` excluded `_WIN32` with nothing replacing it, so the story looked like a missing `SetConsoleCtrlHandler`. One was installed on 25 Nov 2026 and taken back out the same day, because on this platform there is nothing for it to catch. Ctrl+C does not arrive: tvision clears `ENABLE_PROCESSED_INPUT` so Ctrl+C comes through as the key `0x03`, measured with the tick traced -- no handler call, no `^C` echo, no stop, ticks still at 20 Hz. it must not be read as a quit even where it does arrive, because **Ctrl+C is the copy key on Windows, OS/2 and DOS**; atui leaves exiting to Alt-X and the menu's Exit item, which post the same command, and Alt-X is measured on this console in `P4` (exit code 0, palette and buffer restored). The events that do arrive -- close, logoff, shutdown -- end the process when the handler returns, so a flag set there is never read (measured: closing the console window killed a traced atui with no stop line while ticks ran). Ctrl+Break is the one event that would work, and it is not implemented because nothing here can generate it: keyboard injection cannot synthesise Break, and no other process can attach to atui's console to ask (error 32, at any share mode). The suite says so out loud rather than being quietly smaller: POSIX registers four `signal:` tests, Windows and OS/2/DOS register one that skips and names its own reason. |
| No `.rc`/manifest handling | `CMakeLists.txt` | OS/2 needed `tools/os2/atuipm.rc`; a Windows console app may want a manifest, and an XP build needs `SubSystem,5.01`. |
| `.gitignore` has no Windows build dir | `.gitignore:34-35` | `atui.exe` (L12) and `*.obj` (L8) are covered; `build-msvc/` is not. |
| **A Windows session told the model it was on OS/2** -- fixed | `src/tools/app_launch_tool.cpp` | Nothing was misdetected: `core/hostenv.cpp` said "you are running on Windows" in the same request and the image agreed with it (no `OS/2` string anywhere in the Windows binaries). The `app_launch` description's example was `C:\OS2\E.EXE` on every platform, and the path outweighed the name -- a path reads as a fact about the box, an operating system's name as something a person might be speaking loosely about. Reported 2026-12-15 as "the Windows version appears to be reporting to the LLM that it is running on OS/2". The example is the platform's own now, and two checks hold it: a self-test walking every registered tool's text, and `tools/model_text.py`, which reads the built image because a cross build ships no test suite to make the assertion from inside. The general shape is worth the row: text the model is *told* about the machine is a build artifact, and it goes stale the way those do. |

No `compat/` layer is needed for MSVC -- that tree exists because Open Watcom
ships no `<thread>`/`<mutex>`/`<chrono>`, which `src/net/sock.h:12-15` already
records as a fact about headers rather than about platforms.

## The cross-platform approach, settled

Everything above is a list of differences. This is the rule for handling them, so
the next platform -- Borland, Win16, whatever -- is a lookup rather than a
 rediscovery.

**1. One internal form; native only at the boundary.**
`core/paths.cpp` already gets this right and it is the pattern to keep: `isSep()`
accepts `/` and `\` unconditionally on every platform (`:62-64`), `pathAnchor()`
returns a canonical device part whatever was typed, `pathIsUnder()` compares
component-wise with case folding where the filesystem folds it, and
`normalizePath()` rebuilds with `/`. Both separators are *analysed* everywhere and
`/` is *emitted* internally, because DOS-derived APIs accept either. So no
platform branch is needed for separators, and none should be added. What is
allowed to be native is the moment a string is handed to an OS API or to a shell.

**2. A tolerant parser may accept bad input; it may not invent a different value.**
`json_args.cpp:82` is `default: out += e;` -- an unrecognised escape keeps the
character and throws the backslash away, so `C:\Users\x` arrives as `C:Usersx`.
That is not leniency, it is corruption: the wrong path, silently, on a tool that
creates files. Preserving both characters costs one statement and cannot affect
conformant input, because `\` followed by a non-escape character has no defined
meaning to preserve *against*. Do the same in both `json_extract.cpp` readers.

The rule has a limit worth writing down before anyone is surprised by it: `\t`,
`\n`, `\b`, `\f` and `\r` *are* JSON escapes, so an under-escaped path through
`C:\temp` is genuinely ambiguous and stays `C:` followed by a tab. No parser can
settle that one -- the sender has to double the backslash -- and guessing in that
direction would corrupt every legitimate tab in every edit the model makes. What
preserving buys is the unambiguous majority: `\U`, `\s`, `\o`, and the rest of the
letters that cannot escape.

**3. Fix what that investigation found on every platform, not just Windows.**
`case 'u'` existed in `json_args.cpp:62` and in **neither** `json_extract.cpp`
reader. So `"\u00e9"` in a model's answer decoded to the five characters `u00e9`
on Linux, macOS, OS/2 and Windows alike: any API that escapes non-ASCII -- and
several do -- was delivering mangled text, everywhere, today. That is a worse bug
than the one that led to looking, and it would have been missed by treating this
as a Windows issue. The three independent decoders are now one,
`core/jsonstr.{h,cpp}`, which also joins surrogate pairs rather than encoding each
half as three bytes -- an emoji reaching the terminal as two broken characters was
the same carelessness one step along.

One suspicion did not survive reading the transport, and it is recorded here
because the fix it was asking for would have been a rewrite. `parseToolCallFrags`
decodes `arguments` per chunk and `mergeToolFrags` concatenates the *decoded*
pieces, which looks like an escape split across two chunks surviving as a literal
backslash-and-`n`. It cannot survive: `SseStream::feed` does not emit a line until
it has one (`sse.cpp:16-28`), so `applyStreamDelta` is never handed half a payload
and every chunk's `arguments` literal is closed before it is decoded. There is no
boundary for an escape to straddle. The fact the decoder was relying on -- that its input is a whole SSE frame rather
than whatever the last read returned -- was promised by `sse.h` one level too
abstractly to be noticed: it said "one complete payload" and said nothing about
the JSON inside the payload, which is exactly what the caller was reasoning about.
The consequence is now spelled out where the promise is made.

**4. The path the policy decided on must be the path that gets opened.** -- done, W4
`normalizePath()` is a file static in `permissions.cpp:113` and the tools cannot
see it, so `edit_file` asks permission about one string and `fopen`s another
(`edit_file_tool.cpp:163,177,183,191`), including a journal entry built from a
third form (`core::absolutePath`, which does not collapse `..`). Move it into
`core/paths.{h,cpp}`, canonicalise once in the tool, and use that string for the
subject, the open and the journal. On Windows this also removes the drive-relative
and mixed-separator cases at the same time; on POSIX it closes the gap between
what `realpath` reasoned about and what gets written.

What was built is one notch different, and better for it: `normalizePath` stayed
where it is, and `tools::canonicalPath()` was exported from `permissions.h` as a
one-line wrapper over the same internal `absolutePath()` the decision uses. Moving
the canonicaliser would have given the tool a second function to keep in step with
the policy; a wrapper over the policy's own answer cannot drift. `edit_file` now
canonicalises once at the top of `execute()` and uses that for the read, the
writability check, the journal entry and the write, while its messages still quote
the path the model wrote (recognising its own words matters more than a second
spelling of the same file). `core::absolutePath` then receives an already absolute
path and returns it unchanged, so the journal names the file that was written
without it changing.

The case the fix is for is not exotic and was not hypothetical: `main.cpp:158,391`
chdir to the project root at start-up, so cwd and root coincide -- and the
divergence appears exactly when that does not happen (a failed `chdir`, a root set
after start-up). `tool: edit_file opens what it approved` makes them differ on
purpose, and was checked to fail (`rc=-3`, the edit landing in the working
directory's file) against the pre-W4 tool.

**5. Where the OS has a real primitive, use it instead of emulating POSIX.**
The measured case: `command + " 2>&1"` does not merge stderr under `cmd.exe`
(`TESTING.md`), and a failing command produces `rc=1` with no output, so the model
is told a command failed and never why. No spelling fixes that reliably -- it is a
handle-assignment problem, not a syntax problem. `CreateProcess` with
`STARTUPINFO.hStdError` set to the same write handle as `hStdOutput` makes the OS
merge them, and hands back a process handle, which is also what the deadline
(`commandTimeoutIsEnforced`) and killing a command's children have been waiting
for. One native spawn implementation fixes three recorded gaps. The same reasoning
applies to path resolution: `GetFinalPathNameByHandle` resolves both symlinks and
junctions where POSIX would have used `realpath`.

**6. A platform limit must read as a limit, not as a pass and not as a failure.**
The three permission self-tests fail on Windows for one cause: symlink resolution
is POSIX-only (`permissions.cpp:165-174`), and the fixture only creates the link
on non-Windows anyway (`selftest.cpp:1662`). The harness has `pass` and `fail` and
nothing else, so a capability a host cannot offer is indistinguishable from a bug.
It needs a third answer -- a reported *skip*, counted and printed in the summary --
and then those three tests say what is true: skipped here, because this host cannot
resolve a link and the policy says so. Silently `#if`-ing them out is the failure
mode that produced this whole situation: the suite has never been compiled on OS/2,
which is why none of this was found there.

**Order of work**, by how much it unblocks and how little it risks:

| | | |
|---|---|---|
| W1 | One JSON string decoder: `\u` everywhere, lossless unknown escapes | **done** -- `core/jsonstr.{h,cpp}`, both readers calling it; fixes wrong text on all platforms |
| W2 | Rotate the decision log on Windows (remove-then-rename, already the correct order) | **done** -- and the new test was checked against the previous file to be sure it fails there |
| W3 | `CreateProcess` spawn: shared std pipe, process handle, killable tree | **done** -- stderr captured, the limit enforced, the tree killed and the kill asserted; the deadline tests now run on Windows too, through harness helpers that know `sleep` from `ping` |
| W4 | Export the canonicaliser; tools decide and open the same path | **done** -- `tools::canonicalPath()`, `edit_file` opens that, and the test that makes cwd differ from the root was checked to fail without it |
| W5 | `GetFinalPathNameByHandle` resolution, plus skip-aware harness | **done** -- reparse points resolved on Windows, Windows suite green at 148/0, and a host that cannot make a link now reports a counted skip instead of a silent `#ifdef` |
| W6 | `PERMISSIONS.md`: shells, quoting, JSON escapes, and what Windows cannot promise | **done** -- and one sentence in it had to be reversed after measuring (`/s` is not what keeps a quoted command whole; the quotes are) |
| W7 | Requests are documents: build one, then parse it | **done** -- the fault the port found in atui rather than in Windows. A `#if` added for the run_command description cost a brace, and since then every request offering a tool was invalid JSON on every platform. Found by a server's 500, misdiagnosed as the server's fault, then caught by asking the bytes. Now: `tests/json_valid.h` (a strict validator sharing nothing with the product), the schemas and the wire body checked by it, and `note()` in the harness so a failure says what it was |
| W8 | A string's display width is not its byte count | **done** -- found by `P4`, and it was not a Windows bug: `wrap.h:4` said the app never measured cells, and nine places measured a row their own way. One measure in `core/cells.h` now answers for all of them (wrapper, markdown's word split and inline column counter, table cell widths *and* their padding, `Line::width`, the title cut, the draw cursor, the input line's wrap/clip/padding/caret). Verified on the screen both ways: with the fix the transcript is tight and fills its width; with the byte count put back on one line the drift returns exactly where it was. Nine tests, and the table test had to be rewritten after it was caught comparing each row against itself |
| W9 | Ask a Windows console to stop (`SetConsoleCtrlHandler`) | **withdrawn the same day** -- installed, then measured against the screen it was for and found to have nothing to catch: Ctrl+C reaches tvision as the key `0x03` rather than as an event (no handler call under a traced tick), Ctrl+C is the copy key on this platform so it must not quit anything, and the events that do arrive end the process before the flag can be read (window closed: died with no stop line). Ctrl+Break would work and cannot be generated here. `core/signals.h` keeps the measurements; the skip in the suite names the reason |

What this deliberately does **not** include: per-file `#ifdef _WIN32` sprays
(the seams already exist and are used correctly), making POSIX do something worse
to match Windows, or teaching the tests to prefer `\` -- the internal form stays
`/` and the tests keep writing it.

## Build decisions to settle before the first configure

1. **Generator: Ninja**, settled -- but only after measuring which Ninja. VS2017's
   bundled copy is a 64-bit executable and this is a 32-bit Windows, so it cannot
   execute and CMake calls that "unknown error"; the 32-bit one from
   `py -m pip install ninja` works, and `configure.bat` runs the candidate before
   trusting it and falls back to the MSBuild generator otherwise.
2. **CMake version -- settled, and no longer a blocker.** atui asks for 3.16 and
   tvision declares `3.5...3.30`; the installed 3.31.12 satisfies both, so no policy
   override is needed. Worth remembering for later: 3.31 is the last of the 3.x
   line, and CMake 4.x drops compatibility with `cmake_minimum_required` below 3.5,
   so a future move to 4.x wants tvision's floor raised in our fork -- a one-line
   change, but not one to discover mid-build.
3. **Runtime library: `/MT` static** for release, matching how the OS/2 build
   ships one self-contained binary and avoiding the VC redist on a target machine.
   Whatever is chosen, tvision and atui must agree -- MSVC will not let them mix.
4. **One `_WIN32_WINNT` everywhere.** tvision sets `0x0600` privately while the
   19041 SDK defaults the rest of the tree to Win10, which invites mismatched
   inline headers. Decide a single value (0x0601 is a reasonable floor for the
   VS2017/Win10 phase) and define it for every TU.
5. **`UNICODE` stays undefined** unless tvision proves it needs it -- atui passes
   `char` paths around, and turning on `TCHAR` semantics halfway through is a bad
   way to find out.
6. **Language level stays C++98 in `src/`.** MSVC 19.16 will happily accept far
   more than Watcom does, so the compiler cannot be the gate. `gate98.py` runs on
   the Mac with clang and has to stay in the loop -- run it before every sync, not
   after a Windows build. Note it reports two known `tvision/tstrview.h` lies;
   those are pre-existing, not Windows damage.
7. **Work dirs**: source at `C:\Users\stash\atui`, build at
   `C:\Users\stash\atui-build` (outside the source tree entirely, so nothing
   Windows produces can look like a source file).

## The sync loop

`tvision` is a submodule (our fork, `stash763/tvision`, currently `e18590e`) and is
**not yet on the Windows box** -- the first tree copy skipped it. The whole build
needs it, so the copy has to include it.

Until key auth is settled, sync is: build an archive, `scp` it, extract. The recipe
below is the one in use, and it ships **the commit** rather than the working tree:

```sh
# Mac side: exactly what is committed, superproject and submodule, into atui/
cd /Users/stash/code/atui
git archive --format=tar.gz --prefix=atui/ HEAD          > /tmp/atui-src.tar.gz
git -C tvision archive --format=tar.gz --prefix=atui/tvision/ HEAD > /tmp/atui-tv.tar.gz
# Windows side: extract both into %USERPROFILE%, which creates atui\ and atui\tvision\
```

Two rules, both bought by making the mistake. **Ship the commit, not the tree**: a
`tar` of the working directory was 273 MB and carried `build-off/`, `build-asan/`,
`build-nothreads/`, a dozen `build-*.log` files and a `.DS_Store`, all of them
gitignored and none of them source -- and it also smuggled a file named `-`, which was
gitignored *nothing* and turned out to be an artifact of a mistyped redirect that
`git add -A` had committed. `git archive` cannot ship any of that, and as a side effect
it proves the commit is self-sufficient: if the Windows build needs a file that is not
committed, it fails and says so. **Archive with `--prefix=atui/`**: without a prefix the
members are rooted at `./`, so extracting in the profile scatters the whole tree loose
there instead of into `atui\`, which happened and had to be cleaned up file by file
(the removal was driven off the archive's own entry list, never off a hand-typed one).

`COPYFILE_DISABLE=1` still matters for any `tar` that is not `git archive`: without it
macOS ships extended attributes that Windows `tar` materialises as `._*` files in the
tree, which is what happened on the very first copy.

The Windows side is `tools/win/`, written on the Mac and synced like any other
source, following `tools/os2/build.cmd` in putting the machine's paths in a script
that says why they are what they are:

| script | what it does |
|---|---|
| `env.bat` | runs `vcvarsall x86` and puts CMake, Ninja and the tree's location in the environment. Called by the others; usable alone to get a shell that can build. Deliberately no `setlocal` -- see the note in it. |
| `configure.bat` `[--release] [--net] [--clean]` | configures `"%USERPROFILE%\atui-build"`. Network off unless `--net`. Probes Ninja, falls back to MSBuild. |
| `build.bat` `[-j N] [--keep] [--release]` | builds. `--keep` passes `-k 0` to Ninja, which turns a first pass over a new compiler from twenty round trips into one. |
| `selftest.bat` | runs `atui.exe --self-test`, looking in both the single- and multi-config places for it, and prints the binary's own build timestamp before the results. That line matters: a failed build leaves the previous `atui.exe` in place, and the suite will report a clean pass about code that does not compile. It happened -- see the W3 entry in `TESTING.md`. |

The Mac-side driver that ties sync to these does not exist yet. The plan is still
for it to be `tools/atui-win`, following `tools/atui-remote` -- which already does
sync → invoke → pull logs for OS/2 and is the pattern this project uses -- offering
`sync`, `build`, `test`, `shell`, `pull-logs`, and a Windows-specific `run-gui`
that goes through windows-mcp rather than SSH, precisely because of the console
limitation above.

## Phases

**P0 -- Get a configure to happen.** Sync the tree with tvision in it. Configure
`C:\Users\stash\atui-build` with Ninja, `Win32`, VS2017, `-DATUI_HAVE_NETWORK=OFF`
first (fewer moving parts, and `build-off/` shows the no-network configuration is
already a supported shape). *Exit: configure completes with no CMake errors.*
**Done** -- configures clean. What it took: a 32-bit Ninja, and handing CMake its
path explicitly, because searching PATH itself finds the 64-bit one it cannot run.

**P1 -- Compile.** Build tvision, then atui's objects, with `/W3`. Expect a list of
genuine errors -- this code has never seen MSVC. Fix them on the Mac, resync,
repeat. Keep the error list in `TESTING.md` as it goes; the list is the finding.
*Exit: `atui.exe` links for `Win32`.* **Done** -- links, 1.92 MB Debug, no
warnings from our sources. The list was four things, all small, all recorded in
`TESTING.md`; the suite needed the most of them, for the reason in the paragraph
above about per-suite platform branches.

**P2 -- Run headless.** `atui.exe --self-test` over SSH, both configurations
(`ATUI_HAVE_NETWORK` off then on). This is the highest-value signal available over
SSH because it needs no console: 18 test files, `tests/selftest.cpp`, compiled into
the binary, so it tests statics too. *Exit: self-test passes, or every failure is
understood and recorded rather than skipped.* **Met, and then some -- 148 passed,
0 failed** since `W5`; at the point it was first met it was 144/3 with the three
understood, which is what the criterion asked for. (That was the no-network
configuration; the same suite with `--net` is 204 passed and 1 skipped, which is P3, and
the binary now prints `self-test build: network=on|off` on the first line because a
number that changes with the configuration is not evidence until the configuration is
beside it.) This
phase paid for itself: it is the first time the suite has ever been compiled on a
non-POSIX host, and it found bugs that were not Windows cosmetic issues -- a `\u`
decoder missing from both network readers (wrong text on every platform), a
decision log that never rotated, and a policy that decided about one file while the
tool opened another. The first run was 137/7; two of those were test-portability
bugs (`/tmp` assumed; paths concatenated into JSON without escaping backslashes) and
the rest are the gap table above. Detail in `TESTING.md`.

**P3 -- Network.** Turn `ATUI_HAVE_NETWORK` on, which activates `sock_win.cpp`, and
test against `tools/fake_stream.py` running **on the Mac** as an OpenAI-compatible
server that the Windows build talks to over the LAN. That exercises the real
Winsock path -- including the Winsock-specific behaviours `sock.h:19-37` warns
about: no `SIGPIPE`, `close()` on a socket handle, `errno` not maintained,
non-blocking `connect()` returning -1 while succeeding -- without needing a model.
*Exit: a chat turn completes against the fake server; the Winsock quirks are
confirmed or corrected in `sock.h`.*

**Done**, and the file that was supposed to be the risk turned out to be the least
interesting part of it: `sock_win.cpp` compiled clean first time. Two things worth more
than that came out of the phase.

The first is that **the test harness, not the product, was the POSIX-only part.**
`tests/http_pipe.h` is the scripted responder every transport test talks to, and it
included `<arpa/inet.h>` and `<poll.h>` -- so the transport had never been *tested* on
Windows either, which no failing build had mentioned. It goes through one seam now,
`tests/pipe_sock.h`, and that seam deliberately does not reuse `src/net/sock.h`: a
harness that shares its subject's code cannot show the subject wrong, and the green
result would have been two copies of one misunderstanding. With the seam in, the first
Windows run of the transport was 202/2 and both failures were commands spelled for the
other shell -- `touch 'path'`, where cmd treats a single quote as a character and says
the syntax is incorrect -- now spelled through `make_file_command()` and
`in_dir_command()` after measuring what cmd does with each quoting and separator
(`type nul > "path"` creates the file with either separator, measured).

The second is the exit criterion met one step beyond loopback: `tools/fake_stream.py`
on the Mac -- with `--listen`, because a streaming endpoint should not open itself on a
LAN by default -- and `live: model list` and `live: chat stream` passing from Windows
across a real network to it. The other two live tests fail against that server exactly
as they would anywhere, since it has no model behind it: no reasoning deltas, no tool
call. Recorded, not hidden.

And one item in `sock.h`'s Winsock list, which had been inferred from the API, was
**wrong in the direction of danger**: the C library's `close()` on a socket handle does
not return -1 and leak, the way it does on OS/2. The UCRT treats a descriptor it does
not own as an invalid parameter and fails the process fast, 0xC0000409 -- the same code
a stack overrun reports, which is how the mistake would be diagnosed. Numbers and the
rest of it in `TESTING.md`.

**P4 -- Look at it.** Launch `atui.exe` in a console window on the desktop via
windows-mcp and drive it with `Screenshot`/`Snapshot`/`Type`. This is the phase
where UTF-8 output, the code page, and keyboard input are actually verified. What
"verified" means now that `PORTING.md` states the rule: a model answer containing an em
dash, `caf\u00e9`, a CJK character and a box-drawing run reaches the screen unchanged in
a modern console; the same answer in a legacy console with a bitmap font degrades
predictably rather than into noise; typing a non-ASCII path survives `ReadConsoleInputW`
and reaches the policy as the same bytes; and `ATUI_FOLD=1` on the same binary produces
the ASCII transcript, which is the check that the fold is a terminal property and not an
OS one.
*Exit: the TUI renders, keys land, a session is usable on screen, and the four characters
above are accounted for.*

**Measured on the desktop, 24-25 Nov 2026 (exit met).** On `WIN10TEST32B`, 1366x768,
conhost with its default TrueType face, driven through windows-mcp against scripted
endpoints on the Mac:

| criterion | what was watched | result |
|---|---|---|
| renders | menu (`File Sessions Switch model About`), header, transcript, input line, status bar showing provider and model read from `ATUI_CONFIG` | **yes**, first time on this box |
| keys land, session usable | `--ask` prompt sent, answer streamed and laid out, input line accepted typed text, `Alt-X` quit | **yes**; exit returned `EXITCODE=0` with the console's own palette and buffer restored |
| em dash | prose and fenced | **reaches the screen**; at the time it was charged 1 cell in a fence and 3 in prose, which is what led to `W8` (now fixed -- prose is tight and the paragraph fills its width) |
| `café` | Latin-1 in prose, and typed | **renders as accented letters**; typed form verified in the request body |
| CJK | written by atui, and by PowerShell as a control | **the font, not atui**: both drew empty boxes, both advanced 2 cells per ideograph. Displaying CJK is out of scope -- see *Scope: the display language is English* |
| box drawing, shades, arrows, curly quotes | `╭─╮ ┌─┬─┐ ├─┤ ╰──╯ ░▒▓█ → ← “ ” …` | **all render** as themselves |
| typing non-ASCII | `Type` sent `café — 日 ok` into the input line; request captured by `tools/dump_request.py` | **byte-exact** in the JSON body: `U+00E9 U+2014 U+65E5` |
| `ATUI_FOLD=1` | same binary, same fixture | **the ASCII transcript**: `-`, `cafe`, `->`, `+--+`, `????` for CJK -- and no gaps, folded or not, because folding leaves nothing multi-byte to measure |
| resize | window dragged to ~520x260 while streaming | **reflowed**: text rewrapped, menu intact, status bar dropped its hint text instead of garbling it |

Two things this phase needed that did not exist and now do. `tools/win/console_buffer.ps1`
reads the screen buffer of a running console program as the UTF-16 units it holds, with
`-CodePoints` to spell non-ASCII out so no code page can improve on it, and `-Out` to
write bytes; it cannot read atui's screen, and says so with the reason (see the gap
table). `tools/win/attach_probe.c` is the eight-case measurement behind that claim.
And `tools/dump_request.py` grew `--listen`, because the capture server has to be
reachable from the machine being measured.

Two lessons from instruments rather than from atui, both recorded where they bit. A tool
that prints through the console's code page **lies about non-ASCII**: the first version of
the buffer reader reported an em dash as `-` and `é` as `?`, because CP437 was in the way,
and it looked like a finding about the buffer. And a tool must not change what it measures:
setting `[Console]::OutputEncoding` inside the reader changed the *target's* console code
page from 437 to 65001, and the next reading reported 65001 as though that had been the
discovery.

Not measured here: the legacy console with a raster font -- declined, because getting into
one means changing the box's console font setting. The wrap boundary for wide characters is
no longer one of the gaps -- it is what `W8`'s tests cover, and the fix was watched on this
screen in both directions.

**The live test model (corrected -- the earlier version of this paragraph was wrong).**
`10.196.88.170:10001` lists, streams, reasons and calls tools, and both hosts are green
against it: macOS 216 passed / 0 failed, Windows 211 passed / 0 failed / 2 skipped. What
this paragraph said before was that the three live failures were the endpoint's doing, and
every part of that reasoning failed: the `curl` that "worked" was not sending atui's
`tools` array, so it differed from the failing request in exactly the one way that
mattered; and the parse error's column moving between runs is what a server reporting a
position in the **request** does when the request varies -- between tests, and between
hosts whose system prompts name different paths. The failures were atui's own. One
missing `}` in `run_command`'s argument schema, introduced by `ca4503e`, made every
request that offered a tool invalid JSON, and a server that parses its input said 500
while this document went looking for a fault in somebody else's machine. `W7` and
`TESTING.md` have the arc and the A/B.

**P5 -- Fill the Windows gaps.** Each behind its capability query, each measured
before it is claimed. Landed so far, as W1-W4 of the cross-platform work above: the
spawn deadline and the merged output (`W3`), the decision log rotating (`W2`), one
JSON decoder with working `\u` (`W1`), and the tool opening the path the policy
decided about (`W4`). Still to do, in the order the gap table gives them: symlink
containment (`W5`, which is also what stands between this and a green Windows
suite), `src/platform/screen_win.cpp` -- there is no capture at all today and CMake
has no `WIN32` branch for it, so the screenshot tool is simply absent -- plus
`clock.cpp`'s reentrant time calls, a console control handler so `Ctrl+C` does not
die mid-turn without closing the journal, and `.rc`/manifest handling, which is a
prerequisite for the XP subsystem version rather than a nicety. Symlink containment
is no longer in that list: `W5` closed it, and the Windows suite has no failures
left to close.

**P6 -- Then the older Windows targets.** In rough order of how much they can
reuse P1's work: v141_xp and v140_xp (both present; note the last SDK carrying XP
libraries was 10.0.17763 and this box has 10.0.10240/19041 plus 8.1, so whether XP
targeting actually links is an open question to probe), then Borland C++ 5.2. BC5
has both `BCC32.EXE` and 16-bit `BCC.EXE`/`TLINK.EXE`, so Win32s-era and Win16 are
one toolchain apart. Each gets a probe harness in `tools/` first, the way
`tools/os2/probe_*.cpp` did for OS/2: measure what the compiler actually does
before restructuring anything to suit it. The OS/2 build is the template for this
shape of work -- `tools/os2/build.cmd` is 926 lines of learned facts, and it did
not get written in one go.

Landed so far, all of it from this Linux box against an installed BC5 (the Wine
prefix `Win32`; `tools/bcc/bcc-run.sh` drives the 32-bit target and
`tools/bcc/win16.sh` the 16-bit one, each documented with what it measured):

*The era build, `bcc32 -tW`.* 246 of 246 sources compile with no message at all --
tvision's 180 classic `source/tvision` files on top of atui's 66 -- the image
links (a hand-written `ilink32` line, since BC5 has no project driver for it), and
its `--judge-check` output is 14 of 14 identical to g++'s. The console TUI paints
and takes input under Wine. `tdump` reads the import table, which is how one
post-era entry point (`GetNumberOfConsoleMouseButtons`) was found and moved behind
a run-time resolution instead of a link-time one. The language gaps BC5 found are
fixed portably and each measurement is written at the site: `compat/bcc/include/`
for the headers 5.02 lacks, `core::int64` for `long long`, `core::findEntry` and
`core::clearMap` for the map and ICE workarounds, `ATUI_WAIT_FOR_ANSWERS_BOOL` for
`std::cv_status`.

*The 16-bit target, `bcc.exe -tW`.* 193 of 246 compile clean, and the failures are
three known things rather than a wall: two files of tvision's (`tvcursor.cpp`,
`tvwrite.cpp`) that `#error` asking for their 16-bit ASM siblings, and
`tprogram.cpp`, whose `resizeScreen` calls `allocateScreenBuffer` and
`freeScreenBuffer` -- declared only in the `__FLAT__` branch of `hardware.h`. The
application layer fails for two reasons only: it is told it is Win32 (the socket
and thread arms branch on `_WIN32`), and 16-bit Borland C++ has no 64-bit integer
type at all. `<windows.h>` dispatches on `__FLAT__` to a header that calls itself
"Version 3.10" with `WINVER` 0x030a, and the 16-bit libraries and startup objects
are all there (`c0ws`..`c0wc`, `cws`..`cwc`, `import.lib`).

*Windows 3.1 networking: yes, and measured end to end.* BC5 ships no 16-bit winsock
import library, which is not the same as shipping no way to the network:
`INCLUDE\winsock.h` is the Winsock 1.1 header (every prototype `PASCAL FAR`), and
`implib` builds the import library from a 16-bit `WINSOCK.DLL` -- 6,144 bytes from
a Trumpet stack, the 1.1 set plus Trumpet's `TCP*` extensions and `WEP`.
`tools/bcc/probe_win16_net.cpp` calls what the transport calls, links against that
library, and runs. Windows 10 was enough to measure that, because it ships its own
16-bit winsock (`System32\WINSOCK.DLL`, 2,864 bytes, an NE whose version information
calls itself "Windows Socket 16-Bit DLL" 3.10) and its loader finds it: with no
`WINSOCK.DLL` in the image's directory and none in `C:\Windows`, both verified absent
before each run, twelve runs in a row started and completed -- `WSAStartup` version
1.1 ("16-bit Windows Sockets", status "Running."), `socket` a descriptor, `connect`
ok, `send` 39 bytes, `recv` `HTTP/1.0 200 OK`, and the server on this Linux host
logged the same `GET / HTTP/1.0` it answered. The loopback form of the test is the
tightest one: `/h=localhost /p=18080` resolved with `gethostbyname` to 127.0.0.1,
connected to a listener on the Windows box itself, sent 35 bytes that listener
recorded, and read the reply back -- and pointing it at a wrong port produced
`WSAECONNREFUSED`, the stack answering correctly rather than the program failing
quietly. So name resolution is not a reason to keep a 3.1 build dumb either. What networking still costs is design, not toolchain: no threads, so a socket
is driven from the message loop (`WSAAsyncSelect`, or `FIONBIO` with `select`, and
`WSACancelBlockingCall` to break a blocking call); no 64-bit integer type; and a
Win16 build must not be told it is a Win32 one. Winsock 1.1 is a fourth arm of the
seam `src/net` already has three of (`sock_win`, `sock_posix`, `sock_os2`).

*Rules that only the 16-bit tools taught* (each measured, all in `tools/bcc/win16.sh`
where they apply): one toolchain is two emulators, because `bcc.exe`, `implib.exe`
and `tdump.exe` are PE32 under Wine while `tlink.exe` is a 16-bit NE that Wine hands
to DOSBox; `bcc.exe` has no `-o<object>`, so the object lands beside the source;
`tlink` cannot open a long-named object and reads the module-definition filename
through an eleven-character buffer, so a Win16 build names its objects and its `.def`
for DOS; DOSBox writes 8.3 upper-case names and its shell has no `2>&1`, so a link's
answer is `TLINK.LOG`; **an image is not proof of a link** -- `tlink` writes a
46,041-byte `PROBE_01.EXE` with twelve undefined symbols and leaves the module out of
the import table, so `win16.sh` reads the log, not the file, and the sha256 it prints
is what a transfer is checked against; small-model 16-bit C where the API and the C
library disagree about pointer size, `WinMain`'s command line being `FAR` so a near
`char *` reads the data segment instead (a parser did that and reported a peer named
`w:`), small-model `%s` being near, and `atoi` being near--handing it the far token
turned `/p=18080` into port 196, so every crossing between the two copies; and
`WinMain`'s return value not reaching the launcher (measured: 0 reported for a
`WinMain` returning 7), so a 16-bit probe is believed through its log and not its
exit code.

**And one claim here was wrong, and the reason is a rule.** An earlier entry in this
section said the 16-bit import search could not find `WINSOCK.DLL` and that the probe
only ran once a copy sat in the image's own directory. It was never the loader. **A
16-bit program's file names are truncated to 8.3** -- bluntly, not into a `~1` alias
(measured with `tools/bcc/probe_win16_start.cpp`: asking for
`wctl_long_filename.log` produces `wctl_lon.log` on disk, so two names sharing their
first eight characters are one file) -- and the probe's first log was named
`probe_win16_net.log`, so it landed as `probe_wi.log` while the search looked for the
name the program had asked for. "No output" was output under a different name. The
apparent fix was the same artifact in a costume: the edit that moved the log beside
the module also renamed it `PROBE.LOG`, which fits in 8.3. The image had loaded, and
winsock had answered, from the first run.

Two consequences that are not documentation tidies. For the port: every file the
16-bit build creates -- configuration, journal, decision log, temp -- has to be
8.3-legal and distinct in its first eight characters, because that is all the name it
gets. For the method: a 16-bit image that genuinely fails to load is silent (no dialog
to rely on, nothing in the event log), which is precisely why a missing file gets
checked against the name 8.3 allows, and a run gets checked against the binary's
sha256, before anything is blamed on the loader.

*The gate this is safe under.* Nothing here moves until the Linux gates (three
configures plus the selftest), the era sweep, and the OS/2 build are all green, and
the two real targets are re-run: MSVC 14.16 on the 32-bit Windows 10 box took 664 of
664 files identical, built 284 of 284, self-test 159 passed / 0 failed / 2 skipped,
`--judge-check` 14 of 14; OS/2 (Open Watcom 1.9 on `GPCVM`) took 66 of 66, links,
runs, `--judge-check` 16 of 16. Wine is not a Win98 console and NTVDM is not
Windows 3.1: what those give is a compile-and-link answer plus a run answer from the
loader that is actually there.

**P7 -- A Windows GUI front.** The Windows console front (P4) is the whole
program: it reads the console input buffer, writes the console screen buffer, and
blocks in `ReadConsoleInput`. There is a second shape to atui's front on the
shelves -- `atuipm`, the OS/2 Presentation Manager build, which is one hardware
translation unit answering `THardwareInfo`'s 28 members for a window instead of a
console, an eyes file that paints the tvision buffer into that window, a message
loop standing where `readConsole` was, and one native dialog per kit dialog. The
Windows equivalent is that file over USER32 and GDI, and it is the route to
Windows 3.1 as well: the same driver shape with `WIN16` headers, since tvision's
classic driver already covers both.

Decided, with the reason:

*Generalise the PM seams; do not add a Windows-only kit.* `THardwareInfo::windowed()`
is the run-time switch and stays the only one; `gPmDialogs` is one native-dialog
kit shared by both windowed fronts, grown one dialog at a time and null-initialised
so an unimplemented dialog says so rather than lying. Nothing in `src/` asks which
window system it is in.
*Win32 first, Win16 second.* The Win32 GUI front builds with the compiler whose
whole path is already proven end to end (BC5 `bcc32 -tW`, and MSVC once the classic
layer is measured there -- a separate question, not assumed). The 16-bit build reuses
the driver shape once it exists.

`tools/bcc/probe_winui.cpp`, built by `tools/bcc/bcc-run.sh gui-probe`, answered the
questions a plan cannot: how the GUI image is linked by hand, what `WinMain`'s
declaration has to say (`extern "C" int APIENTRY`: `-tW` pre-declares `__stdcall`,
and a hand-linked `c0w32.obj` wants the undecorated name), whether
`MsgWaitForMultipleObjects` exists in this SDK and works (it does, 258 after 47 ms --
the primitive `waitForEvents(timeoutMs)` needs, since a windowed front cannot block in
a console read), and what the key model is (`WM_KEYDOWN`'s `wParam` is the virtual key,
the scan code is in `lParam` bits 16..23 for `WM_KEYDOWN` and `WM_CHAR` alike,
`WM_SYSCHAR` is the Alt channel, and injected Unicode arrives as vk `E7` with scan 0,
so the character channel has to be `WM_CHAR` and cannot be rebuilt from key events).

The measurement that decided a design point: a cell is whatever the platform's fixed font
says it is, so geometry is read from `TEXTMETRIC` at start-up and never assumed. (The
first draft of this paragraph quoted grids measured by painting a grid out of a memory
bitmap; that probe was dropped before it proved anything, and the numbers a real window
gave are in the run log further down. What is kept here is what the probe did measure.)
Two header gotchas live in the same place: BC5's Win32 `TEXTMETRIC` is the Windows 3.1
struct with no `tmFaceName` (ask `GetTextFace`), and `CS_KBTABLES` is `CS_KEYCVTWINDOW`
under that header -- a style for a keyboard-layout window, which this front wants no part
of.

The first increment is built and running: `tvision/source/winui/hardwwin.cpp` answers
`THardwareInfo` for a window, `tools/bcc/tvhello.cpp` is an application written once for
either front, and `tools/bcc/bcc-run.sh gui-build` compiles the classic layer plus that
pair and runs the result. Three files carry the shape: `hardware.h` gates the Borland
console inline bodies off on `ATUI_WINUI` -- a build-wide mark, not the driver's own,
because an image with one TU compiled without it would hold an inline console call that
no windowed driver is ever asked to satisfy -- and `keycvt.h` holds the four key
translation tables so that both fronts mean the same thing by construction rather than
by copy. The front sits in `source/winui`, outside the glob every build of the layer
uses: written into `source/tvision`, a second front is linked into every console image
and collides with `hardwrvr.cpp` over the `THardwareInfo` statics, and a Linux configure
measured itself picking it up for a g++ target before `source/CMakeLists.txt` said
otherwise. Era sweep 246 of 246 clean with the tables extracted into the shared header;
Linux fresh configure, three build directories and the selftest green.

What the targets answered. Wine, image `16ca8b24…`: the fixed font is Courier 8x13, the
driver asks for a 640x325 client area for an 80x25 grid and gets exactly that,
`ATUI_COLS=40 ATUI_ROWS=12` gives a 320x156 client and a 40x10 desktop to tvision, and
`ATUI_COLS=999` is refused in the log with the default kept rather than being ignored
silently. The Windows 10 box, image `42a76465…`: a real window painting the box-drawing
glyphs, the palette and a dialog frame; the font is Fixedsys 8x15; a typed `Hello9`
arrives as key codes `48 65 6C 6C 6F 39` with shift state `0x0200` on the capitals, and
mouse move, press and release arrive with cell coordinates and `mbLeftButton`; when the
application finished the driver's destructor wrote its last line, so the shutdown path
works on a target that is not emulating anything.

Three bugs surfaced first, all mine, all found by running it rather than reading it, and
a fourth came with the exit paths further down:

* `ensureShadow()` sized the shadow from the dimensions the shadow *had* rather than the
  ones the grid has, so the first allocation was `new uchar[0]` and the `memset` after it
  wrote a screen's worth of bytes past the end. The crash appeared pages later, inside a
  different allocation, with no line in the driver's log pointing at any of it.
* The constructor asked `CreateWindow` for `cols*cellW` by `rows*cellH` *before* it had
  measured the font, so it asked for zero by zero and the window manager answered with
  its default. The logged grid was the window manager's choice -- 80x25 on one target,
  80x28 on the other, from one binary -- and nothing in the log looked wrong, because
  every number in it was honest about a question the driver had not asked. Font first,
  grid second, window third, and the log now prints the request next to the answer.
* `WM_SIZE` called the measuring helper, which assigned the new grid: the grid moved out
  from under a shadow that had not been reallocated and an application that had not been
  told, under a comment saying the grid stayed put. The interim answer was to report what
  the new client area would hold and keep drawing what was allocated; going through to
  `resizeScreen` properly is further down.

Then the target again, with the fix, transferred over ssh and hashed against the build
(`c150a740…` for the geometry and the input, `9c9524d2…` for the exit paths -- that build
is the one where a harness can be made deaf on purpose). The driver asks for a 640x375
client for an 80x25 grid and gets exactly that, in a 656x414 window: `AdjustWindowRect` is
right against a themed Windows 10 frame, whose non-client part is 16x39. Typing `Hello9`
again gives `48 65 6C 6C 6F 39` with `0x0200` on the capitals, and the driver's own line
for the last of them reads `vk=231 scan=00 ch=39`: the virtual key of an injected
keystroke is meaningless (0xE7) and the character still arrives, which is what the
`WM_CHAR` channel is for. Dragging the window
to 900x600 logs `size 884x561 would hold 110x37; drawing 80x25 until a resize reaches
tvision`, and the strip of client area the grid no longer covers is the console's colour 0
rather than whatever the window manager had there.

Closing the window is worth its own sentence, because it is the one path where a
windowed front can strand an application: the close box destroys the window, the driver
injects Alt-X, tvision's hotkey table turns it into `evCommand`/`cmQuit`, the application
sees `quit seen` and exits, and the driver's destructor writes its last line. Measured
with a harness deliberately deaf to that key (`tvhello`'s `ATUI_IGNORE_QUIT`): the
injected key arrives, is refused, five seconds later the driver logs `force exit` and the
process is gone -- and nothing runs after `ExitProcess`, so the destructor's line never
appears on that path, which is why every log line is flushed as it is written.

That run exposed a fourth bug. `PostQuitMessage` does not merely post a message: once it
has been called in a thread, `MsgWaitForMultipleObjects` returns immediately, forever, so
with the window gone the wait loop was not waiting -- it went through 6000 round trips in
under a second, burning a core precisely while the grace period counted down, on hardware
where that is the machine stopping. The wait is now a real short sleep once the window is
destroyed, which is also what made the five-second grace measurable at all. The harness
learned something adjacent: a bound counted in polls is only a timeout if each poll costs
what the comment says, which is why `tvhello` bounds by clock now.

Resize then followed, and it went through a door that was already in the layer:
`TProgram::resizeScreen` exists for the PM front ("the one backend that can grow a
screen", its comment says), so the Win32 window uses that and the order `hardwspm.cpp`
uses -- work out the grid the new client area holds, retell the driver, reallocate the
shadow, and only then tell the application, because `resizeScreen` allocates the
application's buffer from the hardware layer's numbers and redraws through `screenWrite`,
which has to land in the new shadow rather than the freed one. `WM_SIZE` also arrives
during `CreateWindow`, before there is an application, so the null test there is a
window's ordinary first size and not defensive padding; `SIZE_MINIMIZED` is refused,
because rebuilding the screen for an icon-sized client area prepares a screen nobody can
see. `WM_GETMINMAXINFO` now keeps the window between the driver's own smallest and largest
grid, so the window manager cannot drag it to a size the driver would answer by drawing
outside the client area.

Measured on both hosts with a harness that resizes its own window -- `ATUI_RESIZE_TO`,
because a path reachable only by somebody dragging a title bar is a path that quietly
stops working. The target grows `80x25 -> 110x37` while the application reports `grid now
110x37, desktop 110x36`, and shrinks to `54x17 / 54x16`; the status line spans the new
width in both directions, the dialog clips to what fits, and none of the previous screen
is left showing. Wine agrees with the same binary at its own cell size.

Reaching that path cost a build fix first. `gui-build` decided a compile had worked by
asking whether the object file existed -- and a failed compile leaves the object from the
last time it worked sitting there. The result was a clean link and a window still printing
the message from code two changes behind, which is the same failure this port keeps
meeting from the other side: a measurement that is not false but simply not about the
thing being measured. The object is deleted before the compiler runs, and an `Error` line
fails the build instead of earning a note.

The clipboard was next and it turned out to be the smallest step so far, which is worth
saying plainly: `CF_OEMTEXT` through `OpenClipboard`/`EmptyClipboard`/`SetClipboardData`,
the console front's five calls, and both directions work. The one deliberate difference
from `hardwrvr.cpp` is that it reaches those through pointers resolved at run time and
this front calls them directly -- that driver has to survive console configurations where
an export may be missing, while a windowed image has already bound itself to USER32 to
have a window at all, and these five are older than that library's name. What was copied
is the discipline: `GMEM_MOVEABLE`, ownership passes to the system at `SetClipboardData`
so the local handle is set to zero there rather than freed twice, the block read back is
locked only for the duration of the accept callback, and `CloseClipboard` on every path
out.

Measured with the two processes that have to agree, on both hosts. Reading: an outside
process put text on the clipboard, the target's driver read it as
`clipboard: read answered 1, 22 byte(s) [seeded-from-outside-42]` -- the byte count of the
seed, not of something cached. Writing: `written-by-atui-on-win98-target` was written and
read back by a process that knows nothing about tvision, and the format enumeration on the
target answers `OemText: True` *and* `UnicodeText: True`/`Text: True`, because the system
generates those from an `CF_OEMTEXT` owner automatically -- so modern applications paste
what this front stores even though only the OEM format was offered. Wine agrees in both
directions with the same binary (`xclip` seeds, `xclip` reads back).

One thing that follows and is not fixed here: the clipboard is owned by the process while
it holds it, so after the application exits the text is gone from the outside reader.
That is normal Win32 behaviour and the same as the console front's, and whether a
windowed front should keep ownership alive (`EmptyClipboard` with `SetClipboardData` and
then a delay-render, or leaving the data after `CloseClipboard`) is an application
question, not a driver one. A Win16 front will not inherit this shape either: a 3.1
clipboard has no `CF_OEMTEXT`, so the format question gets asked again there rather than
recompiled.

The first native dialog went in through the seam `atuipm` had already cut, which is the
reason it was small: `dialogs.cpp` beside the driver installs a kit into the
application's `gPmDialogs` pointer when the driver's window is born, every field it has
not implemented stays null, and the application's tvision path runs for those. The kit is
the PM kit field for field on purpose -- `windowed()` is the runtime switch, and one
application asking the same question of whichever native front it is linked with is what
keeps the two honest about each other. The first field is `about`, and it is a
`MessageBox`: a message box is a dialog and an About is a message, which is how the
application's own comment describes it and how `pmdlg.cpp` implements it with
`WinMessageBox`. That was the reason rather than a preference -- at the time this was written
this build had no resource compiler in it, and the dialogs with lists and fields need a
template; the entry below, from the same day, measures one.

Measured on the Windows 10 target with image `dd234906…` and on Wine with the same code:
the box opens owned by the frame, stays there for two minutes with nobody in front of it,
and a real click on OK returns `IDOK` with the application resuming its event loop
afterwards -- mouse events arriving at the same cell coordinates as before the box. The
hazard the OS/2 front guards with `pmNoteDialog()` (deferring resizes while a dialog count
is up) was tried rather than assumed: with the box open, the frame was moved twice from
outside, and each move ran the whole resize path from the driver's own window procedure --
`resize: grid 80x25 -> 123x40`, then `-> 50x17`, repaint included -- and the application
came back normally when the box was dismissed. So a message box needs no deferral here.

Getting to that measurement needed a trace, because the first runs appeared to show a
modal box dismissing itself in 66 ms. The cause was the harness: its dismiss helper
checked for the dialog before it waited, so it closed the box as soon as it saw it. The
fix is a diary -- `dismiss.log` says present at 0 ms, posting at N, gone at N+50, and
"gone by itself" when that was not our doing -- and `winuiTraceFrameMessages()`, which
logs the frame's messages while a dialog is up, since a box's own messages belong to the
system's dialog procedure and never come to this file. That trace is what showed the frame
painting normally underneath a modal loop, which is the fact the paragraph above rests on.

The driver gained two named offers for the dialog unit -- `winuiFrameWindow()`, because a
dialog needs an owner to sit above the right screen, and `winuiLog()`, which the driver's
own static `winLog` became, so a dialog's lines and the driver's interleave in one file
instead of two that have to be read side by side.

Gates for the increment: era sweep 246 of 246 compile clean; a fresh Linux configure with
the new file in the tree proves `winui/*.cpp` stays out of every target, and the three
build directories plus the selftest pass; the OS/2 Watcom build, whose input set none of
this touches, is green (rc 0, build id `875f`).

The claim in the two paragraphs above -- that this build had no resource compiler -- lasted
about an hour, and the toolchain question is now measured rather than assumed. `brcc32`
runs, and it takes the Microsoft RC dialect with named constants from `<windows.h>`, which
is the opposite of the box's RC/2 and means the two fronts' templates are deliberately
*spelled* differently rather than gratuitously. The template reaches an image through
`tlink32`'s sixth group (objects, exe, dll, libs, stats, resources), which is how Borland's
own `EXAMPLES/DLLMIX/makebc.mak` spells it.

Three traps in getting there, each with a symptom that did not point at the cause. `brcc32`
wants a bare output name: `-foZ:\dir\out.res` produced `tmpdirout.res` in the working
directory with the separators eaten. `bcc32` does not want a `.res` on its command line at
all -- that goes to the compiler, which says `Illegal character '' (0x0)` twenty-six times --
and passing it after `-L` is worse than failing, because the image links and runs and
`FindResource` answers 1812, `ERROR_RESOURCE_DATA_NOT_FOUND`: a clean link containing
nothing. And the name list has to arrive as a raw command tail; under wine any argument
containing spaces is quoted and `tlink32` reads the whole quoted string as one file name,
so the link goes through a `.bat` run by `cmd` -- which is also how a make on an era box
would hand it over. `cw32.lib` must be named explicitly or the startup object's own
`__startup` and `__ExceptInit` come out unresolved.

Measured on the Windows 10 target with both a hand-built image (`e65def35…`) and the one
`tools/bcc/bcc-run.sh res-probe` produces (`3b604996…`), which agree line for line:
`FindResource: found`, `190 bytes, dialog template 220x140 units`, a listbox found by its
identifier and populated with two items read back as `second item`, and
`DialogBoxParam returned 1 (IDOK is 1)`. The About box stays a `MessageBox`: that is what
a message is, and this measurement is about the dialogs that are not.

`switchModel` is the kit's second field and the first dialog this front builds from a
template: the application's provider list, the active one marked, OK and Cancel.
`dialogs.rc` is the Microsoft RC dialect with named constants; `dlgres.h` holds the numbers
the controls are known by, shared by template and code because a disagreement between them is
not a compile error -- the dialog is built from the template's number, the code asks for its
own, and the answer is a null window handle at run time. `gui-build` compiles the `.rc` and
links it in `tlink32`'s resource group, and fails the build if the dialog's caption is not a
UTF-16 string in the resulting image, because a linker that says nothing is not evidence.

The application's half is the same four functions the PM front calls -- `pmModelCount`,
`pmModelLabel`, `pmModelActive`, `pmModelChosen` -- so the list, the mark on it and the switch
itself stay application knowledge. One behaviour is PM's rather than this front's own: with no
models at all the kit declines and answers 0, since an empty box would be an argument between
two native fronts about a state the application can reach (a config with no providers).

Measured on the Windows 10 target with images `7cbf34a0…`, `3f254e32…` and `0aaa51d4…`, the
last two differing in comments only from `977551a6…`, which is what the gates build:

- a real click on a row and a real click on OK: driver `accepted row 3`, application
  `model: chosen 3 [some-other-provider-with-a-longer-name], was 1`;
- a real double click on a row: `accepted row 0` through `LBN_DBLCLK`, and the application
  switched to `atui-primary`;
- a real click on Cancel, the close box, and the Escape key: `answer 2` each, with no change;
- ninety seconds with nobody in front of it: still open; closed afterwards, application
  resumed;
- the frame could not be resized by clicking while the dialog was up. `IsWindowEnabled`
  answered False for the frame, and a real click on its Minimize button did nothing -- a
  modal dialog disables its owner, so the frame-resize test the About box entry describes had
  to be driven programmatically there as well as here;
- driven programmatically, it moved twice under the open dialog: `80x25 -> 135x38 -> 60x17`,
  a repaint at each step, dialog open throughout (381 s), and Cancel then closed it with the
  application resuming normally;
- the dialog did not follow its owner: after the frame shrank, the box hung over the frame's
  bottom edge. A system dialog is positioned once, at creation. Nothing here needs a
  follow-motion hook, and nothing would notice if a later dialog wanted one.

Wine runs the same image with the helper posting the messages the controls post when clicked,
which is what makes the accept path testable on a machine with no remote driver pointed at it:
refuse; accept keeping the active row; accept row 3; accept row 0; OK with nothing selected
(stays open, `accepted with nothing selected`, no `closed` line); and no models at all
(`declined, no models`, answer 0, no dialog at all). The helper's `none` action -- record but
never act -- exists because the first target run lost its measurement to a race with the
helper closing the box at 90 seconds. A test with two actors and no referee is not a test;
every accept and refuse on the target is now a click.

One measured fact changes how the rest of these dialogs should be written. Text enters
a control through an A call, and A calls read bytes with the ANSI page rather than the
OEM page: on the target, `GetACP` 1252 and `GetOEMCP` 437, a row fed to `LB_ADDSTRING`
containing byte `0x80` came back through the accessibility interface as `U+20AC` --
the euro sign CP1252 makes of that byte. Code page 437's reading of `0x80` is `U+00C7`,
a C-cedilla; this entry first called it an e-acute, which is `0x82`, and the mistake
is exactly why `tools/bcc/cprobe.cpp` exists: the tables are not memorable and being
confident about them is not a measurement. The driver's own painting is immune because it
converts CP437 to UTF-16 itself and calls `ExtTextOutW`. A dialog meant to show what the
grid shows has to make the same conversion and use the W entry points, which meant this
front's `MessageBoxA` and `LB_ADDSTRING` were already a little wrong for text above 0x7f.
Provider names and prompts come from a file the user writes, so it is not hypothetical,
and it is better fixed before more dialogs are written in the A dialect. The entry below,
from the next day, is that fix.

Gates: era sweep 246 of 246 compile clean; three Linux build directories plus the selftest; a
fresh configure proves `winui/*.cpp` stays out of every target; the OS/2 Watcom build answers
rc 0, build id `0f65`.

Dialog text now goes through the W calls, which is the fix that note asked for, and the
instrument for it is a read rather than a look. `ATUI_READBACK=N` in the harness sends
`LB_GETTEXT` through `SendMessageW` for row N when the dialog appears and writes what
comes back as code points. Reading the control instead of photographing it matters: a
screenshot is a claim about a font as much as about a string, and the two came apart in
this very increment (below). The read is done from the helper thread in the same process,
so it needs no desktop -- the target was behind its lock screen for the measurement and the
number arrived the same.

The before number is in the note above. The after number, same target, same row (`accent ` +
`0x80` + ` row`), image `2013c7db…`: `0061 0063 0063 0065 006E 0074 0020 00C7 0020 0072
006F 0077` -- `accent `, then `U+00C7`, the C-cedilla code page 437 makes of that byte,
which is the glyph the grid behind the dialog paints for it. The run logs the machine's
two pages beside the number (`ANSI code page 1252, OEM code page 437`), because a code
point quoted without the page it was converted against is a number without a question.
`tools/bcc/cprobe.cpp` is the reference that settles such questions without memory: it asks
`MultiByteToWideChar` with 437, `CP_ACP` and `CP_OEMCP` for the bytes this front uses and
prints the answers, and the target and the wine prefix agree byte for byte.

`winuiTextToWide` lives in the driver, beside the `cellsToWide` that painting converts with,
rather than in the dialog unit, because "the front's text is CP437" is one fact about the
front and a second copy of the answer is how a dialog comes to disagree with the screen
it belongs to. It converts through code page 437, warns once and widens byte-by-byte if
the system refuses that page, and says so when it truncates. `winAboutDialog` converts
and calls `MessageBoxW`; the model list converts each label and calls `SendMessageW` with
`LB_ADDSTRING`; `DialogBoxParamA` became `DialogBoxParamW`. On that same target image the
dialog paths still do what they did before the change: close box gives `answer 2`, a posted
row selection and `IDOK` give `accepted row 2` with the application logging `model: chosen
2 [local-7b], was 1`, and OK with nothing selected is still ignored with the dialog left
open. About opens and closes with `answer 1`. Wine runs the fuller matrix -- accept keeping
the active row, and no models at all declining with answer 0 -- against the same code.

Two facts from the same runs. `MAKEINTRESOURCE` follows the A dialect in BC5's headers, so a
template id passed to a W call has to be `MAKEINTRESOURCEW`; the compiler refuses the mix,
and should, since a resource number that arrives widened one way and read the other is a
null handle at run time rather than a diagnostic. And the helper's `ok` action dismisses a
dialog built from a template but does nothing to a system message box: the box's procedure
wants its own button, and `close` is what ends a one-button message box (answering `IDOK`,
so it measures the same thing). Worth recording because the About box looked briefly like
a hang.

The last fact is a limit rather than a bug, and the screenshot that found it says something
about instruments. Getting the code point right is as far as a dialog goes: a dialog draws
with the desktop's UI font, and that font carries no box-drawing characters. The About
box on wine, enlarged, reads `accents Çüé and box` followed by eight empty boxes --
the accents correct, from bytes `0x80 0x81 0x82`, and the `0xB0..0xDF` sample arriving as
`U+2591..U+2580` correctly and drawing as nothing at all. A dialog is not the grid, and this
front should not promise that it looks like one.

Gates: era sweep 246 of 246 compile clean; three Linux build directories plus the selftest;
the windowed image builds and runs (`a34dfce1…`) with the dialog matrix green on wine;
the OS/2 Watcom build answers rc 0, build id `ba0a`.

`theme` is the kit's third field and this front's second template: two radio buttons over
the application's palette. `DLG_THEME` is the same four controls and the same words as
`tools/os2/atuipm.rc`'s 901 -- "Color theme:", Classic, Dark, OK, Cancel -- and the same
seam: `pmThemeCurrent()` says which radio is checked, `pmThemeApply()` is the whole of what
the tvision picker's OK button did (set it, re-render in the new palette, save it), and
nothing in between knows what a theme is. `CheckRadioButton` rather than PM's two
`BM_SETCHECK` calls, because it settles which button the group considers selected as well
as which ticks, and `BS_AUTORADIOBUTTON`'s either/or works on the group; `WS_GROUP` opens
that group at the first radio and closes it at OK, since leaving the push buttons inside it
gives a keyboard whose arrow keys walk from "Classic" into "OK".

What a kit field answers is fixed by the application rather than by the front's taste, and
it is worth stating where the code says it: every call site in `app.cpp` reads
`if (gPmDialogs && gPmDialogs->field && gPmDialogs->field()) return;`, so non-zero means "a
native dialog appeared, do not draw yours" and zero means "I have nothing for this". It is
not "the user accepted". `switchModel` refused correctly before this -- a cancel answered
1 -- but answered it with a literal, which is the wrong fact to state out loud, and the
wrong fact stated directly is how a later edit makes it wrong for real. Both dialogs now
answer a flag their procedure sets in `WM_INITDIALOG`, which is `pmdlg.cpp`'s `gDlgShown`
for the same reason: a template that fails to load never reaches a procedure,
`DialogBoxParamW` returns -1 at once, and a wrapper claiming "shown" for that would suppress
the tvision fallback on the strength of a claim this front could not keep.

Measured on the Windows 10 target with image `878e7a68…` (the committed image `3a86b554…`
differs from it by a comment) and on wine:

- refusing answers 1 with the theme unchanged -- the answer is about the dialog, and a run
  that said 0 here would be the application drawing its own picker after a Cancel;
- accepting what the dialog was told applies that theme: `theme: applied 0 [classic], was 0`;
- clicking Dark from a classic start applies dark, with the group read back as
  `0=clear 1=checked`; starting dark and clicking Classic applies classic, read back as
  `0=checked 1=clear` -- the direction a run that starts classic cannot see, which is why
  the harness grows `ATUI_THEME_START`;
- the driver's log puts a full repaint *between* `dialog: theme accepted` and
  `dialog: closed`, so the frame paints underneath its own modal dialog while the kit call
  is still blocking the application's event loop. That is the question the harness can ask
  and the palette cannot: it has one palette, so it measures that painting runs, not that a
  theme looks different;
- a UIA walk of the open dialog on the target lists the five controls with their captions,
  ampersands stripped for display, in a window of 300x166 at 34,57.

Two limits of the method belong with those numbers. The clicks
in the measurements above are messages the controls post -- the harness's `BM_CLICK` and
`WM_COMMAND` -- and this dialog has *not* had the real-pointer treatment `switchModel` had,
because the target's session locked itself mid-run and every input API then answered no:
`SetCursorPos` fails and reports the cursor at 0,0 while `LogonUI` is up, which is a clean
way for a machine to say it is not available. And the harness's radio finding is by window
class and style rather than by control number, since a rig that hard-codes the numbers
inside the unit it tests can pass against a version of it it is not running.

Gates: era sweep 246 of 246 compile clean; three Linux build directories plus the selftest;
a fresh configure proves `winui/*.cpp` stays out of every target; the OS/2 Watcom build
answers rc 0, build id `2c1d`.

`settings` is the kit's fourth field, and it changed the front rather than just adding a
dialog: it is the first one the user can *type into*, and text leaving a control needs the
conversion the other way. `DLG_SETTINGS` is three numeric fields with their ranges written
beside them, the permission either-or-three, and the judging model. The ranges come from
`pmSettingsSnapshot()` rather than being written into the template, because the hint text is
supposed to say what the application accepts and not what the template author guessed. A
build with no agent hides the agent's radio and the judging fields, and OK then changes none
of them; the driver logs how many fields it showed, which is how "hidden" is distinguishable
from "shown and ignored".

The numeric fields keep the tvision editor's rule, as `pmdlg.cpp` keeps it: a field with no
digit in it at all leaves that setting alone, and counting starts at the first digit. It is
a strange rule in a native box, where an empty field looks like a mistake the program should
have caught. It stays strange here because three dialogs with three opinions about what an
empty box means is three ways for the same OK button to lie, and the tvision dialog and the
PM dialog both already keep it.

`winuiWideToText` is the new function: read the control through `GetDlgItemTextW`, convert
into the front's bytes, hand the application CP437 rather than the ANSI page. What it
measured is the part that had been assumed. The first version treated a zero return from
`WideCharToMultiByte` as "something did not map" and logged then. On the first run a
character with no CP437 byte arrived, came back as a question mark, and produced no log line
at all -- because the function substitutes the default character and *returns success*. It
fails only with `WC_NO_BEST_FIT_CHARS`, or on a bad argument. The truth is in the last
parameter, so the code passes a flag and reads it.

Measured on the Windows 10 target with image `49e25951…`, and on wine against the same
code:

- refuse: no `applied` line at all, and `answered 1` -- the dialog appeared, which is the
  whole of what the kit answer means;
- accept without touching anything: applies what it opened with, bytes and all;
- empty the prompt-height field, accept: applies 5, the value it opened on -- the rule, not
  the widget;
- type `8`, accept: applies 8; type `x8y`: applies 8, counting from the first digit;
- type e-acute into the judging-model field: the application receives
  `6D 6F 64 82` -- `mod` then byte 0x82, which is what code page 437 makes of U+00E9, the
  byte the grid would draw -- and no warning, because nothing failed;
- type U+4E2D twice: receives `3F 3F`, and the log line `some character(s) of 2 are not in
  code page 437: wrote ? for them`. This is the outbound counterpart of the inbound
  C-cedilla measurement, and it is the first time the front has had to say *no* to a
  character rather than translate it;
- click the agent radio: `mode 2`;
- the no-agent run: `7 field(s) shown` against 11, `mode 1` kept unchanged.

Two limits belong with those numbers. Typing was done by `SetWindowTextW` with code points
named in hex, not by keystrokes: that measures the control-to-application path, which is what
the conversion is, but it does not measure a keyboard layout or an input method delivering
those code points in the first place, and nothing here claims it does. And the accept and
refuse paths are again the messages a click posts -- the target's session locked during the
theme work and has not come back, so this front still owes a real-pointer pass across all
four dialogs. The measurements above are the ones that do not need a desktop; that
distinction is the reason it is written down rather than assumed away.

Gates: era sweep 246 of 246 compile clean; three Linux build directories plus the selftest; a
fresh configure proves `winui/*.cpp` stays out of every target; the OS/2 Watcom build answers
rc 0, build id `9e35`.

`undo` is the fifth field this front has answered -- seventh in `PmDialogs`, with `prompts`
and `providers` still unanswered ahead of it -- and its fourth template: the journal list
with two verbs and no OK. Same five parts as `tools/os2/atuipm.rc`'s 905 -- header, list,
Restore, Discard, status line -- over the same seam: `pmUndoCount()`, `pmUndoLabel()` and
`pmUndoHeader()` fill the box, `pmUndoNeedsConfirm()` and `pmUndoQuestion()` are the
permission policy the tvision path applies to a restore, and
`pmUndoRestore()`/`pmUndoDiscard()` do the work and report back through `msg`. A row is an
ordinal, a path and a clock, and the dialog has no opinion about what any of them mean.

Two things in it are not widgets. The first is row identity: an entry is named by the number
its row's text opens with, as in tvision and `pmdlg.cpp`, and the template deliberately has
no `LBS_SORT`. A sorted list box would put `10.` above `2.`, and the box would then display
one file and restore another on any journal past nine entries. Measured on the target with
eleven entries: display row 10 reads `11. include\atui\core\format.h` and restores exactly
that file. Using the display index would have answered correctly right up until something
sorted it, which is the shape of bug worth paying a parse for.

The second is the nested modal box. Both verbs can ask a question, so a message box sits
above a modal dialog above a disabled frame, and a message box disables its owner -- so the
harness reads the enabled state of both windows at three points, from outside the driver:

- while the box is up: `dialog disabled, frame disabled`;
- after it closes: `dialog enabled, frame disabled`.

The frame is not left clickable by the box on its way out, which is the failure this
arrangement invites. Restore asks only when the application's own rules would not let it
write that file -- so a policy that protects `.env` protects it from this box too -- Discard
asks always, and both default to No, matching tvision's answer buttons and `pmdlg.cpp`'s
`MB_DEFBUTTON2`.

Measured on the Windows 10 target with image `571d55fc…` and on wine against the same code:

- refusing changes nothing and answers 1;
- Restore with no row chosen says `Pick a row first.` and stays open;
- row 0 with No answers 7 (`IDNO`), says `Not restored: you said no`, restores nothing;
- row 0 with Yes restores; row 1 needs no question at all, which is the policy arriving
  rather than the widget responding;
- Discard with Yes leaves two entries where there were three, and the driver's own refill
  logs `2 row(s)` -- the only proof offered that the list came back from the journal rather
  than being redrawn;
- a switched-off journal opens with 0 rows and the header that explains it, and Restore
  there says `Pick a row first.` like any other empty selection;
- the header *wraps* into its two rows: a Win32 static word-wraps where tvision's
  `TStaticText` clips, so the two-row space tvision gives up front is paid for the same way
  here and used better;
- the widest row is measured in the list's own font and handed to `LB_SETHORIZONTALEXTENT`:
  521 px of text in 445 px of list on the target (428 px once the scroll bars exist), 430
  in 377 on wine. Either number alone means nothing; together they say the scroll bar is
  the size of the content.

Then the survey, which found a bug in work already pushed. The harness now reads every
control of an open dialog -- class, caption, and whether the window the resource compiler
built carries `WS_TABSTOP` -- and switch-model's list box did not. A keyboard user could Tab
from the hint straight to OK, be told `accepted with nothing selected`, and be unable to
choose a model at all. Every test written against that dialog had clicked it, which is
precisely the class of defect a click-driven rig cannot see and a user reports as "awkward".
One word in the template fixed it, and the survey reads 3 of 4 controls reachable on both
machines, the hint static being the only thing left out.

The other three dialogs came out correct and were left alone, for a reason worth recording
next to the counts: only the first button of a radio group takes a tab stop, and
`CheckRadioButton` moves that stop to the selected button. Settings, opened on mode 1, shows
the stop on `In-project work is fine`; theme, opened on classic, shows it on Classic. So 9 of
23 and 3 of 5 are the templates being right, not two more bugs waiting. A classic `DIALOG`
also adds `WS_TABSTOP` to `EDIT` controls by itself -- settings' five fields are reachable
without being told -- which is why only the list box needed the word.

Three limits of the method, because two of them cut across everything above. Tab is a posted
key message reaching the dialog manager's `IsDialogMessage`, which is what a keystroke
becomes but is not a keyboard: no scan code, no layout. And the focus position itself is not
reported, because the only call that answers another thread's focus is `GetGUIThreadInfo`,
which arrived with Windows 2000 -- newer than the Windows 98 this port is aimed at -- so BC5
has never heard of it and importing it would link cleanly and fail to load on the target. And
the clicks and button presses in these runs are still the messages a click posts: the
target's session has stayed locked, so all four dialogs still owe a real-pointer pass.

Two fixes to the rig came with it, both found by being fooled by it. A dialog that correctly
refuses to close (OK with nothing selected) was left open until a timer killed the process,
so the run ended by signal and the kit's answer was never logged; the helper now closes it
with a line saying so, and every run in the matrix ends with exit 0. And the two-minute wait
for input is patience for a person, so `ATUI_IDLE_SECONDS` shortens it for runs that have
nobody to wait for -- otherwise twenty dialog runs take forty minutes and every one ends
badly.

Gates: era sweep 246 of 246 compile clean; three Linux build directories plus the selftest; a
fresh configure proves `winui/*.cpp` stays out of every target; the OS/2 Watcom build answers
rc 0, build id `1a3e`.

`prompts` is the fifth field of `PmDialogs` and the sixth this front answers: the instruction
file, read rather than typed, with one checkbox to call its own. The template mirrors
`tools/os2/atuipm.rc`'s 906 -- hint, checkbox, path, count, three preview rows, status, Edit,
Reload, OK, Cancel -- over the same seam: `pmPromptsView()` fills the box, `pmPromptsOk()`
takes the checkbox, `pmPromptsEdit()` launches the editor. The shape is the design rather
than a layout: the file owns the instruction lines, so there is no edit field here and OK
applies exactly one thing. A box that could type those lines would be a second owner of a
file whose real editor may be sitting on it with unsaved work, and the Reload button is the
only bridge between them.

The preview rows shipped with a defect that measuring found and looking would not have. The
application hands the front a line fitted to 119 columns and marks its own cut with a tilde
at the end. In this dialog's font 119 characters measure 699 pixels and the row is 439 wide
-- 578 in 377 on wine -- and a plain static wraps: it takes the overflow onto a second line,
draws it inside its own 9-unit height, and shows neither. So the mark that says "this line
continues" lives on the line that never appears, and every long prompt renders as a sentence
cut in half that looks complete. `SS_ENDELLIPSIS` on the three preview rows and on the count
row, and `SS_PATHELLIPSIS` on the path -- one L, which is what every Windows header has
always spelled it, whatever the documentation says -- make the control say what it did, at
the width the control actually has:

- wine, screenshot: `| Do not add a dependency without asking first, and do not remove one
  just to...`, cut at a word, ellipsis drawn;
- target, style read off the live window: `widest text 699 px in 439 px of control 1466,
  cut short with an ellipsis`. The screen itself could not be captured, because the session
  has stayed locked, so the target evidence for the drawing is the style and the numbers
  rather than pixels;
- both hosts: reading the control back gives the whole fitted line, tilde and all.
  `SS_ENDELLIPSIS` changes the painting and not the string, which is the right split -- a
  screen reader still reads the entire line the application fitted.

The instrument reports the widest of the six file-derived controls, measured in that
control's own font through `GetTextExtentPoint32W`, with the style read from the window
rather than trusted from the template. Two numbers, because 699 px of text means nothing
without 439 px of control beside it.

The second finding is a belief I wrote into the file backwards and the target corrected. What
I had commented, plausibly and without measuring, was that `cmd` returns as soon as an
application with its own window is up -- notepad arrives, the dialog stays usable, Reload is
the user saying when. On the target, `system("notepad <path>")` had not returned seven
seconds later with notepad alive, and returned the moment notepad was stopped (with −1, as it
was killed). A command started this way waits for its application whether or not that
application has a window, so the modal dialog and the disabled frame beneath it are frozen
for the editor's lifetime. A form that does not wait exists and was measured in the same
session: `start notepad` returned 0 with notepad still running. Three things follow. It is
the application's shared `openPromptsEditor()` making the call, identically for every Windows
front, so it is not this dialog's bug. The fix, if the application wants one, is a one-word
change to how the command is launched -- but that is a decision about the user's editor
command, which the front has no business overruling, and the tvision-on-Windows front would
still block while only this one did not. And `src/core/promptfile.cpp`'s comment saying "on
OS/2 and Windows cmd starts the editor's window and returns" has now been asked of both
platforms and is false on both: the OS/2 box waits as well, returning after 26 seconds for
a child that lived 25, and its default editor `e.exe` is a character-mode program -- so the
default Edit on either platform holds its dialog for the editor's lifetime (measured with
`tools/os2/probe_spawn.cpp`; see `TESTING.md`, 2026-12-05). The comment has been rewritten
to say what was measured.

For the same reason there is no `File saved by the editor.` status, which is what the tvision
dialog says and what is true on Unix, where `system()` waits and the file really is saved by
the time it returns. What a return means here depends on a line of someone's configuration,
and a status line the reader has to disbelieve unless they know the configuration is worse
than no status line. The front says only that it started something and which button notices
when it has saved.

Measured on the Windows 10 target with image `d5597be1…` and on wine against the same code,
the two sets agreeing line for line:

- refusing answers 1 and applies nothing;
- accepting as shown applies brief 1 and leaves the file alone -- `pmPromptsOk` re-reads
  the file so that it can honestly say the count is unchanged;
- brief starting clear applies 0;
- ticking the checkbox and accepting applies 0 from a view that said 1. This is the run
  that matters: opening the dialog and accepting it cannot distinguish "OK listens to the
  control" from "OK listens to the file", because the two agree. Making them disagree is
  the only test, and it needed a harness that can post `BM_CLICK` at a checkbox;
- an empty file gives three rows of `(empty -- nothing extra rides the request)` and a
  count line that offers Edit as the way to create the file;
- ten lines give three previews and the overflow above;
- a file that grows by one line while the dialog is open is still shown as `3 lines.` --
  and the log carries both truths at once, the front's stale view (`accepted, brief 1, file
  still 3 line(s)`) and the file's real state (`file still 4 line(s)`), which is the
  divergence Reload exists to close;
- after Reload the driver's own refill says `4 line(s)`, the status says `Reloaded from the
  file.`, and the kit's answer still reports 4. A Reload that merely repainted would have
  logged 3 twice;
- the keyboard survey reads 5 of 12 controls reachable: the checkbox and the four buttons,
  with the seven statics correctly out.

Three limits on the method, since one of them is a coupling rather than a caveat. The clicks,
ticks and key messages are still messages, not pointers -- the target's session has stayed
locked through the whole of this kit, so all six dialogs owe one real-pointer pass. The
harness clones `fitPreviewLine()`'s rule, tilde included, to hand the dialog the bytes the
application would hand it; that is a real dependency between the rig and the application, and
if the fitting changes the copy has to change with it or the front is being measured against
text nobody produces. And wine stands in for the console here as it does elsewhere: it agreed
with the target on every one of these, which is worth something and is not the target.

Gates: era sweep 246 of 246 compile clean; three Linux directories plus the selftest; a fresh
configure keeps `winui/*.cpp` out of every target; the OS/2 Watcom build answers rc 0, build
id `5ddc`.

Still to do, in order: `providers`, the biggest form in the kit, and `sessions` with its
driver-side `sessionsMenuChanged` hook, one per commit, plus that real-pointer pass across
the six dialogs. "MSVC plus the classic driver" remains its own unmeasured question.

**The "still to do" above has since been done, and what replaced it is furniture.** Both items
closed on 2026-12-07: `providers` and `sessions` each had a target pass -- 18 runs and 19 runs on
the box, the logs compared byte for byte against wine's, with the one number that cannot be
compared recorded in the commit rather than smoothed over -- and the kit's eight dialogs all have
Windows twins. The real-pointer pass is still owed by every one of them. The measurements are in
`TESTING.md`; the plan-level facts are here because they changed what the next work is.

Three things fell out of that stretch that are worth more than the dialogs themselves. The
toolchain stopped needing wine: `BCC_NATIVE=1` runs `bcc-run.sh`'s modes with the box's own
compiler, so a target build is a bash script over one HTTP fetch, and `BCC_RUN=0` separates
"produce the image" from "run it", which is what a desktop session needs. `gui-build` stopped
believing tlink32's exit status and started reading its report, after the linker wrote an image
around seven unresolved externals and the script called that "linked" (both in `TESTING.md`).
And the first linked `atui.exe` for Windows said, at the box's desktop, that it needs a terminal
and there is not one -- a start-up gate written for stdout in a pipe, asked of a windowed front,
because wine had been handing GUI images a free console all week. `frontNeedsTerminal()` is the
seam, read from `windowed()`; the console paths were re-checked and are unchanged, and the box has
not yet been asked whether the windowed image now comes up. That run belongs to the application's
first windowed pass, which is below.

**P7a -- the status band, on both hosts.** The windowed front returned nothing for
`initStatusLine_`, so the kit's `status()` -- provider, model, permission mode -- went nowhere.
It is now `hardwspm.cpp`'s shape: a static of the front's own, docked to the bottom of the client
area, outside the grid, wearing the frame's colours, its height taken off the client area before
the rows are counted. Its height comes from `GetTextMetrics` on the UI font and is refused if it
falls outside the cell's limits; `SM_CYMENU`, which is what PM uses, is logged beside it. Both
hosts answer 13 for the font and 19 for the menu strip, and the band follows every resize. The
box adds a case wine could not show: cells are 15 high there, so the band is *shorter than a row
of the grid*, and the layout is exact anyway. What it still owes is the composed sentence and the
ellipsis, both of which need the application rather than the harness.

**P7b -- the entry field, on both hosts.** A multiline `EDIT`, a child of the frame, docked above
the band and outside the grid: the prompt in the shape PM gives it, the platform's control with
the meanings taken out of the stream (Enter submits, Ctrl-T folds, PgUp/PgDn page the transcript,
Alt chords go to the frame, the wheel pages the conversation and not the field), and `keysToPage`
as PM's traffic light for the duration of a tvision modal. Its font is the cell's font, and a
one-line strip has no scroll bar.

The one thing the plan has to carry forward is that the field's height is a host measurement, not
a constant: one text line is **19 px on wine and 21 px on the box**, the difference being entirely
the cell font -- Courier 8x13 there, Fixedsys 8x15 here -- against an identical 1 px margin and
4 px sunken edge. Two lines, three, and the cap's five follow the same arithmetic, and the cap
itself is `pmKitPromptLines()`, clamped and never a literal. The rules the growth engine rests on
were measured on the box rather than assumed from wine: hard breaks, the empty line a trailing
break costs, a long word breaking inside itself, the strip shrinking back when a resize gives it
room. Two SDK answers had to be measured because the hosts disagree -- `EM_GETRECT` returns FALSE
with a correct rectangle on wine and TRUE with a correct rectangle on the box, and `WM_SETTEXT`
notifies nobody on either -- and the first version of the credibility test asked the return code
and fell back to an assumed margin on the machine where the call behaves as documented. Details
and the instruments in `TESTING.md`.

**P7c -- the transcript's bar, on both hosts.** Reaching the middle of a conversation meant a
notch of the wheel or a page of PgUp. The page now has the vertical scroll bar along its right
edge, and it is `hardwspm.cpp`'s design rather than a new one: a `SCROLLBAR` **child** of the frame
(its `3367`), its width from the system (its `3364`), the window made that much wider than the grid
so the bar costs pixels and not columns (its `3391`, `gCols * gCellPxW + gSbW`), the column
subtracted by the same arithmetic that counts cells (its `1203`), and the bar's actions answered
through the two seams the application already exported for it, with the arrow a wheel notch, the
trough a page step and the thumb a jump (its `2784-2816`). It is not the frame's `WS_VSCROLL`:
that style paints the whole client height -- over the entry and the band -- and takes its width out
of the grid itself, two claims this arrangement does not have to defend because it does not make
them.

Two places where the Win32 code is knowingly not the same code. `SBS_AUTOTRACK` does not exist
here: not a BC5 gap, since BC5's headers have no `WM_MOUSEWHEEL` either and this front names that
one for it, but the style is in PM's headers and in no Win32 header (BC5's, and mingw-w64's, which
carries every other `SBS_`). A Win32 bar sends `SB_THUMBTRACK` repeatedly during a drag with nothing
to enable, so the behaviour is measured rather than styled -- writing `0x0040` from memory would
have set `WS_CLIPCHILDREN` and left a claim with nothing behind it. And `SBM_SETSCROLLINFO` takes
ints over a 0-based range, so PM's scaling above 32767 lines and its 1-based `pos + 1` (its
`815-839`) have no counterpart here: the transcript's numbers go in as they come.

The hosts, measured rather than translated. The box's numbers are its own: the image is the one
that box linked, sha256 checked after the copy out of its build directory, from a tree whose
`hardwwin.cpp` is md5-identical to the commit.

| | wine | the box |
|---|---|---|
| `SM_CXVSCROLL` | 17 px | **18 px** |
| client for 80x25 | 657x357, cells 8x13 | 658x409, cells 8x15 |
| bar | 17x325 at x=640 | 18x375 at x=640 |
| its column | 640 of grid + 17 = 657 | 640 of grid + 18 = 658 |
| at birth, one line | `range 0..0 page 0`, `enabled=0` | the same |
| after eight submits | `range 0..40 page 25 pos 16` | the same |
| a wheel notch, and an arrow | 3 lines, `settings::wheelLines` | 3 lines |

375 is 409 - 13 - 21: client minus band minus entry, so the bar ends where the field begins, which
is also what the capture says. The thumb was checked against arithmetic rather than admired -- 17 px
arrows leave a 341 px trough, 25 of 41 lines is 207.9 px, and down the bar's own screen rectangle
(read from `bar info`, so the crop is the bar and not a guess beside it) the thumb is a flat 204 px
run ending against the trough's bottom border; three wheel notches later it had moved 75 px, where
133 px of travel over 16 steps predicts 8.3 px a step.

**P7d -- the frame's menu, on both hosts.** A Win32 frame has always had a menu and this one had
none, so the windowed front answered its dialogs from chords alone and nothing on the screen said
what the application could do. The bar is PM's -- `atuipm.rc`'s MENU 256, item for item and mnemonic
for mnemonic, `~` spelled `&` -- with PM's ids: 1101..1110 for the commands, 1201 for the about box,
and 1140 up for the conversations, sixteen seats because that is the store's cap
(`src/tui/sessions.h:85`) and 1140..1155 is the range PM's `WM_COMMAND` answers (its `2368`).
A pick is not a new path into the application: `WM_COMMAND` turns it into the Alt chord the command
table already answers, exactly as `pmTakeCommand` does at `hardwspm.cpp:1020`, and the conversation
rows are the payload-shaped exception, going to `pmMenuSessionChosen` as PM's rows go to their
`2367`. What PM's menu has that this one cannot keep is the id of a *submenu* -- File 1100, Sessions
1300, About 1200 -- because a Win32 popup has none: the driver's dump of its own live menu reports
`id=-1` for all three, on both hosts.

Built with `CreateMenu` and `AppendMenu` rather than from a resource, which is the first place this
front departs from PM's mechanics on purpose. PM declares its menu in a resource because a PM frame
with no resource segment does not come up at all and RC/2 was the only compiler in reach; here the
label, its mnemonic and the keystroke behind it sit in the one table `takeCommand` reads, so an item
and its chord cannot disagree without that being a line of code rather than a round trip to a
machine that cannot check either half.

The menu takes a strip off the client area, so the strip is measured rather than quoted: **20 px on
the box, 19 on wine**, where `SM_CYMENU` -- the number PM uses, and the number the status band's own
line still prints -- says 19 on both. The window grows by what the measurement says, before
`ShowWindow`, and the grid is what it was: 80x25 in a 658x409 client on the box, 80x25 in 657x357 on
wine. `SetMenu` provokes a `WM_SIZE` of its own and the constructor answers it twice in order --
`80x25 -> 80x23 -> 80x25` on both hosts -- and nobody watches, because it happens before the window
is visible.

The box's numbers, from the image that box linked (sha256 checked after the copy out of its build
directory, tree files hashed identical to the commit first):

| | measured on the box |
|---|---|
| cost of the bar | 20 px, `658x409 -> 658x389`, repaid by growing the window |
| the ten command ids | each logged as its chord (`command 1104 -> Alt-I settings`) and each dialog appeared, seen from outside as `#32770 "atui - Settings"` |
| an id with no chord | `command 1199: no chord for it` |
| rows after one New | `shown 2 of 2, active 1`, ids 1140 and 1141, the mark on 1141 |
| a pick of row 1140 | `menu: session row 0`, then `shown 2 of 2, active 0` with the mark moved to 1140 |
| a pick while a dialog is up | queued, not lost: `prompts closed, answer 2` then `settings opening` |
| Alt-P at the keyboard | still `keyCode=1900`, still opens Providers |
| the field's `EN_CHANGE` | still fires (`entry change chars 26 lines 1 h 21`) |
| the transcript bar | still `18x375`, still disabled when the page fits, still answers `SB_LINEDOWN` |
| resize | 900x700 -> `108x40 in a 884x641 client`; 500x300 -> `58x13`; the birth size -> `80x25` |

Two things this increment can say about the menu that a screenshot of a bar cannot, and one of them
is a correction.  **The popup is chrome, and only the target opens it.** A posted `SC_KEYMENU`
carrying a mnemonic produced a real popup window on the box -- class `#32768`, 171x209 -- whose
capture shows the File menu's eleven items in PM's order with the separators as gaps, and a second
capture shows the Sessions popup after a conversation was created, 142x37 before and 150x81 after,
with the system's own check mark beside the active row. Under wine neither `SC_KEYMENU` nor a posted
`WM_NCLBUTTONDOWN` with `HTMENU` produced any popup at all. The same experiment split the other way
too: `GetMenu` from a *second* process reads the whole menu on the target -- an outside witness for
the id contract, every id and string in place -- while under wine it hands back a non-null handle
whose item count reads 0 with no error set. Both comments in the code said the wine behaviour and
labelled it Win32; both now say which host does which.

And **an open menu stops the application**, which is worth having measured rather than assumed to be
harmless: the last `wait #64` line before the popup is the last line for as long as it is open, and
`wait #128` appears only after `WM_CANCELMODE`. The menu's loop is modal and owns the thread, exactly
the shape the scrollbar thumb turned out to have, so the transcript waits for the menu the way it
waits for a held thumb.

What the menu did not buy is a keyboard route, and that is this driver's doing on both hosts. Every
key message is translated for the grid and none is passed to `DefWindowProc`, which is the only thing
that would put a window in menu mode, so F10 and the Alt mnemonics reach the application rather than
the bar: the menu is a mouse affordance, and the keyboard path into the same commands is the chord
table, which is measured. The pointer that would click it has since arrived: a real click on the bar
enters the system's menu loop on both hosts and every row picks the item its chord picks, which is
2026-12-10 in `TESTING.md`. What is still missing is the keyboard route into the bar, and that stays
this driver's choice rather than an instrument it did not have.

**P8 -- the transport, and the application conversing with a real model on a Windows screen.** The
front has had everything but the thing it is for: every image this project linked for Windows was
built with `ATUI_HAVE_NETWORK` off, so a submit added a line to the transcript and the line after it
said *"This build of atui has no network transport"*. The transport itself is not new -- `src/net`
is the same HTTP/1.1 state machine the OS/2 and POSIX builds compile, `sock_win.cpp` is its third
spelling of four socket operations, and the test suite has run it over a real LAN through Winsock --
but nothing had ever **linked** a Borland image with a socket in it, and the difference between a
file that compiles and a program that talks is the difference this increment is about.

Asking for it is one define (`BCC_NET=1`, which is `ATUI_HAVE_NETWORK=1` plus `ws2_32.lib` on the
link line), and the link line's own story is worth a sentence: `tdump` of the image the box linked
reports its sockets under **`WSOCK32.dll`, not `ws2_32.dll`**, because BC5's `import32.lib` carries 74
entries bound to that DLL and the linker resolves `socket`, `select` and `WSAStartup` there before it
ever reaches `ws2_32.lib` -- deleting that library from the response file produces a byte-identical
image that still answers a live model. The fourteen imported functions are all Winsock 1.1, which is
the friendlier answer for an era target: `wsock32.dll` is what Windows 98 ships, `ws2_32.dll` is an
optional supplement there. (And the network-off image imports exactly the same fourteen: `src/net` is
in the link either way, so `ATUI_HAVE_NETWORK` was always about what the program asks of the sockets,
never about whether they are in the binary.)

The first answer to that one define was a lie from the build system rather than from the platform -- see the commit, or
TESTING.md: an object cache keyed by mtime alone served the network-off objects to the network-on
link, which linked cleanly, ran, and refused to talk. With the flags recorded in the cache's stamp,
the same command takes 244 objects and 45 KB more image, and says so.

What that bought, on both hosts, against the model at `10.196.88.170:10001` (`Ternary-Bonsai-2-27B-PQ2`):

| | wine | the Windows 10 box |
|---|---|---|
| the band, from the config file | `cpp \| Ternary-Bonsai-2-27B-PQ2  perm: in-project ok, a model checks the rest` | the same 95 bytes, hash `af95c474` |
| first submit, 31 bytes | `> Reply with exactly the word PI.`, `[+] thinking (116 chars)`, then `PI` | identical, in the same rows |
| second submit, 47 bytes | `> What is 7 times 6?...`, `thinking (88 chars)`, then `42` | identical |
| the transcript's extent | 1 → 7 → 13 lines | 1 → 7 → 13 lines |
| the Providers dialog | lists the model it fetched: `providers models, 1 row(s), chosen [Ternary-Bonsai-2-27B-PQ2_0.gguf]` | the same line, its window `#32770 "atui - Providers" 531x426` |
| leave | `done:`, `destroy:`, no process | 39 paints, 1081 runs, `done:`, no process |

The permission clause in the band changed from `asks outside` to `a model checks the rest` when the
config gained a provider, which is the application's own model-backed judge switching on: with no
transport there is nothing to ask, so the setting says so.

**Reading the answer needed a new instrument, because Windows will not show one.** The first pass of
the box's script called `PrintWindow` on the frame; it returned TRUE and produced a bitmap with one
distinct colour in it. That is not a bug in the capture and not a locked-desktop artefact: the grid
is `ExtTextOut`'d from the driver's shadow, so no part of it exists in an object the system can
redraw on request, the band is a `STATIC` and can be read, the transcript cannot, and MSAA is not in
this SDK. So the front is now able to say what it is holding: `entrydrive grid` posts a registered
message and the driver writes the shadow out to its log, a row at a time, blanks cut and unprintables
dotted. Every line in the table above came from that dump. Two details of it are worth keeping: the
message is registered, so its number is allocated per session and differs between hosts -- `0xC02D`
on wine, `0xC2A2` on the box -- which is exactly why `RegisterClipboardMessage` would have been the
wrong spelling (in later SDKs it is not a call at all but the constant `WM_USER+501`, and two
programs using the two spellings would have been shouting past each other at fixed addresses).

And the grid dump matters beyond this increment: it is how a Windows pass can be compared with a
PM screen at all, since neither host's desktop can be looked at -- one is behind `LogonUI`, the other
behind a screensaver.

**One era-favourable fact fell out of reading the image, and it is the sort of thing nobody would
have gone looking for.** Both hosts' images declare `MajorSubsystemVersion 3, MinorSubsystemVersion
10` and an OS claim of `1.0` -- tlink32 does not stamp a modern floor, unlike every linker since, so
nothing in the header is going to tell Windows 98 or 2000 that this binary is not for it. Their
imports fit inside four DLLs (`KERNEL32`, `USER32`, `GDI32`, `WSOCK32`) and every name in them is a
Windows 95-era classic -- the newest-looking thing the driver reaches for is `RegisterWindowMessageA`,
older than the front it now serves. That is an inspection of an artifact, not a boot on old silicon:
whether those four DLLs on a 98 or 2000 box answer every name, and what a 3.1 machine makes of a PE32
image at all, are the next phase's measurements rather than this one's claims.

**What the furniture owed, the 2026-12-10 real-input pass paid.** Shift+Enter, the bar's repeat and
thumb tracking, and the menu's items were all unmeasured for one reason, and that reason had two
halves. The box's interactive session was reachable throughout (`WinSta0\Default`, session 1, with
user32 called from PowerShell inside it); what was not true was that the application was on screen
in it. Every pass there had launched it with `-WindowStyle Hidden`, and `SW_HIDE` in the startup
struct outlives the driver's one `ShowWindow`, so `WS_VISIBLE` was clear, the z-order held only
`Progman`, and no event had anything to land on. With a visible window and real input on both
hosts: Shift+Enter puts a newline in the field and sends nothing, and Enter sends it; a held trough
repeats at the platform's own rate, 27 page steps in two real seconds on the box and 34 under wine;
a thumb follows a fourteen-step drag with fourteen `SB_THUMBTRACK` and a closing
`SB_THUMBPOSITION`; one arrow click is three lines on both hosts, because an arrow is a wheel step
in this driver; and every item of the menu opens by click exactly what it opens by chord, the quit
at the bottom included. The numbers, and the three instrument bugs that came within one line of
recording the opposite, are in `TESTING.md` under that date. What remains of this list is different
in kind, and the tab walk paid it the same day and the next: all seven templates in `dialogs.rc` walk
by real Tab keys in the order their live `WS_TABSTOP` words declare, identically on the box and under
wine, with Shift+Tab retracing and radio groups proving that a group is one stop and it is the
button that is on. Read `TESTING.md` for the detail that matters to anyone editing `dialogs.rc`: the
script's declared stops are not the stops the front has -- a stop turns up on every control that takes
the keyboard and on no static text, and in a radio group it belongs to the button that is on, so the
declared stop on `&Classic` walks as `&Dark`. The end-to-end run (P8) has been repeated with a hand on
it since: prompt typed, the model's answer on the screen, and out by a real click on the menu's Quit,
`destroy: the window is gone`, no process left. And nothing in `winui` has been built or run on
anything older than Windows 10: the
era compilers produce the objects, `winuser.h` supplies the names, and the 98/NT/2000 question for
this front is open, with `WM_MOUSEWHEEL` -- not in BC5's headers, defined by the driver from the
value a wheel driver delivers -- the sort of thing that will need checking rather than hoping.

In order from here: the older Windows targets; then the mouse across the dialogs, which the pointer
pass proved possible and which every dialog has not yet had. The two items that were here before
them are paid: `DLG_SESSIONS` has been walked on both hosts, and the dialogs' accelerator keys have
been pressed as well as drawn. What that bought, in the shape of a rule for the next person to edit
`dialogs.rc`: every letter this front's templates carry is one PM's `atuipm.rc` carries too, and the
four that were missing are exactly the four PM already had -- Providers' checkbox and Sessions' three
verbs. Providers' New, Delete, Make active and Refresh stay letterless because PM leaves them
letterless; a mnemonic invented on one host and not the other is the divergence the two files exist
to prevent. Three letters this front has and PM does not (`&Restore`, `&Discard`, `&Include`) were
left alone: taking a letter away is not parity. Pressing the letters also separated the two hosts in
one place worth knowing before anyone builds a test on it: wine's dialog manager moves the keyboard
focus to a push button its mnemonic activates, and Windows 10 runs the verb and leaves the focus where
it was. Selection controls -- the checkbox, the radio group -- move on both. Nothing about what the
front does differs; what differs is where the caret is afterwards, which is enough to make the focused
control an unreliable witness for a button and perfectly good for a checkbox. Numbers, and the
correction of a clause that blamed the test config for a dialog that was never unreachable, in
`TESTING.md` under 2026-12-11.

The Windows console gaps (`paths.cpp`'s wide API, screen capture, `clock.cpp`'s reentrant time, a `.rc`
with `Subsystem,5.01`) and the network link for the console image (`ws2_32.lib` there too -- the
windowed image links it now, `atui.exe`'s console build does not ask for it yet) are unchanged from
where they were.

**P9 -- the desktop seam: the model gets eyes and hands, and a race that hid behind a question.**
Every front but this one could answer the capability queries the desktop tools hang on, so on
Windows the `tools` array that left the box never contained `screenshot`, `windows`, `app_launch`
or their verbs: not refused -- never registered, because `captureAvailable()` answered false and
the registration followed the answer silently. The parity gap was one build mark wide:
`ATUI_HAVE_WIN_DESKTOP` selects `screen_win.cpp` and `appman_win.cpp` together, the two `_none`
files exclude themselves when it is set, and CMake (`elseif(WIN32)`) and the bcc gui-app recipe
carry the mark the same way -- in `BCC_FLAGS`, which is part of the object-cache signature, because
a cached object compiled without the mark would otherwise link into an image whose sources say
otherwise.

What BC5's headers allow, and what the seam therefore says, is probe fact, not inference: at
`WINVER 0x0400` there is no `SendInput`, so the hands are `CreateProcessA` for `app_launch`,
`PostMessage` for the rest, and a toolbar button is pressed by posting `BN_CLICKED(0)` with the id
from `GetDlgCtrlID`. Minimized windows come back from the enumeration and are marked `iconic`,
and `captureWindow` refuses them rather than returning the desktop behind them -- a capture of the
wrong surface is a wrong measurement, not a partial one. `tools/bcc/probe_wincap.cpp` proved the
capture recipe on both hosts before any of it was wired: window rows that match `entrydrive`'s
ground truth, a window destroyed and re-grabbed to show the listing is live rather than cached,
and FNV hashes of two captures of the same desktop that agree.

The seam pass itself is scripted: `tools/toolscript_server.py` plays the model deterministically --
screenshot, `app_launch` notepad, wait, windows with children, `app_close` on the handle parsed out
of the listing, closing answer -- and dumps every request it receives, which makes the server a
witness the injector cannot speak for: request 001's `tools` array is the registration, and the
tool results inside request 005 are the hands' own report. `tools/win/seam_wine.sh` and
`tools/win/seam_box.ps1` run the same script on wine and on the Windows 10 target; both hosts pass
it end to end, and the box's `seam_shot.bmp` decodes to the box's actual desktop -- icons, taskbar,
clock -- at its true 1366x768. The full witness lists and the approval choreography are in
`TESTING.md` under 2026-12-12.

The pass's real catch was not in the seam. It took the deadlock the seam exposed to find that
`retireTurnThread_()` -- the UI pump's thread reaper, running every tick -- joined the turn worker
whenever `ChatTurn::busy()` said idle, and there is a span, measured on wine at 46 milliseconds,
between submit writing `g_turn_ = seat.turn` and the worker's `start()` writing the state machine's
first word, during which a live turn wears an idle face. For a normal turn the join is the whole
turn's worth of frozen UI -- it is the explanation for the "5 second gaps" this port's records had
been carrying since the pointer pass without a cause. For a turn parked on an approval it is fatal
in the strict sense: the worker polls for an answer that can only arrive through a dialog the UI
thread is not running because it is sitting in `WaitForSingleObject(INFINITE)` on that worker.
winedbg said exactly that -- UI thread in `threadPlatformJoin`, worker alive and polling -- and the
trace's last line before the silence was always the pump's `pretire`. The fix is two facts instead
of a sleep: a new `tsLaunching` state claimed by the worker's first instruction, and an `armed`
flag the UI thread sets before the thread exists and the worker clears when it takes over, so no
instruction between submit and `start()` can answer "not busy" about a live turn. It is cross
platform because the race is -- on Linux the window is microseconds instead of 46 milliseconds,
which is why only occasional joins were ever seen there.

Gates: era sweep 248 of 248 compile clean (two files more than the 246 the previous gates cite --
the two seam sources); gate98 unchanged at 139 diagnostics in 12 files; the three Linux build
directories build and pass ctest, one test each; the wine image `d33c922f...` and the box-native
image `5b771b9e...` both ran the six-request pass with no config drift (ini hash identical before
and after) and both hosts left with no `atui`, `entrydrive` or `notepad` process.

**P10 -- the era toolchain builds a Windows console image, and two compilers were filling different fields.**

*Exit: an era-built Windows console image draws a frame and answers a keyboard.*
**Done** -- `tools/ow/build.sh wincon`, a PE32 character-mode image, 1,891,328
bytes, staged with the other three at `build-ow/wincon/atui.exe`, built by
`wpp386 -bt=nt` on the Linux box that already cross-builds both OS/2 images. No
wine in the build; wine only runs it, and that is a check.

The reason it had never been built is a compiler fact and not a missing phase:
`tvision/source/platform/win32con.cpp`, the adapter `P4` looked at and measured on
Windows 10, is C++11 -- `using` aliases in its own headers, `constexpr` in its
neighbours -- and Open Watcom's C++ front stops at C++98: `using B = A;` in a
two-line file is E498, `syntax error before 'B'; probable cause: incorrectly
spelled type name`, measured. MSVC compiles it; this toolchain cannot. So the
platform now has **two console drivers, and the vintage of the compiler picks one**.
Both are in the source list everywhere: the classic file is empty unless `__FLAT__`
is defined, which neither gcc nor MSVC defines, so a modern build gets
`win32con.cpp` and an era build gets `tvision/source/tvision/hardwrvr.cpp`, the
classic Borland driver, with nothing in between. That was already true of the era
build's own era -- BC5 has always linked `hardwrvr.cpp` -- and what it meant for a
Watcom image was that the driver existed and its guard said Borland.

Widening that guard is most of the change, and three places in the driver stayed
Borland's because the DPMI32 host they belong to does not exist under `-bt=nt`:
BIOS INT 10 and its register globals, the `KERNEL32`-exports-`Borland32` probe that
tells a PE from a DOS-extender client, and the width of `getTickCountMs()`, which
`hardware.h` splits by compiler. The trap in it is the kind no error message points
at, and it was fallen into before it was seen: `__FLAT__`, the guard one level up
from the driver bodies, is defined for **both** Watcom targets (macro dump --
`-bt=nt` gives `__NT__ _WIN32 __FLAT__`, `-bt=os2` gives `__OS2__ __FLAT__`), so a
guard naming the compiler alone compiles this Win32 front into the OS/2 build too,
where the OS/2 headers declare none of it -- 21 errors, first
`symbol 'GetModuleHandle' has not been declared`, then `STD_INPUT_HANDLE`, all of
`GetConsoleMode`/`SetConsoleScreenBufferSize` and their flags. The driver's own
guard therefore reads `__BORLANDC__ || ( __WATCOMC__ && __NT__ )`, and `hardware.h`
says the same thing for the ten inline console bodies it shares with the file. The
Borland half stays unqualified because BC5 builds this for Win32 and defines no
`__NT__`; testing it there would switch Borland's own console front off, which is
the opposite failure and equally silent.

That the error took a rebuild to find is worth recording on its own terms, because
the build script said nothing. The first `all` run after the widening exited 0 with
four images while `/tmp/owobj/os2/tv/hardwrvr.o.log` carried those 21 errors: the
compile failed, the object cache still held the object from the last build in which
the file compiled, the count of objects matched the count of sources, and `wlib`
archived the stale object into `tvision.lib`. The images themselves were fine -- the
stale object was the size the fixed guard produces, 3265 bytes, and it predates the
widening by an hour and a half (`hardwrvr.o` 21:51 against its neighbours at 01:02),
because before the widening the file compiled to nothing but its statics for OS/2 --
but the claim "the OS/2 images still link behind this change" was not one that run
had the right to make. `os2_compile_one` and `win_compile_one` now `rm -f` their target
object before invoking the compiler, so a failure leaves a hole for the object count
to find, and the four images were rebuilt from an emptied cache before this paragraph
was written. Two reporting lines in that script were fixed on the way past, both for
printing something untrue rather than nothing: the library member count matched `.o`
names when OMF libraries store source paths (it read "0 modules" for a library that
links), and the PM splice check compared one total against a stated expectation of
another number.

What the image then did was draw its first frame and swallow every keystroke. The
cause is a row this doc's own table should have carried: **`TEventQueue::readKeyPress`
filled `keyDown.text` under `__BORLANDC__` only**, and atui's prompt inserts `text`
rather than the char code, so a non-Borland classic build received the key, queued
it, and had nothing to insert. The console layer was innocent and is now provable
so: `tools/win/console_input_probe.cpp` prints what `ReadConsoleInput` returns,
and the record for `x` arrives `KEY down=1 vk=88 scan=45 ch='x'` with the handle
signalling `WAIT_OBJECT_0` and all five `SetConsoleMode` calls the driver makes
succeeding. Note who was never affected: the MSVC console build, because
`win32con.cpp` fills `text` itself where it makes the event -- which is also why
this stayed hidden. Note who else was: **the windowed front implements
`getKeyEvent` too and also leaves `text` alone**, so the Open Watcom GUI image had
the same hole, and the same one-line rule closes it. The GUI half is compiled and
linked and *not measured* -- driving that front needs `P7`'s injector, and until
someone rebuilds it the claim is "same code path, same fix", which is not a
measurement.
*Update from `P11`*: someone rebuilt it -- `wpp386 -bt=nt` compiles
`tools/bcc/entrydrive.cpp` clean in one pass and it links against user32 -- and the
windowed front has been driven since, for geometry. What has *not* changed is the half
this line is about: what the injector sends reaches the field as `WM_CHAR` and
`EM_REPLACESEL` at the control, which is not the driver's own event conversion, so the
GUI keystroke-text claim is still "same rule, same code path" and not a measurement.

The instrument is `tools/pty` with `FRONT=wincon` -- the same pty kit, the same
seven walks, the same scripted model, and a Windows console program behind wine
instead of a Linux one, because a console program in a pty is the same instrument
whatever made the console. It reproduced, cell for cell against the Linux grids
from the same commit: the box at 24 rows with the whole command hung under the `$`,
the question surviving a 90-line command clipped as `...`, the box still asking
after ten bare letters with Alt-Y answering and Space declining, typed text landing
with the caret behind it. Where the grids differed, they differed for a reason this
doc already had: the classic front puts one byte in a cell, and the console answers
a byte it cannot draw with `?` -- the English-only scope decided above.

Three things this front is not measured on, each with its measurement attached
rather than an assumption: **no click**, because wine's console driver has no mouse
translation and delivers an SGR mouse sequence as keystrokes with left-Alt held
(`vk=18 ctrl=0x2`, then `[` and the rest -- the probe's fourth answer), so the click
claim remains a claim about the Linux front and a harness that "measured" it here
would have measured Alt-chords; **no bracketed paste**, because there is no terminal
between this keyboard and itself; and **no `--self-test`**, because `tests/` is
C++11 (`auto` in loops, `_putenv_s`, and `<limits>` after `windows.h` colliding with
its `min`/`max`) and no era compiler builds it, which `compat/bcc/README.md`
already says. The core's behaviour on a Windows screen is therefore measured through
the TUI and not through the suite.

Gates: era sweep 248 of 248 compile clean, with BC5's own objects for both changed
`tvision` files verified rebuilt rather than stamped; gate98 unchanged at 139
diagnostics in 12 files; the three Linux configurations build with ctest green;
`tools/ow/build.sh all` rc=0 with four images -- OS/2 console, OS/2 PM with 11
resource table entries, Windows GUI, Windows console -- run from an emptied object
cache, and with all 753 per-file logs in that cache checked for `Error!` rather than
the exit code being taken on trust, which is a gate this phase had to add after it
was fooled by the exit code once. The record of the pass, with the grids and the
exclusions, is `TESTING.md` under 2026-12-14.

**P11 -- the two fronts that had not been given the anti-flicker code, and a bar that had
not been told the page got shorter.** Two reports from Windows screens, both real, both
in the driver that draws them, and neither reproducible on OS/2 -- which was the clue
both times, because OS/2 already has the code the Windows fronts were missing.

The console image flickered while an answer streamed because `hardwrvr.cpp` forwarded
every cell it was handed to `WriteConsoleOutput`, and the classic writer does not diff:
it fills a view with background and writes the text over it, so a pass-through driver
puts two states on the screen per repaint and the first one is blank. The driver keeps a
shadow now, flushes it once per frame, and sends the difference -- measured on the same
scenario with the scripted model slowed, 43,880 B/s to 17,117 B/s while the answer
arrives and 2,499 B/s to **nothing at all** while idle, against the Linux front's 10,104
and 139, with the blank-run-immediately-refilled pairs in the raw recordings down from
620 to 7 (`e7afda2`). The instrument for that is `tools/pty` counting bytes rather than
cells, because a grid cannot show a flash and the wire can (`918207d`); wine's console is
the instrument and measures what is pushed, never what a person perceives, and the claim
stops there. What is left above Linux is encoding per run, not a second screen state.

The GUI image's response bar overlapped the prompt's right edge once the prompt grew,
because the bar is a child of the frame docked by hand -- in the constructor and in
`WM_SIZE` -- and growing the strip is neither, while `applyClientSize()`, where the bar
might have been re-docked by accident, returns before that whenever the row count is
unchanged. Being a sibling created after the entry, an out-of-date bar wins the right
edge (`dea1f23`). `P10`'s caveat that this front cannot be driven until someone rebuilds
the injector is retired: `tools/bcc/entrydrive.cpp` compiles clean in one pass with
`wpp386 -bt=nt` and links against user32, and with it the fix is a pair of rects asked of
both images -- entry h19 to h32 with its top at 312, bar 17x325 unchanged and 13 px of it
over the prompt before, bar 17x312 with its bottom on the entry's top after, and the same
agreement after clearing the field by typing and after a window resize. Wine's window
manager and wine's scrollbar control, so a real Windows still owns the pixels.

Gates after both: era sweep 248 of 248, gate98 unchanged at 139 diagnostics in 12 files,
three Linux configurations with ctest green, `all` rc=0 with four images and 0 of 759
per-file logs containing `Error!`, and the five wincon walks passing. The long record,
including the two bugs this change had in it before the caret walk showed them, is
`TESTING.md` under 2026-12-14.

**P12 -- two old boxes refuse the image, and the reason is a name in the import table.**
NT 4.0 named `AssignProcessToJobObject` and Windows 2000 named `GetFinalPathNameByHandleA`
when asked to run the Watcom GUI image: not crashes, load-time refusals, one function name
each and no program. One name is all a loader offers, and it stops at the first import it
cannot resolve, so each box was reporting the earliest letter of its own missing set -- the
table read from this side shows six names newer than NT 4.0, of which `SetHandleInformation`
is the one neither box mentioned. All six are atui's own calls, not the CRT's: the job-object
family in `run_command_tool.cpp`, `SetHandleInformation` in the same file, and
`GetFinalPathNameByHandleA` in `permissions.cpp`. The toolchain cannot warn about this by
construction -- both import libraries carry a stub for every name their SDK knows, and a
fixture that calls two of them directly, `tools/win/late_call.cpp`, compiles and links with
nothing said -- which is why the fix is not to lose the modern behaviour but to stop naming
the calls.

`src/core/winlate.h` resolves them at run time through `GetModuleHandleA` and
`GetProcAddress`, the two names every kernel32 has shipped, and each site keeps the answer it
already had: no job objects means `inJob = false`, the command is killed alone and a `start /b`
grandchild can outlive it, and the self-test calls that a failure; no final path means
containment is decided on the written path; and `SetHandleInformation`, which had no era branch
at all, falls back to a non-inheritable `DuplicateHandle` plus closing the original --
inheritance being a property of the handle rather than of the object. The era image needed this
as much as the Watcom images did and is clean too, at its own NT 3.1 floor.

*The decision this settles*, and it is the `_WIN32_WINNT` one from the open questions below:
`tools/ow/build.sh` keeps `_WIN32_WINNT=0x0600` and the images stay as modern as the headers
allow, because the promise they make is now held somewhere else -- `tools/pe_imports.py --floor
nt4` reads the import directory of every image as it is staged, in both build routes, and fails
the build over a name newer than the floor. Lowering the defines was the other road: it would
catch a late call at compile time rather than at the gate, but `_WIN32_WINNT` also chooses
struct layouts and inline function bodies in the SDK headers, and building against a Windows the
image does not run on is how the two come to disagree quietly. A gate that fails a build is
louder, and it has been seen to fail: `tools/win/late_call.cpp` is reported with both names.
The comments that did state a floor for the image -- the `WINVER` note in `tools/ow/build.sh`,
which said plainly that the OW image was Vista-and-up as the price of 0x0600, and the two notes
at the call sites that agreed with it -- are corrected with this: they were accurate until the
call sites changed, and the price they named is what `winlate.h` pays.

Winsock is decided rather than measured: every 32-bit target has Winsock 2, so `ws2_32.dll` in
the import table is a requirement and not an open question, and Winsock 1.1 belongs to the
16-bit release in question 7. The two images ask it differently and both are right -- Watcom
imports 14 socket names from `WS2_32.DLL`, BC5 binds the same 14 (measured: set difference
empty) to `WSOCK32.DLL` before the linker reaches ws2_32.lib, and that DLL is present wherever
Winsock 2 is.

What is left is the part this box cannot do: no NT 4.0 or Windows 2000 is reachable from here,
so whether the images now start is those boxes' answer. `api_floor_probe.exe` --
`tools/win/api_floor_probe.cpp`, built by hand and staged beside the images in `build-ow/` --
goes on the same trip: one run answers which names a box has, which DLLs are there, and whether
the handle-inheritance fallback really keeps a handle from a child, the last being a claim no
document settles and one tested against a control that has to give the opposite answer first.
Gates after the change: era sweep 248 of 248, gate98 unchanged at 139 diagnostics in 12 files,
three Linux configurations with ctest green, `all` rc=0 with four images and 0 of 759 per-file
logs containing `Error!`, floor gate green on all three PE images and on the probe. The long
record is `TESTING.md` under 2026-12-15.

*The same day, one layer up:* the Windows image was also telling the model it was on
OS/2, and not through a loader this time -- `app_launch`'s description carried
`C:\OS2\E.EXE` as its example on every platform, the one concrete path in a request
whose system message had correctly said Windows (`32b71c7`). Two checks came out of it,
and the second one exists because of a fact about these images that the first one
exposed: **a cross build ships no test suite at all**, `atui.exe --self-test` answering
"this build has no self-test suite (built with -DATUI_BUILD_TESTS=OFF)". So the in-suite
test (`9ee0670`, no registered tool's text may name a system other than the one it was
compiled for) covers the native builds, and `tools/model_text.py --family
os2|windows` (`90a2c6f`) reads the shipped image instead, run in both routes beside the
floor check above and printing its verdict on the way past. Five images pass; the
failing side was exercised on the real files by judging a Windows image as OS/2 text,
which names `c:windows` and `notepad` with the sentence each was found in. The standing
consequence is the uncomfortable one: for the images that go to the old boxes, any
assertion written only inside `--self-test` is an assertion nothing on this planet runs,
so a claim about shipped behaviour needs a twin that reads the artifact -- the same reason
the import floor has one. Whether to build the suite into the cross images at all is open
question 6, and it is now a question about a gap that has been measured rather than
suspected.

## Open questions

1. Generator, runtime library, `_WIN32_WINNT` floor -- the three decisions above
   that are easier to make once than to undo later. *Update from `P12`:* the floor
   is answered for the Watcom images -- NT 4.0 in the import table, held by a gate,
   with `_WIN32_WINNT=0x0600` kept deliberately -- and the era image sits at 3.1.
   Generator and runtime library are still open for any build that is not BC5 or
   Open Watcom.
2. Is x86-only acceptable for all Windows targets? This box cannot run x64, and
   32-bit is what the legacy targets want anyway.
3. Key-based SSH, yes or no? It unlocks `sftp -b`, `rsync`, and uncluttered
   scripting; the cost is passwordless admin on the box.
4. How far back should the VS2017 build itself run -- Windows 10 only, or should
   the phase-1 binary also work on 7/8.1? It changes `_WIN32_WINNT` and nothing else.
5. Which shell does atui treat as *the* Windows shell for `run_command` --
   `cmd.exe` for reach, or `powershell` for behaviour? The permission model needs
   an answer before it can be made as strict on Windows as it is on POSIX.
6. Should `--self-test` be extended to assert the Windows-specific behaviours we
   measure, so a regression on any host shows up as a test failure rather than a
   remembered fact? *Update from `P12`:* the question now has a floor under it, and a
   lower one than expected. The cross images -- the four Watcom ones and the BC5 era
   image, which is everything shipped to an old box -- build no suite at all:
   `atui.exe --self-test` answers "this build has no self-test suite (built with
   `-DATUI_BUILD_TESTS=OFF`)". So an assertion written only in `tests/` is a
   native-build guarantee today, and what covers the shipped binaries is the family of
   checks that read the artifact from outside (`tools/pe_imports.py` for the load-time
   promise, `tools/model_text.py` for the text the model is told). Extending
   `--self-test` is therefore two questions: writing the assertions, and getting
   `tests/selftest.cpp` to compile under `wpp386` and BC5 at all -- the second has not
   been tried, which is why the artifact checks were built first.
7. Where does a Windows 3.1 build run for real? The network path is measured against
   Windows 10's own 16-bit winsock, which answers Winsock 1.1 and is not the stack a
   3.x machine would give -- Trumpet's async select, its blocking-call behaviour and
   its `WSACancelBlockingCall` are unmeasured, and the file that proves the API binds
   says so rather than implying otherwise.
8. What does a 16-bit build do about the standard library where a 64-bit integer is
   concerned? `core::int64` covers the compiler's missing `long long`, but formatting
   and reading one in 16-bit C has no `%lld`, and the app layer's durations and
   sizes assume there is a 64-bit `off_t` and `time_t` behind the API.
