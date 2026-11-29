#pragma once
#include <stdint.h>

struct gpu_mode { uint16_t w, h; };

int          gpu_init(void);
int          gpu_present(void);
const char  *gpu_name(void);
uint16_t     gpu_vendor(void);
uint16_t     gpu_device(void);
uint64_t     gpu_vram_bytes(void);
uint64_t     gpu_fb_phys(void);
int          gpu_accel(void);
uint16_t     gpu_dispi_id(void);

int          gpu_mode_count(void);
const struct gpu_mode *gpu_modes(void);
int          gpu_set_mode(uint32_t w, uint32_t h);
