# atui Porting Notes

How atui is written for the platforms it has to run on: Linux, FreeBSD, Windows,
OS/2 and DOS, with the compilers those systems actually have.

Measured facts -- toolchain behaviour, kernel and stack call spellings, sizes, what
the target answered -- are in `TESTING.md`. The permission model is in
`PERMISSIONS.md`. This file is the part that is about *shape*: what has to be true of
the code so that one program runs on all of them, and what that deliberately does not
give up.

## Threading: what the platforms have

| Platform | Threads | What atui does today |
|---|---|---|
| Linux, FreeBSD | pthreads | pumped, not threaded |
| Windows | Win32 threads (`_beginthreadex`), CRT threaded runtime | pumped, not threaded |
| OS/2 | **in use**: `_beginthread` creates real threads, and `-bm` is not what enables it -- the OS/2 32-bit C library carries the threading machinery already and installs its heap/file locks when the first thread starts (measured both ways in `TESTING.md`) | **threaded**: a turn runs on a worker thread, the UI drains the queue |
| DOS | no preemptive threads | one stack, several tasks, cooperatively -- which is what the pump is |

So: **no platform atui targets forbids threads, and two of them have nothing else to
use instead of a pump.** The design has to allow a threaded host and must not require
one. That is the constraint the rest of this file is about.

The language level is C++98 in `src/`, which also means no C++11 *library*. Open
Watcom ships none of `<mutex>`, `<condition_variable>`, `<chrono>`, `<thread>` or
`<atomic>` -- the includes fail with E059 -- so `compat/os2/include/` supplies what
the program needs over the kernel's own primitives: `mutex` is OS/2 mutex semaphores,
`condition_variable` is an OS/2 event semaphore built to avoid the lost wakeup, and
`chrono` is there too.

`<thread>` and `<atomic>` are **not** supplied, and in the end that cost nothing: the
seam below is what atui uses, so the platforms differ in one `.cpp` file and the
language level never changes. The OS/2 target is threaded now, with `_beginthread`, and
without `-bm` -- `TESTING.md` has the measurement and the reason the flag was never the
gate.

`tools/gate98.py` is what keeps the language level honest; the compat directory is
what keeps the library level honest.

## The rule: work is a state machine, and who runs it is not part of it

Everything in atui that takes longer than a keystroke is an object with this shape:

```cpp
bool start( ... );        // returns false if it could not begin, with a reason
void step( int waitMs );  // at most one wait; moves whatever bytes/bytes-of-work
bool busy() const;
void abort( const std::string &why );
class Sink { ... };       // what the owner hears, called from inside step()
```

`HttpStream`, `SseStream`, `ChatRequest` and `ChatTurn` are all built that way. What
makes it useful is that the owner is not named anywhere in them. Four owners fit:

- **the TUI's idle handler**, which is what the chat path uses: `step(0)` or
  `step(50)` between keystrokes, so the screen draws and a click lands while a model
  thinks;
- **a caller willing to wait** -- `pumpUntilDone(machine, seconds)` in
  `src/net/http_simple.h` -- for the model list and `--judge-check`, which have no
  event loop and should not have a second transport;
- **a cooperative scheduler**: a timer hook that steps several state machines in turn
  is how one stack on DOS does several things at once, and it needs no change to any
  of these objects;
- **a worker thread**, on the platforms that have them: a thread's body is
  `while (machine.busy()) machine.step(50);` and the sink marshals back to whatever
  draws.

Four consequences, and they are the reason the shape is worth its cost:

1. **One pump at a time per object.** Ownership is whoever holds the instance; there
   is no registry of in-flight work for two owners to find. A second request is a
   second object, not a lock on the first.
2. **Sinks return promptly and do not block.** On a pumped host the sink runs on the
   only stack, so a sink that blocks is the UI freezing. A threaded host inherits the
   same rule from the other direction: the sink is where it must hand off to the
   thread that owns the screen.
3. **Inputs are taken at the boundary.** `ChatTurn::start()` copies the endpoint, key,
   model and temperature once, for two reasons: a Providers dialog edited mid-turn
   must not retarget a request already under way, and the object then holds no
   reference into process-wide state while it runs -- which is what makes it movable.
4. **`abort()` is not cancellation.** It closes what can be closed (a socket); a child
   process that is already running is not interruptible, and the turn ends after it.
   That is stated rather than papered over because it is true on every target.

## What is thread-neutral today

Checked rather than assumed:

- **The socket layer** (`src/net/sock_*.cpp`): stack start-up is idempotent and called
  per use (`sock_init()` on OS/2, `WSAStartup()` on Windows), errors come from the call
  that failed rather than a process-wide last-error, and there is no global table of
  sockets -- each `HttpStream` owns its descriptor and closes its own.
- **`HttpStream`, `SseStream`, `ChatRequest`, `ChatTurn`**: per-instance state only --
  no file-scope mutable statics, no locks, no singletons. Each holds its own buffers,
  deadlines and sink pointer.
