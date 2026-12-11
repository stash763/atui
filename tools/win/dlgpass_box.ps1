# dlgpass_box.ps1 -- the dialog keyboard on the Windows 10 image, driven by real keys.
#
# What this is for: the winui front's dialogs are real Win32 dialog boxes built from
# dialogs.rc, so everything a keyboard user gets -- the Tab order, the underlined letters,
# Enter, Escape -- is the system's dialog manager rather than code this front owns.  That
# makes it testable from outside and makes guessing cheap, so it is measured instead.  The
# record this writes is what TESTING.md cites; every claim in there should be reproducible
# by running this file.
#
# The front's own log (hardwwin.log, written in the app's working directory) and
# `entrydrive focus' are the witnesses.  The injector never testifies about its own effect:
# realinput.ps1 prints what it sent and nothing more, and no measurement here reads back a
# SendInput return value.
#
# Seven sections:
#   1. a conversation row (menucmd 1140) is measured for what it does -- a switch, not a
#      dialog.  A past pass sent that id expecting the Sessions dialog, got nothing, and
#      wrote down a reason about the config that the source contradicts: 1140 is kSessRows,
#      and the dialog is kCmdSessions, 1108, "Manage..." (Alt+N).
#   2. DLG_SESSIONS by the command that opens it, with the expectation from dialogs.rc
#      written down before the window exists: 10 controls, 7 with a live stop.  Sessions is
#      also the dialog that changes while you use it, so a real New is followed by a re-read
#      of the map.
#   3. Alt+letter in every dialog, both before and after the templates gained the letters PM
#      gives them.  Three witnesses per keypress -- the control's own state, the focused
#      control, and the front's log -- because toggling a checkbox moves neither the focus
#      nor a window, and one checkbox was written up as unmnemonic for exactly that reason.
#   4. that checkbox three ways: mnemonic, mnemonic again, and a click.
#   5. Enter and Escape as keys, with the config file hashed across the section because
#      Enter is the default button and a default button is allowed to save.  Each step first
#      checks its window is there: a dialog that refuses to close (Sessions with no row
#      picked) leaves the next menucmd opening nothing, and a keyboard then presses into a
#      window that is not there and reports nothing, which reads exactly like a dead key.
#   6. the editor last.  Prompts' Alt+E runs the configured editor through system(), which
#      waits, so the modal dialog is frozen until the editor is gone: a Tab while it lives
#      and a Tab after it dies is that measured.  It goes last because killing a process
#      leaves the foreground where a dead window was, and everything after it is deaf --
#      which is why recovery here is a posted message rather than another keystroke.
#   7. the photographs.  WM_GETTEXT returns "&New" with the ampersand intact, which is what
#      a template text is, so an outside reader cannot tell a mnemonic from a caption that
#      happens to hold an ampersand.  The screen can: the rectangle of each dialog comes
#      from the reader and the picture from CopyFromScreen, and tools/pngdiff.py bars counts
#      the underline in pixels.
#
# Two instrument notes, because both look like the application when they are the harness:
# FindWindowW and EnumWindows, from a PowerShell in this session, do not see the atui
# windows at all -- tried and answered empty while entrydrive, run from the same shell,
# listed them with geometry.  CopyFromScreen does capture them.  So no part of this script
# asks user32 for a window it could ask the reader about.
# And hardwwin.log is opened "w" when the front starts, so the log is read by line offset
# from the moment the script took over, not from the top of a file that may be someone
# else's run.
$ErrorActionPreference = 'Continue'
$ProgressPreference   = 'SilentlyContinue'
$RUN   = if ($Env:RUNDIR)  { $Env:RUNDIR }  else { 'C:\Users\stash\apprun6' }
$RI    = if ($Env:INJECTOR) { $Env:INJECTOR } else { 'C:\Users\stash\realinput.ps1' }
$STAGE = if ($Env:STAGE)   { $Env:STAGE }   else { 'http://10.0.8.2:8098' }
$ED    = Join-Path $RUN 'entrydrive.exe'
$EXE   = Join-Path $RUN 'atui.exe'
$CFG   = if ($Env:ATUI_CONFIG) { $Env:ATUI_CONFIG } else { 'C:\Users\stash\atui_cpp.ini' }
$LOG   = Join-Path $RUN 'hardwwin.log'
$PASS  = Join-Path $RUN 'dlgpass.txt'

