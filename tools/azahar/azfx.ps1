<#
azfx.ps1 - unattended Azahar run of the hardware test (sarecomp3ds-hwtest.3dsx, ./build.sh --hwtest): a replay into
its run folder logs/NNNN, followed through the run's log until it ends; the run folder is copied out afterwards.
Every file below is in the emulated SD's sdmc:/3ds/sarecomp/.

  powershell -NoProfile -ExecutionPolicy Bypass -File tools\azahar\azfx.ps1 -App <sarecomp3ds-hwtest.3dsx> -Tag g5 `
      -Replay <recording log.txt> [-HwConfig <config.txt>] [-Minutes 40] [-CloseAtFrame 0] [-Dsp 1] `
      [-Clock 100] [-WaitMinutes 120] [-Azahar <copy>] [-OutDir <dir>]

  -Replay <file>  replay.txt for the run (a log.txt the app or the hardware test wrote with record=1 and
                  audio_clock=emulated). Without it the hardware test plays normally, without a memory card (card=0),
                  and nothing presses keys for it: give -CloseAtFrame or -Minutes.
  -HwConfig <file>  the run's config keys (docs/CONFIG.md). The hardware test reads test_config.txt when it exists,
                  else config.txt; for the run test_config.txt = -HwConfig's lines (without -HwConfig: the file the
                  test would have read) plus card=0 and log=1; config.txt = yours plus the same two lines. Your
                  test_config.txt and config.txt are moved aside and put back.
  -CloseAtFrame N kill Azahar once the log passes frame N (a run cut short: what reached the SD card)
  -Dsp 0          remove sdmc:/3ds/dspfirm.cdc for the run (put back afterwards); default: install it (from the
                  Azahar folder, else SA_DSPFIRM in tools/local.env)
  -Clock N        the emulated CPU clock in percent (cpu_clock_percentage) for the run. Default: $AzTestClock (100,
                  console-like speed, azcommon.ps1); 300 = the New 3DS's 804 MHz at one cycle per instruction.
                  Azahar's settings are put back as they were after the run.
Ends at "exit: done", at "DONE - safe to power off", at -CloseAtFrame or after -Minutes. Output: OutDir\<Tag>\
(run.txt = this driver's log, close_time.txt, and a copy of the run folder).

Safety: any replay.txt, test_config.txt or config.txt already on the emulated SD card is MOVED ASIDE and PUT BACK.
card=0 and log=1 end both config files of the run (config.txt: yours plus the two lines, so they hold also if the
play app is started by mistake): the hardware test never opens your card vmu_a1.bin (a replay uses replay_vmu.bin,
read only). The play app's settings (settings.txt, settings.tmp) and log files (log.txt, log_prev.txt and the others
of azcommon.ps1 $AzLogFiles) are moved aside and put back as azboot.ps1 does; a log file the run wrote there goes to
OutDir\<Tag>\run-files. The run refuses to start when a run file (runA.txt .. runD.txt, read over the config) has a
card= line other than card=0, before it waits for the lock and again once it holds it, or when OutDir\<Tag> still
holds an earlier run's copies of your files. Waits for the lock (LOCK.txt, no azahar.exe) up to -WaitMinutes. Your
files (the save states, the card vmu_a1.bin with its .bak and .tmp, config.txt, test_config.txt, the play app's
settings and logs, the test files) are hashed and copied to OutDir\<Tag>\user-backup before the run (every copy
verified) and hashed again after it: unchanged = the copy (60+ MB with save states) is deleted again; changed, or a
file the run made = it is KEPT, "!!!" lines say which file, USER_FILES_CHANGED.txt is written and the exit code is 4.
azfx sends no keys and cannot write or load a state. Runs leave new logs/NNNN folders on the emulated SD card and
update logs/next.txt and logs/latest.txt (nothing there is deleted). A run file on the emulated SD overrides the run's
config (README.md, "The hardware test's run selector").
#>
param([Parameter(Mandatory = $true)][string]$App, [Parameter(Mandatory = $true)][string]$Tag, [int]$Minutes = 40,
      [int]$CloseAtFrame = 0, [string]$Replay = "", [string]$HwConfig = "",
      [int]$Dsp = 1, [int]$Clock = 0, [int]$WaitMinutes = 120, [string]$Azahar = "",
      [string]$OutDir = (Join-Path $env:TEMP "sa-azahar-runs"))
