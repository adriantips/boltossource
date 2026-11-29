#pragma once
#include <stdint.h>
#include "gfx.h"

enum { VM_OFF = 0, VM_LOADING, VM_RUNNING, VM_FAILED = -1 };

typedef struct {
    const char *kernel;
    const char *root;
    const char *home;
    uint64_t    home_size;
    int         vcpus;
    int         screen_w, screen_h;
    const char *cmdline;
} vm_config;

int  vm_supported(void);
int  vm_start(const vm_config *c);
void vm_stop(void);
int  vm_state(void);
const char *vm_message(void);
void vm_poll(void);
int  vm_dev(const char *query, char *out, int cap);

enum { FX_NONE, FX_LIST, FX_DOWNLOADING, FX_CHECKING, FX_READY, FX_FAILED };
int  fxget_state(uint64_t *got, uint64_t *total, uint32_t *rate);
void fxget_start(void);
void fxget_cancel(void);
const char *fxget_error(void);
int  fxget_poll(void);

int  vgpu_size(int *w, int *h);
int  vgpu_damage(int *x, int *y, int *w, int *h);
int  vgpu_copy(uint32_t *dst, int stride, int *x, int *y, int *w, int *h);
const uint32_t *vgpu_cursor(int *w, int *h, int *hx, int *hy, uint32_t *gen);
void vinput_key(int key, int ch, int mods);
void vinput_pointer(int x, int y, int buttons, int wheel);
int  vdev_debug(char *out, int cap);

void *vm_ptr(uint64_t ipa, uint64_t len);
void  vm_irq(int spi);
#define VM_SPI_UART    1
#define VM_SPI_RTC     2
#define VM_SPI_VIRTIO  16
#define VM_VIRTIO_BASE 0x0A000000u
#define VM_VIRTIO_SIZE 0x200u
#define VM_VIRTIO_N    8
