# azcommon.ps1 - shared helpers of the tools/azahar drivers. Dot-source it:
#     . (Join-Path $PSScriptRoot "azcommon.ps1")
#
#   $AzDefault                 the Azahar folder: AZAHAR in the environment, else SA_AZAHAR (environment or
#                              tools/local.env); empty when neither is set (each driver's -Azahar names it too)
#   Get-AzPaths ROOT           hashtable: Root, Exe, Cfg (qt-config.ini), SdRoot (sdmc:/3ds), Sd (sdmc:/3ds/sarecomp),
#                              States (user\states), Lock (LOCK.txt); with no folder (ROOT and $AzDefault empty) it
#                              prints one line and ends the script with exit code 2
#   Enter-AzLock P OWNER [WAITMIN]
#                              the lock protocol: waits (polling every 60 s, at most WAITMIN minutes, default 0)
#                              while azahar.exe runs or LOCK.txt exists, then writes LOCK.txt; $false if not free
#   Exit-AzLock P              removes LOCK.txt, but only if this script wrote it
#   $AzTestClock               cpu_clock_percentage of every TEST/measurement run: 100 = console-like speed (calibrated
#                              on the console: Azahar at 300 ran 3.01x the real New 3DS in gameplay, 2.95x in
#                              cutscenes, 2.5x in movies, 2.3x in menus/loading; Azahar charges ~1 cycle per
#                              instruction and has no caches, the console averages ~3.5). 300 is the New 3DS's 804 MHz
#                              (smooth play). Azahar results at 300 are about 3x too fast in gameplay.
#   Set-AzConfig P [-New3ds] [-Clock N] [-GpuTimings] [-GdbStub]
#                              Azahar settings, each key together with its "\default=false" line (Azahar rewrites
#                              qt-config.ini on exit and ignores a value whose \default line says true). Its first
#                              call keeps the lines it is about to change (also in azcfg-restore.txt next to LOCK.txt);
#                              Exit-AzLock puts them back once this folder's azahar.exe has exited (the values found
#                              before the run, whatever they were). When it cannot, it says so and the next
#                              Enter-AzLock in that folder puts them back from azcfg-restore.txt
#   Save-AzFile PATH TAG       moves a file aside to PATH.TAG-bak (returns the backup path, or $null if none);
#                              throws, moving nothing, when an earlier run's PATH.TAG-bak is still there
#   Restore-AzFile PATH BAK    puts a Save-AzFile backup back (over whatever is at PATH now)
#   Set-AzRunConfig PATH BASE LINES TAG / Restore-AzRunConfig RUN
#                              a run's config.txt (or test_config.txt): the file at PATH is moved aside (Save-AzFile)
#                              and PATH gets BASE's bytes (a file, or "" for none), then LINES, then card=0 (no run
#                              opens your memory card), log=1 (the drivers read the log, and the app's own default may
#                              be log=0) and update_check=0 (no emulator run contacts GitHub);
#                              Restore-AzRunConfig removes it and puts yours back
#   Save-AzSettings P TAG / Restore-AzSettings RUN OUT
#                              the play app's settings (settings.txt and a leftover settings.tmp) moved aside for a
#                              run, so it runs on config.txt alone, and put back; a settings file the run made is
#                              moved to OUT\run-made and named in the returned lines (never accepted silently)
#   Save-AzLogs P TAG / Restore-AzLogs RUN OUT LOG
#                              the play app's log files (log.txt, log_prev.txt and the others in $AzLogFiles: yours,
#                              which a run with log=1 would rotate or overwrite) moved aside for a run; after it the
#                              files the run wrote there are moved to OUT\run-files and yours are put back
#   Test-AzRunFileCard P       the hardware test's run files runA.txt .. runD.txt (read over its config): $null, or why
#                              one would open your memory card (a last card= line other than card=0)
#   Set-AzRunConfigs P PLAY TEST LINES TAG / Restore-AzRunConfigs RUNS LOG
#                              both config files for a run (Set-AzRunConfig on config.txt with base PLAY and on
#                              test_config.txt with base TEST), so card=0 and log=1 hold whichever app starts; and both
#                              put back (returns the lines of a step that failed)
#   Invoke-AzRestore WHAT LOG STEP
#                              one step of a driver's finally block (closing Azahar, putting a file back); never
#                              throws: a failure is logged and returned as a line for Complete-AzUserCheck's EXTRA, so
#                              the other steps, the check of your files and Exit-AzLock still run and the exit code is 4
#   Get-AzCardStamp P         "name sha256 ticks" lines of the memory card vmu_a1.bin and its .bak and .tmp (compare
#                              before/after a run)
#   New-AzOutDir DIR TAG       creates DIR\TAG and returns it
#   Get-AzUserStamp P / Backup-AzUser P DIR / Remove-AzBackup DIR / Compare-AzUserStamp BEFORE AFTER
#                              your files ($AzUserFiles: the card, config files, settings, logs, test files; and the
#                              save states) hashed, copied (each copy verified), and compared after a run: the copy is
#                              deleted when nothing changed, kept when something did, a file the run made is reported
#                              (every driver here); Backup-AzUser refuses a DIR that holds an earlier run's copies
#                              (Test-AzOutDirFree DIR: $null, or why)
#   Get-AzStateHashes P / Backup-AzStates P DIR / Restore-AzStates P HASHES BACKUPDIR TESTDIR
#                              user\states (your save states; slot 00 is the Quick Save): hashes, a verified backup, and
#                              putting it back + verifying, for a driver that writes or loads a state (none here does)
#
#   Complete-AzUserCheck P OUT BEFORE TAG LOG [EXTRA]
#                              the end of a run: stamps your files again; unchanged (and no EXTRA lines, such as
#                              Restore-AzSettings's) = the backup copy is deleted; changed or new = the copy is kept,
#                              LOG gets "!!!" lines, USER_FILES_CHANGED.txt is written; returns the changed lines
#                              (empty = nothing changed). Never throws: a check that fails is such a line too
#
# Rules these helpers exist for (CONTRIBUTING.md, "Azahar"; tools/azahar/README.md, "What these scripts touch"): one
# Azahar at a time, LOCK.txt while you use it, never play on, move or change your card, never change your saves, save
# states, config files, settings or logs, put Azahar's settings back as they were, and leave the emulated SD card as you
# found it. Every file the apps read or write sits in one folder, sdmc:/3ds/sarecomp/ ($P.Sd).