$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "azcommon.ps1")
# a missing -HwConfig stops the run before anything is made or locked; a relative path becomes a full one
if ($HwConfig) {
    if (-not (Test-Path -LiteralPath $HwConfig -PathType Leaf)) { "ERROR: no -HwConfig file $HwConfig"; exit 2 }
    $HwConfig = (Resolve-Path -LiteralPath $HwConfig).ProviderPath
}
if (-not $Azahar) { $Azahar = $AzDefault }
$AZ = Get-AzPaths $Azahar
$sd = $AZ.Sd   # the hardware test's files (hw.h: DATA_DIR, RUN_BASE, LATEST_DIR)
$out = New-AzOutDir $OutDir $Tag
function Log([string]$m) { $l = "{0:HH:mm:ss} {1}" -f (Get-Date), $m; $l; Add-Content (Join-Path $out "run.txt") $l }

# before anything is locked or changed (both only read): a run file that turns the card on would win over card=0
$busy = Test-AzOutDirFree $out
if ($busy) { Log "refusing to start: $busy"; exit 2 }
$runCard = Test-AzRunFileCard $AZ
if ($runCard) { Log "refusing to start: $runCard"; exit 2 }
if (-not (Enter-AzLock $AZ "azfx.ps1 run $Tag" $WaitMinutes)) {
    Log "Azahar busy for $WaitMinutes min: giving up"; exit 2
}
$rpPath = Join-Path $sd "replay.txt"; $rpBak = $null; $rpSet = $false
$hcPath = Join-Path $sd "test_config.txt"; $cfgRuns = @{}; $cfgSay = @()
$setRun = $null; $setSay = @(); $logRun = $null; $logSay = @()
$dspDst = Join-Path $AZ.SdRoot "dspfirm.cdc"; $dspBak = $null
$userBefore = $null; $userChanged = $null; $proc = $null
try {
    # again with the lock held: a run file written while this driver waited would turn the card back on
    $runCard = Test-AzRunFileCard $AZ
    if ($runCard) { Log "refusing to start: $runCard"; throw "refusing to start: $runCard" }
    # the copies first: Backup-AzUser refuses a folder that holds an earlier run's copies, before any stamp is taken
    $userBak = Backup-AzUser $AZ $out
    $userBefore = Get-AzUserStamp $AZ
    Set-Content (Join-Path $out "user_stamp_before.txt") $userBefore
    Log ("your files (states, the card, config, settings, logs) hashed and copied (each copy verified) to " +
         "$userBak; the copy is deleted after the run unless something changed")
    $cardBefore = Get-AzCardStamp $AZ
    if ($Clock -le 0) { $Clock = $AzTestClock }; Set-AzConfig $AZ -New3ds $true -Clock $Clock -GpuTimings $true -GdbStub $false; Log "cpu_clock_percentage $Clock"
    if ($Dsp) {
        if (-not (Test-Path -LiteralPath $dspDst)) {
            $src = Join-Path $AZ.Root "dspfirm.cdc"
            if (-not (Test-Path -LiteralPath $src)) { $src = Get-LocalSetting SA_DSPFIRM }
            if ($src -and (Test-Path -LiteralPath $src)) { Copy-Item -LiteralPath $src $dspDst -Force; Log "dspfirm.cdc installed from $src" } else { Log "no dspfirm.cdc found" }
        }
    } else { $dspBak = Save-AzFile $dspDst "azfx" }
    # replay.txt is moved aside in every run (put back afterwards): without -Replay the test plays normally
    $rpBak = Save-AzFile $rpPath "azfx"; $rpSet = $true
    if ($rpBak) { Log "the SD's replay.txt moved aside to $rpBak" }
    if ($Replay) { Copy-Item -LiteralPath $Replay $rpPath -Force; Log "replay.txt = $Replay" }
    # the play app's settings and log files are moved aside as azboot and azrun do: if the play app is started by
    # mistake, it then neither reads your settings nor rotates your log.txt (the hardware test touches neither)
    $setRun = Save-AzSettings $AZ "azfx"
    foreach ($it in $setRun.Items) { if ($it.Bak) { Log "$(Split-Path -Leaf $it.Path) moved aside to $($it.Bak)" } }
    $logRun = Save-AzLogs $AZ "azfx"
    foreach ($it in $logRun.Items) { if ($it.Bak) { Log "$(Split-Path -Leaf $it.Path) moved aside to $($it.Bak)" } }
    # the config the hardware test would read without this run (hwsys.c hw_config_path): test_config.txt, else
    # config.txt; -HwConfig replaces it. config.txt gets the run's lines too, on yours, so they hold also if the play
    # app is started by mistake. card=0 and log=1 are added to both (Set-AzRunConfigs).
    $cp = Join-Path $sd "config.txt"
    $pbase = if (Test-Path -LiteralPath $cp) { $cp } else { "" }
    $base = $HwConfig
    if (-not $base) { $base = $hcPath; if (-not (Test-Path -LiteralPath $base)) { $base = $pbase } }
    if ($base -and -not (Test-Path -LiteralPath $base)) { $base = "" }
    Set-AzRunConfigs $AZ $cfgRuns $pbase $base @() "azfx"
    Log (Get-AzRunConfigLine $cfgRuns.Test $base @())
    Log (Get-AzRunConfigLine $cfgRuns.Play $pbase @())
    $latest = Join-Path $sd "logs\latest.txt"
    # @(...) -join "": Get-Content -Raw returns nothing for an empty file (a [string] cast of that is still $null)
    $prevRun = if (Test-Path -LiteralPath $latest) { (@(Get-Content -LiteralPath $latest -Raw -ErrorAction SilentlyContinue) -join "").Trim() } else { "" }
    Log "starting $App (hardware test) previous run '$prevRun'"
    $proc = Start-Process -FilePath $AZ.Exe -ArgumentList "`"$App`"" -PassThru
    $t0 = Get-Date
    $run = ""; $logf = ""; $last = 0; $why = "timeout"
    while (((Get-Date) - $t0).TotalMinutes -lt $Minutes) {
        Start-Sleep -Seconds 10
        if (-not $run -and (Test-Path -LiteralPath $latest)) {
            $r = (@(Get-Content -LiteralPath $latest -Raw -ErrorAction SilentlyContinue) -join "").Trim()
            # the app writes the run folder's number: anything else is not a folder name to follow or copy
            if ($r -notmatch '^\d{4,8}$') { $r = $prevRun }
            if ($r -ne $prevRun) { $run = $r; $logf = Join-Path $sd "logs\$run\log.txt"; Log "run folder $run" }
        }
        if ($proc.HasExited) { $why = "azahar exited"; break }
        if ($logf -and (Test-Path -LiteralPath $logf)) {
            $tail = @()
            try { $tail = Get-Content -LiteralPath $logf -Tail 60 -ErrorAction Stop } catch { $tail = @() }
            $pf = $tail | Where-Object { $_ -match '^perf: frame (\d+)' } | Select-Object -Last 1
            if ($pf -and $pf -match '^perf: frame (\d+)') { $last = [int]$Matches[1] }
            if ($tail | Where-Object { $_ -match '^exit: done' }) { $why = "app exited (exit: done)"; break }
            if ($tail | Where-Object { $_ -match '^DONE - safe to power off' }) { Start-Sleep -Seconds 3; $why = "replay done (DONE line)"; break }
            if ($CloseAtFrame -gt 0 -and $last -ge $CloseAtFrame) { $why = "close at frame $last"; break }
        }
        if ([int]((Get-Date) - $t0).TotalSeconds % 120 -lt 10) { Log "frame $last" }
    }
    Log "stopping: $why (last perf frame $last)"
    $closeT = Get-Date
    if (-not $proc.HasExited) {
        if ($CloseAtFrame -gt 0) { Stop-Process -Id $proc.Id -Force; $closeT = Get-Date; Log "killed at once (-CloseAtFrame)" }
        else {
            $proc.CloseMainWindow() | Out-Null
            Start-Sleep -Seconds 6
            if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force; Log "killed" }
        }
    }
    Start-Sleep -Seconds 3
    $lm = if ($logf -and (Test-Path -LiteralPath $logf)) { (Get-Item -LiteralPath $logf).LastWriteTime } else { $null }
    "close time {0:o} log.txt last write {1:o}" -f $closeT, $lm | Set-Content (Join-Path $out "close_time.txt")
    if ($run) {
        $src = Join-Path $sd "logs\$run"
        Get-ChildItem -LiteralPath $src | Copy-Item -Destination $out -Recurse -Force
        Log "copied $src to $out"
    } else { Log "WARNING: no new run folder appeared (logs\latest.txt)" }
    if ((Get-AzCardStamp $AZ) -eq $cardBefore) { Log "the card vmu_a1.bin (and .bak, .tmp): unchanged (hash and time)" }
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
        $logSay = @(Restore-AzLogs $logRun $out ${function:Log})   # these three never throw
        $setSay = @(Restore-AzSettings $setRun $out)
        if ($rpSet) {
            $fail += Invoke-AzRestore "putting back replay.txt" ${function:Log} {
                Remove-Item -LiteralPath $rpPath -ErrorAction SilentlyContinue
                Restore-AzFile $rpPath $rpBak
            }
        }
        $cfgSay = @(Restore-AzRunConfigs $cfgRuns ${function:Log})
        $fail += Invoke-AzRestore "putting back dspfirm.cdc" ${function:Log} { Restore-AzFile $dspDst $dspBak }
        $extra = @($logSay) + @($setSay) + @($fail) + @($cfgSay)
        $userChanged = Complete-AzUserCheck $AZ $out $userBefore $Tag ${function:Log} $extra
    } finally { Exit-AzLock $AZ }
}
Log "done"
if ($userChanged) { exit 4 }   # 4: one of your files changed (see USER_FILES_CHANGED.txt); the backup copy was kept
