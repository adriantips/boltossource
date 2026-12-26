# ThunderOS

A desktop operating system on boltkernel for x86-64 PCs. Try it from a USB
stick, install it next to Windows or on its own, or let it live on the stick.
It runs the programs people already use: Debian's Firefox, Mojang's Minecraft
and WineHQ's Wine work as they were shipped, because the kernel in
`thunder/kernel` answers the system calls they were built for. That kernel is
our own. There's no Linux in it, and no virtual machine or emulator underneath.
The programs and the libraries they need do come from Debian.

The boot chain and most drivers come from boltkernel. New here: a multi-core
scheduler, virtual memory with demand paging, processes, threads, signals,
the whole network stack, Wi-Fi, a WireGuard tunnel, epoll, futexes, a disk
format with a journal, FAT, /proc and /sys, graphics drivers, ALSA sound, and
the namespaces and seccomp that app sandboxes are built from. All of it is
about 1 MB.

## Get started

There are two images. Write one to a whole stick with balenaEtcher, or Rufus
in DD mode, or `dd`. Copying the file onto the stick won't boot. Both start on
BIOS and UEFI machines, with Secure Boot off.

| Image | What it's for |
| --- | --- |
| `thunderos.iso` | Trying and installing. Everything runs from the stick and is gone after a restart, until you pick "Install ThunderOS" |
| `thunderos-usb.iso` | Living on the stick. Files, settings and programs stay on it, and it goes from PC to PC |

The installer takes a whole disk, or the free space next to Windows. For that,
make 12 GB or more free in Windows first (Disk Management, Shrink Volume). It
only uses space that belongs to nobody, and then the PC asks at every start
which one you want. This needs a PC that starts with UEFI, which is nearly
all of them since 2012.

The first start asks for your language, keyboard, Wi-Fi and look, and which
extra programs you'd like. You can skip all of it. The desktop speaks
English, German, Spanish, French, Italian, Dutch, Polish, Brazilian
Portuguese, Japanese, Korean and Simplified Chinese.

Press a key as soon as the bolt shows for more ways to start: safe mode, a
text console, and Rescue. Rescue checks the disk, goes back to the version
before, resets the desktop's settings or makes a new password.

## What comes with it

Firefox, Files, Apps, Settings, Terminal, a text editor, pictures, video, PDF,
Calculator (and unit converter), Clock (world clock, alarms, timer,
stopwatch), Calendar and Monitor. That's all.

Notes, To-do, Weather, Music, Paint, Recorder, Money and Games are in the
image as well, but only show up once you tick them at the first start or in
Apps. They need no internet, and are 40 to 60 KB each.

What you make is kept in plain files: notes are text files in your Documents
folder under `Notes`, the to-do list is `To-do.txt`, and Money is `Money.csv`.
Weather asks which town you want and gets the forecast from open-meteo.com.
It doesn't look up where you are.

## What runs

| Program | How |
| --- | --- |
| Firefox | Debian's build, as it is |
| Minecraft Java Edition | Mojang's launcher, from Apps. Modrinth and Prism are there too. You sign in with your own account |
| VS Code, Discord, Telegram and other big names | from Apps, or `thunder install vscode` |
| Half-Life, Counter-Strike 1.6 | the free Xash3D engine, from Apps, with the files from your own copy. No Valve files are included |
| Roblox | Sober, from Apps. It isn't made by Roblox, who may act against accounts that use it. See below |
| Roblox Studio | Vinegar, from Apps. It gets Studio from Roblox and runs it in its own Wine |
| Claude Code | `thunder install claude-code`, then `claude` in a terminal |
| Tor Browser | from Apps, checked against the Tor Project's signature |
| Flatpaks | from Flathub, as they are |
| Windows programs | open an .exe or .msi, and it offers to get Wine 11 (nearly 500 MB). 64-bit and 32-bit |
| Everything else | anything 64-bit from Debian 13, with `apt` |

## Getting more

Open Apps from the panel, or use the `thunder` command:

```bash
thunder search photo editor
thunder install discord modrinth
thunder remove discord
thunder update
```

The catalogue has 113 programs, picked because people use them. Search also
finds everything else in Debian. Each entry says where it comes from:

| From | What's checked |
| --- | --- |
| Debian | Debian's signatures |
| The maker's own repository (VS Code, Chrome, Spotify, Signal) | the maker's signature. It can only supply its own programs |
| WineHQ | the exact files, by checksum |
| A download from the maker (Discord, Modrinth, Telegram) | a safe connection to the maker's site |
| A release on GitHub (Prism, Anki, Obsidian) | a safe connection, and GitHub's checksum when there is one |

