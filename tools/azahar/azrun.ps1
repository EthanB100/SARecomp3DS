<#
azrun.ps1 - one benchmark run of the play app in the Azahar folder SA_AZAHAR names (or -Azahar; New 3DS mode, the
100% test clock unless -Clock N, 3DS GPU timings), with an optional replay.txt and config.txt lines on the emulated SD.
Azahar's settings are put back as they were afterwards (tools/azahar/README.md, "Azahar facts", for why 100% and not
300%).

  powershell -NoProfile -ExecutionPolicy Bypass -File tools\azahar\azrun.ps1 -App <sarecomp3ds.3dsx> -Tag run73 `
      [-Replay <recording>_log.txt] [-ConfigLines "ssaa=0;hud=top"] [-Minutes 15] [-Every 3] `
      [-GpuTimings 1] [-KeepDsp] [-Azahar <copy>] [-OutDir <dir>]

Use a benchmark build of the play app (EXTRA_CFLAGS=-DSA_AUTOSTART ./build.sh: uncapped, START taps,
bench_frames.csv; it writes sarecomp3ds.3dsx like the normal build, so keep a copy per build). Every file below is in
sdmc:/3ds/sarecomp/. The benchmark build replays replay.txt only if it is a recording this version can replay: a log.txt
the app wrote with record=1 and audio_clock=emulated in its config.txt (the plain play app never replays).
Results land in OutDir\<Tag>\: <Tag>_log.txt (the run's log.txt) and <Tag>_frames.csv (its bench_frames.csv); every
log file the run wrote on the SD is moved to OutDir\<Tag>\run-files. -Every is the polling interval in minutes.
Report with
    python -I tools/reports/benchreport.py OutDir\<Tag>\<Tag>_log.txt --scenes <scene map>
(its scene map comes from the PC runner: tools/azahar/README.md). Times in the log are EMULATED time: PC load does not
change them; a 15-minute run reaches the end of a recording of about 32,000 fields.

Safety: takes LOCK.txt (refuses while Azahar runs or another lock exists); moves aside and puts back afterwards an
existing replay.txt, config.txt, the play app's settings (settings.txt, settings.tmp) and your log files (log.txt,
log_prev.txt and the others the app rotates or overwrites with the log on: azcommon.ps1 $AzLogFiles). config.txt for
the run = -ConfigLines plus card=0 and log=1: the app runs without a memory card (the benchmark build has none
anyway), logs whatever its own default is and never stops at its first-start question; the run does not see your
Menu settings. test_config.txt gets the same lines (yours is moved aside and put back), so they hold also if the
hardware test is started by mistake. It refuses to start when a run file (runA.txt .. runD.txt) has a card= line
other than card=0, or when OutDir\<Tag> still holds an earlier run's copies of your files. Your files (the save
states, the card vmu_a1.bin with its .bak and .tmp, which no run opens or moves, the config, settings, log and test
files) are hashed and copied to OutDir\<Tag>\user-backup before the run and hashed again after it: unchanged = the
copy is deleted; changed, or a file the run made = it is KEPT, USER_FILES_CHANGED.txt is written and the exit code
is 4 (a settings file the run wrote is moved to OutDir\<Tag>\run-made).
sdmc:/3ds/dspfirm.cdc is moved aside for the run and put back (every benchmark runs without the DSP
firmware, i.e. without ndsp; -KeepDsp keeps it, which makes results not comparable with those). No keys are sent; no
state is written or loaded.
#>
param([Parameter(Mandatory = $true)][string]$App, [Parameter(Mandatory = $true)][string]$Tag,
      [int]$Minutes = 40, [int]$Every = 4, [int]$GpuTimings = 1, [string]$Replay = "", [string]$ConfigLines = "",
      [switch]$KeepDsp, [int]$Clock = 0, [string]$Azahar = "",
      [string]$OutDir = (Join-Path $env:TEMP "sa-azahar-runs"))
