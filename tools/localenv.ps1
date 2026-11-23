# localenv.ps1 - the PowerShell side of tools/local.env (see tools/local.env.example). Dot-source it:
#     . (Join-Path $PSScriptRoot "localenv.ps1")          (from a script in tools/)
#
#   Get-LocalSetting KEY [DEFAULT]    the environment variable KEY if set, else KEY in tools/local.env (a git worktree
#                                     falls back to the main checkout's file), else DEFAULT ("")
#   Require-LocalSetting KEY WHAT     the same, but stops with a clear message when it is empty

$script:LocalEnvTable = $null

function Get-LocalSetting([string]$Key, [string]$Default = "") {
    $v = [Environment]::GetEnvironmentVariable($Key)
    if ($v) { return $v }
    if ($null -eq $script:LocalEnvTable) {
        $script:LocalEnvTable = @{}
        $p = $env:SA_LOCAL_ENV
        if (-not $p) {
            $p = Join-Path $PSScriptRoot "local.env"
            if (-not (Test-Path -LiteralPath $p)) {
                try {
                    $g = (& git -C $PSScriptRoot rev-parse --path-format=absolute --git-common-dir 2>$null)
                    if ($g) { $p = Join-Path $g "..\tools\local.env" }
                } catch { }
            }
        }
        if (Test-Path -LiteralPath $p) {
            foreach ($line in [IO.File]::ReadAllLines($p)) {
                $line = $line.Trim()
                if (-not $line -or $line.StartsWith("#") -or -not $line.Contains("=")) { continue }
                $i = $line.IndexOf("=")
                $val = $line.Substring($i + 1).Trim().Trim('"')
                if ($val) { $script:LocalEnvTable[$line.Substring(0, $i).Trim()] = $val }
            }
        }
    }
    if ($script:LocalEnvTable.ContainsKey($Key)) { return $script:LocalEnvTable[$Key] }
    return $Default
}

function Require-LocalSetting([string]$Key, [string]$What) {
    $v = Get-LocalSetting $Key
    if (-not $v) {
        throw "$Key ($What) is not set. Copy tools/local.env.example to tools/local.env and fill it in, or set $Key in the environment."
    }
    return $v
}