- **No work is reachable from two places.** Nothing registers a request in a global
  list, so nothing can pick up an object another thread is stepping.
- **Signals are not installed by the transport**, and the one disposition that had to
  change (SIGPIPE, above) is changed per socket rather than for the process, so a
  thread that did not open a socket is not affected by one that did.
- **A stream is constructed with its file or it is not read.** Reading an
  `std::ifstream` that was never given a file returns failure and looks harmless; on OS/2
  with Open Watcom it traps during exit, after the program has printed its correct answer
  (`SYS1808`, exception 0005). `if (!stream)` does not detect it -- an unattached stream
  is not in an error state -- so it has to be avoided by structure. Measured and written up
  in TESTING.md, "An unopened stream is an exit-time crash on Watcom".
- **The only handlers in the program are the three that ask it to stop**
  (`core/signals.h`: SIGHUP, SIGTERM, SIGINT), and a handler sets one
  `volatile sig_atomic_t` and returns. Nothing else may happen there -- no lock, no
  allocation, no write to the terminal -- because a handler runs on whatever
  instruction the signal landed on, and this program has measured the alternative: a
  handler that writes to a terminal nobody is reading never returns. The event loop
  notices the flag on its next tick and quits through the same path Alt-X uses.
  The flag is *not* cleared when the tick acts on it. Leaving is a process rather than an
  instruction -- the teardown joins a worker that may be inside a tool's child process or
  a socket read -- and those waits read the same flag to know they should stop early. A
  tick that forgave the request on its way out left a `sleep 40` to run to completion,
  with the check in place and nothing to see.
- **Being asked to stop is a POSIX affordance, and a new platform should not assume it has
  one.** Windows was tried on 25 Nov 2026 and taken back out the same day: it has console
  control events rather than signals, and installing a handler for them changes nothing a
  user can see. Ctrl+C arrives as the key `0x03` and not as an event, because tvision
  clears `ENABLE_PROCESSED_INPUT`; the events that do arrive -- close, logoff, shutdown --
  end the process when the handler returns, before the loop can read a flag. Nor is Ctrl+C
  free to claim even where it is an event: on Windows, OS/2 and DOS it is the **copy key**,
  and a full-screen program that quits on it has taken a clipboard shortcut away from the
  person using it. So the answer on a platform without signals is not a second handler
  bolted to the same flag: it is that leaving is what Alt-X and the menu's Exit item are
  for, which post one command and are measured on the target. A port should say which of
  these is true there in a skip the suite counts, and `core/signals.h` keeps the
  measurements so the door is not installed twice.

## What a threaded host has to guard

The process-wide state is real and unsynchronised today. It is listed because "it
works single-threaded" is not the same as "it is safe", and the next person to add a
thread should not have to find these by hand:

- `net::providerSettings()`, `tools::permissionMode()`, `judgeSeconds()`,
  `networkPolicy()`, `settings::...` -- read at the boundaries; a thread should read
  once and pass values, which is what `ChatTurn::start()` already does for the
  endpoint.
- `tools::ToolRegistry::instance()`, the plan cache and the session-allowance list in
  `tools/judge.cpp`, `tools::projectRoot()`, `core::journal` (a numbered counter, a
  directory, an in-memory entry list). The worker-thread model that used to run the
  chat path read *and wrote* the plan cache from its thread while the UI thread could
  read it through `--judge-check`-style paths: a real race, of the sort that has never
  been reported because it is a wrong cached plan rather than a crash. The pumped path
  does not have it; a threaded path must not reintroduce it.
- Anything that draws. The sink's owner is the thread that owns the screen.
- **Signal dispositions**, which are process-wide and inherited by every command atui
  runs through the shell. The one that matters here is SIGPIPE: writing to a socket
  whose peer has gone raises it, and the default disposition terminates the process.
  Measured (`tools/probe_sigpipe.cpp`): a peer that accepts, hangs up, and is written
  to again killed the process in 6 runs out of 6, printing nothing -- which in the
  program would be an atui that vanished mid-chat rather than an error line. The fix
  is per-socket (`SO_NOSIGPIPE` where that option exists, `MSG_NOSIGNAL` on the send
  where that flag exists), and `SIG_IGN` at startup is deliberately *not* the answer:
  children inherit an ignored SIGPIPE, and that is how `yes | head` starts misbehaving
  through atui. Neither exists on OS/2 or Windows, which have no SIGPIPE at all, so
  the difference has to be handled in the socket layer rather than assumed.
