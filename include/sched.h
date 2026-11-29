#pragma once
#include <stdint.h>
#include "interrupts.h"

struct proc;

void sched_init(void);
int  sched_add(void (*entry)(void), const char *name);
int  sched_add_user(uint64_t rip, uint64_t ustack_top, uint64_t cr3,
                    struct proc *p, const char *name);
struct registers *schedule(struct registers *r);

void         sched_exit_current(void);
struct proc *sched_current_proc(void);

int          sched_count(void);
int          sched_current(void);
const char  *sched_name(int i);
uint64_t     sched_switches(void);

uint64_t     demo_thread_beats(int which);

int      sched_kill(int slot);
int      sched_slot_of_pid(int pid);
int      sched_is_user(int slot);

uint64_t sched_ticks(void);
uint64_t sched_thread_ticks(int slot);
uint64_t sched_idle_ticks(int slot);

int      sched_starved(uint64_t limit);
