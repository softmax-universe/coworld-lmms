#!/usr/bin/env python3
"""Three copies of LMMS in one session, each a real engine with a script in its user's place.

    tests/aide/session-pair.py BUILD_DIR

It starts `BUILD_DIR/tests/AideLiveSession` three times, as Ana (who owns the session), Ben and Cy, and checks
what doc/aide-session.md says: publishing saves a fork and listens, a guest that joins has the song, a change by
anyone reaches everyone else, a session at rest stays at its revision, the owner's change stands when two change
the song at once, the chat reaches everyone and a newcomer reads what was said, one who leaves keeps the song
and hears no more of it, a fork takes the song without joining, and a session made private sends its guests
away with the song. No copy has a cogent: the relay it is given is not there. Nothing of the user's is read or
written. It takes about a minute.
"""
import json
import os
import subprocess
import sys
import tempfile
import threading
import time

if len(sys.argv) != 2:
    sys.exit(__doc__)
BUILD = os.path.abspath(sys.argv[1])
HOME = tempfile.mkdtemp(prefix="lmms-session-")
START = time.time()


class Copy:
    """One LMMS, and what it printed."""

    def __init__(self, name):
        self.name = name
        self.folder = os.path.join(HOME, name)
        os.makedirs(os.path.join(self.folder, "work"))
        # A configuration of its own, so the user's LMMS settings are neither read nor written.
        with open(os.path.join(self.folder, "lmmsrc.xml"), "w") as config:
            config.write(f"""<?xml version="1.0"?>
<!DOCTYPE lmms-config-file>
<lmms>
  <app configured="1" disablebackup="1" openlastproject="0"/>
  <audioengine audiodev="Dummy (no sound output)" mididev="Dummy (no MIDI support)"/>
  <paths workingdir="{os.path.join(self.folder, 'work')}/"/>
  <ui enableautosave="0"/>
</lmms>
""")
        env = dict(os.environ, LMMS_SESSION_NAME=name, LMMS_SESSION_DIR=os.path.join(self.folder, "sessions"),
                   LMMS_SESSION_PORT="0", LMMS_SESSION_HOST="127.0.0.1", LMMS_AIDE_WORKSHOP="0",
                   # No cogent: nothing listens there, and nothing of Softmax's is asked.
                   AIDE_RELAY_URL="http://127.0.0.1:9", AIDE_WORKSPACE_ID="ws_none", SOFTMAX_TOKEN="none")
        env.setdefault("LMMS_PLUGIN_DIR", os.path.join(BUILD, "plugins"))
        self.program = subprocess.Popen([os.path.join(BUILD, "tests", "AideLiveSession"), os.path.join(self.folder, "lmmsrc.xml")],
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=open(os.path.join(self.folder, "err.txt"), "w"), text=True, env=env)
        self.session, self.chat, self.failed, self.lines = {}, [], [], []
        threading.Thread(target=self.read, daemon=True).start()
        self.wait(lambda: any("ready" in line for line in self.lines), "to start")

    def read(self):
        for raw in self.program.stdout:
            try:
                line = json.loads(raw)
            except ValueError:
                continue
            self.lines.append(line)
            if "session" in line:
                self.session = line["session"]
            elif "session_chat" in line:
                self.chat.append(line["session_chat"])
            elif "session_failed" in line:
                self.failed.append(line["session_failed"])

    def do(self, **command):
        self.program.stdin.write(json.dumps(command) + "\n")
        self.program.stdin.flush()

    def wait(self, held, what, seconds=15):
        end = time.time() + seconds
        while time.time() < end:
            if held():
                return
            time.sleep(0.05)
        raise SystemExit(f"FAIL at {time.time() - START:.1f}s: {self.name} waited {seconds}s {what}.\n"
                         f"  session: {self.session}\n  failed: {self.failed}\n  see {HOME}")

    def has(self, what=None, **wanted):
        """Waits until the session stands as `wanted`, asking LMMS again each time: the tempo is told only then."""
        def held():
            self.do(session=True)
            time.sleep(0.2)
            return all(self.session.get(key) == value for key, value in wanted.items())
        self.wait(held, what or f"for {wanted}")

    def people(self):
        return sorted(member["name"] for member in self.session.get("members", []))


