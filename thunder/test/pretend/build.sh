#!/bin/bash
# Builds an emulator with the pretend cards in it, next to the normal one: build/.tools/qemu/bin/qemu-pretend
cd "$(dirname "$0")/../../.."; R=$PWD; T=$R/build/.tools; S=$T/qsrc/qemu-11.1.2
cp thunder/test/pretend/usb.c $S/hw/usb/dev-pretend.c; cp thunder/test/pretend/stick.c $S/hw/usb/dev-stick.c; cp thunder/test/pretend/air.h $S/hw/usb/; cp thunder/test/pretend/pci.c $S/hw/net/pretend.c; cp thunder/test/pretend/{more,air,intel,atheros}.h thunder/kernel/iwl.h $S/hw/net/
grep -q dev-pretend $S/hw/usb/meson.build || echo "system_ss.add(when: 'CONFIG_USB_NETWORK', if_true: files('dev-pretend.c'))" >> $S/hw/usb/meson.build
grep -q dev-stick $S/hw/usb/meson.build || echo "system_ss.add(when: 'CONFIG_USB_NETWORK', if_true: files('dev-stick.c'))" >> $S/hw/usb/meson.build
grep -q pretend $S/hw/net/meson.build || echo "system_ss.add(when: 'CONFIG_E1000_PCI', if_true: files('pretend.c'))" >> $S/hw/net/meson.build
grep -q USBNET_RNDIS $S/hw/usb/dev-network.c || python3 - $S/hw/usb/dev-network.c <<'P'
import sys; f = sys.argv[1]; s = open(f).read(); a = "    usb_desc_create_serial(dev);\n    usb_desc_init(dev);\n"; assert s.count(a) == 1
open(f, 'w').write(s.replace(a, "    static USBDesc od; static USBDescDevice odd; if (getenv(\"USBNET_RNDIS\")) { odd = desc_device_net; odd.bNumConfigurations = 1; od = desc_net; od.full = &odd; dev->usb_desc = &od; }      /* like a phone that only knows that */\n" + a))
P
export PATH=$T/env/bin:$PATH; ninja -C $S/build qemu-system-x86_64 > $T/pretend.log 2>&1 || { grep -A6 "error:" $T/pretend.log | head -60; tail -3 $T/pretend.log; exit 1; }
cp $S/build/qemu-system-x86_64 $T/qemu/bin/qemu-pretend.new && mv -f $T/qemu/bin/qemu-pretend.new $T/qemu/bin/qemu-pretend && echo "built qemu-pretend"
