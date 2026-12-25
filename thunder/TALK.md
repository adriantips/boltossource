# Who says what to whom

The kernel and the desktop get written separately, so this is what they agreed on. Everything is plain text, `name=value` on a line of its own unless it says otherwise. A name you don't know gets skipped, a file that isn't there means the kernel can't do it yet.

Reading is for everybody. Writing is for root, so the desktop goes through `sudo -n /usr/lib/thunder/admin` for it.

## Kernel files, in /sys/kernel/thunder

**wifi**

```
card=Intel AX200          only when there's a card
driver=1                  0 means we know the card but can't drive it
state=on                  off, idle, scanning, joining, on
ssid=Home
kind=wpa2                 open or wpa2, two networks can share a name
signal=-52                dBm
speed=433                 Mbit/s
why=password              after a join that didn't work: password, gone, refused, or time
net=-47 wpa2 Home         one per network, strongest first: signal, then open, wpa2, wpa3 or old, then the name
net=-71 open Caf\xc3\xa9        odd bytes and backslashes in a name come as \xNN
```

Write `on`, `off`, `scan`, `leave`, or a join in one go: `join`, then `ssid=Home` (same \xNN rule) and `key=the password` on lines of their own. No key means an open network. From a shell the lines may arrive one at a time, then it counts when the file is closed. Everybody may write `scan`.

Known networks are `/etc/thunder/wifi/NAME.net`, 0600, with the same two lines. The kernel reads them itself whenever it looks around: it joins the strongest one, goes back after a drop, and leaves one alone when its password was wrong twice, until the file changes or somebody asks to join. Write the file before or after a `join`, both are fine. To forget one, delete the file, then write `leave`. If `/etc/thunder/wifi/.off` exists, Wi-Fi starts switched off.

Three more things it can say: a network of kind `work` wants a company login, `why=stuck` means the card gave up (write `off`, then `on`), and below the lines above there's more for whoever is fixing the driver. Only `open` and `wpa2` can be joined so far.

**eject**

```
usb0=SanDisk Ultra|31914983424|/media/STICK       name, size, where it's mounted if it is
```

Write `usb0`. It comes back when everything is on the stick and the port is quiet. EBUSY means a program still has files open there.

**power**

```
now=4700      MHz of the fastest core, measured
base=3000     MHz it says on the box
top=4700      MHz it can reach
temp=48       degrees C, the hottest core
mode=balanced
```

Write `mode=quiet`, `mode=balanced` or `mode=fast`.

**memory**

```
total=16302108160
free=9120000000
squeezed=812000000        bytes that got squeezed
into=264000000            bytes they take now
closed=2                  programs closed because nothing else helped, since the start
last=firefox              the latest one, once there was one
```

**display**

```
now=1920x1080
best=2560x1440            what the screen itself says it is, if it said so
later=1                   only the loader can change it on this card, so it's for the next start
nvidia=can                there's a card its driver may work on. ok: on, on trial. kept: on for good. failed: the last start tried and gave up. none: it was told no. off
mode=1920x1080            one line for each it can do
```

There's nothing to write. With `later=1`, `/usr/lib/thunder/install mode 1920x1080` puts the word `mode=1920x1080` into `cmdline`, and `install mode auto` takes it out again. Without that line X can change it right away.

