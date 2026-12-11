# The dialog pass, as it came off the two hosts

Two machine-written records, quoted by `TESTING.md` for 2026-12-11:

| file | host | driver | driver sha256 | lines |
|---|---|---|---|---|
| `box-dlgpass.txt` | Windows 10, the physical box | `../dlgpass_box.ps1` | `792da1d010353bb0...` | 200 |
| `wine-dlgpass.txt` | wine on the Linux host | `../dlgpass_wine.sh` | `36a407910aa448d7...` | 192 |

They are here rather than only in the prose because the last time this front's tooling lived in a
scratch directory, a restart cleared it along with the day's records, and a measurement whose
evidence cannot be re-read is indistinguishable from one that was never made.  Nothing reads these
files programmatically; they exist so that a number in `TESTING.md` can be checked against the line
it came from, including the window handles, which are real and are not repeated by a second run.

Each host ran the pass twice.  Wine's two records are identical with `0x...` handles masked -- 0
differing lines in 192.  The box's differ in nine of 200: two are the New button the fixed caption
pattern found on the second run (`"New"` matched nothing once the template said `"&New"`) and the
store's answer to it, one is the conversation count that follows, one a control id, and four are
where the dialog happened to be on screen when its photograph was taken.  The photographs themselves
are not in here; the pixel numbers `TESTING.md` quotes for them come from
`python3 tools/pngdiff.py underlines <png> 8` on each frame, and both box runs give the same five.

Reproducing a record: start `atui.exe` and `entrydrive.exe` in `C:\Users\stash\apprun6` on the box
(`entrydrive serve` first, then the driver) and run `dlgpass_box.ps1`; on wine, `bash
dlgpass_wine.sh` with the wine prefix this repository's Windows tooling already uses.  Both drivers
back up the config they are pointed at and restore it on the way out, printing the hash they
restored, because section 5 presses Enter and Enter saves.
