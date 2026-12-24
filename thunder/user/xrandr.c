// xrandr, the short one. Old games run it to hear what sizes the screen can do, and trip over their own feet when nobody answers.
// Debian's comes with a whole C preprocessor in its luggage. If somebody installs it anyway, theirs is found first.
#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Display *d; static Window w; static XRRScreenResources *r; static int oops;
static int no(Display *x, XErrorEvent *e) { (void)x; oops = e->error_code; return 0; }
static XRRModeInfo *mode(RRMode id) { for (int i = 0; i < r->nmode; i++) if (r->modes[i].id == id) return &r->modes[i]; return NULL; }
static double rate(XRRModeInfo *m) { double v = m->vTotal; if (m->modeFlags & RR_DoubleScan) v *= 2; if (m->modeFlags & RR_Interlace) v /= 2; return m->hTotal && v > 0 ? (double)m->dotClock / (m->hTotal * v) : 0; }

static void show(void) {
    int a, b, c, e; XRRGetScreenSizeRange(d, w, &a, &b, &c, &e); int s = DefaultScreen(d);
    printf("Screen %d: minimum %d x %d, current %d x %d, maximum %d x %d\n", s, a, b, DisplayWidth(d, s), DisplayHeight(d, s), c, e);
    RROutput main = XRRGetOutputPrimary(d, w);
    for (int i = 0; i < r->noutput; i++) {
        XRROutputInfo *o = XRRGetOutputInfo(d, r, r->outputs[i]); if (!o) continue;
        XRRCrtcInfo *k = o->crtc ? XRRGetCrtcInfo(d, r, o->crtc) : NULL; int on = k && k->mode;
        printf("%s %s", o->name, o->connection == RR_Connected ? "connected" : o->connection == RR_Disconnected ? "disconnected" : "unknown connection");
        if (r->outputs[i] == main) printf(" primary");
        if (on) printf(" %dx%d+%d+%d", k->width, k->height, k->x, k->y);
        printf(" (normal left inverted right x axis y axis)"); if (on) printf(" %lumm x %lumm", o->mm_width, o->mm_height); printf("\n");
        // One line for each size, and every speed it comes in
        for (int j = 0; j < o->nmode; j++) {
            XRRModeInfo *m = mode(o->modes[j]), *q; int been = 0; if (!m) continue;
            for (int l = 0; l < j; l++) if ((q = mode(o->modes[l])) && !strcmp(q->name, m->name)) been = 1;
            if (been) continue;
            printf("   %-12s", m->name);
            for (int l = j; l < o->nmode; l++) if ((q = mode(o->modes[l])) && !strcmp(q->name, m->name)) printf(" %6.2f%c%c", rate(q), on && q->id == k->mode ? '*' : ' ', l < o->npreferred ? '+' : ' ');
            printf("\n");
        }
        if (k) XRRFreeCrtcInfo(k); XRRFreeOutputInfo(o);
    }
}
static void monitors(void) {
    int n = 0; XRRMonitorInfo *m = XRRGetMonitors(d, w, True, &n); printf("Monitors: %d\n", n);
    for (int i = 0; i < n; i++) { char *a = XGetAtomName(d, m[i].name); printf(" %d: %s%s%s %d/%dx%d/%d+%d+%d  %s\n", i, m[i].automatic ? "+" : "", m[i].primary ? "*" : "", a, m[i].width, m[i].mwidth, m[i].height, m[i].mheight, m[i].x, m[i].y, a); XFree(a); }
}