Programs that aren't open source say so before you install them. Installing
from the catalogue doesn't ask for a password. It can't remove what the
desktop needs, and it won't bring in systemd or another kernel. The catalogue
is `/usr/share/thunder/apps.ini`, and the format is explained at the top.

A program you downloaded yourself, as a `.deb` or an AppImage, opens with a
double click. The window says who made it and that nobody here has checked it,
and Apps can remove it again. `apt` works as well. Run `sudo apt update` once
before using it by hand. Both `apt` and a `.deb` ask for your password,
because a package can do anything to the system.

Printer support, and typing Chinese, Japanese or Korean, come from Apps too.
Printers on the network that speak IPP (most of the last ten years) work, the
ones on a USB cable don't yet. Pictures and PDFs print with a right click in
Files.

## Updates

Settings, Updates looks once a day and says when there's something new.
Nothing installs by itself. An update of ThunderOS is signed, takes one click
and a restart, and leaves your files, programs and own changes alone. The
version before stays on the disk. If the new one doesn't get as far as the
desktop, the old one comes back by itself, and there's a button to go back if
you just don't like it.

An installed ThunderOS can also be updated from a stick: put
`thunder/tools/stick-update.sh` on it as `update`, next to a folder `update-files`
with what `thunder/root/release.sh` made, and run
`sudo bash /media/STICK/update`. Files, programs and settings stay.

The USB edition gets its updates by writing the newer image over the stick.
What's yours stays.

## Your data

- The disk has a journal, so losing power doesn't break it. The last few
  seconds of writing can still be lost.
- When memory runs out, what nobody uses gets squeezed first. Only then does
  the biggest program have to close, and a notification says which.
- Sign-ins that programs save are encrypted with your password, and open when
  you sign in. An account that signs in without a password can't have that.
- The screen locks itself after a while. That and the time are in Settings.

## Claude

Claude Code and Claude Desktop are told what they're running on. The guide is
`/etc/claude-code/CLAUDE.md`: how to install things here, what's missing, how to
take a screenshot. Claude Code loads it at the start of every session, and a
user's own settings can't leave it out. Only an administrator can change it.

## VPN

Settings, Network, "Add a WireGuard file". The tunnel is in the kernel, so
there's nothing to install. For Proton VPN, get a WireGuard file from your
Proton account. Proton's own program can't run here: it needs NetworkManager,
systemd and a module for a kernel that isn't ours.

With the kill switch on, nothing but the tunnel leaves the machine, from
before you sign in until you turn it off. IPv6 can't leak, because there
isn't any.

## Opsec

Settings, Opsec has three levels:

| Level | What changes |
| --- | --- |
| Standard | nothing. ThunderOS has no tracking of its own |
| Private | the names of about 270 trackers and telemetry services stop existing, for every program. Browsers get stricter settings, and command line tools are told not to report back |
| Hidden | the same, and every connection goes through I2P |

At Hidden the kernel hands every connection to `thunder-veil`, which passes it
to an I2P router by name. The router is the only thing allowed out. Name
lookups don't leave the machine, apart from the router looking for its first
neighbours. If I2P isn't up yet, nothing gets through.

Good to know:

- It's slow, about 20 KB/s when we tried, and the first few minutes nothing
  may load at all.
- Only web traffic (ports 80 and 443) has a way out of I2P. No calls, games,
  SSH or local network. Sites inside I2P work on any port.
- The way out is `exit.stormycloud.i2p`, the one the I2P project ships with.
  Whoever runs it sees which sites are visited, but not by whom.
- Signing in somewhere still tells them who you are.
- Your provider can see that you use I2P.
- For staying anonymous on websites, Tor Browser is the better tool. It makes
  everybody look the same, and this doesn't. Use it at Private, not at Hidden.

The tracker list is `/usr/share/thunder/trackers.txt`, and your own additions
go in `/etc/thunder/trackers.txt`.

## What doesn't

- **3D on the graphics card** is drawn by the CPU, except maybe on NVIDIA's
  GTX 16 and RTX cards. There's a driver for those, and Settings, Display tries
  it when you ask. So far it has only met a pretend card in an emulator, so
  don't count on it yet. If it leaves the screen dark, the next start is like
  before.
- **Other cards.** There are drivers of our own for showing a picture without
  tearing on virtio, VMware, Bochs and Intel graphics, though the Intel one has
  never met a real chip. AMD and older NVIDIA cards use the picture the
  firmware set up, so a new resolution takes a restart there.
- **A second monitor on those cards** works only if the firmware lights it
  too. Up to four screens work otherwise, side by side, and Settings, Display
  says which one has the panel. If a monitor doesn't say what size it is, it
  gets 1920x1080.
