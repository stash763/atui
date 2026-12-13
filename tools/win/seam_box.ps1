# seam_box.ps1 -- the desktop seam on the Windows 10 image, driven by the
# scripted model server, witnesses on the box and this side of the wire.
#
# Same script as tools/win/seam_wine.sh, run against the real thing: the
# server plays the model so the acts are deterministic (screenshot, windows,
# app_launch notepad, wait, windows, app_close, done), and every fact is read
# back independently: seam_shot.bmp from the capture tool itself, the tool
# results inside the next request body the front sent, entrydrive wins for the
# notepad's life and death, hardwwin.log for the transcript. The injector
# testifies about nothing.
#
# Box conventions inherited from dlgpass_box.ps1: hidden console launches for
# the reader, entrydrive is the only window lister trusted, hardwwin.log is
# read by offset, and nothing here asks user32 for a window PowerShell cannot
# see from this session.
$ErrorActionPreference = 'Continue'
$ProgressPreference   = 'SilentlyContinue'
$RUN   = if ($Env:RUNDIR) { $Env:RUNDIR } else { 'C:\Users\stash\seamrun' }
$STAGE = if ($Env:STAGE)  { $Env:STAGE }  else { 'http://10.0.8.2:8098' }
$GET   = 'http://10.0.8.2:8099'
$SRC   = if ($Env:APPO)   { $Env:APPO }   else { 'C:\Users\stash\bccobj\appo\atui.exe' }
$EDSRC = if ($Env:EDRIVE) { $Env:EDRIVE } else { 'C:\Users\stash\apprun6\entrydrive.exe' }
$INI   = Join-Path $RUN 'atui.ini'
$LOG   = Join-Path $RUN 'hardwwin.log'
$PASS  = Join-Path $RUN 'seampass.txt'

function Write-Record($m) { Add-Content -Path $PASS -Value $m -Encoding ascii }

function Invoke-Ed($args2) {
  for ($try = 1; $try -le 4; $try++) {
    $o = (& $ED @args2 2>&1 | Out-String)
    if ($o -and $o.Trim()) { return @(((($o.Trim()) -split '[\r\n]+') | Where-Object { $_ -ne '' })) }
    Start-Sleep -Milliseconds 900
  }
  return @('INSTRUMENT: entrydrive answered nothing in 4 tries')
}

if (Test-Path $RUN) { Remove-Item -Recurse -Force $RUN }
New-Item -ItemType Directory -Path $RUN | Out-Null
Copy-Item $SRC $RUN\atui.exe -Force
Copy-Item $EDSRC $RUN\entrydrive.exe -Force
$ED = Join-Path $RUN 'entrydrive.exe'
$EXE = Join-Path $RUN 'atui.exe'
@'
[app]
provider = seam

[provider:seam]
name = seam
base_url = http://10.0.8.2:8812/v1
model = toolscript
temperature = 0.0
'@ | Set-Content -Path $INI -Encoding ascii
Copy-Item $INI "$INI.orig" -Force
'' | Set-Content -Path $PASS -Encoding ascii

Write-Record '=== seam pass: identities'
Write-Record ("  atui.exe   sha256 " + (Get-FileHash $EXE -Algorithm SHA256).Hash.ToLower())
Write-Record ("  entrydrive sha256 " + (Get-FileHash $ED -Algorithm SHA256).Hash.ToLower())
Write-Record ("  atui.ini   sha256 " + (Get-FileHash $INI -Algorithm SHA256).Hash.ToLower().Substring(0,16))

Get-Process atui,notepad -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep 1
$env:ATUI_CONFIG = $INI
Start-Process -FilePath $EXE -WorkingDirectory $RUN -WindowStyle Hidden
$up = $false
for ($i = 1; $i -le 40; $i++) {
  Start-Sleep 1
  if (((Invoke-Ed @('geom')) | Out-String) -match 'frame client') { $up = $true; break }
}
Write-Record ("frame up: $up after ${i}s")

Write-Record ''
Write-Record '=== the prompt: the scripted server takes it from here'
Write-Record '  the permission system asks (mode=agent, and these tools are not the'
Write-Record '  judgeable kind): the grid dialog says "Allow this to run?", and Alt+Y'
Write-Record '  approves the one call. Every approval is detected in the shadow dump.'
$RI = 'C:\Users\stash\realinput.ps1'
if (-not (Test-Path $RI)) { (New-Object System.Net.WebClient).DownloadFile('http://10.0.8.2:8099/box-realinput.ps1', $RI) }
$logOff0 = 0
if (Test-Path $LOG) { $logOff0 = (Get-Item $LOG).Length }
function Get-NewLog() {
  if (-not (Test-Path $LOG)) { return '' }
  $fs = [System.IO.File]::Open($LOG, 'Open', 'Read', 'ReadWrite')
  $fs.Seek($script:logOff0) | Out-Null
  $sr = New-Object System.IO.StreamReader($fs)
  $t = $sr.ReadToEnd(); $sr.Close()
  $script:logOff0 = (Get-Item $LOG).Length
  return $t
}
Invoke-Ed @('type','seam')   | Out-Null
Start-Sleep 1
Invoke-Ed @('enter')         | Out-Null

