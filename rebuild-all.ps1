$v = "BoltOS"
$d = "C:\Users\adria\Downloads\boltOS"
$vdi = "$d\iso\boltos.vdi"
$img = "$d\iso\os.img"
$pad = "$d\iso\os_padded.img"
$vb = "C:\Program Files\Oracle\VirtualBox\VBoxManage.exe"

bash $d/build.sh

& $vb storageattach $v --storagectl IDE --port 0 --device 0 --type hdd --medium none

& $vb closemedium disk $vdi 2>$null
Remove-Item $vdi -Force -ErrorAction SilentlyContinue

Copy-Item $img $pad
$f = New-Object System.IO.FileStream($pad, [System.IO.FileMode]::OpenOrCreate, [System.IO.FileAccess]::ReadWrite)
if ($f.Length -lt 1048576) { $f.SetLength(1048576) }
$f.Close()
& $vb convertfromraw $pad $vdi --format VDI
Remove-Item $pad

& $vb storageattach $v --storagectl IDE --port 0 --device 0 --type hdd --medium $vdi

Write-Host "Done. Run: & '$vb' startvm $v"