. (Join-Path $PSScriptRoot "..\localenv.ps1")
# the Azahar folder: AZAHAR (environment), else SA_AZAHAR (environment or tools/local.env; see tools/local.env.example).
# Empty when neither is set: a driver's -Azahar may still name it, so Get-AzPaths checks, not this file.
$AzDefault = $env:AZAHAR
if (-not $AzDefault) { $AzDefault = Get-LocalSetting "SA_AZAHAR" }

function Get-AzPaths([string]$Root = $AzDefault) {
    if (-not $Root) {
        Write-Host "ERROR: no Azahar folder: pass -Azahar <folder>, or set AZAHAR or SA_AZAHAR (tools/local.env.example)"
        exit 2
    }
    $r = [IO.Path]::GetFullPath($Root).TrimEnd('\')
    return @{
        Root   = $r
        Exe    = Join-Path $r "azahar.exe"
        Cfg    = Join-Path $r "user\config\qt-config.ini"
        SdRoot = Join-Path $r "user\sdmc\3ds"
        Sd     = Join-Path $r "user\sdmc\3ds\sarecomp"
        States = Join-Path $r "user\states"
        Lock   = Join-Path $r "LOCK.txt"
    }
}

$script:AzLockMine = $false

function Enter-AzLock([hashtable]$P, [string]$Owner, [int]$WaitMinutes = 0) {
    $t0 = Get-Date
    while ((Test-Path -LiteralPath $P.Lock) -or (Get-Process azahar -ErrorAction SilentlyContinue)) {
        if (((Get-Date) - $t0).TotalMinutes -ge $WaitMinutes) {
            $who = if (Test-Path -LiteralPath $P.Lock) { (@(Get-Content -LiteralPath $P.Lock -Raw -ErrorAction SilentlyContinue) -join "").Trim() } else { "azahar.exe is running" }
            Write-Host "Azahar is busy: $who"
            return $false
        }
        Start-Sleep -Seconds 60
    }
    Set-Content -LiteralPath $P.Lock -Value ("{0} (pid {1}, {2:s})" -f $Owner, $PID, (Get-Date))
    $script:AzLockMine = $true
    Complete-AzPendingRestore $P
    return $true
}

$AzTestClock = 100

# The settings Set-AzConfig writes, and their lines as found before its first write in this run (key or key\default
# -> value; a line that was not there is not in the table). Exit-AzLock writes them back.
$AzConfigKeys = @("is_new_3ds", "cpu_clock_percentage", "simulate_3ds_gpu_timings", "use_gdbstub")
$script:AzCfgBefore = $null

function Get-AzKeyLines([string]$t) {
    $h = @{}
    foreach ($k in $AzConfigKeys) {
        foreach ($name in @($k, "$k\default")) {
            $m = [regex]::Match($t, "(?m)^" + [regex]::Escape($name) + "=([^\r\n]*)")
            if ($m.Success) { $h[$name] = $m.Groups[1].Value }
        }
    }
    return $h
}

# Writes the lines of table $Lines (key or key\default -> value) into qt-config.ini, each over its own line.
function Write-AzKeyLines([hashtable]$P, [hashtable]$Lines) {
    $t = [IO.File]::ReadAllText($P.Cfg, [Text.Encoding]::UTF8)
    foreach ($name in $Lines.Keys) {
        $line = ($name + "=" + [string]$Lines[$name]).Replace('$', '$$')
        $t = [regex]::Replace($t, "(?m)^" + [regex]::Escape($name) + "=[^\r\n]*", $line)
    }
    [IO.File]::WriteAllText($P.Cfg, $t, (New-Object Text.UTF8Encoding $false))
}

# The lines found before a run's first Set-AzConfig are also kept in azcfg-restore.txt next to LOCK.txt until they are
# back in qt-config.ini, so a run that could not put them back (Azahar did not exit in time, the write failed, the
# script was killed) leaves them for the next Enter-AzLock in that folder, which finishes the restore. The file is
# never overwritten while it exists: it holds the values from before the first run that changed them.
function Get-AzPendingPath([hashtable]$P) { return (Join-Path $P.Root "azcfg-restore.txt") }

function Read-AzPending([hashtable]$P) {
    $f = Get-AzPendingPath $P
    if (-not (Test-Path -LiteralPath $f)) { return $null }
    $h = @{}
    $names = @(foreach ($k in $AzConfigKeys) { $k; "$k\default" })
    foreach ($l in [IO.File]::ReadAllLines($f)) {
        $i = $l.IndexOf("=")
        if ($i -gt 0 -and $names -contains $l.Substring(0, $i)) { $h[$l.Substring(0, $i)] = $l.Substring($i + 1) }
    }
    return $h
}

function Complete-AzPendingRestore([hashtable]$P) {
    $h = Read-AzPending $P
    if ($null -eq $h) { return }
    $f = Get-AzPendingPath $P
    try {
        Write-AzKeyLines $P $h
        Remove-Item -LiteralPath $f
        Write-Host "Azahar's settings that an earlier run could not put back are restored ($f)"
    } catch {
        Write-Host "WARNING: Azahar's settings of an earlier run are still not back ($f): $($_.Exception.Message)"
    }
}

# Puts back the lines Set-AzConfig changed. Azahar rewrites the file when it closes, so this first waits (up to 30 s)
# for this folder's azahar.exe to exit (another Azahar install on the PC does not count). If it cannot, it says so and
# leaves azcfg-restore.txt for the next run.
function Restore-AzConfig([hashtable]$P) {
    if ($null -eq $script:AzCfgBefore) { return }
    $mine = { @(Get-Process azahar -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $P.Exe }) }
    $running = & $mine
    if ($running.Count -gt 0) { try { $running | Wait-Process -Timeout 30 -ErrorAction Stop } catch { } }
    $why = $null
    if ((& $mine).Count -gt 0) {
        $why = "its azahar.exe is still running"
    } else {
        try {
            Write-AzKeyLines $P $script:AzCfgBefore
            Remove-Item -LiteralPath (Get-AzPendingPath $P) -ErrorAction SilentlyContinue
        } catch { $why = $_.Exception.Message }
    }
    if ($why) {
        $msg = "WARNING: Azahar's settings were not put back ({0}); the next run in this folder restores them from {1}"
        Write-Host ($msg -f $why, (Get-AzPendingPath $P))
    }
    $script:AzCfgBefore = $null
}

