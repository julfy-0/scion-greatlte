param(
    [string]$Name = (Get-Date -Format 'yyyyMMdd-HHmmss')
)
# Pull Note8 XNU + iOS boot logs from TWRP's ramoops/pstore RAM zones
# (esslog=2 writes to both 0x92180000 pmsg-ramoops-0 and 0x92080000 console-ramoops-0).
$ErrorActionPreference = 'Continue'
$dir = Join-Path $PSScriptRoot 'logs'
New-Item -ItemType Directory -Force $dir | Out-Null

$pmsg = Join-Path $dir "pmsg-$Name.txt"
$con  = Join-Path $dir "console-$Name.txt"

adb shell 'mountpoint -q /sys/fs/pstore || mount -t pstore pstore /sys/fs/pstore 2>/dev/null; ls -la /sys/fs/pstore'

adb pull /sys/fs/pstore/pmsg-ramoops-0 $pmsg | Out-Null
adb pull /sys/fs/pstore/console-ramoops-0 $con | Out-Null

$best = $null
foreach ($path in @($pmsg, $con)) {
    if (Test-Path $path) {
        $bytes = [IO.File]::ReadAllBytes($path)
        $clean = [System.Collections.Generic.List[byte]]::new($bytes.Length)
        foreach ($b in $bytes) {
            if ($b -ne 0) {
                $clean.Add($b)
            }
        }
        [IO.File]::WriteAllBytes($path, $clean.ToArray())
        $len = (Get-Item $path).Length
        Write-Output ("Saved {0} ({1} bytes)" -f $path, $len)
        if ($null -eq $best -or $len -gt (Get-Item $best).Length) {
            $best = $path
        }
    } else {
        Write-Output ("Not present on device: {0}" -f $path)
    }
}

if ($best -and (Get-Item $best).Length -gt 0) {
    Write-Output "`n--- Last 30 lines of $best ---"
    Get-Content $best -Tail 30
} else {
    Write-Warning "No non-empty ramoops logs found in /sys/fs/pstore (boot with esslog=2 first, then reboot straight to TWRP)."
}
