# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Launch BizHawk with a Lua discovery script and a ROM, then move the Lua
# Console window to the right of the game window so gameplay stays visible.
#
# Usage:
#   ./scripts/run-bizhawk.ps1 -Lua bizhawk\nav_level1.lua [-Rom <path>] [-Wait]
#
# Defaults: BizHawk at ..\..\bizhawk (or $env:BIZHAWK_PATH), the ROM in
# ..\..\resources. BizHawk is the SNES reference, not LoopyMSE, so the
# LoopyMSE lock does not apply.

param(
    [Parameter(Mandatory = $true)]
    [string]$Lua,
    [string]$Rom = (Join-Path $PSScriptRoot "..\..\resources\Umihara Kawase (Japan).sfc"),
    [string]$BizHawkPath = $env:BIZHAWK_PATH,
    # Block until EmuHawk exits (scripts end with client.exit()).
    [switch]$Wait
)

$sig = @'
[DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int w, int cy, uint f);
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
[DllImport("user32.dll")] public static extern bool EnumWindows(EnumWindowsProc cb, IntPtr l);
public delegate bool EnumWindowsProc(IntPtr h, IntPtr l);
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
[DllImport("user32.dll", CharSet=CharSet.Auto)] public static extern int GetWindowText(IntPtr h, System.Text.StringBuilder sb, int n);
[DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
[StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
'@
if (-not ("Win32Pos" -as [type])) {
    Add-Type -MemberDefinition $sig -Name Win32Pos -Namespace ""
}

# The process's "MainWindowHandle" is often the Lua Console itself, so find
# both windows by title: the game window ends in "- BizHawk".
function Get-EmuWindows([int]$emuPid) {
    $found = @{ game = [IntPtr]::Zero; lua = [IntPtr]::Zero }
    $cb = [Win32Pos+EnumWindowsProc] {
        param($h, $l)
        $wpid = 0
        [Win32Pos]::GetWindowThreadProcessId($h, [ref]$wpid) | Out-Null
        if ($wpid -eq $emuPid -and [Win32Pos]::IsWindowVisible($h)) {
            $sb = New-Object System.Text.StringBuilder 256
            [Win32Pos]::GetWindowText($h, $sb, 256) | Out-Null
            $t = $sb.ToString()
            if ($t -eq "Lua Console") { $found.lua = $h }
            elseif ($t -like "*- BizHawk") { $found.game = $h }
        }
        $true
    }
    [Win32Pos]::EnumWindows($cb, [IntPtr]::Zero) | Out-Null
    $found
}

$luaFull = (Resolve-Path -LiteralPath $Lua -ErrorAction Stop).Path
$romFull = (Resolve-Path -LiteralPath $Rom -ErrorAction Stop).Path
if (-not $BizHawkPath) { $BizHawkPath = Join-Path $PSScriptRoot "..\..\bizhawk" }

Push-Location $BizHawkPath
$p = Start-Process -FilePath .\EmuHawk.exe `
    -ArgumentList "--lua=`"$luaFull`"", "`"$romFull`"" -PassThru
Pop-Location

# Wait for both windows, then park the Lua Console to the right of the game.
$SWP_NOSIZE = 0x0001; $SWP_NOZORDER = 0x0004
$moved = $false
for ($i = 0; $i -lt 40 -and -not $moved; $i++) {
    Start-Sleep -Milliseconds 500
    $w = Get-EmuWindows $p.Id
    if ($w.lua -ne [IntPtr]::Zero -and $w.game -ne [IntPtr]::Zero) {
        $r = New-Object Win32Pos+RECT
        [Win32Pos]::GetWindowRect($w.game, [ref]$r) | Out-Null
        [Win32Pos]::SetWindowPos($w.lua, [IntPtr]::Zero, $r.Right + 10, $r.Top,
            0, 0, $SWP_NOSIZE -bor $SWP_NOZORDER) | Out-Null
        $moved = $true
    }
}
Write-Output "emuhawk pid $($p.Id); lua console moved: $moved"

if ($Wait) {
    $p.WaitForExit()
    Write-Output "emuhawk exited"
}
