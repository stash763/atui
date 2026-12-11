/*
 * xtestprobe -- put a real event on this X server, and say out loud what was sent.
 *
 * Rebuilt from scratch on 2026-12-10 after a server restart cleared /tmp, where the
 * original lived.  Smaller than the original on purpose: the passes that need it now
 * need a keystroke and a cursor, and a tool that carries verbs it cannot justify is
 * a tool whose output gets misread.  What it kept, and what made the original worth
 * writing:
 *
 *   -- It dlopens Xlib and XTEST rather than linking them, so "this build cannot
 *      even ask" and "this server has no XTEST" are different exits with different
 *      words.  wine's X driver answers XTEST, so under wine this is a hand.
 *
 *   -- Every verb prints what it sent -- keycode, modifier, how many events --
 *      because a silent injector and a platform that refuses look identical in a log
 *      that contains only answers.  That confusion cost a whole pass before it was
 *      understood: a key verb with the wrong argument count fell through every
 *      branch, printed nothing, and the pass wrote down that the keyboard was dead.
 *
 *   -- It says "not observed here" after sending.  This process has no idea whether
 *      the event arrived, was filtered, or went somewhere else; the witness is the
 *      application's own log or a reader like `entrydrive focus', and mixing the two
 *      is how an injector ends up testifying about itself.
 *
 * Build:  cc -O1 -o xtestprobe xtestprobe.c -ldl
 * Verbs:  ask | key <name|char|kc:N> | click <x> <y> [button] | move <x> <y>
 * Names:  tab, esc, enter, space, up, down, kc:<number>, and any letter,
 *         with "shift-" or "alt-" in front of one of them.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>

typedef struct Display Display;
typedef struct
{
    Display *(*OpenDisplay)(const char *);
    int (*CloseDisplay)(Display *);
    int (*XTestQueryExtension)(Display *, int *, int *, unsigned char *, unsigned char *);
    int (*XTestFakeKeyEvent)(Display *, unsigned int, int, unsigned long);
    int (*XTestFakeButtonEvent)(Display *, unsigned int, int, unsigned long);
    int (*XTestFakeMotionEvent)(Display *, int, int, int, unsigned long);
    int (*XSync)(Display *, int);
} X11;

static X11 X;

/* Standard PC X11 keycodes (evdev numbering): the keys a pass names by what they
 * mean, with kc:N as the escape hatch for the rest.  The letters are a table and
 * not arithmetic, because letters are not in alphabetical order on a keyboard -- 'a'
 * is 38 and 't' is 28 -- and a formula that pretends otherwise types a different
 * letter than the one that was asked for.  This pass catches itself doing that: its
 * first section reads the field's text back after typing it. */
#define KC_ESCAPE 9
#define KC_TAB    23
#define KC_ENTER  36
#define KC_SPACE  65
#define KC_UP     111
#define KC_DOWN   116
#define KC_SHIFT  50
#define KC_ALT    64      /* Alt_L: the key a dialog's underlined letter waits for */

static const int kc_for_lower[26] = {
    38, 56, 54, 40, 26, 42, 43, 44, 31, 46, 47, 48, 58,
    57, 32, 33, 24, 27, 39, 28, 30, 41, 25, 53, 29, 52
};

/* Names, with "shift-" and "alt-" as prefixes and the modifiers coming back as
 * flags rather than as extra events to send: an injector that returns a bare
 * keycode cannot report "shift held, nothing else arrived", which is the answer a
 * mnemonic pass needs when the letter is claimed by nobody.  Alt is here because
 * the dialogs' underlined letters are the last part of this front that had been
 * drawn and never pressed -- and because a mnemonic that works is indistinguishable
 * from one that was never sent unless the modifier's own press and release are in
 * the record too. */
static int
keycode_for(const char *c, int *shift, int *alt)
{
    *shift = 0;
    *alt = 0;
    if (!strncmp(c, "shift-", 6)) { *shift = 1; c += 6; }
    else if (!strncmp(c, "alt-", 4)) { *alt = 1; c += 4; }

    if (!strcmp(c, "tab"))          return KC_TAB;
    if (!strcmp(c, "esc"))          return KC_ESCAPE;
    if (!strcmp(c, "enter"))        return KC_ENTER;
    if (!strcmp(c, "space"))        return KC_SPACE;
    if (!strcmp(c, "up"))           return KC_UP;
    if (!strcmp(c, "down"))         return KC_DOWN;
    if (!strncmp(c, "kc:", 3))      return atoi(c + 3);
    /* One character only, and say why: an unknown name that silently typed its
     * first letter would have a pass holding a key it never asked for.  This
     * happened: an unknown word fell through to its first letter and a pass walked
     * the dialogs with Shift+S, recording a keyboard that had stopped moving. */
    if (c[0] != '\0' && c[1] != '\0') return -1;
    if (c[0] >= 'a' && c[0] <= 'z') return kc_for_lower[c[0] - 'a'];
    if (c[0] >= 'A' && c[0] <= 'Z') return kc_for_lower[c[0] - 'A'];
    if (c[0] >= '1' && c[0] <= '9') return 9 + (c[0] - '0');
    if (c[0] == '0')                return 19;
    return -1;
}

