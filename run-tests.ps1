#!/usr/bin/env pwsh
# run-tests.ps1 -- Windows/PowerShell test runner for seed-libs.
#
#   pwsh -NoProfile -File run-tests.ps1 [-Seedc PATH] [-LangDir DIR]
#       [-Package NAME,...] [-IncludeLinuxOnly] [-SkipSortfield]
#       [-TimeoutSeconds N] [-KeepTemp]
#
# The package list is tests/units.txt, shared with the Linux/macOS runners.
# The default set is the portable package tests. `io`, `sync`, `channel`,
# `task` and `mem` are Linux-only; `tls`, `rsa`, `ecdsa` and `log` are opt-in
# on Windows because of the current compiler/runtime gaps. They are skipped
# unless -IncludeLinuxOnly is passed (-Package selects an explicit subset).
# Integration suites written as shell scripts are reported as skipped: the
# Windows equivalents live in seed-lang/tests/windows_corpus.ps1 and
# seed-lang/tests/gates.ps1.
#
# This runner uses PowerShell 7 and native tools only. It does not invoke Bash,
# Git Bash or MSYS2.

[CmdletBinding()]
param(
    [string]$Seedc = '',
    [string]$LangDir = '',
    [string[]]$Package = @(),
    [switch]$IncludeLinuxOnly,
    [switch]$SkipSortfield,
    [int]$TimeoutSeconds = 60,
    [switch]$KeepTemp
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if ($PSVersionTable.PSVersion.Major -lt 7) {
    [Console]::Error.WriteLine('seed-libs: PowerShell 7 or newer is required')
    exit 1
}

$Root = $PSScriptRoot
$linuxOnly = @('io', 'sync', 'channel', 'task', 'mem')
# log needs clock_gettime on the current Windows runtime; rsa/ecdsa tests
# import a module and its dependencies, which the current Windows compiler
# does not deduplicate. They are opt-in until those gaps close.
$experimental = @('tls', 'rsa', 'ecdsa', 'log')

# The package list is shared with the Linux and macOS runners. Fall back to the
# historical list only when tests/units.txt is absent.
$unitListPath = Join-Path $Root 'tests/units.txt'
$allPackages = @()
if (Test-Path -LiteralPath $unitListPath -PathType Leaf) {
    $allPackages = @(Get-Content -LiteralPath $unitListPath |
        ForEach-Object { $_.Trim() } |
        Where-Object { $_ -and -not $_.StartsWith('#') })
}
if ($allPackages.Count -eq 0) {
    $allPackages = @('text', 'cli', 'fs', 'scan', 'json', 'net', 'guard', 'log',
        'http', 'web', 'markdown', 'template', 'i18n', 'crypto', 'sync',
        'channel', 'task', 'mem', 'asn1', 'x509', 'bignum', 'rsa', 'ecdsa',
        'tls')
}

if (-not $LangDir) {
    $candidate = if ($env:SEED_LANG) { $env:SEED_LANG } else { Join-Path $Root '../seed-lang' }
    if (Test-Path -LiteralPath $candidate -PathType Container) {
        $LangDir = $candidate
    } else {
        [Console]::Error.WriteLine('seed-libs: set SEED_LANG or place the compiler checkout at ../seed-lang')
        exit 1
    }
}
$LangDir = (Resolve-Path -LiteralPath $LangDir).Path

$temp = Join-Path ([System.IO.Path]::GetTempPath()) ('seed-libs-' + [guid]::NewGuid().ToString('N'))
[void][System.IO.Directory]::CreateDirectory($temp)

function Write-Failure {
    param([string]$Message)
    Write-Host "FAIL $Message"
}

function Invoke-Process {
    param(
        [Parameter(Mandatory = $true)][string]$File,
        [string[]]$Arguments = @(),
        [string]$WorkingDirectory = $temp,
        [int]$TimeoutSeconds = 60
    )

    $psi = [System.Diagnostics.ProcessStartInfo]::new()
    $psi.FileName = $File
    foreach ($argument in $Arguments) { $psi.ArgumentList.Add($argument) }
    $psi.WorkingDirectory = $WorkingDirectory
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true

    $process = [System.Diagnostics.Process]::Start($psi)
    $stdoutTask = $process.StandardOutput.ReadToEndAsync()
    $stderrTask = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit($TimeoutSeconds * 1000)) {
        try { $process.Kill($true) } catch { }
        [void]$process.WaitForExit(5000)
        return [pscustomobject]@{
            ExitCode = 124
            Stdout = $stdoutTask.Result
            Stderr = $stderrTask.Result + "`ntimed out after $TimeoutSeconds s"
        }
    }
    return [pscustomobject]@{
        ExitCode = $process.ExitCode
        Stdout = $stdoutTask.Result
        Stderr = $stderrTask.Result
    }
}