$confirms = 0
$shotAt = 0
$sawNotepad = $false
for ($i = 1; $i -le 150; $i++) {
  Start-Sleep 1
  if ((-not $shotAt) -and (Test-Path (Join-Path $RUN 'seam_shot.bmp'))) { $shotAt = $i }
  if (Get-Process notepad -ErrorAction SilentlyContinue) { $sawNotepad = $true }
  $g = $null; Invoke-Ed @('grid') | ForEach-Object { $g = $true }
  Start-Sleep 1
  $rows = Get-NewLog
  if ($rows -match 'Allow this to run') {
    # Posted Alt chord first; if the box still asks, focus the frame with a
    # title-bar click and send the real key. (realinput.ps1 prints what it
    # sent and nothing else; the next loop's dump is what says whether it
    # worked.)
    Invoke-Ed @('alt','y') | Out-Null
    Start-Sleep 1
    $again = Get-NewLog
    if ($again -match 'Allow this to run' -or $again -eq '') {
      # entrydrive's geom prints `frame client: w 657 h 357` first and
      # `frame: x 0 y 0 w 665 h 410` second -- anchor on the colon, and the
      # numbers then live at split indices 2 and 4.
      $frame = (Invoke-Ed @('geom')) | Where-Object { $_ -match '^frame:' } | Select-Object -First 1
      $fx = ($frame -split '\s+')[2]; $fy = ($frame -split '\s+')[4]
      & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $RI click ($fx + 80) ($fy + 8) | Out-Null
      Start-Sleep 1
      & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $RI key 59 alt | Out-Null
      $confirms++
      Write-Record "  confirm #$confirms (posted chord missed; title click + real Alt+Y) at ${i}s"
    } else {
      $confirms++
      Write-Record "  confirm #$confirms approved by the posted chord at ${i}s"
    }
  }
  if ($shotAt -and $sawNotepad -and -not (Get-Process notepad -ErrorAction SilentlyContinue) -and $i -gt $shotAt + 15) { break }
}
Write-Record "poll done after ${i}s; seam_shot.bmp first seen at ${shotAt}s; $confirms approvals"
Start-Sleep 2

Write-Record ''
Write-Record '=== the capture itself'
if (Test-Path (Join-Path $RUN 'seam_shot.bmp')) {
  $bmp = Get-Item (Join-Path $RUN 'seam_shot.bmp')
  Write-Record ("  seam_shot.bmp: $($bmp.Length) bytes, sha256 " + (Get-FileHash $bmp -Algorithm SHA256).Hash.ToLower().Substring(0,16))
} else {
  Write-Record '  INSTRUMENT: no seam_shot.bmp'
}

Write-Record ''
Write-Record '=== the desktop after the script'
Write-Record ("  notepad now: " + @(Get-Process notepad -ErrorAction SilentlyContinue).Count + ' (act 5 closed it)')
(Invoke-Ed @('wins')) | Select-Object -First 12 | ForEach-Object { Write-Record "  $_" }
Write-Record ("  atui still up: " + @(Get-Process atui -ErrorAction SilentlyContinue).Count)

Write-Record ''
Write-Record '=== the transcript as the front sees it'
Invoke-Ed @('grid') | Out-Null
Start-Sleep 2
if (Test-Path $LOG) {
  Get-Content $LOG | Select-String '^grid row' | Select-Object -Last 14 | ForEach-Object { Write-Record "  $_" }
}
Write-Record ("  atui.ini sha256 after: " + (Get-FileHash $INI -Algorithm SHA256).Hash.ToLower().Substring(0,16))

Invoke-Ed @('menucmd','1110') | Out-Null
Start-Sleep 2
Write-Record ("atui left: " + @(Get-Process atui -ErrorAction SilentlyContinue).Count + '; notepad left: ' + @(Get-Process notepad -ErrorAction SilentlyContinue).Count)

# Evidence back: the pass record, the screenshot, the transcript, the ini.
foreach ($f in @($PASS, (Join-Path $RUN 'seam_shot.bmp'), $LOG, $INI)) {
  if (Test-Path $f) {
    $name = 'box-' + (Split-Path $f -Leaf)
    try { Invoke-WebRequest -Uri ($STAGE + '/' + $name) -Method Put -InFile $f -UseBasicParsing | Out-Null } catch { Write-Record "  UPLOAD FAILED $name : $_" }
  }
}
Write-Record 'evidence uploaded'
