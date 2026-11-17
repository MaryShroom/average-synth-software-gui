#!/usr/bin/env python3
"""
MIDI stress test for Average Synth Software: sends a known number of note-ons, note-offs and controller messages, so you can compare
what was SENT with what the program COUNTED (Settings > MIDI > "Keys pressed: N, released: N").

If the numbers match and no key stays down, the program (and the Linux MIDI path) lost nothing, and a missing note-off on your keyboard
happens before it reaches the computer (the keyboard, its cable, a USB port or hub that cannot power it, ...).

Setup (once):   pip install mido python-rtmidi          (on Ubuntu you may need: sudo apt install libasound2-dev)
Run:            python3 tools/midi_stress.py            (a virtual port "ASS stress test" appears; pick it in Settings > MIDI, press Enter)

Options:
  --rate N       messages per second (default 1000, about what a 5-pin MIDI cable carries; USB can do several times more)
  --seconds S    how long (default 10)
  --poly N       keys down at the same time, at most (default 10)
  --cc F         share of messages that are controller / pitch bend moves, 0..1 (default 0.3: a busy player with moving wheels)
  --burst N      first send N messages back to back, with no pause (default 0): tests the program's 4096 message queue
  --port NAME    send to an existing output port instead of making a virtual one (a loopback, or a hardware MIDI out)
  --list         list the output ports and exit
Run it again with --rate 3000 or 5000 to see where it starts to fail (the program shows "messages were lost" if its queue overflows).
"""
import argparse
import random
import sys
import time

try:
    import mido
except ImportError:
    sys.exit("This needs mido and python-rtmidi:   pip install mido python-rtmidi")


def main():
    ap = argparse.ArgumentParser(description="MIDI stress test for Average Synth Software")
    ap.add_argument("--rate", type=float, default=1000.0)
    ap.add_argument("--seconds", type=float, default=10.0)
    ap.add_argument("--poly", type=int, default=10)
    ap.add_argument("--cc", type=float, default=0.3)
    ap.add_argument("--burst", type=int, default=0)
    ap.add_argument("--port", default=None)
    ap.add_argument("--list", action="store_true")
    a = ap.parse_args()
    mido.set_backend("mido.backends.rtmidi")
    if a.list:
        for n in mido.get_output_names():
            print(n)
        return
    if a.port:
        out = mido.open_output(a.port)
    else:
        out = mido.open_output("ASS stress test", virtual=True)
        print('A virtual MIDI port "ASS stress test" is open.')
        print("In the program: Settings > MIDI > pick it. Press the Message log's clear (or reconnect) so the counters start at 0.")
        input("Then press Enter here to start... ")

    rnd = random.Random(1)
    down = []
    sent = {"on": 0, "off": 0, "cc": 0, "bend": 0}

    def one():
        """One message: mostly key presses and releases, some wheel moves."""
        if rnd.random() < a.cc:
            if rnd.random() < 0.5:
                out.send(mido.Message("control_change", channel=0, control=rnd.choice((1, 11, 74)), value=rnd.randrange(128)))
                sent["cc"] += 1
            else:
                out.send(mido.Message("pitchwheel", channel=0, pitch=rnd.randrange(-8192, 8192)))
                sent["bend"] += 1
            return
        if down and (len(down) >= a.poly or rnd.random() < 0.5):
            n = down.pop(rnd.randrange(len(down)))
            if rnd.random() < 0.5:
                out.send(mido.Message("note_off", channel=0, note=n, velocity=64))
            else:
                out.send(mido.Message("note_on", channel=0, note=n, velocity=0))   # many keyboards release like this
            sent["off"] += 1
        else:
            free = [n for n in range(36, 96) if n not in down]
            n = rnd.choice(free)
            down.append(n)
            out.send(mido.Message("note_on", channel=0, note=n, velocity=rnd.randrange(1, 128)))
            sent["on"] += 1

    t0 = time.perf_counter()
    for _ in range(a.burst):
        one()
    if a.burst:
        print(f"burst of {a.burst} messages sent in {time.perf_counter() - t0:.3f} s")
        time.sleep(1.0)                                    # let the program empty its queue

    total = int(a.rate * a.seconds)
    t0 = time.perf_counter()
    late = 0.0
    for i in range(total):
        due = t0 + i / a.rate
        now = time.perf_counter()
        if now < due:
            time.sleep(due - now)
        else:
            late = max(late, now - due)
        one()
    elapsed = time.perf_counter() - t0
    for n in down:                                         # let go of what is still down
        out.send(mido.Message("note_off", channel=0, note=n, velocity=0))
        sent["off"] += 1
    out.send(mido.Message("control_change", channel=0, control=123, value=0))   # all notes off, just in case
    time.sleep(0.5)
    out.close()
    print(f"sent {sum(sent.values())} messages in {elapsed:.2f} s ({total / elapsed:.0f}/s; the script itself was at most {late * 1000:.1f} ms late)")
    print(f"  key presses: {sent['on']}   releases: {sent['off']}   controller moves: {sent['cc']}   pitch bends: {sent['bend']}")
    print()
    print('Compare with Settings > MIDI:  "Keys pressed: %d, released: %d" and no "messages were lost" line.' % (sent["on"], sent["off"]))
    print("The program should show 0 for 'pressed again without a release' and 'release without a press', and nothing should be left sounding.")


if __name__ == "__main__":
    main()