function Exit-AzLock([hashtable]$P) {
    if ($script:AzLockMine) {
        Restore-AzConfig $P
        Remove-Item -LiteralPath $P.Lock -ErrorAction SilentlyContinue
        $script:AzLockMine = $false
    }
}

function Set-AzKey([string]$t, [string]$Key, [string]$Value) {
    $t = $t -replace "(?m)^$Key\\default=\w+", "$Key\default=false"
    $t = $t -replace "(?m)^$Key=[^\r\n]*", "$Key=$Value"
    return $t
}

function Set-AzConfig([hashtable]$P, [bool]$New3ds = $true, [int]$Clock = 300, [bool]$GpuTimings = $true, [bool]$GdbStub = $false) {
    # As UTF-8 (Azahar writes it so, without a BOM): Windows PowerShell's Get-Content reads such a file as the
    # ANSI code page, and writing that back as UTF-8 double-encoded every non-ASCII character at every call (the
    # controller names "A / <cross>" grew to 60 MB each in 21 runs and Azahar hung at start).
    $t = [IO.File]::ReadAllText($P.Cfg, [Text.Encoding]::UTF8)
    if ($null -eq $script:AzCfgBefore) {
        # an older run's values still waiting (Enter-AzLock could not write them) are the ones to put back
        $script:AzCfgBefore = Read-AzPending $P
        if ($null -eq $script:AzCfgBefore) {
            $script:AzCfgBefore = Get-AzKeyLines $t
            $kept = @(foreach ($name in $script:AzCfgBefore.Keys) { $name + "=" + $script:AzCfgBefore[$name] })
            [IO.File]::WriteAllLines((Get-AzPendingPath $P), [string[]]$kept)
        }
    }
    $t = Set-AzKey $t "is_new_3ds" ($(if ($New3ds) { "true" } else { "false" }))
    $t = Set-AzKey $t "cpu_clock_percentage" ([string]$Clock)
    $t = Set-AzKey $t "simulate_3ds_gpu_timings" ($(if ($GpuTimings) { "true" } else { "false" }))
    $t = Set-AzKey $t "use_gdbstub" ($(if ($GdbStub) { "true" } else { "false" }))
    [IO.File]::WriteAllText($P.Cfg, $t, (New-Object Text.UTF8Encoding $false))
}

function Save-AzFile([string]$Path, [string]$Tag) {
    $b = "$Path.$Tag-bak"
    if (Test-Path -LiteralPath $b) { throw "an earlier run's backup $b is still there (it may be your file): put it back by hand first" }
    if (Test-Path -LiteralPath $Path) {
        Move-Item -LiteralPath $Path -Destination $b -Force
        return $b
    }
    return $null
}