static int
load(void)
{
    void *x11 = dlopen("libX11.so.6", RTLD_NOW);
    void *xtst = dlopen("libXtst.so.6", RTLD_NOW);
    if (!x11 || !xtst)
        {
        fprintf(stderr, "dlopen: %s (this host has no Xlib/XTEST to even ask with)\n",
                dlerror());
        return 0;
        }
#define S(n, s) do { *(void **) &X.n = dlsym(xtst, s); if (!X.n) *(void **) &X.n = dlsym(x11, s); } while (0)
    S(OpenDisplay, "XOpenDisplay");
    S(CloseDisplay, "XCloseDisplay");
    S(XTestQueryExtension, "XTestQueryExtension");
    S(XTestFakeKeyEvent, "XTestFakeKeyEvent");
    S(XTestFakeButtonEvent, "XTestFakeButtonEvent");
    S(XTestFakeMotionEvent, "XTestFakeMotionEvent");
    S(XSync, "XSync");
#undef S
    return X.OpenDisplay && X.XTestQueryExtension;
}

int
main(int argc, char **argv)
{
    Display *d;
    int ev = -1, err = -1, major = 0, minor = 0;

    if (!load())
        return 2;
    d = X.OpenDisplay(NULL);
    if (!d)
        {
        fprintf(stderr, "XOpenDisplay failed: no DISPLAY, or the server rejects this client\n");
        return 2;
        }
    if (!X.XTestQueryExtension(d, &ev, &err, (unsigned char *) &major, (unsigned char *) &minor))
        {
        printf("XTEST: not present on this server\n");
        X.CloseDisplay(d);
        return 1;
        }
    printf("XTEST: present, version %d.%d\n", major, minor);
    if (argc < 2)
        {
        printf("verbs: ask | key <name|char|kc:N> | click <x> <y> [button] | move <x> <y>\n");
        printf("       names: tab esc enter space up down kc:N, letters; prefixes shift- alt-\n");
        X.CloseDisplay(d);
        return 0;
        }

    if (!strcmp(argv[1], "ask"))
        {
        printf("nothing sent: this was only the question\n");
        }
    else if (!strcmp(argv[1], "key") && argc >= 3 && X.XTestFakeKeyEvent)
        {
        int shift = 0, alt = 0;
        int kc = keycode_for(argv[2], &shift, &alt);
        if (kc < 0)
            {
            /* Said, not swallowed: an argument mistake that prints nothing is
             * indistinguishable from a keystroke that was ignored. */
            fprintf(stderr, "key: no keycode for [%s]; nothing was sent\n", argv[2]);
            X.CloseDisplay(d);
            return 2;
            }
        if (alt && X.XTestFakeKeyEvent(d, KC_ALT, 1, 0) == 0)
            fprintf(stderr, "key: the alt press was refused\n");
        if (shift && X.XTestFakeKeyEvent(d, KC_SHIFT, 1, 0) == 0)
            fprintf(stderr, "key: the shift press was refused\n");
        X.XTestFakeKeyEvent(d, (unsigned int) kc, 1, 0);
        X.XSync(d, 0);
        X.XTestFakeKeyEvent(d, (unsigned int) kc, 0, 0);
        if (shift && X.XTestFakeKeyEvent(d, KC_SHIFT, 0, 0) == 0)
            fprintf(stderr, "key: the shift release was refused\n");
        if (alt && X.XTestFakeKeyEvent(d, KC_ALT, 0, 0) == 0)
            fprintf(stderr, "key: the alt release was refused\n");
        X.XSync(d, 0);
        printf("XTEST: keycode %d%s%s pressed and released (not observed here)\n",
               kc, alt ? " with alt" : "", shift ? " with shift" : "");
        }
    else if ((!strcmp(argv[1], "click") || !strcmp(argv[1], "move")) && argc >= 4
             && X.XTestFakeMotionEvent && X.XTestFakeButtonEvent)
        {
        int x = atoi(argv[2]), y = atoi(argv[3]);
        int button = argc >= 5 ? atoi(argv[4]) : 1;
        X.XTestFakeMotionEvent(d, -1, x, y, 0);
        X.XSync(d, 0);
        if (!strcmp(argv[1], "click"))
            {
            X.XTestFakeButtonEvent(d, (unsigned int) button, 1, 0);
            X.XSync(d, 0);
            X.XTestFakeButtonEvent(d, (unsigned int) button, 0, 0);
            X.XSync(d, 0);
            printf("XTEST: button %d at %d,%d pressed and released (not observed here)\n",
                   button, x, y);
            }
        else
            printf("XTEST: pointer moved to %d,%d (not observed here)\n", x, y);
        }
    else
        {
        fprintf(stderr, "xtestprobe: no verb matched [%s] (ask, key, click, move)\n", argv[1]);
        X.CloseDisplay(d);
        return 2;
        }
    X.CloseDisplay(d);
    return 0;
}
