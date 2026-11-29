#pragma once
#include <stdint.h>

/* Notifications that stick around after the toast is gone. A fixed ring in .bss, so
 * anything can post from anywhere and it can't fail. */

enum { NOTE_INFO = 0, NOTE_SUCCESS, NOTE_WARN, NOTE_ERROR };

#define NOTE_MAX       64      /* ring capacity; oldest is dropped when full */
#define NOTE_SRC_MAX   20
#define NOTE_TEXT_MAX  120

typedef struct {
    uint32_t id;                    /* monotonic; never 0 for a live entry    */
    uint8_t  level;                 /* NOTE_*                                  */
    uint8_t  read;                  /* seen in the notification centre         */
    uint8_t  toasted;               /* its toast has been shown and expired    */
    uint8_t  hour, min;             /* wall clock when posted                  */
    uint64_t posted;                /* pit tick, for toast expiry              */
    char     source[NOTE_SRC_MAX];  /* the app or subsystem that posted it     */
    char     text[NOTE_TEXT_MAX];
} notification_t;

/* Post one. Returns its id (0 only if text is empty). `source` may be NULL,
 * which is recorded as "System". Safe to call from any context that can
 * kprintf: notifications are mirrored into the kernel log so a headless run
 * and `dmesg` see them too. */
uint32_t notify_post(int level, const char *source, const char *text);

/* Convenience wrappers, so a call site reads as what it is. */
uint32_t notify_info(const char *source, const char *text);
uint32_t notify_warn(const char *source, const char *text);
uint32_t notify_error(const char *source, const char *text);
uint32_t notify_success(const char *source, const char *text);

int  notify_count(void);                    /* how many are stored (<= NOTE_MAX) */
const notification_t *notify_at(int i);     /* i = 0 is the newest; NULL past end */
const notification_t *notify_by_id(uint32_t id);
int  notify_unread(void);
void notify_mark_read(uint32_t id);
void notify_mark_all_read(void);
int  notify_dismiss(uint32_t id);           /* remove one; 1 if it was there      */
void notify_clear(void);                    /* remove all                          */

/* The compositor registers here so a notification posted from a driver or the
 * network stack still lights up the desktop. NULL unregisters. */
void notify_set_hook(void (*fn)(const notification_t *));

/* Level name ("info", "success", "warn", "error") and the reverse. */
const char *notify_level_name(int level);
int         notify_level_from_name(const char *name);   /* -1 if unknown */