function Write-Record($m) { Add-Content -Path $PASS -Value $m -Encoding ascii }

# The hand: one real keystroke, and its own line kept in the record so the pass says what
# it did rather than only what it saw.
function Invoke-Hand($args2) {
  $o = (& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $RI @args2 2>&1 | Out-String).Trim()
  if (-not $o) { $o = 'INSTRUMENT: realinput.ps1 printed nothing at all' }
  return (($o -split '[\r\n]+' | Select-Object -Last 1))
}
# The reader: separate process, separate thread, no interest in what just happened.
function Invoke-Ed($args2) {
  for ($try = 1; $try -le 4; $try++) {
    $o = (& $ED @args2 2>&1 | Out-String)
    if ($o -and $o.Trim()) { return @(((($o.Trim()) -split '[\r\n]+') | Where-Object { $_ -ne '' })) }
    Start-Sleep -Milliseconds 900
  }
  return @('INSTRUMENT: entrydrive answered nothing in 4 tries')
}
function Get-FocusLine($name) {
  try {
    foreach ($l in (Invoke-Ed @('focus', $name))) {
      $t = $l.Trim()
      if ($t -like 'focus: thread focus*') { return ($t -replace '^focus: thread focus ', '') }
    }
  } catch { return "INSTRUMENT: the focus read threw [$_]" }
  return 'INSTRUMENT: no thread-focus line'
}
function Get-Map($name) {
  @(Invoke-Ed @('focus', $name)) | ForEach-Object { $_.Trim() } | Where-Object { $_ -match '^focus: +[0-9]+\[' }
}
function Test-Dialog($title) {
  foreach ($l in (Invoke-Ed @('wins'))) { if ($l -like "*""atui - $title""*") { return $true } }
  return $false
}
function Get-Rect($title) {
  foreach ($l in (Invoke-Ed @('wins'))) {
    if ($l -like "*""$title""*") {
      if ($l -match '([0-9]+)x([0-9]+)\+(-?[0-9]+)\+(-?[0-9]+)') {
        return @{ X = [int]$matches[3]; Y = [int]$matches[4]; W = [int]$matches[1]; H = [int]$matches[2] }
      }
      return $null
    }
  }
  return $null
}
$script:Offset = 0
function Mark-Log {
  if (Test-Path $LOG) { $script:Offset = @(Get-Content $LOG -ErrorAction SilentlyContinue).Count } else { $script:Offset = 0 }
}
function Get-NewLog {
  $out = @()
  if (Test-Path $LOG) {
    $all = @(Get-Content $LOG -ErrorAction SilentlyContinue)
    if ($all.Count -gt $script:Offset) { $out = @($all[$script:Offset..($all.Count - 1)] | Where-Object { $_ -notmatch '^wait ' }) }
    $script:Offset = $all.Count
  }
  return , $out
}
# Opening with its precondition.  Two things are checked, in this order: that no window of
# that title is up BEFORE the command, and that one is up after it.  A modal already up
# disables the frame, and the command then opens nothing at all -- but the title test on its
# own is satisfied by the stale dialog, and a pass that presses keys into "a Sessions window"
# can be pressing into the one it forgot to close.  That is not hypothetical: a draft of this
# pass left a dialog open at the end of one section, and the next section's Escape "failed"
# while a perfectly healthy second dialog sat underneath it, and the record said the dialog
# manager had stopped answering Escape.
function Open-Dialog($id, $name) {
  if (Test-Dialog $name) {
    Write-Record "    PRECONDITION: a $name window was already up before menucmd $id; not pressing into it"
    return $false
  }
  & $ED menucmd $id | Out-Null
  Start-Sleep -Seconds 2
  if (-not (Test-Dialog $name)) {
    Write-Record "    PRECONDITION: menucmd $id opened no $name window; not pressing anything"
    return $false
  }
  return $true
}
function State-Of($name, $id) {
  foreach ($m in (Get-Map $name)) { if ($m -match " id=$id(\s|$)") { return $m } }
  return "INSTRUMENT: no child id=$id in $name"
}
# One Alt+letter, three witnesses, one line of record.
function Alt-Key($letter, $name) {
  Mark-Log
  Invoke-Hand @('key', ('{0:X}' -f [int][char]$letter.ToUpper()), 'alt') | Out-Null
  Start-Sleep -Seconds 1
  $eff = Get-NewLog
  $f = Get-FocusLine $name
  if ($eff.Count -gt 0) {
    $line = ($eff -join ' | ')
    if ($line.Length -gt 150) { $line = $line.Substring(0, 150) }
    Write-Record "    alt-$letter : log [$line]  focus $f"
  } else {
    Write-Record "    alt-$letter : nothing in the log  focus $f"
  }
}

