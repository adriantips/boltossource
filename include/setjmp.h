#pragma once
typedef unsigned long __jmp_buf[8];
typedef struct { __jmp_buf __jb; } jmp_buf[1];
typedef jmp_buf sigjmp_buf;

int  setjmp(jmp_buf env);
void longjmp(jmp_buf env, int val) __attribute__((noreturn));
#define setjmp(env) setjmp(env)
#define sigsetjmp(env, savemask) setjmp(env)
#define siglongjmp(env, val)     longjmp(env, val)
int  _setjmp(jmp_buf env);
void _longjmp(jmp_buf env, int val) __attribute__((noreturn));
