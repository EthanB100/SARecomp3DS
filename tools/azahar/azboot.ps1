<#
azboot.ps1 - one unattended boot of the play app (sarecomp3ds.3dsx, ./build.sh) in the Azahar folder SA_AZAHAR names
(or -Azahar): boot, intro movies, title. Follows sdmc:/3ds/sarecomp/log.txt until its perf: lines pass -Frame,
closes Azahar, copies that log.txt to OutDir\<Tag>\log.txt. It checks that the app boots.

  powershell -NoProfile -ExecutionPolicy Bypass -File tools\azahar\azboot.ps1 -App sarecomp3ds.3dsx -Tag b1 `
      [-OutDir <dir>] [-Frame 1600] [-Minutes 25] [-Azahar <copy>]

The boot movies are about 7,100 fields long: -Frame 8000 reaches the title. The 100% test clock; Azahar's settings
are put back as they were afterwards. Every file below is in sdmc:/3ds/sarecomp/. The app reads config.txt: for the
run that file is your config.txt (if any) plus card=0 and log=1, so the app runs without a memory card and writes
log.txt whatever your settings say; yours is moved aside and put back; with that log= line the app never stops at its
first-start question. test_config.txt gets the same two lines (on yours, else on your config.txt; yours is moved aside
and put back), so they hold also if the hardware test is started by mistake. Moved aside for the run and put back
afterwards: replay.txt (the play app ignores it; a benchmark build would replay it), the play app's settings
settings.txt and settings.tmp (the run boots on config.txt alone, whatever you set in the Menu), and your log
files (log.txt, log_prev.txt and the others the app rotates or overwrites with the log on: azcommon.ps1
$AzLogFiles). The log files the run wrote are moved to OutDir\<Tag>\run-files.

Safety as azfx.ps1: the lock; your save states, the card vmu_a1.bin (never opened: card=0; never moved) with its .bak
and .tmp, the config, settings, log and test files hashed and copied before the run and hashed after it. A change, or
a file the run made, keeps the copy, writes USER_FILES_CHANGED.txt and exits with code 4; a settings file the run
wrote is moved to OutDir\<Tag>\run-made and reported. It refuses to start when a run file (runA.txt .. runD.txt) has
a card= line other than card=0, or when OutDir\<Tag> still holds an earlier run's copies of your files. No keys are
sent; no state is written or loaded.
#>
param([Parameter(Mandatory = $true)][string]$App, [Parameter(Mandatory = $true)][string]$Tag,
      [string]$OutDir = (Join-Path $env:TEMP "sa-azahar-runs"),
      [int]$Frame = 1600, [int]$Minutes = 25, [string]$Azahar = "",
      [string]$Tools = "")
$ErrorActionPreference = "Stop"
# (not a param default: Windows PowerShell 5.1 leaves $PSScriptRoot empty there in a script with [Parameter] attributes)
if (-not $Tools) { $Tools = $PSScriptRoot }
. (Join-Path $Tools "azcommon.ps1")
if (-not $Azahar) { $Azahar = $AzDefault }
$AZ = Get-AzPaths $Azahar
$sd = $AZ.Sd
$out = New-AzOutDir $OutDir $Tag
function Log([string]$m) { $l = "{0:HH:mm:ss} {1}" -f (Get-Date), $m; $l; Add-Content (Join-Path $out "run.txt") $l }
# before anything is locked or changed (both only read)
$busy = Test-AzOutDirFree $out
if ($busy) { Log "refusing to start: $busy"; exit 2 }
$runCard = Test-AzRunFileCard $AZ
if ($runCard) { Log "refusing to start: $runCard"; exit 2 }
if (-not (Enter-AzLock $AZ "azboot.ps1 $Tag" 30)) { Log "Azahar busy: giving up"; exit 2 }
$userBefore = $null; $userChanged = $null; $cfgRuns = @{}; $proc = $null; $setRun = $null; $setSay = @()
$logRun = $null; $logSay = @(); $cfgSay = @()
$rp = Join-Path $sd "replay.txt"; $bakReplay = $null; $rpMoved = $false
try {
    # again with the lock held: a run file written while this driver waited would turn the card back on
    $runCard = Test-AzRunFileCard $AZ
    if ($runCard) { Log "refusing to start: $runCard"; throw "refusing to start: $runCard" }
    # the copies first: Backup-AzUser refuses a folder that holds an earlier run's copies, before any stamp is taken
    $userBak = Backup-AzUser $AZ $out
    $userBefore = Get-AzUserStamp $AZ
    Set-Content (Join-Path $out "user_stamp_before.txt") $userBefore
    Log "your files (states, the card, config, settings, logs) hashed and copied (each copy verified) to $userBak"
    $cardBefore = Get-AzCardStamp $AZ
    Set-AzConfig $AZ -New3ds $true -Clock $AzTestClock -GpuTimings $true -GdbStub $false; Log "cpu_clock_percentage $AzTestClock"
    $dspDst = Join-Path $AZ.SdRoot "dspfirm.cdc"
    if (-not (Test-Path -LiteralPath $dspDst)) {
        $src = Join-Path $AZ.Root "dspfirm.cdc"
        if (Test-Path -LiteralPath $src) { Copy-Item -LiteralPath $src $dspDst -Force; Log "dspfirm.cdc installed" }
    }
    # a replay.txt on the emulated SD is moved aside and put back: a boot must not replay a recording
    $bakReplay = Save-AzFile $rp "azboot"; $rpMoved = $true
    if ($bakReplay) { Log "replay.txt moved aside to $bakReplay" }
    # the Menu's settings win over config.txt (log= among them): moved aside, so the run boots on config.txt
    $setRun = Save-AzSettings $AZ "azboot"
    foreach ($it in $setRun.Items) { if ($it.Bak) { Log "$(Split-Path -Leaf $it.Path) moved aside to $($it.Bak)" } }
    # with log=1 the app rotates log.txt to log_prev.txt: yours are moved aside, so the run's log is the only one
    $logRun = Save-AzLogs $AZ "azboot"
    foreach ($it in $logRun.Items) { if ($it.Bak) { Log "$(Split-Path -Leaf $it.Path) moved aside to $($it.Bak)" } }
    # both config files get card=0 and log=1, so they hold also if the hardware test is started by mistake: config.txt
    # on yours, test_config.txt on the file the hardware test would read (yours, else your config.txt)
    $cp = Join-Path $sd "config.txt"; $tp = Join-Path $sd "test_config.txt"
    $base = if (Test-Path -LiteralPath $cp) { $cp } else { "" }
    $tbase = if (Test-Path -LiteralPath $tp) { $tp } else { $base }
    Set-AzRunConfigs $AZ $cfgRuns $base $tbase @() "azboot"
    Log (Get-AzRunConfigLine $cfgRuns.Play $base @())
    Log (Get-AzRunConfigLine $cfgRuns.Test $tbase @())
    $logf = Join-Path $sd "log.txt"
    Log "starting $App (the play app)"
    $proc = Start-Process -FilePath $AZ.Exe -ArgumentList "`"$App`"" -PassThru
    $t0 = Get-Date; $last = 0; $why = "timeout"
    while (((Get-Date) - $t0).TotalMinutes -lt $Minutes) {
        Start-Sleep -Seconds 10
        if ($proc.HasExited) { $why = "azahar exited"; break }
        if (Test-Path -LiteralPath $logf) {
            $tail = @(); try { $tail = Get-Content -LiteralPath $logf -Tail 80 -ErrorAction Stop } catch { $tail = @() }
            $pf = $tail | Where-Object { $_ -match '^perf: frame (\d+)' } | Select-Object -Last 1
            if ($pf -and $pf -match '^perf: frame (\d+)') { $last = [int]$Matches[1] }
            if ($last -ge $Frame) { $why = "log passed frame $Frame"; break }
        }
        $el = ((Get-Date) - $t0).TotalSeconds
        if ([int]$el % 60 -lt 10) { Log "frame $last" }
    }
    Log "stopping: $why (last perf frame $last)"
    if (-not $proc.HasExited) { $proc.CloseMainWindow() | Out-Null; Start-Sleep -Seconds 6; if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force; Log "killed" } }
    Start-Sleep -Seconds 3
    if (Test-Path -LiteralPath $logf) { Copy-Item -LiteralPath $logf (Join-Path $out "log.txt") -Force }
    if ((Get-AzCardStamp $AZ) -eq $cardBefore) { Log "the card vmu_a1.bin (and .bak, .tmp): unchanged" }
    else { Log "WARNING: the card vmu_a1.bin (or its .bak or .tmp) CHANGED" }
} catch {
    Log "ERROR: $($_.Exception.Message)"
    throw
} finally {
    # each step on its own (Invoke-AzRestore): one that fails is logged and reported, and never skips the others
    try {
        $fail = @()
        # an error above must not leave this run's Azahar going without the lock
        $fail += Invoke-AzRestore "closing Azahar" ${function:Log} {
            if ($proc -and -not $proc.HasExited) {
                $proc.CloseMainWindow() | Out-Null; Start-Sleep -Seconds 6
                if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
            }
        }
        $logSay = @(Restore-AzLogs $logRun $out ${function:Log})   # these two never throw
        $setSay = @(Restore-AzSettings $setRun $out)
        if ($rpMoved) { $fail += Invoke-AzRestore "putting back replay.txt" ${function:Log} { Restore-AzFile $rp $bakReplay } }
        $cfgSay = @(Restore-AzRunConfigs $cfgRuns ${function:Log})   # never throws
        $extra = @($logSay) + @($setSay) + @($fail) + @($cfgSay)
        $userChanged = Complete-AzUserCheck $AZ $out $userBefore $Tag ${function:Log} $extra
    } finally { Exit-AzLock $AZ }
}
Log "done"
if ($userChanged) { exit 4 }   # 4: one of your files changed (see USER_FILES_CHANGED.txt); the backup copy was kept
