#pragma once
void say(const char *fmt, ...) __attribute__((format(printf, 1, 2))), say_hex(const char *what, const void *p, int n), again_map(void), usb_turn(void), usb_done(void), hda_tell(void (*say)(const char *fmt, ...));
void nvme_tell(void), sata_tell(void), usbdisk_tell(void), c0_usb_tell(void), c1_usb_tell(void), c2_usb_tell(void), c3_usb_tell(void);
