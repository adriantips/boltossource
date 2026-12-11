#!/usr/bin/env python3
"""Build the microSD card image for BoltOS Mini on an Orange Pi Zero3 or 4 Pro.

    mkcard.py OUT --boot boltboot.bin [--kernel boltos.bin] [--fat-mb 128] [--board zero3|opi4pro]

Layout: MBR at LBA 0, firmware at 8 KiB, FAT32 "BOLTOS" with BOLTOS.BIN on it, from 1 MiB
(Zero3) or 4 MiB (4 Pro, whose U-Boot is past a megabyte).
"""
import argparse, os, struct, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
import mkusb

SECTOR = 512
UBOOT_OFFSET = 8 * 1024
PART_LBA = {"zero3": 2048, "opi4pro": 8192}

README_4PRO = b"""BoltOS Mini for the Orange Pi 4 Pro
===================================

This card boots BoltOS Mini. U-Boot sits in front of this partition (8 KiB
into the card), puts HDMI up and loads BOLTOS.BIN from here.

To try a new kernel, copy it over BOLTOS.BIN on this partition. There's no
USB-C install window on the 4 Pro: its USB-C port can't be a USB device yet.

The screen gets the mode its EDID asks for. If it stays dark, put a line in
SCREEN.TXT here, like the Pi's hdmi_cvt:

    480x800@60 dvi     most 4" HDMI touch screens
    800x480            the size, at 60 Hz
    31.04 480 520 530 610 800 813 816 848     or a modeline (MHz, H, V)

A 3.5" SPI screen (ST7796S or ILI9488, 480 x 320) on the 40-pin header
takes over from HDMI. Wire it to the same pins as on the Zero3:

    VCC 17 (3.3 V)   GND 20   SCK 23   MOSI 19   MISO 21   CS 24
    DC 22   RESET 18   LED 16   touch CS 26 (XPT2046, shares SCK/MOSI/MISO)

It goes on even when MISO isn't wired; it then gets 18-bit pixels, which
both chips take. The panel turns navy as soon as Mini reaches it.

Boot logs land here too: UBOOT.LOG (with the screen's EDID), BOOTLOG.TXT
from Mini, and MINI.LOG, the log Mini had in RAM before its last restart.

See MINI.md in the BoltOS repository.
"""

README = b"""BoltOS Mini for the Orange Pi Zero3
===================================

This card boots BoltOS Mini. U-Boot sits in front of this partition (8 KiB
into the card) and loads BOLTOS.BIN from here.

To put a new kernel on the card without taking it out of the Pi, plug the
Pi's USB-C port into the Mac and run:

    python3 mini/tools/pi.py install build/mini/boltos.bin

See MINI.md in the BoltOS repository.
"""


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("out")
    ap.add_argument("--boot", "--uboot", dest="uboot", required=True,
                    help="the firmware: build/mini/boltboot.bin (or a U-Boot image)")
    ap.add_argument("--kernel")
    ap.add_argument("--fat-mb", type=int, default=128)
    ap.add_argument("--board", choices=sorted(PART_LBA), default="zero3")
    a = ap.parse_args(argv)
    part_lba = PART_LBA[a.board]

    uboot = open(a.uboot, "rb").read()
    if uboot[4:12] != b"eGON.BT0":
        raise SystemExit("%s has no eGON header: not an Allwinner boot image" % a.uboot)
    if UBOOT_OFFSET + len(uboot) > part_lba * SECTOR:
        raise SystemExit("the firmware is %d bytes and runs into the partition at %d MiB"
                         % (len(uboot), part_lba * SECTOR >> 20))

    files = {"README.TXT": README_4PRO if a.board == "opi4pro" else README}
    if a.kernel:
        files["BOLTOS.BIN"] = open(a.kernel, "rb").read()

    fat_sectors = a.fat_mb * 1024 * 1024 // SECTOR
    fat = mkusb.build_esp(fat_sectors, part_lba, "BOLTOS", files, 0x424F4C54)

    mbr = bytearray(SECTOR)
    mbr[440:444] = struct.pack("<I", 0x4D494E49)
    mbr[446:462] = mkusb.part_entry(0x80, mkusb.PART_ESP, part_lba, fat_sectors)
    mbr[510:512] = b"\x55\xAA"

    tmp = a.out + ".tmp"
    with open(tmp, "wb") as f:
        f.write(mbr)
        f.seek(UBOOT_OFFSET)
        f.write(uboot)
        f.seek(part_lba * SECTOR)
        f.write(fat)
    os.replace(tmp, a.out)
    size = os.path.getsize(a.out)
    print("%s: %d MiB (%s %d KiB, FAT32 %d MiB%s)" % (
        a.out, size >> 20, "BoltBoot" if uboot[0x14:0x18] == b"BOLT" else "U-Boot", len(uboot) >> 10, a.fat_mb,
        ", kernel %d KiB" % (len(files["BOLTOS.BIN"]) >> 10) if a.kernel else ", no kernel yet"))


if __name__ == "__main__":
    main(sys.argv[1:])