**bootlist**: what the firmware offers when the PC starts, in order. `0003=ThunderOS`, one a line. Only there when the PC started with UEFI. Root writes `add NAME|GUID|\EFI\...` (the partition's own GUID, and it goes to the front), `drop NAME`, `next 0003` for just the next start, or `next setup` for the firmware's own settings. EOPNOTSUPP: this firmware won't let us.

**keep**: the USB edition's memory.

```
state=on                  off (some other ThunderOS), new (a stick that has never been set up), on, broken
stick=usb0
part=usb0p4               where it keeps things
ok=3                      3 when both halves are set up
news=1                    what happened since last time, added up: 1 the power went, 2 the system starts from nothing, 4 so does home
used=812000000
room=24000000000
moved=12000               blocks it had to tidy away
```

The system is `/dev/keep0` then, home is `/dev/keep1`. Root writes `make usb0p4`, `open usb0p4`, `ready` and `reset` (a fresh system at the next start, home stays). That's init's and rescue's job.

**crash**: what the kernel said before it went down last time, as it was. Empty if it shut down like it should. Root only. Init saves it as `/var/log/thunder/crash DATE.txt` and writes `clear`. After a crash the kernel starts itself again, without the BIOS, and gives up after the fourth one in five minutes. Writing `now`, `hang` or `circle` breaks it on purpose.

**root**: the disk ThunderOS runs from, `vda ok 0`: its name, then `ok`, `saved` (the power went, the journal brought home that many changes) or `check` (needs `e2fsck`, and stays read-only until somebody remounts it).

**hardware**: what's in this PC, `pci 00:1f.6 8086:15b8 020000 1043:8694 intel` or `usb 0.3.0 0bda:8153 00 usbeth` a line. For network cards the last word is who drives it, `-` for nobody. `thunder hardware` puts names to them.

`/sys/class/net/NAME/chip` is what's behind a cable socket, `Intel I219-V`, and `speed` is in Mbit/s, -1 without a cable.

**splash**: write a line and it shows up under the bolt while starting. Root only.

**report**: everything the drivers know about this PC, for fixing things from far away. No serial numbers or addresses. Root only. `/usr/lib/thunder/check` puts it into the file it saves.

`/sys/class/block/NAME/hidden` is 1 for partitions that asked not to be shown: EFI ones, and those with the no-drive-letter flag. Leave them out of lists.

## News, in /run/thunder/news

How init and friends get a notification on the screen. One file each, named so they sort by time: the first line is the title, the second is the text. A third line `open=/some/file` or `run=thunder-settings updates` makes it clickable. The shell watches the folder and shows what's new. Init throws files away after ten minutes.

## Signing in

The sign-in screen writes `name\0password\0` to file descriptor 9. Whoever has no password at all gets in with an empty one, and `OPEN="name name"` in its environment says who that is. Sticks are mounted with `uid=1000,gid=46,umask=002`, so everybody in `plugdev` can write to them.

## Settings the lower half reads, in /etc/thunder

| File | What's in it |
| --- | --- |
| `clock` | `auto` or `manual`, then `rtc=utc` or `rtc=local` (Windows wants local) |
| `power` | one word: `quiet`, `balanced` or `fast` |
| `print` | if it's there, init runs cups, avahi and ipp-usb |
| `screen` | `display=`, `scale=` and `turn=` for the sign-in screen. The desktop writes it, Rescue deletes it when it resets the desktop's settings |
| `autologin` | a name. Who that is gets signed in when the PC starts, but not again after signing out (on a live stick every time) |
| `live` | init makes it on a live stick, where nothing stays |
| `usb` | init makes it on the USB edition, where everything stays |

`clock` says `manual`: init leaves the time alone. Otherwise it asks the internet, moves the clock slowly when it's a little off, in one go when it's a lot, and writes it into the PC's own clock. Windows wants local time in there, which is what `rtc=local` is for.

## The USB edition

`thunderos-usb.iso` is the same system with the word `keep` on the end of its `cmdline`. On its first start it makes a partition for itself on the free part of the stick, and from then on everything that changes stays there. `/etc/thunder/usb` is how the desktop knows, and `/etc/thunder/live` isn't there then.

- `/home/.thunder/` is ours. `/usr/lib/thunder/keep save` puts accounts, settings and the list of apps there, every few hours and at the end. After somebody wrote a newer ThunderOS to the stick, the system starts from nothing and `keep restore` brings all of that back. Apps it can't bring back are in `/var/lib/thunder/missing`, one a line, for the desktop to offer.
- `update get` must not touch the boot files there. A newer version gets written to the stick from another computer, and the files stay.
- In the start menu: "As a guest, nothing is kept" (the word `guest`) and Rescue (the word `rescue`).

## Words on the kernel's line

| Word | What it does |
| --- | --- |
| `live` | runs from the squeezed image, changes stay in memory |
| `live keep` | the same, but changes go to the stick |
| `guest` | `keep`, but not this time |
| `toram` | copies the image to memory, so the stick can come out |
| `rescue` | starts with the disk only to read, and init shows its rescue screen |
| `safe nowifi` | safe mode: no Wi-Fi, no power saving, no clever CPU things |
| `verbose` | shows what the kernel says instead of the bolt |
| `nodesktop shell=tty0` | a text console |
| `mode=1920x1080` | the picture the loader should ask for |
| `report` | saves a report to the stick by itself, for a PC nobody can look at |
| `update=try`, `update=failed` | from the loader: this kernel is new, or the new one didn't make it and this is the old one |
| `screen=2560x1440` | from the loader: what the screen says about itself |

## The two loaders

`thunder/menu` on the EFI partition is the start menu: `Name|what to do` on each line, first one first. What to do is either words for the kernel, or the path of another loader (`/EFI/Microsoft/Boot/bootmgfw.efi`), and one that isn't there any more is left out. Safe mode and the two after it get added by the loader. If another system is in there, the menu shows up by itself for five seconds. Otherwise it takes a key press in the first half second.

They look in the system partition (`thunder/` on the EFI one) for `kernel.bin`, `cmdline`, and after an update `kernel.new` with a `try` file. `try` holds how many starts it has left, "2" to begin with. The loader counts it down before starting `kernel.new`, and goes back to `kernel.bin` at 0. Init makes it official once somebody has been signed in for a minute: `kernel.bin` becomes `kernel.old`, `kernel.new` becomes `kernel.bin`, `try` goes away. `/usr/lib/thunder/update keep` does that, `update undo` puts `kernel.old` back. `/etc/thunder/boot` runs before anything else at every start. If it exits with 3 it moved files around, and init starts over from the new ones. While an update is going on, `/var/lib/thunder/previous/init` is there: the kernel runs that one when it had to come back.
