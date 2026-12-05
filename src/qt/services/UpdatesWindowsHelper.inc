// SPDX-License-Identifier: GPL-3.0-only
// Windows PowerShell 5.1, shipped with supported Windows versions. This script is copied
// beside a JSON plan; paths and command arguments are data, never interpolated into code.
static constexpr char WindowsUpdateHelper[] = R"PERCH_PS(
param([Parameter(Mandatory=$true)][string]$PlanPath)
$ErrorActionPreference = 'Stop'
$changes = New-Object System.Collections.Generic.List[object]
$createdDirectories = New-Object System.Collections.Generic.List[string]
$plan = $null
$complete = $false
$parentExited = $false
function Save-Result([bool]$Success, [string]$Problem) {
    $record = @{ success=$Success; error=$Problem; transaction=$work }
    [System.IO.File]::WriteAllText((Join-Path $work 'result.json'), ($record | ConvertTo-Json), [System.Text.UTF8Encoding]::new($false))
}
function Safe-Relative([string]$Path) {
    if ([string]::IsNullOrWhiteSpace($Path) -or [System.IO.Path]::IsPathRooted($Path) -or $Path.Contains(':') -or $Path.Contains('\')) { throw 'Unsafe path in update plan.' }
    foreach ($part in $Path.Split('/')) {
        if ($part -eq '' -or $part -eq '.') { continue }
        if ($part -eq '..') { throw 'Parent path in update plan.' }
        if ($part.EndsWith('.') -or $part.EndsWith(' ') -or $part -match '[<>"|?*]') { throw 'Ambiguous Windows path in update plan.' }
        $base = ($part.Split('.')[0]).TrimEnd([char[]]@(' ')).ToUpperInvariant()
        if ($base -match '^(CON|PRN|AUX|NUL|COM[1-9\u00b9\u00b2\u00b3]|LPT[1-9\u00b9\u00b2\u00b3])$') { throw 'Reserved Windows device path in update plan.' }
    }
    foreach ($character in $Path.ToCharArray()) { if ([int]$character -lt 32 -or [int]$character -eq 127) { throw 'Control character in update path.' } }
}
if ([System.Environment]::OSVersion.Platform -eq [System.PlatformID]::Win32NT) {
    Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class PerchUpdatePaths {
    [DllImport("kernel32.dll", EntryPoint="GetLongPathNameW", CharSet=CharSet.Unicode, SetLastError=true)]
    public static extern uint GetLongPathName(string path, StringBuilder output, uint size);
}
'@
}
function Destination-Relative([string]$Relative) {
    $current = $root
    $parts = New-Object System.Collections.Generic.List[string]
    foreach ($part in $Relative.Split('/')) {
        if ($part -eq '' -or $part -eq '.') { continue }
        $current = Join-Path $current $part
        No-Link $current
        if ([System.Environment]::OSVersion.Platform -eq [System.PlatformID]::Win32NT -and (Test-Path -LiteralPath $current)) {
            $required = [PerchUpdatePaths]::GetLongPathName($current, $null, 0)
            if ($required -eq 0) { throw 'Could not resolve a Windows destination safely.' }
            $buffer = New-Object System.Text.StringBuilder ([int]$required)
            $length = [PerchUpdatePaths]::GetLongPathName($current, $buffer, $required)
            if ($length -eq 0 -or $length -ge $required) { throw 'Could not resolve a Windows destination safely.' }
            $current = $buffer.ToString()
            $parts.Add([System.IO.Path]::GetFileName($current))
        } else { $parts.Add($part) }
    }
    return ($parts -join '/')
}
function Protected-Relative([string]$Relative) {
    $lower = $Relative.ToLowerInvariant()
    foreach ($name in @('models','characters','saves','save','userdata','user-data','personal','album','screenshots') + @($plan.preservedPaths)) {
        if ([string]::IsNullOrEmpty([string]$name)) { continue }
        $prefix = ([string]$name).Replace('\','/').TrimEnd('/').ToLowerInvariant()
        while ($prefix.StartsWith('./')) { $prefix = $prefix.Substring(2) }
        if ($lower -eq $prefix -or $lower.StartsWith($prefix + '/')) { return $true }
    }
    foreach ($suffix in '.ini','.db','.sqlite','.sqlite3') { if ($lower.EndsWith($suffix)) { return $true } }
    return $lower -in @('memory.txt','planner.txt','bond.txt','settings.json','preferences.json','character-data.json','desktop.json','.perch-update-error.json')
}
function No-Link([string]$Path) {
    if (Test-Path -LiteralPath $Path) {
        $item = Get-Item -LiteralPath $Path -Force
        if (($item.Attributes -band [System.IO.FileAttributes]::ReparsePoint) -ne 0) { throw ('Link in update destination: ' + $Path) }
    }
}
function Ensure-Parent([string]$Relative) {
    $target = $root
    $parts = $Relative.Split('/')
    for ($i = 0; $i -lt $parts.Length - 1; ++$i) {
        if ($parts[$i] -eq '.' -or $parts[$i] -eq '') { continue }
        $target = Join-Path $target $parts[$i]
        No-Link $target
        if (Test-Path -LiteralPath $target) {
            if (-not [System.IO.Directory]::Exists($target)) { throw ('Destination directory is a file: ' + $target) }
        } else {
            [System.IO.Directory]::CreateDirectory($target) | Out-Null
            $createdDirectories.Add($target)
        }
    }
}
function Move-File([string]$Source, [string]$Target) {
    # Antivirus can keep a just-closed DLL open briefly. Every attempt remains an atomic
    # same-filesystem move; failures never fall back to copying over an installed file.
    for ($attempt = 0; $attempt -lt 25; ++$attempt) {
        try { [System.IO.File]::Move($Source, $Target); return } catch {
            if ($attempt -eq 24) { throw }
            Start-Sleep -Milliseconds 200
        }
    }
}
function Quote-Argument([string]$Argument) {
    $quoted = '"' + [regex]::Replace($Argument, '(\\*)"', '$1$1\"')
    return [regex]::Replace($quoted, '(\\+)$', '$1$1') + '"'
}
function Launch-App {
    $start = New-Object System.Diagnostics.ProcessStartInfo
    $start.FileName = Join-Path $root ([string]$plan.executableName)
    $start.WorkingDirectory = $root
    $start.UseShellExecute = $false
    $start.Arguments = (@($plan.arguments | ForEach-Object { Quote-Argument ([string]$_) }) -join ' ')
    [System.Diagnostics.Process]::Start($start) | Out-Null
}
try {
    $work = [System.IO.Path]::GetFullPath([System.IO.Path]::GetDirectoryName($PlanPath))
    $plan = [System.IO.File]::ReadAllText($PlanPath, [System.Text.Encoding]::UTF8) | ConvertFrom-Json
    $root = [System.IO.Path]::GetFullPath([string]$plan.applicationDir)
    if (-not [System.IO.Directory]::Exists($root) -or -not ([System.IO.Path]::GetFileName($work)).StartsWith('.perch-update-')) { throw 'Invalid update transaction.' }
    if ([System.IO.Path]::GetDirectoryName($root) -ne [System.IO.Path]::GetDirectoryName($work)) { throw 'The transaction is not beside the application.' }
    No-Link $root
    No-Link $work
    Safe-Relative ([string]$plan.executableName)
    foreach ($relative in $plan.files) {
        Safe-Relative ([string]$relative)
        $resolved = Destination-Relative ([string]$relative)
        if ($relative -ne '.perch-updated.json' -and (Protected-Relative $resolved)) { throw ('Protected personal path in update plan: ' + $relative) }
        $source = Join-Path (Join-Path $work 'new') ([string]$relative)
        No-Link $source
        if (-not [System.IO.File]::Exists($source)) { throw ('Missing prepared file: ' + $relative) }
    }
    [System.IO.File]::WriteAllText((Join-Path $work 'ready'), 'ready')
    $oldProcess = Get-Process -Id ([int]$plan.parentProcessId) -ErrorAction SilentlyContinue
    if ($null -ne $oldProcess) {
        while (-not $oldProcess.WaitForExit(200)) {
            if (Test-Path -LiteralPath (Join-Path $work 'cancel')) { throw 'Update cancelled before application exit.' }
        }
    }
    if (Test-Path -LiteralPath (Join-Path $work 'cancel')) { throw 'Update cancelled before installation.' }
    $parentExited = $true
    foreach ($relative in $plan.files) {
        $relative = [string]$relative
        Ensure-Parent $relative
        $target = Join-Path $root $relative
        $saved = Join-Path (Join-Path $work 'backup') $relative
        No-Link $target
        if ([System.IO.Directory]::Exists($target)) { throw ('Destination is a directory: ' + $relative) }
        $change = @{ relative=$relative; previous=$false; installed=$false }
        if ([System.IO.File]::Exists($target)) {
            [System.IO.Directory]::CreateDirectory([System.IO.Path]::GetDirectoryName($saved)) | Out-Null
            Move-File $target $saved
            $change.previous = $true
        }
        $changes.Add($change)
        Move-File (Join-Path (Join-Path $work 'new') $relative) $target
        $change.installed = $true
    }
    [System.IO.File]::Delete((Join-Path $root '.perch-update-error.json'))
    Save-Result $true ''
    Launch-App
    $complete = $true
} catch {
    $problem = $_.Exception.Message
    $rollbackProblems = New-Object System.Collections.Generic.List[string]
    for ($i = $changes.Count - 1; $i -ge 0; --$i) {
        $change = $changes[$i]
        $target = Join-Path $root $change.relative
        try {
            if ($change.installed) { [System.IO.File]::Delete($target) }
            if ($change.previous) { Move-File (Join-Path (Join-Path $work 'backup') $change.relative) $target }
        } catch { $rollbackProblems.Add($_.Exception.Message) }
    }
    for ($i = $createdDirectories.Count - 1; $i -ge 0; --$i) {
        try { [System.IO.Directory]::Delete($createdDirectories[$i], $false) } catch { }
    }
    if ($rollbackProblems.Count -gt 0) { $problem += "`nRollback files retained in $work`n" + ($rollbackProblems -join "`n") }
    try { Save-Result $false $problem } catch { }
    if ($null -ne $plan) {
        # Persist the error so the restored application can show it after restarting.
        try { [System.IO.File]::WriteAllText((Join-Path $root '.perch-update-error.json'), (@{ error=$problem; transaction=$work } | ConvertTo-Json), [System.Text.UTF8Encoding]::new($false)) } catch { }
        if ($parentExited) { try { Launch-App } catch { } }
    }
    exit 1
}
# Successful backups and helper files are cleaned on next startup, once the new image is
# running. Failed transactions remain available for diagnosis or recovery.
exit 0
)PERCH_PS";
