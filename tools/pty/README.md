# The pty pass: measuring the Linux front against a screen, not against itself

Three of the four fixes in the 2026-12-13 section of `TESTING.md` were found by
this kit and every claim in that section was re-measured with it, so it lives
here rather than in somebody's `/tmp`.

The program runs in a pty. A scenario writes its input and a real terminal
emulator ([`pyte`](https://pyte.readthedocs.io/)) assembles the bytes into a
grid, which is what gets printed — including the cursor position the emulator
computed from those bytes. That is the whole point: a caret, an indent, and a
dialog's last row are claims about cells, and "the program says it drew it" and
"the screen shows it" are different facts. The disagreement between them is the
bug class — the approval box that showed ten rows of script and no question was
one, and it is invisible to any test that asks the program what it thinks it
rendered.

## Running it

```
python3 -m venv tools/pty/.venv && tools/pty/.venv/bin/pip install pyte
tools/pty/pass.sh                 # every case, grids in /tmp/atui-pty-pass/
tools/pty/pass.sh paste click     # or some of them
BINARY=./build-nothreads/atui tools/pty/pass.sh card
FRONT=wincon tools/pty/pass.sh    # the Open Watcom Windows console image, under wine
```

`pass.sh` starts `model.py`, writes an ini that points at it with the permission
mode that asks, and runs the cases at the geometry each measurement was taken
at. It does not judge the grids: read them against the expected result written
at the top of the case file. A script grepping for those words would be a test
of the words.

`drive.py` alone, for a scenario not in the kit:

```
ATUI_CONFIG=my.ini python3 tools/pty/drive.py build/atui --rows 24 --cols 72 \
    --scenario tools/pty/cases/card.py
```

## The driver, in one paragraph

A scenario is Python that sets `scenario` to steps: `("keys", b"...")` writes the
bytes in **one** `write()`, which is what a burst looks like to an input queue
that guesses; `("type", b"...")` writes a byte at a time 30 ms apart, which is
what typing looks like; `("wait", s)` pumps output; `("show", label)` prints the
grid with the cursor marked `<` and says in the heading whether that cursor is
visible or hidden; `("do", fn)` runs something with `fd`, `screen`, `pump` and
`resize` in scope. For anything paste-shaped the difference between
`keys` and `type` is the experiment — see `cases/paste.py`, where the order of
the steps is itself the case. `click(col, row)` builds an SGR press and release.
Visibility is in the heading because "the caret is in the middle of the
confirmation box" is only a defect if a caret is showing, and the two Windows and
Linux fronts leave a hidden cursor in different cells with a dialog up.

## Cases

| case | what it walks | backs |
|---|---|---|
| `card.py`, `cardlong.py` | the approval box at 24 rows (the height at which the old one lost its question), then the record of the call, with a command longer than the preview budget | "A record of a tool call shows the command" |
| `click.py` | clicks at a wrapped row, past the end of a row, on the separator, and in the transcript, each followed by a character typed | "A click in the prompt puts the caret where it landed" |
| `caret.py` | wrap boundary, a two-cell character at that boundary, home/end and vertical moves, a prompt taller than its panel, typing while the answer streams | the caret claims of the same section |
| `paste.py` | a burst-typed Enter before and after the terminal sends its first bracketed-paste marker, and a two-line paste between them | "A terminal that delimits its own pastes stops being second-guessed" |
| `dlgkeys.py`, `dlgkeys_space.py` | ten letters at the confirmation box, then Alt-Y; and Space on its own | "A dialog button answers its hot key only as an Alt chord" |

`model.py` is the scripted model: it answers a first turn with a streamed
`run_command` tool call — three lines of shell, the third longer than any
terminal, and a 90-line version if the message says "long" — and the turn after
with a long markdown answer, always the same bytes. A live model measures two
different answers, which measures nothing; that is also why
`tools/fake_stream.py` exists.

## Two fronts, and what each cannot be asked

The kit drives a **terminal program** in a pty, which it now does for two of
them: the Linux front, and the Open Watcom Windows console image
(`tools/ow/build.sh wincon`) under wine. The second is not a build trick — wine
sits between the pty and a PE32 console program, and what is read is that
program's own console calls rendered by an emulator that has never heard of
either. It is a check, which is what wine is for here.

What the Windows front cannot be asked through this instrument, and why:

* **a click.** wine's console driver does not turn a mouse escape sequence into a
  `MOUSE_EVENT`; measured with a probe that prints what `ReadConsoleInput`
  returns, an SGR press at 6,13 arrives as keystrokes with the left-Alt state set
  (`vk=18 ctrl=0x2`, then `[` and the rest). So `cases/click.py` is not in this
  front's list, and "a click puts the caret where it landed" stays a claim about
  the Linux front. A real mouse on a real console is the Windows box's to measure.
* **a bracketed paste.** `cases/paste.py` is about a terminal telling the queue
  where its paste begins; this front has no terminal between its keyboard and
  itself. What a burst of keys does here is the same question with a different
  shape, and it is written up in `TESTING.md` rather than run.
* **the wide-character expectation.** This front puts one byte in a cell, and the
  console answers a byte it cannot represent with `?` — the English-only scope
  `WINDOWS_PORT.md` records. The `caret.py` steps still run and still mean
  something: the caret follows a row the front wrapped.

The OS/2 fronts have their own instruments (`tools/os2/`) and their own records,
and nothing here should be read as a claim about them.

Nothing here measures timing: the waits in a scenario are "enough for this program
on this machine", not assertions, and a case that needs longer on slower hardware
should get a longer wait rather than a pass criterion. Nor does it measure the
windowed Windows front — that is `tools/win/`, which has the injector and the
resource checks a program that does not own a screen needs.
