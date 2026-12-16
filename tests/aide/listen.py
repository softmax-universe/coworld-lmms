#!/usr/bin/env python3
"""Live sound-design acceptance test using a disposable workspace and LMMS's chat.

Run python3 tests/aide/listen.py build. See test-workspace.py for prerequisites.
"""

import base64
import hashlib
import io
import itertools
import json
import os
import queue
import re
import struct
import subprocess
import sys
import tempfile
import threading
import time
import wave
from pathlib import Path

import workspaces

FIRST = """In this scratch LMMS project, make a one-bar TripleOscillator lead phrase in bar 1.
I want a bright, clear lead that cuts through a mix without being harsh. Start with the default synth.
Listen to the result now. Pull audio with bars [1,1], mixer_channel 0, format wav. Save the result
directly in your workspace, decode the base64 WAV and analyze the actual PCM samples with code.
Do not print the base64. Report the first 16 hex digits of SHA256 of the whole decoded WAV file
and the number of left-channel sign changes (adjacent samples differ in whether they are negative).
Use send_message to send the digest and count to this LMMS chat along with a short tonal
judgment and propose a synth change and a native effect to improve it. Stop after
reporting this baseline and wait for me before making any sound-design edits."""
SECOND = """Apply your judgment now. Change the oscillator waveform and add a native effect on the
instrument track, adjusting its controls as needed. Keep the notes and tempo unchanged. Listen again
with the same master WAV pull, decode it and report its new SHA256 prefix and left-channel sign
change count as before. Compare the before and after sound, including any tradeoffs. Leave it set.
Use send_message to send the digest, count and judgment to this LMMS chat."""


def capture(value, folder):
    """Independently measure the WAV that LMMS sent, without sharing the answers with the cogent."""
    data = base64.b64decode(value.pop("base64"), validate=True)
    digest = hashlib.sha256(data).hexdigest()
    with wave.open(io.BytesIO(data)) as wav:
        assert wav.getnchannels() == 2 and wav.getsampwidth() == 2
        frames = struct.iter_unpack("<hh", wav.readframes(wav.getnframes()))
        signs = [left < 0 for left, right in frames]
    value["sign_changes"] = sum(a != b for a, b in itertools.pairwise(signs))
    value["sha256"] = digest
    (folder / f"{digest[:16]}.wav").write_bytes(data)


def check_edits(actions):
    """Check the applied control values, not just the names of requested actions."""
    waveform = effect = False
    for action in actions:
        name = action["actuator"]
        value = action["answer"].get("value")
        if name == "add_effect" and "track" in action["args"]:
            effect = True
        if name in ("set_control", "set_controls"):
            for control in value if isinstance(value, list) else [value]:
                label = control["name"].lower()
                if "wave shape" in label and control["value"] != 0:
                    waveform = True
                assert "tempo" not in label, "Tempo changed during comparison"
        assert name not in ("set_notes", "set_steps", "set_clip", "add_clip", "remove_clip"), "Phrase changed"
    assert waveform and effect, "Expected a waveform change and a track effect before re-rendering"