Set-Content -Path $PASS -Value '' -Encoding ascii
Write-Record "atui.exe     sha256: $((Get-FileHash $EXE -Algorithm SHA256).Hash)"
Write-Record "entrydrive   sha256: $((Get-FileHash $ED -Algorithm SHA256).Hash)"
Copy-Item $CFG "$CFG.dlgpass" -Force
Stop-Process -Name atui, notepad -Force -ErrorAction SilentlyContinue
Start-Sleep -Seconds 1
$env:ATUI_CONFIG = $CFG
Start-Process -FilePath $EXE -WorkingDirectory $RUN
$up = $false
for ($i = 0; $i -lt 30; $i++) {
  Start-Sleep -Seconds 1
  foreach ($l in (Invoke-Ed @('geom'))) { if ($l -like '*frame client*') { $up = $true } }
  if ($up) { break }
}
Write-Record "frame up: $up after $i s"
Write-Record "atui.ini sha256 at start: $((Get-FileHash $CFG -Algorithm SHA256).Hash.Substring(0,16))"
Mark-Log

Write-Record ''
Write-Record '=== 1. what a conversation row does, so the old confusion cannot come back'
Write-Record "  windows titled Sessions before: $(Test-Dialog 'Sessions')"
& $ED menucmd 1140 | Out-Null
Start-Sleep -Seconds 2
Write-Record '  after menucmd 1140 (kSessRows: a conversation row, not a dialog):'
Write-Record "    windows titled Sessions: $(Test-Dialog 'Sessions')"
Write-Record "    log: $((Get-NewLog) -join ' | ')"
Write-Record "    focus: $(Get-FocusLine 'atui')"

Write-Record ''
Write-Record '=== 2. DLG_SESSIONS by the command that opens it (kCmdSessions = 1108, "Manage...")'
Write-Record '  expectation from dialogs.rc, written before the window exists: 10 controls;'
Write-Record '  the ones that should carry a live stop are list, title edit, New, Rename, Delete, Switch, Cancel = 7'
if (Open-Dialog 1108 'Sessions') {
  $map = Get-Map 'Sessions'
  foreach ($m in $map) { Write-Record "    $m" }
  $stops = @($map | Where-Object { $_ -like '*TABSTOP*' })
  Write-Record "  live stops: $($stops.Count) (the expectation was 7)"
  Write-Record ('  what carries one: ' + (($stops | ForEach-Object {
      if ($_ -match '^focus: +[0-9]+\[(.*)\] id=([-0-9]+)') { "$($_.Substring($_.IndexOf('[')))" }
    }) -join ' '))
  $i = 1
  while ($i -le ($stops.Count + 1)) {
    Write-Record "      $(Invoke-Hand @('key', '9'))"
    Start-Sleep -Seconds 1
    Write-Record "    Tab $i : $(Get-FocusLine 'Sessions')"
    $i++
  }
  foreach ($i in 1..2) {
    Write-Record "      $(Invoke-Hand @('key', '9', 'shift'))"
    Start-Sleep -Seconds 1
    Write-Record "    Shift+Tab $i : $(Get-FocusLine 'Sessions')"
  }
  $newid = $null
  # `&?` because the caption is "&New" now: a pattern looking for "New" matches nothing on a
  # template whose buttons carry letters, and the step then clicks control "#" -- which is no
  # control at all -- while the line below it still prints a stop count that looks measured.
  foreach ($m in $map) { if ($m -match 'id=([-0-9]+).*"&?New"') { $newid = $matches[1] } }
  if (-not $newid) { Write-Record '  INSTRUMENT: no New button in the map: the dialog is not being changed under itself' }
  Write-Record "  the dialog that changes under you: New, id $newid"
  Mark-Log
  & $ED dlgclick Sessions "#$newid" | Out-Null
  Start-Sleep -Seconds 2
  Write-Record "    log: $((Get-NewLog) -join ' | ')"
  $stops2 = @(Get-Map 'Sessions' | Where-Object { $_ -like '*TABSTOP*' })
  Write-Record "    live stops after New: $($stops2.Count) (was $($stops.Count))"
  Invoke-Hand @('escape') | Out-Null
  Start-Sleep -Seconds 1
  Write-Record "  windows left after Escape: $(Test-Dialog 'Sessions')"
}