function Restore-AzFile([string]$Path, $Backup) {
    if ($Backup -and (Test-Path -LiteralPath $Backup)) { Move-Item -LiteralPath $Backup -Destination $Path -Force }
}

# A run's config file (the play app reads sdmc:/3ds/sarecomp/config.txt; the hardware test reads test_config.txt
# there instead when it exists). Reads BASE first (it may be PATH itself), moves the file at PATH aside to
# PATH.TAG-bak, and writes PATH: BASE's bytes unchanged, a newline, LINES, then card=0, log=1 and update_check=0 last
# (the last line of a key wins). card=0: the app runs without a memory card, so no run plays on your vmu_a1.bin,
# whatever BASE or LINES say. log=1: the drivers follow log.txt or a run folder, which the app writes only with the
# log on (the test builds log anyway). update_check=0: the play app's update check stays off, so no emulator run
# contacts GitHub (settings.txt, whose line would win, is moved aside for every run: Save-AzSettings). Refuses (throws)
# when an earlier run's PATH.TAG-bak is still there: that file may be your config, and it is never overwritten. Returns
# the state Restore-AzRunConfig needs.
# Nothing about the 800 dots: in an emulator the game draws 400 by itself, because Azahar's window shows only the first
# 400 of 800 columns; a run that wants the 800 dots says top800=1 (the hardware test's screenshots have them all).
function Set-AzRunConfig([string]$Path, [string]$Base = "", [string[]]$Lines = @(), [string]$Tag = "az") {
    $bak = "$Path.$Tag-bak"
    if (Test-Path -LiteralPath $bak) {
        throw "an earlier run's backup $bak is still there (it may be your config file): put it back by hand first"
    }
    $bytes = [byte[]]@()
    if ($Base) { $bytes = [IO.File]::ReadAllBytes($Base) }
    $own = @($Lines | Where-Object { $_ })
    $added = @("card=0", "log=1", "update_check=0")
    $moved = Save-AzFile $Path $Tag
    $run = @{ Path = $Path; Bak = $moved; Added = $added }
    $all = $own + $added
    $add = "`n# added by tools/azahar for this run`n" + ($all -join "`n") + "`n"
    # a failed write: the partial file goes, yours is put back, and the error goes on to the driver
    try { [IO.File]::WriteAllBytes($Path, [byte[]]($bytes + [Text.Encoding]::ASCII.GetBytes($add))) }
    catch { Remove-Item -LiteralPath $Path -ErrorAction SilentlyContinue; Restore-AzFile $Path $moved; throw }
    return $run
}

# Removes the run's config.txt and puts back the file Set-AzRunConfig moved aside (moved, so its time is kept).
function Restore-AzRunConfig($Run) {
    if ($null -eq $Run) { return }
    Remove-Item -LiteralPath $Run.Path -ErrorAction SilentlyContinue
    Restore-AzFile $Run.Path $Run.Bak
}

# Both config files of a run, so that card=0 and log=1 are in force whichever app is started (the play app reads
# config.txt, the hardware test test_config.txt when it exists): RUNS (a hashtable the caller made, filled as each file
# is written, so a throw half way still leaves the first for Restore-AzRunConfigs) gets Test and Play. test_config.txt
# is written first: its base may be your config.txt, which is replaced second. PLAY and TEST are the bases ("" none).
function Set-AzRunConfigs([hashtable]$P, [hashtable]$Runs, [string]$PlayBase, [string]$TestBase, [string[]]$Lines,
                          [string]$Tag) {
    $Runs.Test = Set-AzRunConfig (Join-Path $P.Sd "test_config.txt") $TestBase $Lines $Tag
    $Runs.Play = Set-AzRunConfig (Join-Path $P.Sd "config.txt") $PlayBase $Lines $Tag
}

# Puts back both (each on its own, Invoke-AzRestore). Never throws; returns the lines of a step that failed.
function Restore-AzRunConfigs([hashtable]$Runs, [scriptblock]$Log) {
    if ($null -eq $Runs) { return @() }
    $r = @()
    $r += Invoke-AzRestore "putting back config.txt" $Log { Restore-AzRunConfig $Runs.Play }
    $r += Invoke-AzRestore "putting back test_config.txt" $Log { Restore-AzRunConfig $Runs.Test }
    return @($r | Where-Object { $_ })
}

# The line a driver logs for one of them: "NAME = BASE + LINES + the lines Set-AzRunConfig added" (and where yours went).
function Get-AzRunConfigLine($Run, [string]$Base, [string[]]$Lines) {
    $name = Split-Path -Leaf $Run.Path
    $b = if ($Base) { $Base } else { "(no base)" }
    $l = @($Lines | Where-Object { $_ }) + $Run.Added
    $s = "$name = $b + " + ($l -join " + ")
    if ($Run.Bak) { $s += "; yours moved aside to $($Run.Bak)" }
    return $s
}

# The play app's settings file, written by its Menu's Settings and its first-start question, read at every boot
# after config.txt: its keys (log= among them) win. A test run must not depend on the player's saved settings, so the
# drivers that run the play app move it aside for the run. settings.tmp goes too: at boot the app renames a complete
# settings.tmp to settings.txt when there is no settings.txt, which would change your files.
$AzSettingsFiles = @("settings.txt", "settings.tmp")

