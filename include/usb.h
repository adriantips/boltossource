#pragma once
#include <stdint.h>

// USB for class drivers: open pipes, submit transfers, reap them later. drivers/xhci.c does the rest.

#define USB_ANY    0xFFFF
#define USB_ANY8   0xFF

#define USB_EIO    (-1)       // the transfer failed; usb_pipe_reset() before trusting the pipe again
#define USB_EAGAIN (-2)       // nothing has finished yet

struct usbdev;                // a device on the bus
struct usb_pipe;              // one bulk or interrupt endpoint, ready for async use

struct usb_id {
    uint16_t vendor, product;     // USB_ANY matches anything
    uint8_t  cls, sub, proto;     // interface class triple, USB_ANY8 matches anything
    uint8_t  data;                // the driver's own tag: which chip, which flavour
};

// What a driver is shown at probe time. cfg is only valid until probe returns.
struct usb_iface {
    struct usbdev *dev;
    uint16_t vendor, product, bcd;
    uint8_t  num, cls, sub, proto;
    uint8_t  nifaces, config;     // interfaces in this configuration, and its bConfigurationValue
    const uint8_t *cfg;
    uint16_t cfglen, at;          // the whole configuration descriptor, and this interface's offset
};

struct usb_driver {
    const char *name;
    const struct usb_id *ids;
    int nids;
    int (*probe)(const struct usb_iface *f, const struct usb_id *id);   // 0 = taken
};

struct usb_ep {
    uint8_t  addr;                // bit 7 set = IN
    uint8_t  type;                // 2 bulk, 3 interrupt
    uint8_t  interval, burst;
    uint16_t mps;
    // the driver fills these in before usb_open():
    uint8_t  depth;               // transfers in flight at once, 1..16
    uint32_t bufsz;               // bytes per transfer, up to 64 KB
    struct usb_pipe *pipe;        // usb_open() puts the pipe here
};

// Descriptors.
const uint8_t *usb_find_iface(const struct usb_iface *f, uint8_t num, uint8_t alt);
int  usb_find_eps(const struct usb_iface *f, uint8_t num, uint8_t alt, struct usb_ep *eps, int max);
struct usb_ep *usb_pick_ep(struct usb_ep *eps, int n, uint8_t type, int in);
int  usb_get_config(struct usbdev *d, uint8_t index, uint8_t *buf, uint16_t cap);
int  usb_string(struct usbdev *d, uint8_t index, char *out, int cap);

// Control requests on endpoint 0. Returns the bytes moved, or -1.
int  usb_control(struct usbdev *d, uint8_t type, uint8_t req, uint16_t value,
                 uint16_t index, void *buf, uint16_t len);
int  usb_set_config(struct usbdev *d, uint8_t value);   // drops every pipe on the device first
int  usb_set_interface(struct usbdev *d, uint8_t num, uint8_t alt);

// Pipes. usb_open() sets up a whole batch of endpoints in one go.
int  usb_open(struct usbdev *d, struct usb_ep *eps, int n);
int  usb_submit(struct usb_pipe *p, const void *data, uint32_t len);   // data 0 = already in usb_txbuf()
uint8_t *usb_txbuf(struct usb_pipe *p);                                 // where the next submit's bytes go
int  usb_reap(struct usb_pipe *p, uint8_t **data);                      // bytes, USB_EAGAIN or USB_EIO
int  usb_inflight(const struct usb_pipe *p);
int  usb_depth(const struct usb_pipe *p);
uint16_t usb_mps(const struct usb_pipe *p);
int  usb_pipe_reset(struct usb_pipe *p);
int  usb_xfer(struct usb_pipe *p, void *buf, uint32_t len, uint32_t timeout_ms);   // submit + wait
void usb_service(void);       // drain the event ring, for anyone polling
int  usb_slot(const struct usbdev *d);
void usb_claim(struct usbdev *d, uint8_t num, const char *driver);

// The class drivers.
extern const struct usb_driver usbstor_driver, usbnet_driver, usbserial_driver;

int         usbstor_count(void);
const char *usbstor_name(int i);

int  usbnet_count(void);
int  usbnet_describe(int i, char *out, int cap);
int  usbnet_switch(const char *name, const char *proto);   // "ecm" or "rndis"

int         usbserial_count(void);
const char *usbserial_name(int i);
int  usbserial_find(const char *name);
int  usbserial_describe(int i, char *out, int cap);
int  usbserial_write(int i, const void *buf, int len);
int  usbserial_read(int i, void *buf, int cap);
int  usbserial_baud(int i, uint32_t baud);
void usbserial_poll(void);