struct want { const char *out, *mode; double rate; int x, y, off, primary, best; };
static int set(struct want *u) {
    for (int i = 0; i < r->noutput; i++) {
        XRROutputInfo *o = XRRGetOutputInfo(d, r, r->outputs[i]); if (!o || strcmp(o->name, u->out)) continue;
        if (u->primary) XRRSetOutputPrimary(d, w, r->outputs[i]);
        if (!u->mode && !u->off && !u->best && u->x < 0) return 0;
        RRCrtc c = o->crtc ? o->crtc : o->ncrtc ? o->crtcs[0] : 0; XRRCrtcInfo *k = c ? XRRGetCrtcInfo(d, r, c) : NULL; if (!k) return fprintf(stderr, "xrandr: cannot find crtc for output %s\n", u->out), 1;
        if (u->off) { XRRSetCrtcConfig(d, r, c, CurrentTime, 0, 0, None, RR_Rotate_0, NULL, 0); return 0; }
        XRRModeInfo *m = u->mode || u->best ? NULL : mode(k->mode);
        for (int j = 0; j < o->nmode; j++) {
            XRRModeInfo *q = mode(o->modes[j]); if (!q || (u->mode && strcmp(q->name, u->mode) && strtoul(u->mode, NULL, 0) != q->id)) continue;
            if (!m || (u->rate > 0 && fabs(rate(q) - u->rate) < fabs(rate(m) - u->rate))) m = q;
        }
        if (!m) return fprintf(stderr, "xrandr: cannot find mode %s\n", u->mode ? u->mode : ""), 1;
        int x = u->x < 0 ? k->x : u->x, y = u->x < 0 ? k->y : u->y, W = x + (int)m->width, H = y + (int)m->height, s = DefaultScreen(d);
        for (int j = 0; j < r->ncrtc; j++) if (r->crtcs[j] != c) { XRRCrtcInfo *z = XRRGetCrtcInfo(d, r, r->crtcs[j]); if (z && z->mode) { W = fmax(W, z->x + (int)z->width); H = fmax(H, z->y + (int)z->height); } }
        int more = W > DisplayWidth(d, s) || H > DisplayHeight(d, s);      // room first if it grows, afterwards if it shrinks
        if (more) XRRSetScreenSize(d, w, fmax(W, DisplayWidth(d, s)), fmax(H, DisplayHeight(d, s)), W * 254 / 960, H * 254 / 960);
        if (XRRSetCrtcConfig(d, r, c, CurrentTime, x, y, m->id, k->rotation, &r->outputs[i], 1)) return fprintf(stderr, "xrandr: Configure crtc %d failed\n", i), 1;
        if (!more && (W != DisplayWidth(d, s) || H != DisplayHeight(d, s))) XRRSetScreenSize(d, w, W, H, W * 254 / 960, H * 254 / 960);
        return 0;
    }
    fprintf(stderr, "warning: output %s not found; ignoring\n", u->out); return 0;
}

int main(int n, char **v) {
    struct want u[16] = { 0 }; int k = -1, query = n < 2, list = 0; const char *name = NULL;
    for (int i = 1; i < n; i++) {
        const char *a = v[i], *b = i + 1 < n ? v[i + 1] : NULL; if (!strncmp(a, "--", 2)) a++;
#define IS(s) !strcmp(a, "-" s)
#define ARG(s) (IS(s) && b && ++i)
        if (IS("q") || IS("query") || IS("current") || IS("verbose") || IS("prop") || IS("properties")) query = 1;
        else if (IS("listmonitors") || IS("listactivemonitors")) list = 1;
        else if (IS("v") || IS("version")) { printf("xrandr program version       1.5.3\n"); query |= n < 3; }
        else if (ARG("d") || ARG("display")) name = b;
        else if (ARG("output")) { if (k < 15) k++; u[k] = (struct want){ .out = b, .x = -1 }; }
        else if (ARG("screen") || ARG("fb") || ARG("dpi") || ARG("rotate") || ARG("reflect") || ARG("scale") || ARG("gamma") || ARG("brightness") || ARG("left-of") || ARG("right-of") || ARG("above") || ARG("below") || ARG("same-as")) ;
        else if (k < 0) continue;
        else if (ARG("mode")) u[k].mode = b;
        else if (ARG("rate") || ARG("r") || ARG("refresh")) u[k].rate = atof(b);
        else if (ARG("pos")) { if (sscanf(b, "%dx%d", &u[k].x, &u[k].y) != 2) u[k].x = -1; }
        else if (IS("auto") || IS("preferred")) u[k].best = 1;
        else if (IS("off")) u[k].off = 1;
        else if (IS("primary")) u[k].primary = 1;
    }
    if (!(d = XOpenDisplay(name))) { fprintf(stderr, "Can't open display %s\n", name ? name : getenv("DISPLAY") ? getenv("DISPLAY") : ""); return 1; }
    XSetErrorHandler(no); w = DefaultRootWindow(d); if (!(r = XRRGetScreenResourcesCurrent(d, w))) return 1;
    int bad = 0; for (int i = 0; i <= k; i++) bad |= set(&u[i]);
    if (list) monitors(); else if (query) show();
    XSync(d, False); XCloseDisplay(d); return bad || oops;
}