# The play app's log files in sdmc:/3ds/sarecomp/: with log=1 the app renames log.txt to log_prev.txt at boot (and
# deletes the older log_prev.txt), the same for log_vmu.bin, and writes crash.txt, hang.txt, crash_resume.txt,
# gpu_cmdlist.bin or bench_frames.csv when that happens. Whatever is there before a run is yours: moved aside for the
# run, so the run starts with none of them and every one found afterwards is the run's own.
$AzLogFiles = @("log.txt", "log_prev.txt", "log_vmu.bin", "log_prev_vmu.bin", "crash.txt", "hang.txt",
                "crash_resume.txt", "gpu_cmdlist.bin", "bench_frames.csv")

# Moves each of NAMES in the folder DIR aside (PATH.TAG-bak). Refuses (throws, moving nothing) when an earlier run's
# backup of any is still there; a failed move puts back what was moved and throws. WHAT names the files in that
# message. Returns the state Restore-AzFileSet needs.
function Save-AzFileSet([string]$Dir, [string[]]$Names, [string]$Tag, [string]$What) {
    $paths = @($Names | ForEach-Object { Join-Path $Dir $_ })
    foreach ($f in $paths) {
        if (Test-Path -LiteralPath "$f.$Tag-bak") {
            throw "an earlier run's backup $f.$Tag-bak is still there (it may be your $What): put it back by hand first"
        }
    }
    $items = New-Object System.Collections.ArrayList
    try {
        foreach ($f in $paths) { [void]$items.Add(@{ Path = $f; Bak = (Save-AzFile $f $Tag) }) }
    } catch {
        foreach ($it in $items) { Restore-AzFile $it.Path $it.Bak }
        throw
    }
    return @{ Items = $items.ToArray() }
}

# After the run (Azahar closed): a file found at one of the set's places now was written by the run. It is MOVED to
# DEST (never deleted; a name taken there gets .1, .2, ...); then yours is put back. Never throws. Returns
# @{ Made = "name -> where it went" lines; Fail = lines for a file that could not be moved or put back (yours then
# stays as PATH.TAG-bak, and the next run refuses until it is put back by hand) }.
function Restore-AzFileSet($Run, [string]$Dest) {
    $made = @(); $fail = @()
    if ($null -eq $Run) { return @{ Made = $made; Fail = $fail } }
    foreach ($it in $Run.Items) {
        $leaf = Split-Path -Leaf $it.Path
        try {
            if (Test-Path -LiteralPath $it.Path) {
                New-Item -ItemType Directory -Force -Path $Dest | Out-Null
                $dst = Join-Path $Dest $leaf
                $i = 1
                while (Test-Path -LiteralPath $dst) { $dst = Join-Path $Dest ("{0}.{1}" -f $leaf, $i); $i++ }
                Move-Item -LiteralPath $it.Path -Destination $dst
                $made += "${leaf}: moved to $dst"
            }
            Restore-AzFile $it.Path $it.Bak
        } catch {
            $fail += "${leaf}: NOT put back ($($_.Exception.Message)); yours is $($it.Bak)"
        }
    }
    return @{ Made = $made; Fail = $fail }
}

# Moves settings.txt and settings.tmp aside (Save-AzFileSet). Returns the state Restore-AzSettings needs.
function Save-AzSettings([hashtable]$P, [string]$Tag) {
    return (Save-AzFileSet $P.Sd $AzSettingsFiles $Tag "settings")
}

# After the run: a settings file found at its place now was made by the run (no keys are pressed, and a run's
# config.txt has a log= line, so the app should write none). It is MOVED to OUT\run-made and named in the returned
# lines; then yours is put back. Never throws. Empty = nothing to report.
function Restore-AzSettings($Run, [string]$Out) {
    $r = Restore-AzFileSet $Run (Join-Path $Out "run-made")
    return @(@($r.Made | ForEach-Object { "NEW during the run (the play app wrote its settings): $_" }) + @($r.Fail))
}

# Moves your log files ($AzLogFiles) aside for a run of the play app. Returns the state Restore-AzLogs needs.
function Save-AzLogs([hashtable]$P, [string]$Tag) {
    return (Save-AzFileSet $P.Sd $AzLogFiles $Tag "log files")
}

# After the run (Azahar closed): the log files the run wrote are its results, MOVED to OUT\run-files and named
# through LOG (a scriptblock taking one line); then yours are put back. Never throws. Returns the lines of a file
# that could not be moved or put back (empty = all done), for Complete-AzUserCheck's EXTRA.
function Restore-AzLogs($Run, [string]$Out, [scriptblock]$Log) {
    $r = Restore-AzFileSet $Run (Join-Path $Out "run-files")
    foreach ($m in $r.Made) { try { & $Log "the run's $m" | Out-Host } catch { Write-Host "the run's $m" } }
    return @($r.Fail)
}

