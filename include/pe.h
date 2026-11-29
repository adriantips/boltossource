#pragma once
#include <stdint.h>

/* PE32+ loader: load a Windows console .exe, copy its sections, bind its kernel32 imports
 * to our shim, and call the entry point. */
int pe_run(const uint8_t *image, uint32_t size);

/* Build a real Windows PE32+ .exe from BoltOS source by patching the embedded
 * boltrt template (BoltCC/BoltPython baked in). lang: 0=C 1=C++ 2=C# 3=Python.
 * Returns a freshly kmalloc'd image (caller kfree) and sets *out_sz, or 0 on
 * failure. The result runs on Windows 11 and under pe_run(). */
uint8_t *pe_build_exe(int lang, const uint8_t *src, uint32_t len, uint32_t *out_sz);