def run(build, folder, connection):
    config = folder / "lmmsrc.xml"
    config.write_text(f"""<lmms>
  <app configured="1" nommpz="1" disablebackup="1" openlastproject="0"/>
  <audioengine audiodev="Dummy (no sound output)" mididev="Dummy (no MIDI support)"/>
  <paths workingdir="{folder}/"/>
  <ui enableautosave="0"/>
</lmms>""")
    env = dict(
        os.environ,
        **connection,
        LMMS_PLUGIN_DIR=str(build / "plugins"),
        LMMS_DATA_DIR=str(Path(__file__).resolve().parents[2] / "data") + "/",
        QT_QPA_PLATFORM="offscreen",
        LMMS_AIDE_WORKSHOP="0",
        LMMS_TEST_KEEP_WAV="1",
    )
    for name in ("AIDE_COWORLD", "AIDE_LEAGUE"):
        env.pop(name, None)
    with (folder / "lmms.log").open("w") as errors, (folder / "events.jsonl").open("w") as log:
        app = subprocess.Popen(
            [build / "tests/AideLiveSession", config, "--window"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=errors,
            text=True,
            env=env,
        )
        incoming = queue.Queue()

        def read():
            for line in app.stdout:
                if line.startswith("{"):
                    incoming.put(json.loads(line))
            incoming.put(None)

        def ask(text):
            print("Request:", text[:65], flush=True)
            print(json.dumps({"chat": text}), file=app.stdin, flush=True)

        threading.Thread(target=read, daemon=True).start()
        try:
            phase = 0
            deadline = time.monotonic() + 900
            edits = []
            clip = None
            reminders = 0
            report = ""
            while True:
                event = incoming.get(timeout=max(0, deadline - time.monotonic()))
                if event is None:
                    raise RuntimeError("LMMS exited")
                if event.get("pulled", {}).get("sensor") == "audio":
                    result = event["pulled"]["answer"].get("value", {})
                    if result.get("format") == "wav":
                        capture(result, folder)
                print(json.dumps(event), file=log, flush=True)
                if not phase and event.get("connection", {}).get("ready"):
                    ask(FIRST)
                    phase = 1
                if "acted" in event:
                    act = event["acted"]
                    print(act["actuator"], str(act["args"])[:120], flush=True)
                    if phase == 2 and "error" not in act["answer"]:
                        edits.append(act)
                        clip = None
                if "pulled" in event:
                    pull = event["pulled"]
                    print("Pull", pull["sensor"], pull["args"], flush=True)
                    value = pull["answer"].get("value", {})
                    if (
                        pull["sensor"] == "audio"
                        and value.get("format") == "wav"
                        and value.get("bars") == [1, 1]
                        and value.get("mixer_channel") == 0
                        and not value["silent"]
                    ):
                        clip = value
                        print("WAV", clip["sha256"][:16], clip["analysis"]["power_centroid_hz"], flush=True)
                if event.get("chat", {}).get("role") == "cogent":
                    text = event["chat"]["text"]
                    print(text, flush=True)
                    report += " " + text.lower().replace(",", "")
                    if (
                        clip
                        and clip["sha256"][:16] in report
                        and str(clip["sign_changes"]) in re.findall(r"\d+", report)
                    ):
                        report = ""
                        if phase == 1:
                            before, clip, phase = clip, None, 2
                            reminders = 0
                            ask(SECOND)
                        elif phase == 2:
                            check_edits(edits)
                            assert before["sha256"] != clip["sha256"]
                            assert before["analysis"]["band_fractions"] != clip["analysis"]["band_fractions"]
                            print("PASS", flush=True)
                            return
                if event.get("chat_state", {}).get("busy") is False and phase and clip:
                    if reminders >= 3:
                        raise RuntimeError("Missing or incorrect WAV evidence in chat")
                    reminders += 1
                    ask(
                        "Please use send_message now to report the last WAV's first 16 SHA256 hex digits, "
                        "left-channel sign change count as an integer and your tonal judgment here. "
                        "Use the decoded PCM, no further edits."
                    )
                if "not_sent" in event or event.get("chat_state", {}).get("error"):
                    raise RuntimeError(event)
        finally:
            if app.poll() is None:
                print('{"quit":true}', file=app.stdin, flush=True)
                try:
                    app.wait(10)
                except subprocess.TimeoutExpired:
                    app.kill()
                    app.wait()


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    folder = Path(tempfile.mkdtemp(prefix="lmms-listen-"))
    print(folder, flush=True)
    process, connection = workspaces.start(str(folder / "workspace.log"))
    try:
        run(Path(sys.argv[1]).resolve(), folder, connection)
    finally:
        workspaces.stop([process])