Write-Record ''
Write-Record '=== 3. Alt+letter pressed in every dialog'
Write-Record '  the letters are the ones some control somewhere is named for, plus q, which nothing claims.'
$letters = @('c','d','e','i','m','n','o','q','r','s','t','y')
foreach ($spec in @('1106:Switch model:none','1105:Theme:&Classic &Dark','1104:Settings:none','1102:Undo a file change:&Restore &Discard','1107:Prompts:&Include &Edit &Reload','1103:Providers:&Resend thinking in history','1108:Sessions:&New &Rename &Delete')) {
  $parts = $spec -split ':'
  $id = $parts[0]; $name = $parts[1]; $decl = $parts[2]
  if (-not (Open-Dialog $id $name)) { Write-Record "--- $name : skipped, see the PRECONDITION line above"; continue }
  Write-Record "--- $name (mnemonics declared in the template: $decl)"
  foreach ($l in $letters) {
    if ($name -eq 'Prompts' -and $l -eq 'e') {
      Write-Record '    alt-e : left for section 6: it starts an editor and that one goes last'
      continue
    }
    Alt-Key $l $name
  }
  # Two presses, counted, because a letter nothing claims can leave the frame's menu bar in
  # menu mode and the first Escape then leaves the menu rather than refusing the dialog.
  # How many it takes is a per-host answer, which is why it is measured on both rather than
  # once: wine and Windows are two dialog managers and this is one of the places they were
  # reported to differ.
  Invoke-Hand @('escape') | Out-Null
  Start-Sleep -Seconds 1
  $one = -not (Test-Dialog $name)
  Invoke-Hand @('escape') | Out-Null
  Start-Sleep -Seconds 1
  Write-Record "  Escape after the letters: closed on the first press: $one; on the second: $(-not (Test-Dialog $name))"
}

Write-Record ''
Write-Record '=== 4. the two checkboxes three ways, with their own state as the witness'
# A checkbox is the control a keyboard claim gets wrong most easily: toggling it moves the
# focus nowhere and opens and closes nothing, so a witness that watches the window sees an
# inert dialog.  Each is therefore read by `BM_GETCHECK' before, between and after.
foreach ($spec in @('1107:Prompts:Include the host brief:49', '1103:Providers:Resend thinking in history:52')) {
  $p = $spec -split ':'
  $name = $p[1]; $label = $p[2]; $vk = $p[3]
  if (-not (Open-Dialog $p[0] $name)) { continue }
  $letter = [char][Convert]::ToInt32($vk, 16)
  $ctl = $null
  foreach ($m in (Get-Map $name)) { if ($m -match $label) { if ($m -match 'id=([-0-9]+)') { $ctl = $matches[1] } } }
  Write-Record "--- $name's checkbox, id $ctl, letter $letter"
  Write-Record "  open            : $(State-Of $name $ctl)"
  Invoke-Hand @('key', $vk, 'alt') | Out-Null
  Start-Sleep -Seconds 1
  Write-Record "  after alt-$letter : $(State-Of $name $ctl)"
  Invoke-Hand @('key', $vk, 'alt') | Out-Null
  Start-Sleep -Seconds 1
  Write-Record "  after again     : $(State-Of $name $ctl)"
  Mark-Log
  & $ED dlgclick $name "#$ctl" | Out-Null
  Start-Sleep -Seconds 1
  Write-Record "  after a click   : $(State-Of $name $ctl)  log $((Get-NewLog) -join ' | ')"
  Invoke-Hand @('escape') | Out-Null
  Start-Sleep -Seconds 1
  Write-Record "  Escape closed it: $(-not (Test-Dialog $name))"
}

