#pragma once
#include <stdint.h>

static inline uint32_t mmio_read32(volatile void *base, uint32_t off) {
    uint32_t v = *(volatile uint32_t *)((volatile uint8_t *)base + off);
    __asm__ volatile("" ::: "memory");
    return v;
}
static inline void mmio_write32(volatile void *base, uint32_t off, uint32_t v) {
    *(volatile uint32_t *)((volatile uint8_t *)base + off) = v;
    __asm__ volatile("" ::: "memory");
}
static inline uint16_t mmio_read16(volatile void *base, uint32_t off) {
    uint16_t v = *(volatile uint16_t *)((volatile uint8_t *)base + off);
    __asm__ volatile("" ::: "memory");
    return v;
}
static inline void mmio_write16(volatile void *base, uint32_t off, uint16_t v) {
    *(volatile uint16_t *)((volatile uint8_t *)base + off) = v;
    __asm__ volatile("" ::: "memory");
}
static inline uint8_t mmio_read8(volatile void *base, uint32_t off) {
    uint8_t v = *(volatile uint8_t *)((volatile uint8_t *)base + off);
    __asm__ volatile("" ::: "memory");
    return v;
}
static inline void mmio_write8(volatile void *base, uint32_t off, uint8_t v) {
    *(volatile uint8_t *)((volatile uint8_t *)base + off) = v;
    __asm__ volatile("" ::: "memory");
}
