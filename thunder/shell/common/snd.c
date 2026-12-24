// PulseAudio through its own little command, asked in the background so no window ever waits for it.
#include "../th.h"

static void drop(gpointer p) { struct snd *s = p; g_free(s->id); g_free(s->name); g_free(s); }
struct ask { void (*f)(GPtrArray *, gpointer); gpointer d; };
static void heard(int ok, char *t, gpointer d) {
    struct ask *a = d; GPtrArray *r = g_ptr_array_new_with_free_func(drop); char **l = g_strsplit(ok ? t : "", "\n", -1), *def = NULL; struct snd *s = NULL;
    for (int i = 0; l[i]; i++) {
        char *x = l[i]; if (g_str_has_prefix(x, "default ")) { def = x + 8; continue; } if (g_str_has_prefix(x, "Sink #") || g_str_has_prefix(x, "Source #")) { g_ptr_array_add(r, s = g_new0(struct snd, 1)); continue; } if (!s) continue; g_strstrip(x);
        if (g_str_has_prefix(x, "Name: ") && !s->id) s->id = g_strdup(x + 6); else if (g_str_has_prefix(x, "Description: ") && !s->name) s->name = g_strdup(x + 13); else if (g_str_has_prefix(x, "Mute: ")) s->mute = x[6] == 'y'; else if (g_str_has_prefix(x, "Volume: ")) { char *p = strchr(x, '%'); while (p && p > x && g_ascii_isdigit(p[-1])) p--; if (p) s->vol = atoi(p); }
    }
    // What's being played can be listened to as well, but nobody calls that a microphone. And an empty seat isn't an output
    for (guint i = r->len; i--;) { s = r->pdata[i]; if (!s->id || g_str_has_suffix(s->id, ".monitor") || strstr(s->id, "null")) { g_ptr_array_remove_index(r, i); continue; } s->now = def && !strcmp(def, s->id); if (!s->name) s->name = g_strdup(s->id); else { char *n = g_strdup(_(s->name)); g_free(s->name); s->name = n; } }
    a->f(r, a->d); g_ptr_array_unref(r); g_strfreev(l); g_free(a); (void)N_("Speakers"); (void)N_("Headphones"); (void)N_("Microphone");
}
void th_snds(int in, void (*f)(GPtrArray *, gpointer), gpointer d) { struct ask *a = g_new(struct ask, 1); a->f = f; a->d = d; th_do(NULL, heard, a, "/bin/sh", "-c", in ? "export LC_ALL=C.UTF-8; echo \"default $(pactl get-default-source)\"; exec pactl list sources" : "export LC_ALL=C.UTF-8; echo \"default $(pactl get-default-sink)\"; exec pactl list sinks", NULL); }
static const char *who(int in) { return in ? "@DEFAULT_SOURCE@" : "@DEFAULT_SINK@"; }
// Dragging a slider asks for fifty volumes a second. One at a time, and always the newest
static int want[2] = { -1, -1 }, busy[2];
static void set(int in) { char v[16]; g_snprintf(v, 16, "%d%%", want[in]); want[in] = -1; busy[in] = 1; extern void th_snd_next(int, char *, gpointer); th_do(NULL, th_snd_next, GINT_TO_POINTER(in), "pactl", in ? "set-source-volume" : "set-sink-volume", who(in), v, NULL); }
void th_snd_next(int ok, char *o, gpointer d) { (void)ok; (void)o; int in = GPOINTER_TO_INT(d); busy[in] = 0; if (want[in] >= 0) set(in); }
void th_snd_vol(int in, int v) { want[in] = CLAMP(v, 0, 150); if (!busy[in]) set(in); }
void th_snd_mute(int in, int on) { th_do(NULL, NULL, NULL, "pactl", in ? "set-source-mute" : "set-sink-mute", who(in), on ? "1" : "0", NULL); }
// Whatever plays right now moves along
void th_snd_use(int in, const char *id) { th_do(NULL, NULL, NULL, "/bin/sh", "-c", in ? "pactl set-default-source \"$1\"; for i in $(pactl list short source-outputs | cut -f1); do pactl move-source-output $i \"$1\"; done" : "pactl set-default-sink \"$1\"; for i in $(pactl list short sink-inputs | cut -f1); do pactl move-sink-input $i \"$1\"; done", "sh", id, NULL); }

struct ear { void (*f)(gpointer); gpointer d; guint t; };
static gboolean tell(gpointer d) { struct ear *e = d; e->t = 0; e->f(e->d); return FALSE; }
static void listen(struct ear *e);
static gboolean retry(gpointer d) { listen(d); return FALSE; }
static void line(GObject *s, GAsyncResult *r, gpointer d) {
    struct ear *e = d; char *t = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(s), r, NULL, NULL); if (!t) { g_object_unref(s); g_timeout_add_seconds(3, retry, e); return; }
    if ((strstr(t, "sink #") || strstr(t, "source #") || strstr(t, "server")) && !e->t) e->t = g_timeout_add(60, tell, e);
    g_free(t); g_data_input_stream_read_line_async(G_DATA_INPUT_STREAM(s), 0, NULL, line, e);
}
static void listen(struct ear *e) {
    GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE); g_subprocess_launcher_setenv(l, "LC_ALL", "C", TRUE); g_subprocess_launcher_set_child_setup(l, th_child, NULL, NULL); GSubprocess *p = g_subprocess_launcher_spawn(l, NULL, "pactl", "subscribe", NULL); g_object_unref(l); if (!p) return;
    g_data_input_stream_read_line_async(g_data_input_stream_new(g_subprocess_get_stdout_pipe(p)), 0, NULL, line, e); e->f(e->d); g_object_unref(p);
}
void th_snd_watch(void (*f)(gpointer), gpointer d) { struct ear *e = g_new0(struct ear, 1); e->f = f; e->d = d; listen(e); }