Write-Record ''
Write-Record '=== 5. Enter and Escape as keys, each step checking its window is there'
Write-Record "  atui.ini sha256 before: $((Get-FileHash $CFG -Algorithm SHA256).Hash.Substring(0,16))"
if (Open-Dialog 1108 'Sessions') {
  Invoke-Hand @('escape') | Out-Null
  Start-Sleep -Seconds 1
  Write-Record "  Sessions, fresh: Escape closed it: $(-not (Test-Dialog 'Sessions'))"
}
if (Open-Dialog 1108 'Sessions') {
  Mark-Log
  Invoke-Hand @('key', '0D') | Out-Null
  Start-Sleep -Seconds 1
  Write-Record "  Sessions, Enter with no row picked: still open $(Test-Dialog 'Sessions'); log $((Get-NewLog) -join ' | ')"
  Invoke-Hand @('escape') | Out-Null
  Start-Sleep -Seconds 1
  Write-Record "  Sessions, Escape after that refusal: closed $(-not (Test-Dialog 'Sessions'))"
}
foreach ($spec in @('1106:Switch model', '1105:Theme', '1102:Undo a file change', '1103:Providers')) {
  $id = ($spec -split ':')[0]; $name = ($spec -split ':')[1]
  if (-not (Open-Dialog $id $name)) { continue }
  Mark-Log
  Invoke-Hand @('key', '0D') | Out-Null
  Start-Sleep -Seconds 1
  Write-Record "  $name : Enter closed it: $(-not (Test-Dialog $name)); log $((Get-NewLog) -join ' | ')"
}
Write-Record "  atui.ini sha256 after: $((Get-FileHash $CFG -Algorithm SHA256).Hash.Substring(0,16))"

Write-Record ''
Write-Record '=== 6. the editor, and whether the dialog is frozen while it lives'
# The witness is the shadow dump, not a keystroke.  `entrydrive grid` posts a message to
# the frame and the frame answers by writing the grid into its own log, so rows appearing
# means the application's thread ran, and rows NOT appearing for three seconds while
# something else is happening means it did not.  A keystroke cannot answer this: a key
# sent to a blocked thread sits in the queue and is processed when the thread returns,
# which is exactly what an earlier draft of this section mistook for a live dialog -- the
# Tab had moved the focus, but only after the editor was gone.
#
# The dialog itself is the control: the same dump is asked for with the modal dialog up
# and the editor not started, and a modal loop is not a blocked thread, so rows are
# expected there.
#
# And no reader call between the editor starting and it dying, which is not shyness but
# the box's own instruction: a draft of this section asked `entrydrive wins` while notepad
# was up, and the reader sat blocked for four and a half minutes -- entrydrive listing the
# desktop sends to the windows it lists, and a target inside system() is not going to
# answer.  It came back when the editor was killed, with the answer, which is the same
# fact as the grid rows in the shape of a hung harness.  Between those two lines the only
# witness allowed is the log file, because reading it needs no reply from anybody.
if (Open-Dialog 1107 'Prompts') {
  Mark-Log
  & $ED grid | Out-Null
  Start-Sleep -Seconds 2
  $rows = 0
  if (Test-Path $LOG) { $rows = @(Get-Content $LOG -ErrorAction SilentlyContinue | Where-Object { $_ -match '^grid row' }).Count }
  Write-Record "  with the modal dialog up and nothing else started: $rows grid rows answered in 2 s (a modal loop still runs the thread)"
  Mark-Log
  Write-Record "      $(Invoke-Hand @('key', '45', 'alt'))"
  Start-Sleep -Seconds 3
  Write-Record "  notepad alive: $(@(Get-Process -Name notepad -ErrorAction SilentlyContinue).Count)"
  & $ED grid | Out-Null
  Start-Sleep -Seconds 3
  $rowsLive = 0
  if (Test-Path $LOG) { $rowsLive = @(Get-Content $LOG -ErrorAction SilentlyContinue | Where-Object { $_ -match '^grid row' }).Count }
  Write-Record "  while the editor lives: $($rowsLive - $rows) grid rows answered in 3 s"
  Stop-Process -Name notepad -Force -ErrorAction SilentlyContinue
  Start-Sleep -Seconds 2
  $rowsAfter = 0
  if (Test-Path $LOG) { $rowsAfter = @(Get-Content $LOG -ErrorAction SilentlyContinue | Where-Object { $_ -match '^grid row' }).Count }
  Write-Record "  after the kill: $($rowsAfter - $rows) grid rows answered in total (a queue drains, so a zero above is a wait and not a loss)"
  Write-Record "  focus after it all: $(Get-FocusLine 'Prompts')"
  # Not an Escape: a killed process leaves the foreground where its window was, so a key
  # here can land on nothing.  A posted BM_CLICK goes to the control regardless, which is
  # the difference this pass is about.
  & $ED dlgclick Prompts '#2' | Out-Null
  Start-Sleep -Seconds 2
  Write-Record "  Cancel as a message after the kill: closed $(-not (Test-Dialog 'Prompts')); log $((Get-NewLog) -join ' | ')"
}