# The hardware test waits for a button at start and reads the run file it selects (runA.txt with none pressed; a key
# that reaches Azahar's window may pick B, C or D) over its config file, so a card= line there would win over the
# run's card=0. Returns $null, or why the run must not start (the first run file whose last card= line is not 0).
# Read as the app reads it: '#' starts a comment, key and value are trimmed, the last card= line wins.
function Test-AzRunFileCard([hashtable]$P) {
    foreach ($n in @("runA.txt", "runB.txt", "runC.txt", "runD.txt")) {
        $f = Join-Path $P.Sd $n
        if (-not (Test-Path -LiteralPath $f)) { continue }
        $v = $null
        foreach ($l in [IO.File]::ReadAllLines($f)) {
            $s = $l; $h = $s.IndexOf('#'); if ($h -ge 0) { $s = $s.Substring(0, $h) }
            $e = $s.IndexOf('='); if ($e -lt 0) { continue }
            if ($s.Substring(0, $e).Trim() -eq "card") { $v = $s.Substring($e + 1).Trim() }
        }
        if ($null -ne $v -and $v -ne "0") {
            return "$f says card=${v}: the run would open your memory card (remove that line, or the file)"
        }
    }
    return $null
}

# Runs STEP (a scriptblock) and returns $null, or, when it throws, logs "WARNING: WHAT failed: ..." through LOG and
# returns "WHAT: FAILED (...)". Never throws, so one failed step in a finally block cannot skip the steps after it
# (the other files put back, the check of your files, the lock released) and the failure still reaches the exit code.
function Invoke-AzRestore([string]$What, [scriptblock]$Log, [scriptblock]$Step) {
    try { & $Step | Out-Null; return $null }
    catch {
        $line = "${What}: FAILED ($($_.Exception.Message))"
        # a log that cannot be written either: the console still shows the line
        try { & $Log "WARNING: $line" | Out-Host } catch { Write-Host "WARNING: $line" }
        return $line
    }
}

