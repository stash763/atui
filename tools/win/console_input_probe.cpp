/* What a Win32 console front may assume about input, measured on the host that
   runs the image.  atui's classic driver (tvision/source/tvision/hardwrvr.cpp)
   waits with WaitForSingleObject on the input handle, then reads records with
   ReadConsoleInput -- so a host where the handle is never signalled looks like a
   program that has stopped listening, and the difference between those two is
   worth more than one line of the app's own log.

   Build and run under the same conditions the image is run in.  Compile then
   link: the `wcl` driver route is not usable with these headers (E909 "Invalid
   register name 'eax'" from winnt.h), and wpp386 plus wlink is what
   tools/ow/build.sh does anyway.

       wpp386 -bt=nt -5 -D__WIN32__ -DWIN32 -DWINVER=0x0600 \
              -D_WIN32_WINNT=0x0600 -i="$OWINC_NT" -i="$OWINC_COMMON" \
              tools/win/console_input_probe.cpp -fo=probe.obj
       wlink system nt name console_input_probe.exe file probe.obj
       WINEDEBUG=-all wine console_input_probe.exe      # in a pty; type, or click

   WHAT IT ANSWERED, on 2026-12-14 with wine-9.0 and the image from
   tools/ow/build.sh wincon -- written here because both answers changed what this
   port says, and the last one is why tools/pty does not run its click case
   against a Windows console:

     1. Every SetConsoleMode call hardwrvr.cpp makes succeeds, one flag at a time,
        including ENABLE_EXTENDED_FLAGS and clearing ENABLE_QUICK_EDIT_MODE:
        0x1f7 in, 0x1b7 out, err=0 on all five.
     2. The input handle signals.  Typing returns WAIT_OBJECT_0, so the driver's
        infinite wait is not the reason a screen stops changing.
     3. ReadConsoleInput delivers real records with real PC scan codes: a 'x'
        arrives KEY down=1 vk=88 scan=45 ch='x', then the up event.
     4. A mouse escape sequence does NOT arrive as a MOUSE_EVENT.  An SGR press at
        6,13 comes in as keystrokes with the left-Alt state set -- vk=18 ctrl=0x2,
        then '[' and the rest -- the terminal driver has no mouse translation to
        do and reads the sequence as chords.  Nothing a console front does with a
        MOUSE_EVENT record can be reached this way.

   So: when a Windows console program draws and then appears deaf, the fault is
   not necessarily the console layer -- and an instrument that feeds it mouse
   gestures is feeding it Alt-chords.  tools/pty can drive it directly:

       tools/pty/drive.py wine --scenario ... --args console_input_probe.exe
*/
#include <stdio.h>
#include <windows.h>

static const char *waitName(DWORD r)
{
    if (r == WAIT_OBJECT_0) return "WAIT_OBJECT_0 (input ready)";
    if (r == WAIT_TIMEOUT) return "WAIT_TIMEOUT";
    if (r == WAIT_FAILED) return "WAIT_FAILED (getLastError)";
    return "other";
}

int main(void)
{
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0, n = 0, rc;
    INPUT_RECORD ir;
    BOOL ok;
    ULONGLONG t0;

    printf("handle=%p isConsole=%d\n", in, (int) GetConsoleMode(in, &mode));
    fflush(stdout);

    /* The exact sequence the driver uses, one call at a time, so a refusal names
       the flag that caused it instead of the whole mode. */
    printf("mode start      = 0x%lx\n", mode);
    ok = SetConsoleMode(in, mode | ENABLE_WINDOW_INPUT);
    printf("  +WINDOW_INPUT      ok=%d err=%lu\n", ok, GetLastError());
    ok = SetConsoleMode(in, mode & ~ENABLE_PROCESSED_INPUT);
    printf("  -PROCESSED_INPUT   ok=%d err=%lu\n", ok, GetLastError());
    ok = SetConsoleMode(in, mode & ~(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT));
    printf("  -ECHO|LINE_INPUT   ok=%d err=%lu\n", ok, GetLastError());
    ok = SetConsoleMode(in, mode | ENABLE_EXTENDED_FLAGS);
    printf("  +EXTENDED_FLAGS    ok=%d err=%lu\n", ok, GetLastError());
    ok = SetConsoleMode(in, mode & ~ENABLE_QUICK_EDIT_MODE);
    printf("  -QUICK_EDIT_MODE   ok=%d err=%lu\n", ok, GetLastError());
    GetConsoleMode(in, &mode);
    printf("mode end        = 0x%lx\n", mode);
    fflush(stdout);

    /* 2. Does the handle ever signal?  Six seconds is long enough to type into. */
    printf("waiting 6000 ms on the input handle ...\n");
    fflush(stdout);
    rc = WaitForSingleObject(in, 6000);
    printf("WaitForSingleObject -> %lu %s\n", rc, waitName(rc));
    fflush(stdout);

    /* 3. What is queued, and what does one record look like? */
    n = 0;
    GetNumberOfConsoleInputEvents(in, &n);
    printf("queued events   = %lu\n", n);
    fflush(stdout);
    t0 = GetTickCount64();
    while (GetTickCount64() - t0 < 6000) {
        n = 0;
        GetNumberOfConsoleInputEvents(in, &n);
        if (!n) { Sleep(50); continue; }
        if (!ReadConsoleInput(in, &ir, 1, &n) || !n) continue;
        if (ir.EventType == KEY_EVENT) {
            KEY_EVENT_RECORD *k = &ir.Event.KeyEvent;
            printf("KEY down=%d vk=%u scan=%u ch='%c' ctrl=0x%x\n",
                   k->bKeyDown, (unsigned) k->wVirtualKeyCode,
                   (unsigned) k->wVirtualScanCode,
                   k->uChar.AsciiChar ? k->uChar.AsciiChar : ' ',
                   (unsigned) k->dwControlKeyState);
            fflush(stdout);
            if (!k->bKeyDown) return 0;    /* one keypress is the answer */
        } else if (ir.EventType == MOUSE_EVENT) {
            printf("MOUSE x=%d y=%d state=0x%x flags=0x%x\n",
                   ir.Event.MouseEvent.dwMousePosition.X,
                   ir.Event.MouseEvent.dwMousePosition.Y,
                   (unsigned) ir.Event.MouseEvent.dwButtonState,
                   (unsigned) ir.Event.MouseEvent.dwEventFlags);
            fflush(stdout);
            return 0;
        } else {
            printf("event type %u\n", (unsigned) ir.EventType);
            fflush(stdout);
        }
    }
    printf("no key and no mouse within 6000 ms of reading\n");
    fflush(stdout);
    (void) out;
    return 0;
}
