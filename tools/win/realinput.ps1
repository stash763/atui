# realinput.ps1 -- a real pointer and a real keyboard on the box, from inside it.
#
# Why this exists: every pass so far drove the front with posted messages, under a
# note that no real pointer could be reached here because the interactive session
# belongs to LogonUI and the windows-remote GUI channel cannot draw its control
# cursor.  Both of those block the *remote* hand and neither blocks a hand inside
# the session: SetCursorPos and mouse_event do not go through the remote-desktop
# channel at all, they go through the window manager, which is the thing that has
# never been tested here.  A posted WM_LBUTTONDOWN and a mouse_event differ in
# exactly the ways that matter for this front: the second is hit-tested, takes the
# focus, enters the scroll bar's modal loop and repeats, and a real Alt chord is
# delivered as a system key by the input stack rather than asserted by a caller.
#
# Usage, one verb per run (each is under a second):
#   powershell -File realinput.ps1 where
#   powershell -File realinput.ps1 click <x> <y>
#   powershell -File realinput.ps1 drag <x0> <y0> <x1> <y1> <steps>
#   powershell -File realinput.ps1 hold <x> <y> <milliseconds>
#   powershell -File realinput.ps1 wheel <x> <y> <notches>      negative = towards
#   powershell -File realinput.ps1 key <VK-hex> [shift|ctrl|alt]
#   powershell -File realinput.ps1 text <string>
#   powershell -File realinput.ps1 clickmenu <n>      the nth menu bar item, by hit
#   powershell -File realinput.ps1 clickpopup <row>   the nth row of the open popup
#
# Everything it says is about where the hand went; whether anything received it is
# read back by entrydrive and by the driver's own log, which is the same discipline
# the wine pass uses and for the same reason: the injector cannot be the witness.
param([Parameter(ValueFromRemainingArguments=$true)][string[]]$Rest)

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public class RI {
  [StructLayout(LayoutKind.Sequential)] public struct P { public int X; public int Y; }
  [StructLayout(LayoutKind.Sequential)] public struct R { public int L; public int T; public int Rr; public int B; }
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern bool GetCursorPos(out P p);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, UIntPtr extra);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte sc, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint vk, uint mapType);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string cls, string title);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out R r);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref P p);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(P p);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
  [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  /* kernel32, not user32: the first draft asked user32 for it and every call
   * answered EntryPointNotFoundException, which is a tool failing rather than
   * a platform refusing, and looks the same from a distance. */
  [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
  [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint a, uint b, bool attach);

  /* The finds, done in C# where a null pointer is a null pointer: PowerShell's
   * binder turns $null into the empty string for a string parameter, and
   * FindWindow("") means "match a window whose title is empty" -- a lookup that
   * answers nothing while GetForegroundWindow is holding the window itself.
   *
   * And a second thing, learned the hard way on 2026-12-11 and worth more than the
   * first: on the box, FindWindowW by title AND by class answers 0 for the front's
   * windows -- `atui`, `#32770` -- while entrydrive, a second process run from the same
   * shell in the same second, lists them with class, title and rectangle, and
   * GetForegroundWindow names the very handle FindWindow could not find.  Nothing in the
   * log distinguishes that from a front whose windows have vanished, which is why the
   * rule here is not "retry" but "ask the reader": every verb of this script that needs
   * a rectangle is given one by entrydrive's `wins` line, and the verbs that would find
   * it by title (`shot` with no rectangle, `zorder`, `styles`) are only good for a
   * window this shell can see, which the front's are not.  Why the two processes differ
   * was not established; that it does is, twice, with the calls printed above. */
  public static IntPtr ByTitle(string t) { return FindWindow(null, t); }
  public static IntPtr ByClass(string c) { return FindWindow(c, null); }
  public static IntPtr FirstPopup() { return FindWindowEx(IntPtr.Zero, IntPtr.Zero, "#32768", null); }
  public static IntPtr Foreground() { return GetForegroundWindow(); }

  public static string Name(IntPtr h) {
    if (h == IntPtr.Zero) return "(none)";
    StringBuilder c = new StringBuilder(128); GetClassName(h, c, 128);
    StringBuilder t = new StringBuilder(128); GetWindowText(h, t, 128);
    return "[" + c + "] \"" + t + "\"";
  }
  public static string Rect(IntPtr h) {
    R r; if (!GetWindowRect(h, out r)) return "(no rect)";
    return r.L + "," + r.T + " " + (r.Rr - r.L) + "x" + (r.B - r.T);
  }
  /* The click a hand makes: warp, down, up.  mouse_event's coordinates are only
   * used with MOUSEEVENTF_ABSOLUTE, and moving the pointer first is what a hand
   * does anyway -- it also means the point that is hit is the point that was set,
   * which GetCursorPos below confirms rather than assumes. */
  public static void Click(int x, int y) {
    SetCursorPos(x, y);
    mouse_event(2u, 0u, 0u, 0u, UIntPtr.Zero);
    System.Threading.Thread.Sleep(60);
    mouse_event(4u, 0u, 0u, 0u, UIntPtr.Zero);
  }
  public static void Press(int x, int y) { SetCursorPos(x, y); mouse_event(2u, 0u, 0u, 0u, UIntPtr.Zero); }
  public static void RightClick() {
    mouse_event(8u, 0u, 0u, 0u, UIntPtr.Zero);
    System.Threading.Thread.Sleep(60);
    mouse_event(16u, 0u, 0u, 0u, UIntPtr.Zero);
  }
  [DllImport("user32.dll")] public static extern int GetWindowLong(IntPtr h, int idx);
  [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr h, uint cmd);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  public static System.Collections.Generic.List<string> ZOrder() {
    /* EnumWindows hands back the z-order, but a delegate marshalled from a script
     * is a thing to get wrong; walking GW_HWNDFIRST/GW_HWNDNEXT is the same list
     * with nothing to collect. */
    var list = new System.Collections.Generic.List<string>();
    IntPtr h = GetWindow(GetShellWindow(), 4u);              /* GW_HWNDPREV of the shell: the top */
    if (h == IntPtr.Zero) h = GetWindow(GetShellWindow(), 3u);
    int i = 0;
    while (h != IntPtr.Zero && i < 40) {
      var sb = new StringBuilder(128); GetWindowText(h, sb, 128);
      var cb = new StringBuilder(64); GetClassName(h, cb, 64);
      R r; GetWindowRect(h, out r);
      list.Add((i + 1).ToString() + (IsWindowVisible(h) ? "  " : " hid ") + " [" + cb + "] \"" + sb + "\" " +
               r.L + "," + r.T + " " + (r.Rr - r.L) + "x" + (r.B - r.T));
      h = GetWindow(h, 2u);                                  /* GW_HWNDNEXT: downwards */
      ++i;
    }
    return list;
  }
  [DllImport("user32.dll")] public static extern IntPtr GetShellWindow();
  public static void Release() { mouse_event(4u, 0u, 0u, 0u, UIntPtr.Zero); }
  public static void Move(int x, int y) { SetCursorPos(x, y); }
  public static void Wheel(int notches) {
    /* WHEEL_DELTA per notch, signed: positive is the wheel turned away from the
     * user, which the API takes as the two's-complement bits in a UINT. */
    uint data = (uint)(120 * notches);
    mouse_event(0x800u, 0u, 0u, data, UIntPtr.Zero);
  }
  public static void Key(byte vk, string mod) {
    byte sc = (byte)MapVirtualKey(vk, 0);
    byte msc = 0; byte mvk = 0;
    if (mod == "shift") mvk = 0x10; else if (mod == "ctrl") mvk = 0x11; else if (mod == "alt") mvk = 0x12;
    if (mvk != 0) { msc = (byte)MapVirtualKey(mvk, 0); keybd_event(mvk, msc, 0u, UIntPtr.Zero); }
    keybd_event(vk, sc, 0u, UIntPtr.Zero);
    System.Threading.Thread.Sleep(30);
    keybd_event(vk, sc, 2u, UIntPtr.Zero);
    if (mvk != 0) keybd_event(mvk, msc, 2u, UIntPtr.Zero);
  }
}
'@

Add-Type -AssemblyName System.Windows.Forms

function Find-Atui { return [RI]::ByTitle('atui') }

$verb = if ($Rest.Count -gt 0) { $Rest[0] } else { 'where' }
# Forced to an array, and this one cost a run: a pipeline that yields one item
# assigns a *scalar* to $A, and $A[0] of the string '1' is the character '1',
# whose integer is 49 -- so `clickmenu 1' clicked at x = width/8*49, off the edge
# of the screen, where SetCursorPos clamps it and the desktop catches a click that
# was meant for a menu bar.
$A = @()
if ($Rest.Count -gt 1) { $A = @($Rest[1..($Rest.Count - 1)]) }

switch ($verb) {
  'where' {
    # Where everything is, as the window manager says: the front's window, its
    # client area's top-left (which is what a menu-strip click is measured from),
    # the foreground window (which is the difference between a keystroke arriving
    # and a keystroke going somewhere else), and where a point would land.
    $atui = [RI]::ByTitle('atui')
    Write-Output ("atui window: " + [RI]::Name($atui) + " " + [RI]::Rect($atui))
    if ($atui -ne [IntPtr]::Zero) {
      $p = New-Object RI+P; $p.X = 0; $p.Y = 0
      [void][RI]::ClientToScreen($atui, [ref]$p)
      Write-Output ("client origin on screen: " + $p.X + "," + $p.Y)
      # Every y the menu strip could be at, asked of the window manager rather
      # than assumed: which of these answers [atui] is where a hand has to land.
      foreach ($dy in 4, 10, 19) {
        $pt = New-Object RI+P; $pt.X = $p.X + 20; $pt.Y = $p.Y - $dy
        Write-Output ("  20 across, $dy above the client, " + $pt.X + "," + $pt.Y + ", is " + [RI]::Name([RI]::WindowFromPoint($pt)))
      }
      $pc = New-Object RI+P; $pc.X = $p.X + 200; $pc.Y = $p.Y + 100
      Write-Output ("  200 across, 100 below the client, " + $pc.X + "," + $pc.Y + ", is " + [RI]::Name([RI]::WindowFromPoint($pc)))
    }
    $fg = [RI]::GetForegroundWindow()
    Write-Output ("foreground window: " + [RI]::Name($fg) + " " + [RI]::Rect($fg))
    $pop = [RI]::FirstPopup()
    Write-Output ("menu popup: " + [RI]::Name($pop) + " " + [RI]::Rect($pop))
    $c = New-Object RI+P; [void][RI]::GetCursorPos([ref]$c)
    Write-Output ("cursor: " + $c.X + "," + $c.Y)
  }
  'focus' {
    # Asking for the foreground the polite way and then the other way, and saying
    # which worked: SetForegroundWindow is refused across a thread boundary unless
    # the caller attaches to the target's input queue first, and a pass that does
    # not check is a pass that types into nothing.
    $atui = [RI]::ByTitle('atui')
    if ($atui -eq [IntPtr]::Zero) { Write-Output 'no atui window'; break }
    $ok = [RI]::SetForegroundWindow($atui)
    Start-Sleep -Milliseconds 200
    $fg = [RI]::GetForegroundWindow()
    $attached = ''
    if ($fg -ne $atui) {
      $pid2 = 0; $tid = [RI]::GetWindowThreadProcessId($atui, [ref]$pid2)
      [void][RI]::AttachThreadInput([RI]::GetCurrentThreadId(), $tid, $true)
      [void][RI]::BringWindowToTop($atui)
      $ok2 = [RI]::SetForegroundWindow($atui)
      [void][RI]::AttachThreadInput([RI]::GetCurrentThreadId(), $tid, $false)
      Start-Sleep -Milliseconds 200
      $fg = [RI]::GetForegroundWindow()
      $attached = " (after AttachThreadInput + BringWindowToTop: $ok2)"
    }
    Write-Output ("SetForegroundWindow=$ok$attached, foreground now " + [RI]::Name($fg) +
                  ", matches atui: " + ($fg -eq $atui))
  }
  'click' { [RI]::Click([int]$A[0], [int]$A[1]); Write-Output "clicked at $($A[0]),$($A[1])" }
  'hold' {
    [RI]::Press([int]$A[0], [int]$A[1])
    Start-Sleep -Milliseconds ([int]$A[2])
    [RI]::Release()
    Write-Output "held at $($A[0]),$($A[1]) for $($A[2]) ms"
  }
  'drag' {
    $x0 = [int]$A[0]; $y0 = [int]$A[1]; $x1 = [int]$A[2]; $y1 = [int]$A[3]
    $n = if ($A.Count -gt 4) { [int]$A[4] } else { 12 }
    [RI]::Press($x0, $y0)
    for ($i = 1; $i -le $n; $i++) {
      [RI]::Move(($x0 + ($x1 - $x0) * $i / $n), ($y0 + ($y1 - $y0) * $i / $n))
      Start-Sleep -Milliseconds 25
    }
    [RI]::Release()
    Write-Output "dragged ($x0,$y0)->($x1,$y1) in $n steps"
  }
  'wheel' {
    [RI]::Move([int]$A[0], [int]$A[1])
    $n = [int]$A[2]
    $s = if ($n -ge 0) { 1 } else { -1 }
    for ($i = 0; $i -lt [Math]::Abs($n); $i++) { [RI]::Wheel($s); Start-Sleep -Milliseconds 80 }
    Write-Output "$n notch(es) at $($A[0]),$($A[1]): $(if ($n -ge 0) { 'away from the user' } else { 'towards the user' })"
  }
  'key' {
    $vk = [Convert]::ToByte($A[0], 16)
    $mod = if ($A.Count -gt 1) { $A[1] } else { '' }
    [RI]::Key($vk, $mod)
    Write-Output "key VK_$($A[0]) $(if ($mod) { "+$mod" })"
  }
  'text' {
    $s = ($A -join ' ')
    foreach ($ch in $s.ToCharArray()) {
      $vk = [System.Windows.Forms.Keys]::None
      $shift = $false
      if ($ch -ge 'a' -and $ch -le 'z') { $vk = [byte]([char]([int][char]'A' + [int][char]$ch - [int][char]'a')) }
      elseif ($ch -ge 'A' -and $ch -le 'Z') { $vk = [byte][char]$ch; $shift = $true }
      elseif ($ch -ge '0' -and $ch -le '9') { $vk = [byte][char]$ch }
      elseif ($ch -eq ' ') { $vk = 0x20 }
      elseif ($ch -eq '.') { $vk = 0xBE }
      elseif ($ch -eq ',') { $vk = 0xBC }
      elseif ($ch -eq '?') { $vk = 0xBF; $shift = $true }
      else { Write-Output "text: no VK for [$ch], stopped"; break }
      $m = ''; if ($shift) { $m = 'shift' }
      [RI]::Key($vk, $m)
      Start-Sleep -Milliseconds 20
    }
    Write-Output "typed $($s.Length) characters"
  }
  'clickmenu' {
    # The nth menu bar item, by hit: the strip above the client area, split into
    # as many pieces as there are top-level items, and the middle of the nth one.
    $atui = [RI]::ByTitle('atui')
    if ($atui -eq [IntPtr]::Zero) { Write-Output 'no atui window'; break }
    $p = New-Object RI+P; [void][RI]::ClientToScreen($atui, [ref]$p)
    $r = New-Object RI+R; [void][RI]::GetWindowRect($atui, [ref]$r)
    $n = if ($A.Count -gt 0) { [int]$A[0] } else { 1 }
    $item = ($r.Rr - $r.L) / 8                       # a generous slice for one title
    $x = $p.X + ($n - 1) * $item + [int]($item / 3)
    $y = $p.Y - 10                                   # the strip above the client
    [RI]::Click($x, $y)
    Write-Output "clicked menu item $n at $x,$y (client origin $($p.X),$($p.Y))"
  }
  'clickpopup' {
    $pop = [RI]::FirstPopup()
    if ($pop -eq [IntPtr]::Zero) { Write-Output 'no popup is open'; break }
    $r = New-Object RI+R; [void][RI]::GetWindowRect($pop, [ref]$r)
    $row = if ($A.Count -gt 0) { [int]$A[0] } else { 1 }
    $rows = if ($A.Count -gt 1) { [int]$A[1] } else { 11 }
    $y = $r.T + 6 + [int](($r.B - $r.T - 12) * (2 * $row - 1) / (2 * $rows))
    $x = $r.L + [int](($r.Rr - $r.L) / 2)
    [RI]::Click($x, $y)
    Write-Output "clicked popup row $row of $rows at $x,$y (popup " + [RI]::Rect($pop) + ")"
  }
  'rclick' {
    # A right button, for the desktop's own context menu: if a right-click at a
    # point opens a menu, then button events are delivered and hit-tested, and
    # which menu opens says what the hit test found.
    [RI]::Move([int]$A[0], [int]$A[1])
    [RI]::RightClick()
    Write-Output "right-clicked at $($A[0]),$($A[1])"
  }
  'styles' {
    # The window's own style words, because a window that a real click passes
    # through while a real keystroke reaches it is a window the hit test is
    # skipping -- and WS_EX_TRANSPARENT is exactly that, or the driver has
    # invented something.  Both words, printed as hex, with the bits named.
    $atui = [RI]::ByTitle('atui')
    if ($atui -eq [IntPtr]::Zero) { Write-Output 'no atui window'; break }
    $st = [RI]::GetWindowLong($atui, -16)
    $ex = [RI]::GetWindowLong($atui, -20)
    Write-Output ('  style  = 0x' + $st.ToString('X8') + ' (WS_CHILD ' + [bool]($st -band 0x40000000) +
                  ', WS_VISIBLE ' + [bool]($st -band 0x10000000) + ', WS_DISABLED ' + [bool]($st -band 0x08000000) +
                  ', WS_POPUP ' + [bool]($st -band 0x80000000) + ', WS_OVERLAPPEDWINDOW-ish ' + (($st -band 0x00CF0000) -eq 0x00CF0000) + ')')
    Write-Output ('  exstyle= 0x' + $ex.ToString('X8') + ' (WS_EX_TRANSPARENT ' + [bool]($ex -band 0x20) +
                  ', WS_EX_LAYERED ' + [bool]($ex -band 0x00080000) + ', WS_EX_TOOLWINDOW ' + [bool]($ex -band 0x80) +
                  ', WS_EX_TOPMOST ' + [bool]($ex -band 8) + ', WS_EX_NOACTIVATE ' + [bool]($ex -band 0x08000000) +
                  ', WS_EX_WINDOWEDGE ' + [bool]($ex -band 0x100) + ', WS_EX_CLIENTEDGE ' + [bool]($ex -band 0x200) + ')')
  }
  'popup' {
    # Just the popup, in one line, for a pass that polls it: the full `where'
    # report is six lines and a loop that asks ten times learns nothing from that.
    $pop = [RI]::FirstPopup()
    if ($pop -eq [IntPtr]::Zero) { Write-Output 'popup: none' }
    else { Write-Output ('popup: ' + [RI]::Rect($pop)) }
  }
  'client' {
    # The front's client origin and the geometry of its two children, in the
    # window manager's units, one line each: a pass that clicks needs the numbers
    # without the prose, and this one exists because a pass that guessed at the
    # field's row clicked in the transcript instead.
    $atui = [RI]::ByTitle('atui')
    if ($atui -eq [IntPtr]::Zero) { Write-Output 'no atui window'; break }
    $p = New-Object RI+P; [void][RI]::ClientToScreen($atui, [ref]$p)
    Write-Output ('client: ' + $p.X + ',' + $p.Y)
    $sc = [RI]::FindWindowEx($atui, [IntPtr]::Zero, 'ScrollBar', $null)
    if ($sc -ne [IntPtr]::Zero) { Write-Output ('scrollbar: ' + [RI]::Rect($sc)) }
    $ed = [RI]::FindWindowEx($atui, [IntPtr]::Zero, 'Edit', $null)
    if ($ed -ne [IntPtr]::Zero) { Write-Output ('edit: ' + [RI]::Rect($ed)) }
  }
  'pixprobe' {
    # What a rectangle of the screen is actually made of, as a colour histogram:
    # a picture of a piece of text is a background colour in the great majority
    # and a foreground colour in a few per cent of its pixels, and a picture of
    # nothing at all is one colour.  This exists because "the front paints the
    # transcript" has been asserted from a colour count twice, and one of those
    # times the pixels were a desktop gradient.  Give it a rectangle; the band,
    # a row of the grid, and an empty stretch of the client are the three worth
    # asking about together, because the third is the control that says whether
    # the first two mean anything.
    Add-Type -AssemblyName System.Drawing
    $x = [int]$A[0]; $y = [int]$A[1]; $w = [int]$A[2]; $h = [int]$A[3]
    $bmp = New-Object System.Drawing.Bitmap($w, $h)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($x, $y, 0, 0, (New-Object System.Drawing.Size($w, $h)))
    $g.Dispose()
    $hist = @{}
    for ($py = 0; $py -lt $h; $py++) {
      for ($px = 0; $px -lt $w; $px++) {
        $c = $bmp.GetPixel($px, $py)
        $k = ($c.R -shl 16) -bor ($c.G -shl 8) -bor $c.B
        if ($hist.ContainsKey($k)) { $hist[$k] = $hist[$k] + 1 } else { $hist[$k] = 1 }
      }
    }
    $total = $w * $h
    $bmp.Dispose()
    Write-Output ('pixprobe: ' + $w + 'x' + $h + ' at ' + $x + ',' + $y + ' = ' + $total + ' pixels, ' + $hist.Count + ' distinct colours')
    $hist.GetEnumerator() | Sort-Object -Property Value -Descending | Select-Object -First 6 | ForEach-Object {
      Write-Output ('  ' + $_.Value.ToString().PadLeft(6) + ' x #' + ('{0:X6}' -f [int]$_.Key) + '  ' + [math]::Round(100.0 * $_.Value / $total, 1) + '%')
    }
  }
  'zorder' { [RI]::ZOrder() | ForEach-Object { Write-Output ('  ' + $_) } }
  'raise' {
    # Put the window above everything in the z-order and say whether it stayed: a window
    # that falls back behind the desktop the moment it is released is a window no
    # pointer can reach, which is a different story from a pointer that does not work.
    $atui = [RI]::ByTitle('atui')
    if ($atui -eq [IntPtr]::Zero) { Write-Output 'no atui window'; break }
    # SWP_NOSIZE 1 | SWP_NOMOVE 2 | SWP_NOACTIVATE 16, summed in decimal because
    # PowerShell has no unsigned literal suffix and says so at parse time.
    $ok = [RI]::SetWindowPos($atui, [IntPtr](-1), 0, 0, 0, 0, 19)
    Write-Output ("SetWindowPos(HWND_TOPMOST, NOMOVE|NOSIZE|NOACTIVATE) = $ok")
  }
  'shot' {
    # A picture of a rectangle, from the screen rather than from the window: the
    # GUI channel cannot draw its control cursor, and PrintWindow paints one flat
    # colour for a front that draws from its own shadow, so the only witness left
    # is the desktop's own bits.  The colour count travels with the file, because
    # a picture of one colour and a picture of nothing else are otherwise
    # indistinguishable, and one has been filed as evidence before.
    #
    # Arguments, all optional: `shot [x y w h] [path.png]`.  With no rectangle it
    # photographs the front's window; with no path it writes C:\Users\stash\ptr-shot.png.
    Add-Type -AssemblyName System.Drawing
    $path = 'C:\Users\stash\ptr-shot.png'
    $rest = @($A)
    if ($rest.Count -gt 0 -and ($rest[$rest.Count - 1] -match '\.png$')) {
      $path = $rest[$rest.Count - 1]
      $rest = @($rest[0..($rest.Count - 2)])
    }
    $atui = [RI]::ByTitle('atui')
    if ($rest.Count -ge 4) {
      $x = [int]$rest[0]; $y = [int]$rest[1]; $w = [int]$rest[2]; $h = [int]$rest[3]
    } elseif ($atui -ne [IntPtr]::Zero) {
      $r = New-Object RI+R; [void][RI]::GetWindowRect($atui, [ref]$r)
      $x = $r.L; $y = $r.T; $w = $r.Rr - $r.L; $h = $r.B - $r.T
    } else { Write-Output 'no rectangle: no atui window and none given'; break }
    $bmp = New-Object System.Drawing.Bitmap($w, $h)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($x, $y, 0, 0, (New-Object System.Drawing.Size($w, $h)))
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose()
    # Sampled, not swept: GetPixel from PowerShell is slow enough that a full sweep
    # of a window takes longer than a tool call is allowed to, and a fifth of the
    # pixels answers the question being asked -- is there anything here at all.
    $set = @{}; $step = 6
    for ($py = 0; $py -lt $h; $py += $step) {
      for ($px = 0; $px -lt $w; $px += $step) { $set[$bmp.GetPixel($px, $py).ToArgb()] = 1 }
    }
    $bmp.Dispose()
    Write-Output ("wrote ${path}: ${w}x${h} at $x,$y, every ${step}px, distinct colours: " + $set.Count)
  }
  'escape' { [RI]::Key(0x1B, ''); Write-Output 'Escape' }
  default { Write-Output "unknown verb [$verb]" }
}
