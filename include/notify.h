#pragma once
#include <stdint.h>

enum { NOTE_INFO = 0, NOTE_SUCCESS, NOTE_WARN, NOTE_ERROR };

#define NOTE_MAX       64
#define NOTE_SRC_MAX   20
#define NOTE_TEXT_MAX  120

typedef struct {
    uint32_t id;
    uint8_t  level;
    uint8_t  read;
    uint8_t  toasted;
    uint8_t  hour, min;
    uint64_t posted;
    char     source[NOTE_SRC_MAX];
    char     text[NOTE_TEXT_MAX];
} notification_t;

uint32_t notify_post(int level, const char *source, const char *text);

uint32_t notify_info(const char *source, const char *text);
uint32_t notify_warn(const char *source, const char *text);
uint32_t notify_error(const char *source, const char *text);
uint32_t notify_success(const char *source, const char *text);

int  notify_count(void);
const notification_t *notify_at(int i);
const notification_t *notify_by_id(uint32_t id);
int  notify_unread(void);
void notify_mark_read(uint32_t id);
void notify_mark_all_read(void);
int  notify_dismiss(uint32_t id);
void notify_clear(void);

void notify_set_hook(void (*fn)(const notification_t *));

const char *notify_level_name(int level);
int         notify_level_from_name(const char *name);
