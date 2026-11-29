#pragma once
#include <stdint.h>

typedef struct bpy_vm bpy_vm;

int  bpy_run(const char *src);

bpy_vm *bpy_new(void);
void    bpy_free(bpy_vm *vm);

int     bpy_exec(bpy_vm *vm, const char *src, int echo);

void    bpy_set_input(int (*reader)(char *buf, int cap));

const char *bpy_version(void);