def step(text):
    print(f"{time.time() - START:5.1f}s  {text}", flush=True)


ana, ben, cy = Copy("Ana"), Copy("Ben"), Copy("Cy")
copies = [ana, ben, cy]
try:
    ana.has(mode="private")
    ana.do(tempo=100)
    ana.do(publish="Jam")
    ana.has(mode="public", title="Jam", revision=1, tempo=100)
    address = ana.session["address"]
    fork = ana.session["file"]
    assert fork.startswith(os.path.join(ana.folder, "sessions")) and os.path.exists(fork), fork
    assert ana.people() == ["Ana"]
    step(f"Ana published at {address}, on the fork {os.path.basename(fork)}")

    ben.do(join=address)
    ben.has(mode="joined", title="Jam", owner="Ana", revision=1, tempo=100)
    assert ben.session["file"].startswith(os.path.join(ben.folder, "sessions")), ben.session
    ana.wait(lambda: ana.people() == ["Ana", "Ben"], "for Ben among the members")
    ben.wait(lambda: ben.people() == ["Ana", "Ben"], "for the members")
    step("Ben joined and has the song")

    ana.do(tempo=111)
    ben.has(tempo=111, revision=2, changed_by="Ana")
    step("The owner's change reached the guest")
    ben.do(tempo=122)
    ana.has(tempo=122, revision=3, changed_by="Ben")
    ben.has(tempo=122, revision=3)
    step("The guest's change reached the owner")

    time.sleep(8)
    ana.has(tempo=122, revision=3)
    ben.has(tempo=122, revision=3)
    step("At rest the session stayed at its revision")

    # Both at once: the owner's stands.
    ana.do(tempo=90)
    ben.do(tempo=95)
    ana.has(tempo=90)
    ben.has("for the owner's tempo in place of his own", tempo=90)
    time.sleep(3)
    ana.has(tempo=90)
    ben.has(tempo=90, revision=ana.session["revision"])
    step(f"Two changes at once: the owner's stood, at revision {ana.session['revision']}")

    ana.do(say="Trying it slower.")
    ben.wait(lambda: any(m["text"] == "Trying it slower." and m["from"] == "Ana" and m["kind"] == "person" and not m["yours"]
                         for m in ben.chat), "for Ana's message")
    ben.do(say="Slower is good.")
    ana.wait(lambda: any(m["text"] == "Slower is good." and m["from"] == "Ben" and not m["yours"] for m in ana.chat), "for Ben's message")
    ben.wait(lambda: any(m["text"] == "Slower is good." and m["yours"] for m in ben.chat), "for his own message")
    step("The chat went both ways")

    cy.do(join=address)
    cy.has(mode="joined", tempo=90)
    ana.wait(lambda: ana.people() == ["Ana", "Ben", "Cy"], "for Cy among the members")
    cy.do(tempo=133)
    ana.has(tempo=133, changed_by="Cy")
    ben.has(tempo=133, changed_by="Cy")
    assert any(m["kind"] == "session" and "Cy joined" in m["text"] for m in ben.chat), ben.chat
    step("A third joined, and its change reached both others")

    ben.do(leave=True)
    ben.has(mode="private", tempo=133)
    ana.wait(lambda: ana.people() == ["Ana", "Cy"], "for Ben to be gone")
    ana.do(tempo=140)
    cy.has(tempo=140)
    time.sleep(2)
    ben.has(mode="private", tempo=133)
    step("One who left kept the song as it was, and hears no more of it")

    said = len(ana.chat)
    ben.do(fork={"from": address, "public": True})
    ben.has(mode="public", title="Jam", owner="Ben", tempo=140, revision=1)
    assert ben.session["address"] != address
    assert ana.people() == ["Ana", "Cy"] and len(ana.chat) == said, "A fork is no member of the session it took."
    step(f"Ben forked the song into a session of his own at {ben.session['address']}")

    ana.do(private=True)
    ana.has(mode="private", tempo=140)
    cy.has(mode="private", tempo=140)
    assert any("private" in why for why in cy.failed), cy.failed
    step("Made private: the guest was sent away with the song")
    print(f"PASS session: three copies of LMMS, in {time.time() - START:.0f}s")
finally:
    for each in copies:
        try:
            each.do(quit=True)
            each.program.wait(5)
        except Exception:
            each.program.kill()