- What a thread does to `run_command`'s child handling: the deadline work already has
  to reason about a process group; two threads reaping is a worse question, so child
  handling should stay on one owner (see `TESTING.md`, "What a command atui runs
  gets").
- `run_command` uses `system()` / `_popen` with a copy of the environment: it inherits
  the process's cwd and environment, and two of them at once is a decision to make
  deliberately, not accidentally.
- **A finished turn has to have its thread taken back, every turn.** `Thread` reports
  `running()` from `start()` until `join()` -- that is the whole of what it reports --
  and the join is what makes the task safe to destroy. A program that joins only at exit
  therefore cannot tell a turn that finished an hour ago from one in flight, and if "is
  a turn in flight" is what gates the next prompt, the first answer of a session is also
  the last one. `retireTurnThread_()` in `tui/app.cpp` is the one place that answers it,
  and it joins only when `ChatTurn::busy()` says the turn is over: joining a *running*
  turn would leave `running()` false with the worker still stepping it, and the pump
  would then step the same HTTP stream from the UI stack as well. (`TESTING.md`, "The
  second question in a session was never answered".)

## Where the work runs: a thread where the platform has one, a timer where it does not

The requirement, stated plainly: **the UI must not be blocked while an HTTP response
is waited for, or while a tool call runs.** That rules out "pumped everywhere" as the
final answer, and it rules it out for a reason a state machine cannot argue away: on
these platforms waiting for a child process has no non-blocking form at all, so a tool
call blocks whatever runs it, and the only way the screen keeps moving is if the thing
being blocked is not the thread that draws.

So the direction is: **run the work on a thread on the platforms that have them, and
emulate the thread where they do not** -- DOS by stepping several state machines from a
timer tick, which is the same cooperative shape the pump already is. Threads were
measured working on the OS/2 target, heap and `printf` and TCP/IP from a child
included, so the platforms divide as `Threading: what the platforms have` above; what
is missing is not a platform's permission but two headers of atui's own.

What that does *not* change is the part worth keeping from the pumped design, and the
distinction matters, because the thing this restructure spent a week deleting was not
"a thread" -- it was **two transports and a handoff between them**:

- **One body of logic.** `HttpStream`, `SseStream`, `ChatRequest`, `ChatTurn` stay
  exactly as they are: `start()`, `step(waitMs)`, `busy()`, `abort()`, a sink. Nobody
  in them knows or cares who calls `step()`.
- **One owner per machine**, chosen by whoever holds it -- and now: a thread.
- **One UI-side path.** The thread's sink calls go into a queue the UI drains on its
  own event loop, and on a platform with no thread the same queue is filled by the
  cooperative step on the UI's own timer. The screen code does not have two versions,
  and neither do the tests.
- **The sink still never blocks**, and it still does not draw: on a threaded host it
  is where the handoff happens; the thread that owns the screen is the one that draws.

### The order to do it in

1. ~~`core/thread.{h,cpp}`~~ **done**: `core/thread.h` with `thread_posix.cpp`,
   `thread_os2.cpp` (`_beginthread` plus an event semaphore for the join),
   `thread_win.cpp` (compiles; not yet run on Windows, and the file says so) and
   `thread_none.cpp`, which is what makes "no threads" a configuration that works
   rather than a link error. No `<atomic>` anywhere: sharing is a mutex and a queue,
   because the mutex atui has on OS/2 is a kernel semaphore and that is enough. Tested
   in three configurations on the host, including one built specifically to have no
   threads, and compile-checked on the target (`TESTING.md`, "The thread seam").
2. ~~`core/task_runner.{h,cpp}`~~ → **`net/turn_queue.{h,cpp}`, and no runner.** What
   turned out to be wrong about the plan is the word "generic": a runner in `core`
   would have to know when a machine is waiting on its owner rather than on a socket,
   and the only honest way for it to learn that is a hook every machine implements --
   which is a framework, and frameworks are how a port ends up with two ways to do a
   thing. So `core` keeps `Thread` (one thread, one join, no opinions), and the pump
   loop lives with the machine that has the states: `while (turn.busy()) { if
   (!queue.waitIfWaiting()) turn.step(50); }`. The queue is the part that is genuinely
   shared and genuinely tested: `net::TurnQueue` implements `ChatTurn::Sink`, appends
   on the worker's stack in order, and carries the approval question both ways -- take
   it once, answer it once, and a question nobody answers ends as a refusal.
3. Put a `ChatTurn` behind it. The visible win is a `run_command` that takes a minute:
   today it stops the screen, and after this it does not.
4. Move the process-wide state out of the way first, in the same change: read once at
   the boundary and pass values, which `ChatTurn::start()` already does for the
   endpoint. The list it has to cover is above under "What a threaded host has to
   guard"; the plan cache is the one that already raced in the old threaded model.
5. ~~Decide `-bm` as a build configuration~~ **Decided against, by measurement.** The
   OS/2 build defines `ATUI_HAVE_OS2_THREADS` and does not pass `-bm`: with and without
   it, two children ran 100,000 concurrent `new`/`delete` pairs and finished clean, and
   `__MT__` is defined by neither. The flag would cost a rebuilt tvision -- 177 objects
   that all have to agree about the run time -- for nothing measured.
6. **The wake-up, settled by measurement rather than by design** (`TESTING.md`, "The
   transcript was the freeze"). The UI thread on the box looked like a thread that was
   never woken -- 317 seconds without a timer event -- and the fix that would have
   followed from that guess was a wakeup channel into tvision's input wait. Measured,
   the input wait returns when asked (20 calls a second, none over 70 ms) and the timer
   fires at ~20 Hz; what held the UI thread for 317 seconds was the transcript's own
   layout, quadratic in the conversation because every streamed chunk re-wrapped and
   repainted the whole document. That is fixed, and a record now reaches the screen
   within one tick on every platform, so **no wakeup pipe is needed and none was built**
   -- on OS/2 there is nothing to wake anyway, since readiness is `KbdPeek()` on a
   console rather than a descriptor a `select()` could watch.
   What the rule comes down to is the two that the measurements actually support:
   `pumpUntilDone()` never runs on the UI thread, and a UI path that costs more than a
   tick is a bug on the slowest target even when it is invisible on the fastest.

`-DATUI_HAVE_THREADS` is the only place the platforms differ, and the state machines
never test it. That is the test the design has to pass: a machine that can be stepped
by a thread and by a timer without either one being mentioned in it.

## The screen on OS/2: VIO, and the session handle is 0

Two rules about the display on the target, both consequences of one decision, and both
things a person will otherwise discover as a bug.

**VIO is the display, and it works in a telnet session as well as at the machine's own
screen.** It was ruled out here by a mistake of mine, which is worth recording because it
cost the port its only way of drawing on the box: the session handle passed to every `Vio*`
call was `1`, which is not a handle but a leftover from the 16-bit guarded-segment era, and
the answer it produced -- `ERROR_VIO_INVALID_HANDLE` (436) -- looked like a policy of the
system rather than a bug in the probe. **The handle is 0.** With it, on the box and from a
telnet session, `VioGetMode` reports the geometry, `VioWrtCellStr` writes, `VioReadCellStr`
reads back what was written, `VioSetCurPos` moves the cursor, and `KbdPeek` sees the keys.
The two facts that should have contradicted the 436 are in the same report: `KbdOpen(0)`
and `MouOpen(0)` both succeeded, and a process with no session does not get a keyboard and
a mouse. `tools/os2/probe_vio.c` is the probe, and it answers all of this in one run.

What the API actually looks like in Open Watcom, since it is not the 32-bit shape the
documentation's summaries suggest: these entry points are `APIRET16 APIENTRY16` and were
never ported to 32-bit types, so lengths are `USHORT` where a modern reader expects
`PULONG` (`VioGetBuf`, `VioReadCellStr`, `VioGetAnsi`), and the write call keeps its 1.x
name, **`VioWrtCellStr`**, not `VioWriteCellStr`. `VIOMODEINFO.row` and `.col` are the
*count* of rows and columns, so valid coordinates are `0 .. row-1`; asking for row 25 of a
25-row screen answers 358 (`ERROR_VIO_ROW`). A cell is a character and an attribute byte --
the same byte the rest of tvision uses, which is why the 16-colour themes need no mapping.

**A telnet server can render this session's screen, provided the client says it is ANSI,
and it renders it by diffing.** The evidence is the wire itself: a `VioWrtCellStr` of
`ATUI-VIO-PROBE-OK` at row 24 with attribute 0x1E puts this on the connection --

    ESC [ s   ESC [ ? 7 l   ESC [ 2 5 ; 1 H   ESC [ 0 ; 1 ; 3 3 ; 4 4 m   ATUI-VIO-PROBE-OK   ESC [ u

-- save cursor, stop autowrap, position, colour, text, restore cursor. Intensity becomes
`1`, so 0x1E is `33;44`; 0x1F is `37;44`. Every row from 0 to 24 can be repainted this way
(written, held, restored, one after another, all of them visible on the wire), so a
full-screen application is not restricted to a band at the bottom. And because the server
diffs against the image it last sent, **repainting whole rows costs nothing that changed
nothing** -- which is the flood problem solved on the target by the layer that owns the
answer. What a program writes can also be read back, cell for cell, over the same
connection: standing in front of the machine and measuring from here are the same
observation. The client has to mean ANSI -- the Windows telnet client with `/t ansi` and
Zoc work; answering the terminal-type query with `pcansi` renders nothing, and TeraTerm
does not do it at all.

**The size is the session's, asked once.** `VioGetMode` on this box answers 80x25, and it
answers 80x25 to a client whose window is 100x40 at login and 80x25 resized to 100x40: the
telnet server's session screen is fixed, and OS/2 windows do not resize under a running
program. So the driver asks once at startup and never polls -- no `ESC [ 18 t`, no
`VioSavRedrawWait`, no size timer. A full-screen session the operator configured as 132x43
will answer 132x43, which is the point of asking instead of assuming.

**Which display is in use is asked once, at construction, and never again.** The driver
calls `VioGetMode( &mode, 0 )`: a session that answers has a screen and gets VIO, one that
does not gets the escape stream. `ATUI_OS2_STREAM=1` declines VIO deliberately, for a client
that cannot render it. `ATUI_COLS`/`ATUI_ROWS` are read only on the stream path -- under VIO
they would make the application lie about the screen it has been handed.

VIO is worth what it costs: the size is real, the box's own display works, the caret is the
session's caret, attributes are the byte tvision already carries, a program can read back
what it drew, and the repaint flood cannot occur because the server sends what changed.
Input goes the same way as output once the screen does: `KbdPeek` asks whether a key is
waiting and `KbdCharIn` takes it, which delivers **one record per key carrying the character,
the scan code and the modifier state**. That is not a refinement:

*   The scan code is what `tkeys.h` and every view compare against. conio answers a byte, so
    the stream path carries a table of the scan code a character probably came from, and an
    arrow key is two bytes that can arrive 390 ms apart and be read as two keys.
*   The modifier state is what an Alt hotkey *is*. There is no byte that says Alt, so on the
    stream path `kbAltF` cannot be produced at all -- and the heuristic that stands in for it
    (an escape followed by a letter means Alt+letter) is worse than nothing at a real
    keyboard, because Escape is a key people press on its own: Escape then `x` quit the
    program, since Alt-X is Quit. Measured before and after, both over the same session:
    under the stream path it exits, under VIO the `x` arrives as the letter it was.
*   `MouOpen`/`MouSetEventMask`/`MouReadEventQue` give the machine's own mouse. Note what the
    queue does not report: a button release. That arrives as a plain motion with no button
    bit set, which is why Open Watcom's own UI reads `fs & 0x06` as "button 1 is down" and
    never looks for an up. tvision wants press and release as separate events, and works it
    out from the button mask changing between one event and the next, so the driver reports
    the state it was given and the layer above makes clicks.

What it does not do yet:

*   **Ctrl-C leaves the screen as the program left it.** OS/2 delivers Ctrl-C to a VIO
    process by aborting the console call it is sitting in and cancelling the process at the
    DOS level -- measured, with the message `The external process was cancelled by a Ctrl+Break
    or another process.` -- so the C-level SIGINT handler never runs, the destructor never
    runs, and the saved screen is never written back. `DosSetCtrlCHandler` is the API that
    gives the process the choice instead. Nothing is lost but the operator's patience with
    `cls`: the transcript is flushed with every record.
*   **The mouse has not been verified from here.** The code is written, it compiles, and the
    API shapes came from working code rather than from a guess; but this server does not put
    mouse reports into the session's queue -- sending SGR `\e[<0;3;25M` arrives as the
    literal text `[<0;3;25M`, with the escape swallowed, the same way `ESC[H` does -- so
    there is no way to cause a mouse event over a cable. It needs a hand on the box.
*   **A forced stream in an ANSI-translating session draws garbage.** With VIO present, the
    escapes this driver writes are seen first by the session's own ANSI interpretation
    (`VioGetAnsi` says it is on) and then by the server's translation of the screen, so they
    arrive doubled: measured, the menu bar came out `A¢¢¢¢...`. That is the fallback seen in
    a configuration it was not meant for, not a fault in it -- and its own configuration, a
    session that answers 436 to `VioGetMode`, has not been produced on this box at all.

For the stream path the size still has to be stated rather than asked:

    [<P4>-D:\atui]set ATUI_COLS=100& set ATUI_ROWS=40& atui.exe

fills a 100x40 window (measured: separator across 98 columns, status line on row 40).

Keys read from a VIO session arrive as BIOS codes, which is more than the stream gives and
costs nothing to use: letters and digits as their ASCII byte with the scan code beside
them, arrows as `0xE0` with scan `0x48`/`0x50`/`0x4D`/`0x4B` for up/down/right/left,
Delete as `0xE0 0x53`, F1 as `0x00 0x3B`, Ctrl-T as `0x14` with shift state `0x0104`. The
server translates the arrow and Delete sequences and the SS3 forms (`ESC O P` is F1), but
not `ESC [ H`, `ESC [ F` or `ESC [ 11 ~`: those lose the ESC and arrive as the literal
characters after it, which is what "hotkeys generally cannot be sent over a telnet" looks
like in codes. A lone ESC is `0x00 0x00`. `KbdCharIn`'s wait/echo parameter has no named
constants in these headers; Watcom's own conio calls it with 0, meaning wait and do not
echo.

## A legacy terminal driver writes every cell it is handed

`tvision/source/tvision/tvwrite.cpp` calls `THardwareInfo::screenWrite()` for the run a
view just drew, and it does not compare anything first. So on the platforms that use the
classic layer -- OS/2 and DOS above all, because they cannot build the modern terminal
code that does its own diffing -- **a repaint is output**. Two rules follow, and both were
learned by getting them backwards (the measurements are in TESTING.md, "The separator that
redrew itself forever"):

*   **Draw each cell at most once per pass, and let the driver coalesce what it cannot
    avoid.** The shape `blank the row, then write the text over it` sends both halves if
    writes go out as they are made. Views cannot always avoid it -- a view does not know
    what is under it, and `TView::draw()` filling its rows first is the correct thing for
    a view to do -- so the driver is the place it gets fixed, by the frame coalescing in
    the third bullet. Padding text out to the width of the row (what atui's prompt does)
    is still worth doing: it keeps the *change set* small, which is what costs on a wire.
*   **Do not skip a repaint because nothing *you* changed.** A view does not own the screen:
    a sibling or the desktop can paint over it, and a view that decided it had nothing new
    to draw leaves a hole. Skipping has to happen where the truth is -- in the driver, which
    is the only thing that knows what the terminal was last sent. That is what its shadow
    buffer is for, and its one weakness is worth knowing: the shadow is a claim about the
    terminal, so anything that changes the screen behind the driver's back (a program
    sharing the terminal, a window resized) leaves the display wrong until something
    repaints those cells.
*   **The frame is the unit of output, not the write.** A shadow that compares per cell
    still shows the blank between a view's fill and its text, because the fill reaches the
    screen as a state of its own -- which is what a streamed answer looked like, flashing
    the whole response area once per character. The OS/2 driver therefore *defers*:
    `screenWrite()` only records what each cell should become, and `flushScreen()` --
    called from `waitForEvents()`, once per turn of the event loop, before it blocks --
    sends the difference between the last frame and this one. A cell written twice in one
    frame is sent once, with the value it ended on. `source/platform/hardware.cpp` defers
    for the same reason, in those words.

    The consequence for a porter is one rule about where output can be waited for: a frame
    appears when the application next goes looking for an event, so code that draws and
    then blocks on something *else* -- a child process, a sleep, a socket of its own --
    is not showing anything while it does. That is normal, and it is why every wait in
    atui goes through the event loop.

*   **One layout of a block costs the length of the block, so decide how often to pay
    for it.** The transcript re-wraps a block from its own beginning -- fold, markdown
    render, wrap, whole -- because a change anywhere in it can re-flow anything below.
    That is right for a block that is finished and wrong to do twenty times a second for
    one that is still arriving: the cost of an answer becomes its length times its
    duration, which is what "high cpu utilization as the response grows" was. The view
    therefore paces the layout of a block that is still `open` -- four times what the last
    layout cost, never under 120 ms, never over a second -- and lays out immediately for
    everything a person reads the result of: a block closing, a tool's result, a click.
    The pace has to be measured rather than chosen, and that is the portable lesson: 120 ms
    is eight repaints a second on a machine where a layout costs a millisecond and all of
    the cpu on one where it costs 120. The porter's note: this is a *pace*, not a cache, and so it cannot
    go stale; nothing is remembered about the text except the clock reading of the last
    layout. Deferred *caching* of laid-out rows is a faster thing to build and a
    different class of bug -- the markdown renderer reads the whole block for table
    widths and link definitions -- and has not been attempted here.

*   **And when the screen *has* been changed behind the driver's back, tell the driver.**
    The weakness in the bullet above is not hypothetical: a child process writes to the
    controlling terminal whenever it likes -- `sudo`'s password prompt goes to `/dev/tty`,
    past both pipes atui holds -- and the row it used then stays wrong indefinitely,
    because every repaint after it agrees with the shadow and sends nothing. So the driver
    has `THardwareInfo::redrawScreen()`: send the whole screen whether or not it changed.
    On the platforms with a modern driver that is `DisplayBuffer::redrawScreen()`, which
    already existed for this reason and is already called after an OSC sequence that might
    have messed up the terminal; on OS/2 it marks every cell of the shadow dirty and
    flushes, the shadow being the application's own picture of the screen. atui calls it,
    with the desktop redrawn first, when a dialog goes up and when it comes down, and once
    after any command has finished.

    Where to put that "once after" is the part that was got wrong first: marking *before*
    the child starts repairs the screen a few milliseconds too early and still leaves the
    prompt the child wrote. Mark it when the child is done, so that every byte it wrote is
    behind the repaint (`tools/run_command_tool.cpp`, `takeTerminalTouched()`).
## Text has one form: UTF-8, and a code page is a boundary

Adding UTF-8-capable output on Windows must not cost anything to a platform that does not
have it, which is the same shape of problem the path rules already settled and gets the
same three answers.

**One internal form.** Every string in atui is UTF-8: transcript blocks, tool arguments,
journal records, `~/.atui` files, the decision log, what is sent to a server and what
comes back. Nothing in the program is ever stored, passed or compared in a code page. A
build for DOS has UTF-8 in its data structures and never anything else; what differs is
what it can *display*, and that is a property of the view.

**Convert at the boundary, in the seam that owns it.** There are three boundaries and each
has one owner:

| Boundary | Who converts | What it does |
|---|---|---|
| the console | tvision's platform adapter | Windows: UTF-8 → UTF-16 and `WriteConsoleOutputW`, `ReadConsoleInputW` → UTF-8; it sets the console's own code pages and, on a legacy console with a bitmap font, chooses the OEM page instead of UTF-8 so an unsupported glyph degrades to a similar one rather than to noise. OS/2 and DOS: the code page *is* the boundary (CP437/CP850), and tvision's `TText::toCodePage` answers `'\0'` for a character it cannot express. |
| the screen's character set | `src/tui/ascii_fold.{h,cpp}` | The ASCII fold, where the terminal cannot do better than 8 bits. |
| the filesystem | atui, `src/core/paths.cpp` | Nothing yet, on any platform. On POSIX that is correct and free. On Windows it is a real defect, measured below. |

**A boundary that cannot represent something has to say so, and must not invent a
different value.** This is the rule a decoder learns the hard way (see `core/jsonstr.h`)
and it applies to bytes going out as much as to bytes coming in. `TText::toCodePage`
returning `'\0'` is the good shape: the caller decides. A Windows file call that
best-fits a name into a neighbouring name is the bad shape, and it is what happens today.

**The display language is English.** That is a scope decision, recorded with its
measurements in `WINDOWS_PORT.md` (*Scope: the display language is English*), and it is
about display, not about this contract: everything in this section is about moving bytes to
a boundary without lying about them, which an English-only product still needs, because an
em dash is not a foreign character, `café` is a name, and a model can answer in a language
atui will draw as boxes. What English does put out of scope is rendering CJK well, and with
it the per-console mode that would require console behaviour atui cannot measure. A port to
a new platform therefore inherits every rule in this section and no obligation to draw Han
-- and it should not weaken the width or fold rules in order to avoid that, because those
are what keeps the rest of the line in place when a character arrives that nothing on
screen can show.

**The fold is a property of the terminal in front of the program, not of the machine it
was compiled for.** `foldTerminalText()` answers yes for OS/2, DOS and DPMI and no
elsewhere, and `ATUI_FOLD` overrides it either way, because a CP850 window on a
UTF-8-capable host wants folding and a UTF-8 OS/2 session does not. It is read on every
call rather than cached so that it can be changed in front of a developer.

What that means for the platforms, in their own terms:

- **POSIX**: nothing changes and nothing new is required. Bytes go out as UTF-8 because
  that is what the terminal was already told to expect.
- **OS/2 and DOS**: unchanged, and that is the point -- no new code path runs there, the
  fold stays on, and the fact that some other platform can now draw an em dash is not
  visible to them at all.
- **Windows NT-family (2000, XP, 10)**: no fold, because the console boundary is UTF-16
  and does not care which code page the user left the window on. `SetConsoleOutputCP` is
  tvision's business, not a requirement atui imposes on the machine.
- **Win32s, Windows 3.1, Windows 9x** (the Borland C++ 5 targets): there is no Unicode
  console there, so those builds want the fold. It must be asked, not assumed from the
  OS name -- and the signal must be one that does not lie on a modern system, which rules
  out the version-number calls that report 6.2 to an unmanifested binary.

Nothing stored is affected by any of this. A folded screen is a decision about pixels: the
transcript block, the journal and the log keep the UTF-8 they were given, so a session on
a DOS box and a session on a Windows 10 box produce the same files, and the difference is
only what a person could see at the time.

**The gap this leaves, measured on the target.** atui uses the A-family file API on
Windows (`_access`, `CreateFileA`, `FindFirstFileA`), and those read the bytes they are
given as the **ANSI** code page. So a UTF-8 name is not a name Windows understands, and
the failure is not an error, it is a different file (console code page 437, ANSI 1252):

    file created as p3_caf<U+00E9>.txt with CreateFileW
      _access with UTF-8 bytes    -> not found
      _access with CP1252 bytes   -> found

    a file named p3_<U+65E5><U+672C>.txt, seen through FindFirstFileA
      -> 70 33 5F 3F 3F 2E 74 78 74          "p3_??.txt": the name is gone
      -> FindFirstFileW returns 65E5 672C    and it is not gone, only lost

    atui creating a file with UTF-8 bytes
      -> succeeds, err=0, and makes p3_caf<U+00C3><U+00A9>.txt

That last line is the one to be troubled by: `caf\xc3\xa9` became `cafÃ©`, a file nobody
asked for, created without complaint. It is the same failure as a JSON decoder that drops
a backslash, at the other end of the program, and it has the same consequence for policy:
the name the permission layer decided about is not the name the file got, and a lossy
mapping can also run the other way, two spellings collapsing onto one file -- which is
the 8.3-alias problem from `W5` arriving again through a wider door. The fix is the wide
API on NT behind the seam in `src/core/paths.cpp`, with the same rule as every other
boundary: refuse a name that cannot survive the round trip instead of accepting a
near-miss, and leave DOS, OS/2 and the Win16/Win32s builds exactly where they are.

**A string's length in bytes is not its width on screen.** The internal form is UTF-8, and
UTF-8 makes the number of bytes a function of the character rather than of the text: `é`
is two bytes, an em dash or an arrow three, an ideograph three. A layout that advances one
column per byte is therefore wrong by one column per continuation byte -- invisible until
something is padded, wrapped or aligned, and then visible in proportion to how much of the
text is not ASCII. This is not a Windows defect and not a tvision one. atui's own wrapping
rule used to state it as policy, in a comment that was a simplification rather than a lie
about the screen it was written for:

    src/tui/wrap.h:4   // One byte is one display column (the app never measured cells)

Measured on the target, with a fixture whose rows line up only if widths are charged
correctly (five em dashes in a row, so a wrong charge is five cells): in prose, `A—B`
occupies three cells and draws one glyph; `é` gains one cell; arrows and curly quotes gain
two; an ideograph is charged three cells against the two the console draws it in. Inside a
fenced block the same characters look right, because a short line is neither padded nor
wrapped and the placement comes from the terminal's own advance -- which is exactly the
kind of half-correct that hides a bug: the transcript can show a character right and wrong
depending on whether it arrived in a code block.

The console's arithmetic, measured rather than assumed, is what a fix has to match:

    x日本y advances 6 cells        two per ideograph
    x—y   advances 3 cells         one per em dash
    xcéf y advances 5 cells        one per accented letter

and the buffer holds one code unit per cell with no spacer, so *storage and advance
disagree for wide characters* -- a fact invisible to anyone reading only the buffer or only
the screen.

So: **cell width is a property of the display boundary, asked once and used by every
layout.** It lives in `core/cells.h` -- `charCells()` for one character and where it ends,
`displayWidth()` for a string, `clipToColumns()` for the prefix of a string that fits --
and nine places ask it: the wrapper, markdown's word-fitting and inline column counter, a
table's cell widths *and* the padding that fills them out, `Line::width`, the title cut,
the transcript's draw cursor, and the input line's wrap, clip, padding and caret. Fixing
the wrapper alone would not have fixed the screen, which is the practical content of "asked
once and used by every layout": the list of consumers is the fix, not the function. Two of
those consumers were worse than misaligned -- markdown's long-word split and the input
line's wrap cut a character in half at a byte boundary, so half a character went to the
screen and into anything exported -- and one was invisible in a screenshot of one span: the
draw cursor advanced by bytes, so it only showed up as text after a non-ASCII span sitting
too far right.

Two things follow that keep the other platforms whole. Folding is not the fix -- folding to
ASCII makes byte and cell agree again only by destroying the text that was laid out, which
is a screen decision and the transcript keeps the bytes regardless. And a platform whose
screen really is one byte per cell (OS/2, DOS, where the fold is on anyway) must see no
behaviour change, so the width function belongs in the shared code rather than in a branch.

Two more things followed from how it was answered. The answer is a table, not a question to
the live console, because a layout has to be reproducible in a self-test that runs with no
terminal and has to give every caller in one frame the same number; where the table and a
terminal could disagree it charges *more*, so the failure is a row that wraps early rather
than text drawn over a column it does not own. The table's gaps are stated where they are:
Indic combining marks are absent, a Devanagari transcript therefore wraps slightly early,
and adding the block is a table edit. And a test that measures with the table it is checking
can only agree with itself, so `tests/cells_test.cpp` carries its own width oracle written
again on purpose -- which is how one of its own tests was found to be vacuous, comparing
each table row against itself, passing while the borders it claimed to check were at
columns 7, 6, 5 and 7.

## A measurement belongs to the host that made it

The Windows front's first two pieces of furniture -- the status band and the entry field, both in
`WINDOWS_PORT.md` -- produced three rules that are not about Windows, and every one of them cost a
measurement that had to be taken back.

**A status flag is a second value to check, never a shortcut for the first.** `EM_GETRECT` fills
in the rectangle a text control lays its text out in, and returns a success flag with it. On wine
the flag is FALSE and the rectangle is correct; on the Windows 10 target the flag is TRUE and the
rectangle is correct. Code that asks the flag and code that asks the opposite flag are therefore
both wrong, and each looks right from one of the two machines: the first version of this front's
credibility test asked whether the call had failed and fell back to an assumed margin on the host
where the API behaves the way the documentation says. The rule generalises past that call. The
same shape appeared in a test tool that printed "failed, error 0" while holding the right numbers,
and in a wheel whose direction was read from a word that had never varied in its life because the
delta had been put in the wrong half of a message parameter. Read the value; test the value; let
the flag be logged beside it so the next host can be compared on numbers.

**An emulator is a second host, not a proxy for the first.** wine and the target agreed on the
band's 13 px and disagreed on the cell: Courier 8x13 on wine, Fixedsys 8x15 on the box, so one
line of the prompt is 19 px on one machine and 21 px on the other, and every height derived from
it follows. Neither number is the general case and neither may be written into the code as a
constant. And wine handed a GUI image the console of the shell that started it, satisfying an
`isatty()` gate that on the target refused to start the program at all -- an emulator's generosity
is the most durable kind of bug, because nothing on the development machine ever reports it.

**A tool that reports a number is itself under test.** Both the instruments written for this work
-- `tools/bcc/entrydrive.cpp`, which drives a window's field from another process, and
`tools/bcc/probe_entry_rect.cpp`, which asks the SDK the questions the front answers with -- were
wrong in ways that produced plausible readings rather than errors. The checks that caught them were
that a value printed twice looked identical when it should not have, and that a second host was
asked the same question. Which is the cheapest form of the rule: measure on two machines as
early as the work can be run on two machines, and when one of them disagrees, believe the
disagreement rather than the documentation either host happens to agree with.
