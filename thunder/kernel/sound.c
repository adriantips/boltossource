// boltkernel's sound driver, plus the whole story of what's inside the chip and which sockets have something in them.
#include "hda.c"

void hda_tell(void (*say)(const char *fmt, ...)) {
    static const char *const kind[16] = { "dac", "adc", "mixer", "selector", "pin", "power", "knob", "beep", "8", "9", "10", "11", "12", "13", "14", "maker's own" }, *const use[16] = { "line out", "speaker", "headphones", "cd", "spdif out", "digital out", "modem", "handset", "line in", "aux", "mic", "telephone", "spdif in", "digital in", "?", "other" }, *const spot[16] = { "?", "back", "front", "left", "right", "top", "bottom", "special", "drive bay", "riser", "hdmi", "atapi", "lid", "bottom", "?", "?" };
    if (!h.present) { say("no sound card with sockets on it\n"); return; }
    uint32_t id = param(0, P_VENDOR_ID), wn = param(h.afg, P_NODE_COUNT); uint16_t w0 = (uint16_t)(wn >> 16 & 0xFF), wc = (uint16_t)(wn & 0xFF);
    say("chip %04x:%04x, revision %x, board %08x, plays through %d outputs, %s, gpio %x %x %x of %x\n", id >> 16, id & 0xFFFF, param(0, 2), cmd(h.afg, 0xF20, 0), h.outs, h.use_corb ? "ring" : "one by one", cmd(h.afg, 0xF15, 0), cmd(h.afg, 0xF16, 0), cmd(h.afg, 0xF17, 0), param(h.afg, 0x11));
    for (uint16_t w = w0; w < w0 + wc; w++) {
        uint32_t cap = param(w, P_AUDIO_CAP), t = cap >> 20 & 0xF; say("%02x %s, caps %08x, power %x", w, kind[t], cap, cmd(w, 0xF05, 0));
        if (t == WT_PIN) {
            uint32_t c = cmd(w, V_GET_CFG_DEF, 0), pc = param(w, P_PIN_CAP); say(", %s%s %s (%08x), can %08x, set %02x", c >> 30 == 1 ? "not wired up, " : "", spot[c >> 24 & 15], use[c >> 20 & 15], c, pc, cmd(w, 0xF07, 0));
            if (pc & 4 && c >> 30 != 1) { if (pc & 2) { cmd(w, 0x709, 0); udelay(2000); } uint32_t s = cmd(w, 0xF09, 0); say(", %s (%08x)", s >> 31 ? "something is plugged in" : "empty", s); }
            if (pc & PINCAP_EAPD) say(", amplifier %x", cmd(w, 0xF0C, 0));
        }
        if (t == WT_DAC || t == WT_ADC) say(", stream %02x, format %04x", cmd(w, 0xF06, 0), cmd(w, 0xA00, 0));
        if (cap & WCAP_OUT_AMP) say(", out %02x %02x of %08x", cmd(w, 0xB00, 0xA000) & 0xFF, cmd(w, 0xB00, 0x8000) & 0xFF, amp_cap(w, 0));
        uint16_t from[16]; int n = cap >> 8 & 1 ? conn_list(w, from, 16) : 0, sel = n > 1 && t != WT_MIXER ? (int)cmd(w, 0xF01, 0) : -1;
        if (cap & WCAP_IN_AMP) { say(", in"); for (int i = 0; i < (n ? n : 1); i++) say(" %02x", cmd(w, 0xB00, (uint16_t)(0x2000 | i)) & 0xFF); say(" of %08x", amp_cap(w, 1)); }
        if (n) { say(", from"); for (int i = 0; i < n; i++) say(" %02x%s", from[i], i == sel ? "*" : ""); }
        say("\n");
    }
    if (id >> 16 == 0x10EC) { say("coefs"); for (int i = 0; i < 0x70; i++) { cmd(0x20, 0x500, (uint16_t)i); say("%s%04x", i % 16 ? " " : "\n    ", cmd(0x20, 0xC00, 0)); } say("\n"); }
}
