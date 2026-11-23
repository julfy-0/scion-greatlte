param(
    [string]$ImgPath = "C:\Users\Rafi Saputra\Downloads\note8\xnu-greatlte-ios.img"
)
$ErrorActionPreference = "Stop"
$hostHash = (Get-FileHash -Algorithm SHA256 $ImgPath).Hash.ToLower()
$imgBytes = (Get-Item $ImgPath).Length

Write-Host "Waiting for TWRP recovery..."
adb wait-for-recovery
adb push $ImgPath /tmp/boot.img | Out-Null

$devHash = (adb shell "sha256sum /tmp/boot.img").Trim().Split()[0].ToLower()
if ($devHash -ne $hostHash) {
    throw "Push hash mismatch: $devHash != $hostHash"
}

Write-Host "Flashing /dev/block/by-name/BOOT..."
adb shell "dd if=/tmp/boot.img of=/dev/block/by-name/BOOT bs=4096 conv=fsync && sync"
$readbackHash = (adb shell "head -c $imgBytes /dev/block/by-name/BOOT | sha256sum").Trim().Split()[0].ToLower()
if ($readbackHash -ne $hostHash) {
    throw "BOOT readback hash mismatch: $readbackHash != $hostHash"
}
Write-Host "BOOT verified ($readbackHash). Rebooting into iOS..."
adb reboot