# "name sha256 ticks" of one file below the Azahar folder ("name none" if it is not there).
function Get-AzFileStampLine([hashtable]$P, [string]$File) {
    $n = $File.Substring($P.Root.Length + 1)
    if (Test-Path -LiteralPath $File) { return "{0} {1} {2}" -f $n, (Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash, (Get-Item -LiteralPath $File).LastWriteTimeUtc.Ticks }
    return "$n none"
}

# The memory card of both apps: vmu_a1.bin, the .bak the app makes before a session's first save, and the .tmp of a
# save in progress. On an emulated SD it is the player's own save: every run has card=0 (Set-AzRunConfig), so no app
# opens it; these lines prove it was not touched. The drivers never move it.
$AzCardFiles = @("vmu_a1.bin", "vmu_a1.bak", "vmu_a1.tmp")

function Get-AzCardStamp([hashtable]$P) {
    return (@($AzCardFiles | ForEach-Object { Get-AzFileStampLine $P (Join-Path $P.Sd $_) }) -join "`n")
}

# Your files a run must leave as they were (all in sdmc:/3ds/sarecomp/), besides the save states (below): the card,
# the config files, the play app's settings (settings.old: the app keeps a replaced one), its logs, and the test
# files a run reads or replaces (replay.txt, the hardware test's run files).
$AzUserFiles = @(@($AzCardFiles) + @("config.txt", "test_config.txt") + @($AzSettingsFiles) + @("settings.old") +
                 @($AzLogFiles) + @("replay.txt", "replay_vmu.bin", "runA.txt", "runB.txt", "runC.txt", "runD.txt") |
                 ForEach-Object { "user\sdmc\3ds\sarecomp\$_" })

# "name sha256 ticks" lines of those files and of every file in user\states ("name none" if missing, so a file a run
# made shows as a change too).
function Get-AzUserStamp([hashtable]$P) {
    $files = @($AzUserFiles | ForEach-Object { Join-Path $P.Root $_ })
    if (Test-Path -LiteralPath $P.States) { $files += @(Get-ChildItem -LiteralPath $P.States -File | ForEach-Object { $_.FullName }) }
    $lines = foreach ($f in $files) { Get-AzFileStampLine $P $f }
    return ($lines -join "`n")
}

# Copies of those files into DIR\user-backup (to put back by hand if a run changed one). Each copy is checked by
# SHA-256 against its original (throws if one differs). The folder is 60+ MB (the Quick Save state): the caller
# deletes it with Remove-AzBackup when the run changed nothing and keeps it when something changed.
# Refuses (throws, touching nothing) when DIR already holds copies from an earlier run or its USER_FILES_CHANGED.txt
# (Test-AzOutDirFree: $null, or that message): they may be the only copies from before a change, and this run would
# overwrite them, then delete them. The drivers ask Test-AzOutDirFree before the lock, and call Backup-AzUser before
# they stamp your files, so a refusal leaves no stamp and Complete-AzUserCheck deletes nothing.
function Test-AzOutDirFree([string]$Dir) {
    $b = Join-Path $Dir "user-backup"
    $held = (Test-Path -LiteralPath (Join-Path $Dir "USER_FILES_CHANGED.txt")) -or
            ((Test-Path -LiteralPath $b) -and @(Get-ChildItem -LiteralPath $b -Force).Count -gt 0)
    if (-not $held) { return $null }
    return ("$Dir already holds copies of your files from an earlier run (they may be the only copies from " +
            "before a change): use another -Tag, or put them back and remove that folder first")
}

function Backup-AzUser([hashtable]$P, [string]$Dir) {
    $why = Test-AzOutDirFree $Dir
    if ($why) { throw $why }
    $b = Join-Path $Dir "user-backup"
    New-Item -ItemType Directory -Force -Path $b | Out-Null
    $pairs = @()
    foreach ($rel in $AzUserFiles) {
        $f = Join-Path $P.Root $rel
        if (Test-Path -LiteralPath $f) { $pairs += , @($f, (Join-Path $b ($rel -replace '[\\/]', '_'))) }
    }
    if (Test-Path -LiteralPath $P.States) {
        foreach ($s in @(Get-ChildItem -LiteralPath $P.States -File)) { $pairs += , @($s.FullName, (Join-Path $b $s.Name)) }
    }
    foreach ($pr in $pairs) {
        Copy-Item -LiteralPath $pr[0] -Destination $pr[1] -Force
        $h0 = (Get-FileHash -LiteralPath $pr[0] -Algorithm SHA256).Hash
        $h1 = (Get-FileHash -LiteralPath $pr[1] -Algorithm SHA256).Hash
        if ($h0 -ne $h1) { throw "backup of $($pr[0]) does not verify (original $h0, copy $h1)" }
    }
    return $b
}

# Deletes a backup folder this module made: only one named user-backup (Backup-AzUser) or states_before
# (a state-writing driver's Backup-AzStates folder), never anything else. $true if it is gone.
function Remove-AzBackup([string]$Backup) {
    if (-not $Backup -or (Split-Path -Leaf $Backup) -notin @("user-backup", "states_before")) { return $false }
    if (Test-Path -LiteralPath $Backup) { Remove-Item -LiteralPath $Backup -Recurse -Force -ErrorAction SilentlyContinue }
    return -not (Test-Path -LiteralPath $Backup)
}

# The lines of two Get-AzUserStamp results that differ ("name: was ... / now ..."); empty = nothing changed.
function Compare-AzUserStamp([string]$Before, [string]$After) {
    $a = @{}; $b = @{}
    foreach ($l in ($Before -split "`n")) { if ($l) { $a[$l.Split(' ')[0]] = $l } }
    foreach ($l in ($After -split "`n")) { if ($l) { $b[$l.Split(' ')[0]] = $l } }
    $out = @()
    foreach ($n in (@($a.Keys) + @($b.Keys) | Sort-Object -Unique)) {
        if ($a[$n] -ne $b[$n]) {
            $was = if ($a.ContainsKey($n)) { $a[$n].Substring($n.Length).Trim() } else { "(not listed)" }
            $now = if ($b.ContainsKey($n)) { $b[$n].Substring($n.Length).Trim() } else { "(not listed)" }
            $what = if ($was -eq "none" -or $was -eq "(not listed)") { "NEW (the run made it)" }
                    elseif ($now -eq "none" -or $now -eq "(not listed)") { "GONE" } else { "CHANGED" }
            $out += "${n}: $what; was $was / now $now"
        }
    }
    return $out
}

# The end of a run, after the driver put its own files back (replay.txt, config, settings, logs): stamps your files
# again and compares them with BEFORE (Get-AzUserStamp before the run). EXTRA: lines the driver found itself (a
# settings file the run made, Restore-AzSettings), each a change. Unchanged and no EXTRA: the backup copy
# OUT\user-backup is deleted. Changed, new or gone: the copy is KEPT, LOG (a scriptblock taking one line) gets "!!!"
# lines naming each file, OUT\user_stamp_after.txt and OUT\USER_FILES_CHANGED.txt are written. Returns those lines
# (empty = nothing changed); the drivers then exit with code 4.
function Complete-AzUserCheck([hashtable]$P, [string]$Out, $Before, [string]$Tag, [scriptblock]$Log, [string[]]$Extra = @()) {
    $bakDir = Join-Path $Out "user-backup"   # also when Backup-AzUser stopped half way
    $Extra = @($Extra | Where-Object { $_ })
    if ($null -eq $Before) {
        & $Log "WARNING: no stamp of your files was taken" | Out-Host
        foreach ($c in $Extra) { & $Log "!!!   $c" | Out-Host }
        return $Extra
    }
    $changed = @()
    try {
        $after = Get-AzUserStamp $P
        if ($after -eq $Before -and $Extra.Count -eq 0) {
            & $Log "your files (states, the card, config, settings, logs): unchanged (sha256 and time)" | Out-Host
            # 60+ MB with save states per run: gone again when it was not needed
            if (Remove-AzBackup $bakDir) { & $Log "their backup copy removed (nothing changed)" | Out-Host }
            else { & $Log "note: the backup copy $bakDir could not be removed" | Out-Host }
            return @()
        }
        Set-Content (Join-Path $Out "user_stamp_after.txt") $after
        $changed = @(Compare-AzUserStamp $Before $after) + $Extra
        & $Log "!!!!!! YOUR FILES CHANGED during this run (states, the card, config, settings, logs) !!!!!!" | Out-Host
        foreach ($c in $changed) { & $Log "!!!   $c" | Out-Host }
        & $Log "!!! the copies made before the run are KEPT in $bakDir (put them back by hand; a NEW file did not exist before the run); stamps: user_stamp_before.txt, user_stamp_after.txt" | Out-Host
        Set-Content (Join-Path $Out "USER_FILES_CHANGED.txt") (@("files changed by run $Tag") + $changed + "backup copies: $bakDir")
    } catch {
        # never throws (the driver's Exit-AzLock comes next): a check that failed counts as a change, the copy is kept
        $changed = @("the check of your files: FAILED ($($_.Exception.Message)); the copies made before the run are KEPT in $bakDir") + $Extra
        foreach ($c in $changed) { try { & $Log "!!!   $c" | Out-Host } catch { Write-Host "!!!   $c" } }
        try { Set-Content (Join-Path $Out "USER_FILES_CHANGED.txt") (@("files changed by run $Tag") + $changed) }
        catch { Write-Host "!!!   USER_FILES_CHANGED.txt could not be written: $($_.Exception.Message)" }
    }
    return $changed
}

# ---- Save states (user\states; the Quick Save is 0000000000000000.00.cst). ----
# A driver that writes or loads a state (none of the drivers here does) brackets its run with these: back up and
# verify, then put back and verify.

# "relative name" -> SHA-256 of every file in user\states.
function Get-AzStateHashes([hashtable]$P) {
    $h = [ordered]@{}
    if (Test-Path -LiteralPath $P.States) {
        foreach ($f in @(Get-ChildItem -LiteralPath $P.States -File -Recurse | Sort-Object FullName)) {
            $h[$f.FullName.Substring($P.States.Length + 1)] = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash
        }
    }
    return $h
}

# Copies every file of user\states to DIR (same relative names), checks each copy by SHA-256 against the original,
# writes DIR\states.sha256, and returns the originals' hashes (Get-AzStateHashes form). Throws if a copy differs.
function Backup-AzStates([hashtable]$P, [string]$Dir) {
    $before = Get-AzStateHashes $P
    New-Item -ItemType Directory -Force -Path $Dir | Out-Null
    foreach ($n in @($before.Keys)) {
        $dst = Join-Path $Dir $n
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
        Copy-Item -LiteralPath (Join-Path $P.States $n) -Destination $dst -Force
        $got = (Get-FileHash -LiteralPath $dst -Algorithm SHA256).Hash
        if ($got -ne $before[$n]) { throw "the backup of state '$n' does not verify (original $($before[$n]), copy $got)" }
    }
    $lines = @(foreach ($n in $before.Keys) { "{0}  {1}" -f $before[$n], $n })
    Set-Content -LiteralPath (Join-Path $Dir "states.sha256") -Value $lines -Encoding ASCII
    return $before
}

# After the run (Azahar closed): puts user\states back as Backup-AzStates found it, and verifies it. A file whose
# SHA-256 is an original's stays where it is. Any other file (the test's own state, or an original it overwrote)
# is MOVED to TestDir, never deleted; an original that is missing or was overwritten is copied back from
# BackupDir. Returns @{ Ok = every original is back with its SHA-256; Say = lines for the caller's log }.
function Restore-AzStates([hashtable]$P, $Before, [string]$BackupDir, [string]$TestDir) {
    $say = @(); $ok = $true
    if (Test-Path -LiteralPath $P.States) {
        foreach ($f in @(Get-ChildItem -LiteralPath $P.States -File -Recurse)) {
            $n = $f.FullName.Substring($P.States.Length + 1)
            $h = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash
            if ($Before.Contains($n) -and $Before[$n] -eq $h) { continue }
            $dst = Join-Path $TestDir $n
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
            Move-Item -LiteralPath $f.FullName -Destination $dst -Force
            $say += "state '$n' (sha256 $h) is not an original: moved to $dst"
        }
    }
    foreach ($n in @($Before.Keys)) {
        $dst = Join-Path $P.States $n
        if (-not (Test-Path -LiteralPath $dst)) {
            $bk = Join-Path $BackupDir $n
            if (-not (Test-Path -LiteralPath $bk) -or (Get-FileHash -LiteralPath $bk -Algorithm SHA256).Hash -ne $Before[$n]) {
                $ok = $false; $say += "!!! state '$n' is gone and its backup $bk is missing or does not match: NOT put back"
                continue
            }
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
            Copy-Item -LiteralPath $bk -Destination $dst -Force
            $say += "state '$n' put back from the backup"
        }
        $h = (Get-FileHash -LiteralPath $dst -Algorithm SHA256).Hash
        if ($h -eq $Before[$n]) { $say += "state '$n': sha256 $h = the original" }
        else { $ok = $false; $say += "!!! state '$n': sha256 $h is NOT the original $($Before[$n]) (backup: $BackupDir)" }
    }
    $left = @(Get-ChildItem -LiteralPath $P.States -File -Recurse -ErrorAction SilentlyContinue).Count
    if ($left -ne $Before.Count) { $ok = $false; $say += "!!! user\states holds $left files, the original had $($Before.Count)" }
    return @{ Ok = $ok; Say = $say }
}

function New-AzOutDir([string]$Dir, [string]$Tag) {
    $o = Join-Path $Dir $Tag
    New-Item -ItemType Directory -Force -Path $o | Out-Null
    return $o
}
