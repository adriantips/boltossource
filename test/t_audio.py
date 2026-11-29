#!/usr/bin/env python3
"""Intel HDA and AC'97: check the samples that actually come out of the guest."""
import os, re, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from boltvm import BoltVM
from wavcheck import read_wav, dominant_hz, seconds

LOGIN_USER, LOGIN_PASS = "user", "bolt"
TONE_HZ = 440


def sign_in(vm):
    vm.sign_in(LOGIN_USER, LOGIN_PASS, timeout=180)


def open_terminal(vm):
    vm.open_app("Terminal")


def play(vm, ms, device):
    """Play a tone; return the elapsed milliseconds the kernel reported."""
    vm.clear()
    vm.type("play %d %d\n" % (TONE_HZ, ms))
    assert vm.wait_for("ms elapsed", timeout=90), \
        "play %d never finished:\n%s" % (ms, vm.serial()[-800:])
    m = re.search(r"play: (\d+) ms elapsed on (.+)", vm.serial())
    assert m, "play did not report its duration:\n" + vm.serial()[-600:]
    got, name = int(m.group(1)), m.group(2).strip()
    assert name == device, "expected %r to play it, got %r" % (device, name)
    return got


def hda_plays_real_audio():
    """An AC'97 and an HDA in the same machine: HDA wins, and what it sends to
    the speakers is a 440 Hz tone of the length that was asked for."""
    wav = "audio-hda.wav"
    with BoltVM(name="audio-hda", net=False, audio="both", wav=wav) as vm:
        sign_in(vm)
        log = vm.serial()
        m = re.search(r"\[ok\] Intel HDA \S+ \(codec (\d+), pin (\d+) -> dac (\d+), "
                      r"(CORB/RIRB|immediate)\)", log)
        assert m, "the HDA driver did not claim the controller:\n" + log[-1500:]
        print("  ok: codec %s routed pin %s -> dac %s over %s"
              % (m.group(1), m.group(2), m.group(3), m.group(4)))
        assert "AC97 audio" not in log, \
            "the AC'97 was opened even though an HDA was available:\n" + log[-1200:]
        print("  ok: the AC'97 in the same machine was left alone")

        open_terminal(vm)
        # Two lengths. One would also be satisfied by a driver that waits a
        # fixed time and streams nothing; both together will not be.
        short_ms = play(vm, 300, "Intel HDA")
        long_ms = play(vm, 1200, "Intel HDA")
        assert long_ms > short_ms * 2, (
            "playback does not scale with the length asked for: 300 ms took "
            "%d ms and 1200 ms took %d ms. A fixed wait looks like this."
            % (short_ms, long_ms))
        print("  ok: 300 ms took %d ms, 1200 ms took %d ms" % (short_ms, long_ms))
        vm.expect_absent("KERNEL PANIC")
        wav_path = vm.wav_path

    # QEMU has exited, so the capture is complete and its header is fixed up.
    rate, chans, frames, samples = read_wav(wav_path)
    assert chans == 2, "the capture is %d-channel, not stereo" % chans
    print("  ok: QEMU received %d frames at %d Hz, stereo" % (frames, rate))

    # 1.5 s of tone went out; the pad and scheduling slack put the rest around
    # it. Well under a second means most of the samples never left the machine.
    secs = seconds(frames, rate)
    assert secs >= 1.2, \
        "only %.2f s of audio reached the sound card for 1.5 s of tone" % secs
    print("  ok: %.2f s of audio arrived at the sound card" % secs)

    hz = dominant_hz(samples, chans, rate)
    assert abs(hz - TONE_HZ) < TONE_HZ * 0.1, (
        "the tone came out at %.0f Hz, not %d Hz. The stream format or the "
        "sample rate the converter was programmed with is wrong."
        % (hz, TONE_HZ))
    print("  ok: it is a %.0f Hz tone (asked for %d Hz)" % (hz, TONE_HZ))


def ac97_still_plays():
    """No HDA at all: the older codec is still the one that plays."""
    wav = "audio-ac97.wav"
    with BoltVM(name="audio-ac97", net=False, audio="ac97", wav=wav) as vm:
        sign_in(vm)
        log = vm.serial()
        assert "AC97 audio" in log, "the AC'97 was not claimed:\n" + log[-1500:]
        assert "Intel HDA" not in log, \
            "an HDA was reported in a machine that has none:\n" + log[-1200:]
        print("  ok: AC'97 claimed, and no HDA invented")

        open_terminal(vm)
        play(vm, 1200, "AC97")
        vm.expect_absent("KERNEL PANIC")
        wav_path = vm.wav_path

    rate, chans, frames, samples = read_wav(wav_path)
    hz = dominant_hz(samples, chans, rate)
    assert abs(hz - TONE_HZ) < TONE_HZ * 0.1, \
        "the AC'97 path came out at %.0f Hz, not %d Hz" % (hz, TONE_HZ)
    print("  ok: AC'97 still delivers a %.0f Hz tone through the new interface" % hz)


def hda_without_codec():
    """A controller with an empty link is not an audio device."""
    with BoltVM(name="audio-bare", net=False, audio="hda-nocodec") as vm:
        vm.expect("no codec attached", timeout=180)
        vm.expect("PC speaker only", timeout=60)
        print("  ok: an HDA with no codec is declined, not claimed")
        vm.expect_absent("KERNEL PANIC")


def main():
    hda_plays_real_audio()
    ac97_still_plays()
    hda_without_codec()
    print("PASS audio: HDA drives real hardware, AC'97 still drives the rest")
    return 0


if __name__ == "__main__":
    sys.exit(main())