$ErrorActionPreference = "Stop"
if ($Replay -eq "-") { $Replay = "" }       # "-" = none (empty arguments do not survive every caller)
if ($ConfigLines -eq "-") { $ConfigLines = "" }
. (Join-Path $PSScriptRoot "azcommon.ps1")
if (-not $Azahar) { $Azahar = $AzDefault }
$AZ = Get-AzPaths $Azahar
$out = New-AzOutDir $OutDir $Tag
function Log([string]$m) { $l = "{0:HH:mm:ss} {1}" -f (Get-Date), $m; $l; Add-Content (Join-Path $out "run.txt") $l }
if (-not (Test-Path -LiteralPath $App)) { "ERROR: no app $App"; exit 2 }
# before anything is locked or changed (both only read)
$busy = Test-AzOutDirFree $out
if ($busy) { Log "refusing to start: $busy"; exit 2 }
$runCard = Test-AzRunFileCard $AZ
if ($runCard) { Log "refusing to start: $runCard"; exit 2 }
if (-not (Enter-AzLock $AZ "azrun.ps1 benchmark $Tag")) { "ERROR: Azahar busy - refusing to start"; exit 2 }
$sd = $AZ.Sd   # the app's log.txt and bench_frames.csv (hw.h LOG_DIR), replay.txt, config.txt
$rp = Join-Path $sd "replay.txt"
$bakReplay = $null; $rpMoved = $false; $cfgRuns = @{}; $cfgSay = @(); $bakDsp = $null; $proc = $null
$userBefore = $null; $userChanged = $null; $setRun = $null; $setSay = @(); $logRun = $null; $logSay = @()
try {
    # again with the lock held: a run file written while this driver waited would turn the card back on
    $runCard = Test-AzRunFileCard $AZ
    if ($runCard) { Log "refusing to start: $runCard"; throw "refusing to start: $runCard" }
    # the copies first: Backup-AzUser refuses a folder that holds an earlier run's copies, before any stamp is taken
    $userBak = Backup-AzUser $AZ $out
    $userBefore = Get-AzUserStamp $AZ
    Set-Content (Join-Path $out "user_stamp_before.txt") $userBefore
    Log "your files (states, the card, config, settings, logs) hashed and copied (each copy verified) to $userBak"
    $card0 = Get-AzCardStamp $AZ
    if ($Clock -le 0) { $Clock = $AzTestClock }; Set-AzConfig $AZ -New3ds $true -Clock $Clock -GpuTimings ([bool]$GpuTimings) -GdbStub $false
    Log "cpu_clock_percentage $Clock"
    $dsp = Join-Path $AZ.SdRoot "dspfirm.cdc"
    if (-not $KeepDsp) { $bakDsp = Save-AzFile $dsp "bench" }
    $bakReplay = Save-AzFile $rp "azrun"; $rpMoved = $true
    if ($Replay) { Copy-Item -LiteralPath $Replay $rp -Force; Log "replay.txt = $Replay" }
    # the Menu's settings win over config.txt: moved aside, so a benchmark runs on -ConfigLines alone
    $setRun = Save-AzSettings $AZ "azrun"
    foreach ($it in $setRun.Items) { if ($it.Bak) { Log "$(Split-Path -Leaf $it.Path) moved aside to $($it.Bak)" } }
    # with log=1 the app rotates log.txt to log_prev.txt: yours are moved aside (a stale bench_frames.csv too)
    $logRun = Save-AzLogs $AZ "azrun"
    foreach ($it in $logRun.Items) { if ($it.Bak) { Log "$(Split-Path -Leaf $it.Path) moved aside to $($it.Bak)" } }
    # the run's config.txt: -ConfigLines, card=0 and log=1 (yours is moved aside: a benchmark runs on the
    # defaults); test_config.txt the same, so the lines hold also if the hardware test is started by mistake
    $lines = @($ConfigLines -split ';')
    Set-AzRunConfigs $AZ $cfgRuns "" "" $lines "azrun"
    Log (Get-AzRunConfigLine $cfgRuns.Play "" $lines)
    Log (Get-AzRunConfigLine $cfgRuns.Test "" $lines)
    $proc = Start-Process -FilePath $AZ.Exe -ArgumentList "`"$App`"" -PassThru
    $proc.Id | Out-File (Join-Path $out "azpid.txt")
    $t = 0
    while ($t -lt $Minutes) {
        Start-Sleep -Seconds ($Every * 60)
        $t += $Every
        if ($proc.HasExited) { Log "azahar exited at $t min"; break }
    }
    # 30 s: Azahar writes qt-config.ini on exit; a kill in the middle leaves a qt-config.ini.XXXXXX temp file
    if (-not $proc.HasExited) { $proc.CloseMainWindow() | Out-Null; Start-Sleep -Seconds 30; if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force } }
    Start-Sleep -Seconds 2
    Copy-Item -LiteralPath (Join-Path $sd "log.txt") (Join-Path $out "$($Tag)_log.txt") -ErrorAction SilentlyContinue
    # the benchmark build's per-field timing (tools/reports/benchreport.py); the SD's copy goes to run-files at the end,
    # so a stale file is never reused
    $bf = Join-Path $sd "bench_frames.csv"
    if (Test-Path -LiteralPath $bf) { Copy-Item -LiteralPath $bf (Join-Path $out "$($Tag)_frames.csv") -Force }
    if ((Get-AzCardStamp $AZ) -eq $card0) { Log "the card vmu_a1.bin (and .bak, .tmp): unchanged" }
    else { Log "WARNING: the card vmu_a1.bin (or its .bak or .tmp) CHANGED during the run" }
    Log "done: $out"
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
                $proc.CloseMainWindow() | Out-Null; Start-Sleep -Seconds 30
                if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
            }
        }
        $logSay = @(Restore-AzLogs $logRun $out ${function:Log})   # these two never throw
        $setSay = @(Restore-AzSettings $setRun $out)
        if ($rpMoved) {
            $fail += Invoke-AzRestore "putting back replay.txt" ${function:Log} {
                if ($Replay) { Remove-Item -LiteralPath $rp -ErrorAction SilentlyContinue }
                Restore-AzFile $rp $bakReplay
            }
        }
        $cfgSay = @(Restore-AzRunConfigs $cfgRuns ${function:Log})   # never throws
        $fail += Invoke-AzRestore "putting back dspfirm.cdc" ${function:Log} { Restore-AzFile (Join-Path $AZ.SdRoot "dspfirm.cdc") $bakDsp }
        $extra = @($logSay) + @($setSay) + @($fail) + @($cfgSay)
        $userChanged = Complete-AzUserCheck $AZ $out $userBefore $Tag ${function:Log} $extra
    } finally { Exit-AzLock $AZ }
}
if ($userChanged) { exit 4 }   # 4: one of your files changed (see USER_FILES_CHANGED.txt); the backup copy was kept