Write-Record ''
Write-Record '=== 7. the photographs: what the reader reads, and what the screen paints'
foreach ($pair in @('1108:Sessions:mnem-sessions.png', '1103:Providers:mnem-providers.png')) {
  $p = $pair -split ':'
  if (-not (Open-Dialog $p[0] $p[1])) { continue }
  foreach ($m in (Get-Map $p[1])) {
    if ($m -match '&(New|Rename|Delete|Resend)') { Write-Record "  reader: $m" }
  }
  $r = Get-Rect "atui - $($p[1])"
  if ($null -eq $r -or $r.W -lt 40 -or $r.H -lt 40) {
    Write-Record "  INSTRUMENT: no usable rectangle for $($p[1]) from the reader"
  } else {
    Write-Record "  reader's rectangle: $($r.W)x$($r.H) at $($r.X),$($r.Y)"
    $o = (& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $RI shot $r.X $r.Y $r.W $r.H (Join-Path $RUN $p[2]) 2>&1 | Out-String).Trim()
    $shotLines = @($o -split '[\r\n]+') | Where-Object { $_ -ne '' }
    Write-Record ('    ' + ($shotLines -join ' | '))
  }
  Invoke-Hand @('escape') | Out-Null
  Start-Sleep -Seconds 1
}

& $ED menucmd 1110 | Out-Null
Start-Sleep -Seconds 2
Stop-Process -Name atui, notepad -Force -ErrorAction SilentlyContinue
Write-Record ''
Write-Record "atui left: $(@(Get-Process -Name atui -ErrorAction SilentlyContinue).Count); notepad left: $(@(Get-Process -Name notepad -ErrorAction SilentlyContinue).Count)"
Copy-Item "$CFG.dlgpass" $CFG -Force
Write-Record "atui.ini restored from the backup taken before the run: $((Get-FileHash $CFG -Algorithm SHA256).Hash.Substring(0,16))"
try {
  $zip = Join-Path $RUN 'dlgpass.zip'
  Compress-Archive -Path $PASS, (Join-Path $RUN 'mnem-*.png') -DestinationPath $zip -Force
  $null = Invoke-WebRequest -Uri "$STAGE/box-dlgpass.zip" -Method Post -InFile $zip -UseBasicParsing
  Write-Record "posted the record and both photographs to $STAGE"
} catch {
  Write-Record "INSTRUMENT: could not post the zip: $_"
  try {
    $null = Invoke-WebRequest -Uri "$STAGE/box-dlgpass.txt" -Method Post -InFile $PASS -UseBasicParsing
    Write-Record 'posted the record on its own'
  } catch { Write-Record "INSTRUMENT: could not post the record either: $_" }
}
Write-Record "done: $(Get-Date -Format 's')"