- **Some Wi-Fi cards.** Most of Intel's have a driver, some of Atheros' and one
  of Realtek's, [listed below](#wi-fi-cards). Broadcom, MediaTek and the rest
  don't, so bring a cable, a USB adapter, or a phone with USB tethering.
  Settings, Network shows which card you have, and `thunder hardware` lists
  everything else.
- **WPA3 and company networks.** Open and WPA2 ones work.
- **Playing Roblox** is unproven. Sober installs and starts Roblox, and then
  asks for a real graphics card, which an emulator hasn't got.
- **32-bit programs**, apart from Windows ones. That includes the Steam
  client.
- **Sound** other than Intel HDA, so no USB headsets or HDMI audio. Every analog
  socket plays at once: plugging in headphones doesn't silence the speakers.
- IPv6, Bluetooth, sleep, and printers on a USB cable.
- **Laptops** start, but nothing was made for them: no battery, touchpad
  gestures or brightness.
- **Docker and Snap.** Flatpak works.
- exFAT sticks are read-only, and NTFS doesn't open at all. FAT32 and ext2 can
  be read and written.
- **Encrypted disks.** Only saved sign-ins are encrypted. Whoever finds your
  stick or takes your disk can read the rest.
- No systemd, so Debian packages that need it to run a service won't. A small
  package called `thunderos-base` stands in for it, so others can be
  installed.
- Disks behind Intel's RST or VMD aren't found. If yours is missing from the
  installer, look for AHCI or NVMe mode in the firmware settings.
- **A few apps ignore the dark theme**, because they bring their own copy of Qt.
  Prism Launcher is one. It has a dark theme of its own to pick.
- USB on PCs without USB 3 (roughly before 2012).

## Network cards

| Maker | Which |
| --- | --- |
| Intel | PRO/100, PRO/1000, 82540 to 82583, ICH8 to ICH10, I210, I211, I217 to I219, I225, I226, I350 |
| Realtek | RTL8139, RTL8169, RTL8101 to RTL8168, RTL8125, RTL8126 |
| Killer | E2200 to E2600, E3000, E5000 |
| Atheros, Qualcomm | AR8131, AR8132, AR8151, AR8152, AR816x, QCA817x |
| Broadcom | BCM4401, BCM5705 to BCM5906, BCM57760 to BCM57795 |
| Marvell | Yukon and Yukon 2: 88E8001 to 88E8075 |
| Older | VIA Rhine and Velocity, 3Com 3c900 and 3c905, SiS 900, National DP83815, IC Plus IP100A, AMD PCnet, NE2000, DEC Tulip and its copies |
| USB | anything that speaks CDC (ECM, NCM or EEM) or RNDIS, which is most adapters, docks and Android phones. Also ASIX AX88772 and AX88179, Microchip LAN95xx, and Davicom DM9601 |

What that's worth depends on how it was tested:

- **Against somebody else's idea of the chip:** PRO/100, PRO/1000, 82574, 82576,
  RTL8139, PCnet, NE2000, Tulip, CDC-ECM and RNDIS run on QEMU's own models.
- **Against our own idea of it:** the others run on pretend cards from
  `thunder/test/pretend/`. That finds slips, not misunderstandings, so expect a few to
  need fixing on the real thing.
- **Against nothing at all:** Intel's ICH, 82577 to I219, I225 and I226. Nobody
  has made a model of those.

If yours doesn't work, Settings, About, Check this PC writes down what its driver
saw.

Not there: iPhone tethering, NVIDIA nForce, JMicron, Aquantia, SiS 190, the older
Attansic chips, and VMware's vmxnet3 (pick E1000 there).

## Wi-Fi cards

| Maker | Which |
| --- | --- |
| Intel | Wireless-AC 3165, 3168, 7260, 8260, 8265, 9260 and 9560, Wi-Fi 6 AX200 and AX201, Wi-Fi 6E AX211 |
| Atheros | AR9380, AR9462, AR9485, AR9565, AR9580 |
| Realtek | RTL8821CE, and USB sticks with an RTL8811CU or RTL8821CU |

Only the RTL8821CE has met a real card. The others run on pretend ones, which
finds slips, not misunderstandings, so expect a few to need fixing. The AR9565
is the shakiest: its driver doesn't take turns on the antenna with Bluetooth. If
yours doesn't work, Settings, About, Check this PC writes down how far it got.

- **A few Intel cards are known but have no firmware here:** AX210, AX411, the
  first Wireless-AC 7265, 3160, and some AX201 and 9560 in newer laptops. The
  log says which file is missing. Put it in `/usr/lib/firmware` and restart.