try {
    if (-not $Seedc) {
        $Seedc = Join-Path $temp 'seedc.exe'
        $seedbuild = Join-Path $LangDir 'tools/seedbuild.ps1'
        if (-not (Test-Path -LiteralPath $seedbuild -PathType Leaf)) {
            [Console]::Error.WriteLine("seed-libs: PowerShell compiler builder not found: $seedbuild")
            exit 1
        }
        $cache = Join-Path $temp 'cache'
        Write-Host "seed-libs: building seedc from $LangDir"
        & $seedbuild build (Join-Path $LangDir 'compiler/seedc.sd') --out $Seedc --cache $cache
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $Seedc -PathType Leaf)) {
            [Console]::Error.WriteLine('seed-libs: compiler build failed')
            exit 1
        }
    } else {
        $Seedc = (Resolve-Path -LiteralPath $Seedc).Path
    }

    if ($Package.Count -gt 0) {
        $selected = @()
        foreach ($item in $Package) {
            $selected += @($item -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
        }
    } else {
        if ($IncludeLinuxOnly) {
            $selected = @($allPackages)
        } else {
            $selected = @($allPackages | Where-Object {
                ($linuxOnly -notcontains $_) -and ($experimental -notcontains $_)
            })
        }
    }

    $pass = 0
    $fail = 0
    $skip = 0
    foreach ($name in $selected) {
        $src = Join-Path $Root "$name/tests/${name}_test.sd"
        if (-not (Test-Path -LiteralPath $src -PathType Leaf)) {
            Write-Host "skip $name (no ${name}_test.sd)"
            $skip++
            continue
        }
        if (($linuxOnly -contains $name) -and -not $IncludeLinuxOnly) {
            Write-Host "skip $name (Linux-only; pass -IncludeLinuxOnly to try)"
            $skip++
            continue
        }
        $exe = Join-Path $temp "$name-test"
        if ($IsWindows) { $exe += '.exe' }
        $compileArguments = @($src, $exe)
        if ($IsWindows) { $compileArguments += 'windows' }
        $compile = Invoke-Process -File $Seedc -Arguments $compileArguments -WorkingDirectory (Split-Path -Parent $src) -TimeoutSeconds $TimeoutSeconds
        if ($compile.ExitCode -ne 0) {
            Write-Failure "$name (compile)"
            if ($compile.Stderr.Trim()) { Write-Host "  $($compile.Stderr.Trim())" }
            $fail++
            continue
        }
        $run = Invoke-Process -File $exe -Arguments @() -WorkingDirectory $temp -TimeoutSeconds $TimeoutSeconds
        if ($run.ExitCode -ne 0) {
            Write-Failure "$name (run)"
            if ($run.Stderr.Trim()) { Write-Host "  $($run.Stderr.Trim())" }
            $fail++
            continue
        }
        if ($run.Stdout.Trim() -ne 'ok') {
            Write-Failure "$name (output): $($run.Stdout.Trim())"
            $fail++
            continue
        }
        Write-Host "ok $name"
        $pass++
    }

    # The installed-project consumer, built directly from its source tree.
    $sortfield = Join-Path $Root 'sortfield.sd'
    if (-not $SkipSortfield -and (Test-Path -LiteralPath $sortfield -PathType Leaf)) {
        $exe = Join-Path $temp 'sortfield'
        if ($IsWindows) { $exe += '.exe' }
        $compileArguments = @($sortfield, $exe)
        if ($IsWindows) { $compileArguments += 'windows' }
        $compile = Invoke-Process -File $Seedc -Arguments $compileArguments -WorkingDirectory $Root -TimeoutSeconds $TimeoutSeconds
        if ($compile.ExitCode -ne 0) {
            Write-Failure 'sortfield (compile)'
            if ($compile.Stderr.Trim()) { Write-Host "  $($compile.Stderr.Trim())" }
            $fail++
        } else {
            [System.IO.File]::WriteAllText((Join-Path $temp 'sortfield_in.txt'), "b 2`na 9`nc 1`n")
            $run = Invoke-Process -File $exe -Arguments @('--field', '1', 'sortfield_in.txt') -WorkingDirectory $temp -TimeoutSeconds $TimeoutSeconds
            $expected = "c 1`nb 2`na 9"
            if ($run.ExitCode -ne 0 -or $run.Stdout.Trim() -ne $expected) {
                Write-Failure "sortfield (run): exit $($run.ExitCode), output [$($run.Stdout.Trim())]"
                $fail++
            } else {
                Write-Host 'ok sortfield'
                $pass++
            }
        }
    }

    $hostnameTool = Join-Path $Root 'net\tests\run_net_hostname.sd'
    if ($IsWindows -and (Test-Path -LiteralPath $hostnameTool -PathType Leaf)) {
        $hostnameExe = Join-Path $temp 'run_net_hostname.exe'
        $compile = Invoke-Process -File $Seedc -Arguments @($hostnameTool, $hostnameExe, 'windows') -WorkingDirectory $Root -TimeoutSeconds $TimeoutSeconds
        if ($compile.ExitCode -ne 0) {
            Write-Failure "net-hostname tool (compile): $($compile.Stderr.Trim())"
            $fail++
        } else {
            $run = Invoke-Process -File $hostnameExe -Arguments @($Seedc) -WorkingDirectory $Root -TimeoutSeconds $TimeoutSeconds
            if ($run.ExitCode -ne 0 -or $run.Stdout -notmatch 'net-hostname: ok') {
                Write-Failure "net-hostname: $($run.Stdout.Trim()) $($run.Stderr.Trim())"
                $fail++
            } else {
                Write-Host 'ok net-hostname'
                $pass++
            }
        }
    }

    $integration = @(Get-ChildItem -LiteralPath $Root -Recurse -File -Filter '*.sh' |
        Where-Object { $_.FullName -match '\\tests\\' } |
        Sort-Object FullName)
    if ($integration.Count -gt 0) {
        Write-Host "skip $($integration.Count) shell integration suites (Linux-only; Windows coverage is in seed-lang/tests/windows_corpus.ps1)"
        $skip += $integration.Count
    }

    Write-Host "seed-libs: pass=$pass fail=$fail skip=$skip"
    if ($fail -ne 0) { exit 1 }
    exit 0
} finally {
    if ($KeepTemp) {
        Write-Host "seed-libs: preserved $temp"
    } elseif (Test-Path -LiteralPath $temp) {
        Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue
    }
}
