$ErrorActionPreference = "Stop"
$dir = "C:\Users\Rafi Saputra\Downloads\note8\userdata-hfs"
$expectHead = "e0e03408ad30d1824b88c0ca042338717e9b443a645b5bf26488223e1ad55cfb"

Write-Host "Waiting for TWRP recovery..."
adb wait-for-recovery

Write-Host "Unmounting /data and /sdcard..."
adb shell "umount /sdcard 2>/dev/null; umount /data 2>/dev/null; true"

Write-Host "Pushing userdata-head.img.gz and userdata-tail.img..."
adb push "$dir\userdata-head.img.gz" /tmp/userdata-head.img.gz | Out-Null
adb push "$dir\userdata-tail.img" /tmp/userdata-tail.img | Out-Null

Write-Host "Writing 51.8 GB HFSX volume head (1036 MB uncompressed) & tail to USERDATA..."
adb shell "gzip -dc /tmp/userdata-head.img.gz | dd of=/dev/block/by-name/USERDATA bs=1048576 conv=fsync"
adb shell "dd if=/tmp/userdata-tail.img of=/dev/block/by-name/USERDATA bs=4096 seek=13259386 conv=fsync && sync"

Write-Host "Verifying SHA-256 of USERDATA HFSX head (1036611584 bytes)..."
$rb = (adb shell "head -c 1036611584 /dev/block/by-name/USERDATA | sha256sum").Trim().Split()[0].ToLower()
if ($rb -ne $expectHead) {
    throw "USERDATA head SHA-256 mismatch: $rb != $expectHead"
}
Write-Host "USERDATA HFSX verified ($rb)!"