- **A stick takes over when the built-in card can't start**, and rests when it
  can. It can be plugged in and pulled out whenever you like. Some sticks pretend
  to be a CD with a Windows driver on it first. That one gets ejected for you.
- Two antennas and 80 MHz are the most any of them uses, so a Wi-Fi 6 card is
  fast but not as fast as it could be.

Nearly all testing so far has been in QEMU. The first real PC, a desktop with an
ASUS TUF B360 board, starts it and has already found bugs QEMU never would.

## Build it

On a Mac, with the toolchain in `build/.tools`:

```bash
thunder/build.sh              # kernel and loaders
thunder/nv/build.sh           # the NVIDIA driver, made for exactly that kernel
thunder/root/dev.sh           # once: a ThunderOS disk with a compiler
thunder/root/build.sh         # the desktop and its programs, built on ThunderOS
thunder/mkiso.sh              # both images, in build/thunder
thunder/test.sh               # everything that can be checked without a PC
thunder/tools/live.py up      # try it in QEMU
```

QEMU 11.1.2 needs `thunder/tools/qemu-rewritten-code.patch`. Without it, a core can run
half-rewritten code when another core is swapping it out, and browsers and
Claude crash now and then. `thunder/tools/jumpstress.c` shows it within seconds.

Real mice and keyboards are less polite than the ones QEMU pretends to have.
`test/qemu-awkward-usb.patch` adds some that ignore what they're told, and
`test/t_hid.py` feeds the reader (`kernel/hidparse.c`, shared with BoltOS)
descriptions of real ones, whole and damaged.

`thunder/nv/build.sh` runs after `thunder/build.sh` and makes the NVIDIA driver. It needs the
source of NVIDIA's open kernel modules, version 550.163.01, in `build/nv/src`.
Only the part that knows the cards is used, `thunder/nv/*.c` is what connects it to our
kernel. `thunder/shell/present` is a Vulkan layer that brings the card's frames into a
window. NVIDIA's firmware and 3D libraries aren't open and aren't in the image:
a PC with such a card gets them from Debian when somebody asks for it.
With `NVFAKE=1` it builds a driver with a pretend card and two monitors.

ThunderOS builds itself: `thunder/root/build.sh` starts it with the new image as a
second disk, and it compiles the desktop and puts everything in place. What
still can't be made that way is the very first Debian base and the Half-Life
engine, which came out of a Debian VM (`tools/vm.sh`, `root/mkbase.sh`,
`root/mkroot.sh` and `games/`, all in `thunder/`). With a `root.img` in `build/thunder` you don't
need it.

`thunder/root/release.sh` packs and signs an update. `thunder/root/publish.sh go`
puts it on boltos.dev together with both images. The kernel and the desktop talk
through small text files, and `thunder/TALK.md` says what's in them.

| Folder | What's there |
| --- | --- |
| `thunder/boot/` | BIOS and UEFI loaders |
| `thunder/kernel/` | the kernel |
| `thunder/nv/` | the NVIDIA driver, around NVIDIA's own open core |
| `thunder/drivers/` | network cards. `ids.py` picks their chips out of pci.ids and usb.ids |
| `thunder/user/` | init, Rescue, and the daemon behind Opsec |
| `thunder/shell/` | panel, menu, Settings, installer, sign-in and lock screens, Apps, and the everyday programs |
| `thunder/root/` | what gets added to Debian's packages, the package manager, updates, and the translations in `lang/` |
| `thunder/games/` | the Half-Life engine's build |
| `thunder/tools/` | QEMU, tests, image packing. `lz4/` is Yann Collet's LZ4, for squeezing the live image |
| `kernel/`, `mm/`, `drivers/`, `net/`, `libc/`, `include/` | boltkernel's older drivers and headers, shared with [BoltOS](https://github.com/adriantips/boltossource) |

The programs and libraries in the image come from Debian, under their own licences.
The core of the NVIDIA driver is NVIDIA's, under MIT, and its notices are in
`thunder/root/files/usr/share/doc/nvidia-open/copyright`.
Their source is at https://sources.debian.org. Two Wi-Fi drivers load a table of radio
settings that Realtek and Atheros worked out, and their notices are in
`thunder/root/files/usr/share/doc/wifi-cards/copyright`.

Wi-Fi firmware belongs to Realtek and Intel and isn't in this repository. It comes from
the linux-firmware collection and goes next to the licences in
`thunder/root/files/usr/lib/firmware/`: `rtw88/rtw8821c_fw.bin`, and the `iwlwifi` files
that `thunder/kernel/iwl.c` asks for. Without them everything works except those cards.
