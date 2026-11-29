#!/usr/bin/env python3
"""The media player keeps playing while the machine does other things."""
import os, re, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM
from wavcheck import read_wav, freq_windows, held_tone, seconds

LOGIN_USER, LOGIN_PASS = "user", "bolt"
SOUNDS = "/usr/share/sounds"
CHIME = SOUNDS + "/chime.wav"
CHIME_HZ, BLIP_HZ = 880, 1320
FREE_RUN_S = 6.0
MIN_AUDIO_S = 4.0


def sign_in(vm):
    vm.sign_in(LOGIN_USER, LOGIN_PASS, timeout=180)
    vm.open_app("Terminal")


def run(vm, line, wait_for, timeout=60, settle=0.0):
    vm.clear()
    vm.type(line + "\n")
    assert vm.wait_for(wait_for, timeout=timeout), \
        "%r never printed %r:\n%s" % (line, wait_for, vm.serial()[-900:])
    if settle:
        time.sleep(settle)
    return vm.serial()


def field(out, key):
    """The last value of a `media status` field, e.g. field(out, 'State')."""
    m = re.findall(r"^%s\s*: (.*)$" % key, out, re.M)
    assert m, "no %s line in:\n%s" % (key, out[-700:])
    return m[-1].strip()


def status(vm):
    return run(vm, "media status", "Device  :")


def main():
    with BoltVM(name="media", net=False, audio="hda", wav="media-capture.wav") as vm:
        sign_in(vm)

        t0 = time.time()
        out = run(vm, "media open " + CHIME, "Device  :")
        elapsed = time.time() - t0
        assert field(out, "Track") == "chime.wav", \
            "the wrong track is open: %s" % field(out, "Track")
        assert field(out, "State") == "playing", \
            "opening a file did not start it: %s" % field(out, "State")
        assert "Problem" not in out, "the player reported a problem:\n" + out[-600:]
        print("  ok: `media open` started chime.wav and returned in %.1fs" % elapsed)

        out = run(vm, "media list", "blip.wav")
        assert re.search(r"^\*\s+\d+\s+chime\.wav", out, re.M), \
            "the playing track is not marked in the list:\n" + out[-400:]
        print("  ok: the folder is the playlist, with the playing track marked")

        time.sleep(FREE_RUN_S)
        out = status(vm)
        assert field(out, "State") == "playing", \
            "it stopped while nothing was touching it: %s" % field(out, "State")
        playing_now = field(out, "Track")
        assert playing_now in ("chime.wav", "blip.wav"), "unexpected track %r" % playing_now
        print("  ok: still playing (%s) after %.0fs of nobody driving it"
              % (playing_now, FREE_RUN_S))

        out = run(vm, "media pause", "Device  :")
        assert field(out, "State") == "paused", "pause did not pause: " + field(out, "State")
        paused_at = field(out, "Position")
        time.sleep(2.5)
        out = status(vm)
        assert field(out, "State") == "paused", \
            "something restarted a paused track: " + field(out, "State")
        assert field(out, "Position") == paused_at, \
            "a paused track's position moved on its own: %s -> %s" \
            % (paused_at, field(out, "Position"))
        print("  ok: paused at %s, and still there 2.5s later" % paused_at)

        out = run(vm, "media play", "Device  :")
        assert field(out, "State") == "playing", "resume did not resume"
        out = run(vm, "media play", "Device  :")
        assert field(out, "State") == "playing", \
            "`media play` on a playing track stopped it -- that is toggle, not play"
        print("  ok: play resumes, and `play` twice does not mean stop")

        out = run(vm, "media next ; media pause", "State   : paused", settle=0.5)
        first = field(out, "Track")
        out = run(vm, "media next ; media pause", "State   : paused", settle=0.5)
        second = field(out, "Track")
        assert second != first, "next did not move off %s" % first
        print("  ok: next walks the playlist (%s -> %s)" % (first, second))

        out = run(vm, "media seek 0:00", "Device  :")
        assert field(out, "Position").startswith("0:00"), \
            "seek to the start reported %s" % field(out, "Position")
        out = run(vm, "media vol 55", "volume")
        assert "volume 55%" in out, "volume was not set:\n" + out[-300:]
        print("  ok: seek and volume are the same controls the window has")

        run(vm, "media play", "State   : playing")
        run(vm, "play 660 200", "ms elapsed")
        out = status(vm)
        assert field(out, "State") == "paused",             "a blocking `play` did not take the codec off the player: %s"             % field(out, "State")
        print("  ok: `play` preempts the player instead of talking over it")

        out = run(vm, "media open " + SOUNDS + "/nope.wav", "media:")
        assert "cannot open" in out, "a missing file was not reported:\n" + out[-400:]
        out = run(vm, "media open /bin/hello", "media:")
        assert "not a WAV file" in out, \
            "an ELF was not refused as a non-WAV:\n" + out[-400:]
        print("  ok: a missing file and a non-WAV are refused, and differently")

        run(vm, "media open " + CHIME, "Device  :")
        vm.open_app("Media", probe=False)
        vm.screenshot("media.ppm")
        print("  ok: the window is in test/out/media.ppm")

        vm.expect_absent("KERNEL PANIC")
        wav_path = vm.wav_path

    rate, chans, frames, samples = read_wav(wav_path)
    total = seconds(frames, rate)
    print("  ok: %.2f s of audio reached the sound card" % total)

    assert total >= MIN_AUDIO_S, (
        "only %.2f s of audio arrived, out of at least %.0f s of playing. The "
        "player stopped feeding the codec as soon as nobody was typing at it, "
        "which is the one thing it exists to do." % (total, MIN_AUDIO_S))

    wins = freq_windows(samples, chans, rate)
    for hz, what in ((CHIME_HZ, "chime.wav"), (BLIP_HZ, "blip.wav")):
        assert held_tone(wins, hz), (
            "no sustained %d Hz in the capture, so %s never played. Windows "
            "measured: %s" % (hz, what, ", ".join("%.0f" % f for _, f in wins if f)))
    print("  ok: both tracks are in the capture, so it advanced without being asked")

    print("PASS media: audio that plays on while the machine gets on with something else")
    return 0


if __name__ == "__main__":
    sys.exit(main())
