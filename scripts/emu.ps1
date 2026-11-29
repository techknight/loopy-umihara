# Umihara Kawase for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later

<#
.SYNOPSIS
  Run a ROM in LoopyMSE, honouring the shared emulator lock.

.DESCRIPTION
  Takes G:\Locks\LoopyMSE.lock for owner LoopyUmihara before launching (see
  G:\Locks\README.md). If another project holds the lock this script stops
  without launching and exits 1; check again in five minutes (the lock
  script's `wait` action does that). The lock is kept afterwards; release it
  when the emulator won't be needed for a while:
    pwsh -NoProfile -File G:\Locks\loopymse-lock.ps1 release -Owner LoopyUmihara

  The emulator folder is ../../emu (stock) or, with -Dev, ../../emu-dev: the
  dev-automation build, which accepts --screenshot-every, --screenshot-at,
  --screenshot-dir, --exit-after-frames, --input-script, --headless-fast and
  --no-sram-write (see its README-dev.md). LOOPYMSE_PATH overrides either.

  -Shots TOPIC is shorthand for --screenshot-dir <screenshots>\TOPIC, where
  <screenshots> is the folder beside the repository. Extra arguments after
  the ROM are passed straight to the emulator. With --exit-after-frames (or
  -Wait / -LogFile) the script waits for the emulator to exit.

.EXAMPLE
  pwsh -File scripts\emu.ps1 LoopyUmihara.bin
  pwsh -File scripts\emu.ps1 -Dev -Shots boot LoopyUmihara.bin --exit-after-frames 300 --screenshot-every 30 --no-sram-write
#>
param(
	[switch]$Dev,
	[switch]$Wait,
	[string]$LogFile,
	[string]$Shots,
	# PowerShell takes --verbose for its own -Verbose switch.
	[switch]$EmuVerbose,
	[Parameter(Mandatory = $true, Position = 0)][string]$Rom,
	[Parameter(ValueFromRemainingArguments = $true)][string[]]$EmuArgs
)

$ErrorActionPreference = 'Stop'
$lock = 'G:\Locks\loopymse-lock.ps1'
$repo = Split-Path -Parent $PSScriptRoot
$top = Split-Path -Parent $repo
$emuDir = if ($env:LOOPYMSE_PATH) { $env:LOOPYMSE_PATH } elseif ($Dev) { Join-Path $top 'emu-dev' } else { Join-Path $top 'emu' }

& pwsh -NoProfile -File $lock acquire -Owner LoopyUmihara -Note 'Umihara Kawase port test runs'
if ($LASTEXITCODE -ne 0) {
	Write-Host 'LoopyMSE is in use by another project; not launching. Check again in five minutes.'
	exit 1
}

$romPath = (Resolve-Path -LiteralPath $Rom).Path
$exe = Join-Path $emuDir 'LoopyMSE.exe'
if (-not (Test-Path -LiteralPath $exe)) {
	Write-Host "no emulator at $exe"
	exit 1
}

$argList = @("`"$romPath`"") + @($EmuArgs | Where-Object { $_ })
if ($Shots) {
	$dir = Join-Path (Join-Path $top 'screenshots') $Shots
	New-Item -ItemType Directory -Force $dir | Out-Null
	$argList += @('--screenshot-dir', "`"$dir`"")
}
if ($EmuVerbose) { $argList += '--verbose' }

Push-Location $emuDir
try {
	if ($LogFile) {
		$p = Start-Process -FilePath $exe -ArgumentList $argList -PassThru -Wait -NoNewWindow `
			-RedirectStandardOutput $LogFile -RedirectStandardError "$LogFile.err"
		exit $p.ExitCode
	} elseif ($Wait -or $EmuArgs -contains '--exit-after-frames') {
		$p = Start-Process -FilePath $exe -ArgumentList $argList -PassThru -Wait -NoNewWindow
		exit $p.ExitCode
	} else {
		Start-Process -FilePath $exe -ArgumentList $argList | Out-Null
	}
} finally {
	Pop-Location
}
