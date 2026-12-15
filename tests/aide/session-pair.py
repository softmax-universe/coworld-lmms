#!/usr/bin/env python3
"""Three copies of LMMS in one session, each a real engine with a script in its user's place.

    tests/aide/session-pair.py BUILD_DIR

It starts `BUILD_DIR/tests/AideLiveSession` three times, as Ana (who owns the session), Ben and Cy, and checks
what doc/aide-session.md says: publishing saves a fork and listens, a guest that joins has the song, a change by
anyone reaches everyone else, a session at rest stays at its revision, the owner's change stands when two change
the song at once, the chat reaches everyone and a newcomer reads what was said, one who leaves keeps the song
and hears no more of it, a fork takes the song without joining, and a session made private sends its guests
away with the song. The owner goes back to a version from before a guest removed a track, and takes and declines
what guests changed while they are asked first. No copy has a cogent: the relay it is given is not there. Nothing of the user's is read or
written. It takes about a minute.
"""
import shutil
import signal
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
PASSED = False


def interrupted(*_):
    """Ctrl-C and a kill end the run as a failure does: through the teardown below."""
    raise KeyboardInterrupt


for each in (signal.SIGTERM, signal.SIGHUP):
    signal.signal(each, interrupted)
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

    def project(self):
        """The whole project, as a pull of it answers."""
        seen = len(self.lines)
        self.do(project=True)
        self.wait(lambda: any("project" in line for line in self.lines[seen:]), "for its project")
        return next(line["project"] for line in self.lines[seen:] if "project" in line)

    def ids(self):
        """Every id in the project, by where it is: the tracks' and the knobs'."""
        found = {}

        def walk(value, where):
            if isinstance(value, dict):
                if "id" in value:
                    found[where] = value["id"]
                for key, inner in value.items():
                    walk(inner, f"{where}/{key}")
            elif isinstance(value, list):
                for index, inner in enumerate(value):
                    walk(inner, f"{where}/{inner.get('name', index) if isinstance(inner, dict) else index}#{index}")
        walk(self.project(), "")
        return found

    def find(self, wanted):
        """What the project says of the thing with this id, or None."""
        def walk(value):
            if isinstance(value, dict):
                if value.get("id") == wanted:
                    return value
                value = list(value.values())
            if isinstance(value, list):
                for inner in value:
                    found = walk(inner)
                    if found:
                        return found
            return None
        return walk(self.project())

    def controls(self, track):
        """A track's own controls' ids, by name."""
        found = {}

        def walk(value, name):
            if isinstance(value, dict):
                if "id" in value and "value" in value:
                    found.setdefault(str(value.get("name", name)).lower(), value["id"])
                for key, inner in value.items():
                    walk(inner, key)
            elif isinstance(value, list):
                for inner in value:
                    walk(inner, name)
        walk(self.find(track), "")
        return found

    def value(self, control):
        return (self.find(control) or {}).get("value")

    def keys(self, clip):
        return [note["key"] for note in (self.find(clip) or {}).get("notes", [])]

    def clip(self, track, at):
        """The person adds a clip to a track, and its id."""
        seen = len(self.lines)
        self.do(clip=track, at=at)
        self.wait(lambda: any("clip" in line for line in self.lines[seen:]), "for its new clip")
        return next(line["clip"] for line in self.lines[seen:] if "clip" in line)

    def tracks(self):
        return {track["name"]: track["id"] for track in self.project()["tracks"]}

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

    # A track is the same track in every copy, and a knob keeps its id when a song is taken in.
    assert ana.tracks() == ben.tracks(), (ana.tracks(), ben.tracks())
    before = ben.ids()
    assert len(before) > 50, len(before)

    # Both at once, the same part of the song: the owner's stands.
    ana.do(tempo=90)
    ben.do(tempo=95)
    ana.has(tempo=90)
    ben.has("for the owner's tempo in place of his own", tempo=90)
    time.sleep(3)
    ana.has(tempo=90)
    ben.has(tempo=90, revision=ana.session["revision"])
    step(f"Two changes to the tempo at once: the owner's stood, at revision {ana.session['revision']}")
    # Ben's song was loaded whole for that, and everything in it still has the id it had.
    after = ben.ids()
    assert after == before, sorted(key for key in before if after.get(key) != before[key])[:5]
    step(f"All {len(before)} ids in the guest's project are what they were before the song was loaded again")

    # Both at once, different parts of the song: both stand, and nothing is loaded again.
    ben.do(tempo=77)
    ana.do(track="Pads")
    ana.has(tempo=77)
    ben.has(tempo=77)
    ana.wait(lambda: "Pads" in ana.tracks(), "to keep her new track")
    ben.wait(lambda: "Pads" in ben.tracks(), "for Ana's new track")
    assert ana.tracks() == ben.tracks(), (ana.tracks(), ben.tracks())
    kept = ben.ids()
    assert all(kept.get(key) == value for key, value in before.items()), "ids changed"
    time.sleep(4)
    ana.has(tempo=77, revision=ben.session["revision"])
    step("A tempo by the guest and a new track by the owner at once: both stood")
    # And two guests' changes to different parts, sent from the same revision.
    ana.do(tempo=90)
    ben.has(tempo=90)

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

    # Every track, clip and control has the same id in every copy.
    everywhere = ana.ids()
    bens, cys = ben.ids(), cy.ids()
    assert bens == everywhere and cys == everywhere, [
        (key, everywhere[key], bens.get(key), cys.get(key)) for key in sorted(everywhere)
        if bens.get(key) != everywhere[key] or cys.get(key) != everywhere[key]][:5]
    step(f"All {len(everywhere)} ids are the same in the three copies")

    # Two guests turn different knobs of one track at once: both stand.
    pads = ana.tracks()["Pads"]
    knobs = ana.controls(pads)
    volume, panning = knobs["volume"], knobs["panning"]
    ben.do(set={"id": volume, "value": 60})
    cy.do(set={"id": panning, "value": -30})
    for each in (ana, ben, cy):
        each.wait(lambda: (each.value(volume), each.value(panning)) == (60, -30), "for both knobs of Pads")
    step("Two guests turned different knobs of one track at once: both stood")

    # And write in different clips of it.
    first, second = ana.clip(pads, 0), ana.clip(pads, 768)
    for each in (ben, cy):
        each.wait(lambda: each.find(first) and each.find(second), "for the two clips")
    ben.do(notes={"clip": first, "key": 60})
    cy.do(notes={"clip": second, "key": 67})
    for each in (ana, ben, cy):
        each.wait(lambda: (each.keys(first), each.keys(second)) == ([60], [67]), "for both clips' notes")
    # The knobs are as they were: the track was not made again for its clips.
    assert (ana.value(volume), ana.value(panning)) == (60, -30)
    step("Two guests wrote in different clips of one track at once: both stood")

    # Both in the same clip at once: one of them stands everywhere, and the other is told theirs was not taken.
    ben.do(notes={"clip": first, "key": 62})
    cy.do(notes={"clip": first, "key": 65})
    ana.wait(lambda: ana.keys(first) in ([62], [65]), "for one of the two notes")
    time.sleep(4)
    stood = ana.keys(first)
    for each in (ben, cy):
        each.wait(lambda: each.keys(first) == stood, f"for the note that stood, {stood}")
    lost = [m for m in ben.chat + cy.chat if m.get("only_you") and "a clip of Pads" in m["text"]]
    assert len(lost) == 1 and "Not taken" in lost[0]["text"], (lost, ben.chat, cy.chat)
    step(f"Two guests wrote in the same clip at once: {stood} stood, and the other was told: {lost[0]['text']}")

    # A guest removes a track. The owner goes back to the version from before that, and everyone has it again.
    versions = ana.session["versions"]
    assert versions[-1]["revision"] == ana.session["revision"], versions
    good = versions[-1]["revision"]
    ben.do(remove=pads)
    ana.wait(lambda: "Pads" not in ana.tracks(), "for Pads to be gone")
    ana.has()
    assert ana.session["versions"][-1]["by"] == "Ben" and "removed Pads" in ana.session["versions"][-1]["what"], ana.session["versions"]
    ben.do(restore=good)
    ben.wait(lambda: any("Only the owner" in why for why in ben.failed), "to be told that the versions are the owner's")
    ana.do(restore=good)
    for each in copies:
        each.wait(lambda: each.keys(first) == stood and each.keys(second) == [67], "for Pads and its clips")
        assert (each.value(volume), each.value(panning)) == (60, -30), (each.value(volume), each.value(panning))
    assert ana.ids() == ben.ids() == cy.ids()
    ana.has()
    assert ana.session["versions"][-1]["what"][0] == f"went back to version {good}", ana.session["versions"]
    ben.wait(lambda: any(m["kind"] == "session" and f"went back to version {good}" in m["text"] for m in ben.chat), "to be told")
    step(f"Ben removed a track, and Ana went back to version {good}: everyone has the track again, with the same ids")
    # And that can be gone back on.
    ana.do(restore=ana.session["revision"] - 1)
    for each in copies:
        each.wait(lambda: "Pads" not in each.tracks(), "for Pads to be gone again")
    ana.do(restore=good)
    for each in copies:
        each.wait(lambda: each.keys(first) == stood, "for Pads again")
    step("Going back was gone back on, and that too")

    # Which pattern a pattern track is goes by its place among the tracks. One that went and comes back is the same
    # pattern again, with its own notes, whether the owner goes back or the guest undoes.
    ana.do(track="Second beat", pattern=True)
    ana.do(track="Third beat", pattern=True)

    def beats(copy):
        rows = copy.project()["patterns"]["tracks"]
        return [[note["key"] for note in clip.get("notes", [])] for clip in rows[0]["clips"]]

    ana.wait(lambda: len(beats(ana)) == 3, "for a clip in each pattern")
    for place, key in enumerate((50, 51, 52)):
        ana.do(notes={"clip": ana.project()["patterns"]["tracks"][0]["clips"][place]["id"], "key": key})
    order = [track["name"] for track in ana.project()["tracks"]]

    def whole(copy):
        return beats(copy) == [[50], [51], [52]] and [track["name"] for track in copy.project()["tracks"]] == order

    for each in copies:
        each.wait(lambda: whole(each), "for three patterns")
    time.sleep(1)
    ana.has()
    good = ana.session["revision"]
    beat = next(track["id"] for track in ben.project()["tracks"] if track["type"] == "pattern")
    ben.do(remove=beat)
    for each in copies:
        each.wait(lambda: beats(each) == [[51], [52]], "for the first pattern to be gone")
    ana.do(restore=good)
    for each in copies:
        each.wait(lambda: whole(each), f"for the patterns of version {good}, {beats(each)}")
    time.sleep(5)
    assert all(whole(each) for each in copies), [beats(each) for each in copies]
    ben.do(remove=beat)
    for each in copies:
        each.wait(lambda: beats(each) == [[51], [52]], "for the first pattern to be gone again")
    ben.do(undo=True)
    for each in copies:
        each.wait(lambda: whole(each), f"for the patterns Ben's undo put back, {beats(each)}")
    time.sleep(5)
    assert all(whole(each) for each in copies), [beats(each) for each in copies]
    # LMMS's undo of a removed track makes the song's tracks again, and their controls have new ids: the same in all.
    assert ana.ids() == ben.ids() == cy.ids()
    knobs = ana.controls(ana.tracks()["Pads"])
    volume, panning = knobs["volume"], knobs["panning"]
    step("A pattern track that was removed came back as the same pattern, by a version and by an undo")

    # The owner is asked first. What a guest changes stays theirs, and they go on working.
    def waits():
        ana.has()
        return {each["name"]: " / ".join(each["what"]) for each in ana.session.get("waiting", [])}

    ana.do(review=True)
    ben.do(tempo=150)
    ben.has(tempo=150, waiting_for_owner=True)
    ana.wait(lambda: waits() == {"Ben": "tempo 133 → 150"}, "for what Ben changed to wait")
    ana.has(tempo=133)
    cy.has(tempo=133)
    ben.do(set={"id": volume, "value": 44})
    ana.wait(lambda: "Pads: a control" in waits()["Ben"] and "tempo" in waits()["Ben"], "for both of Ben's changes to wait")
    # What the owner changes meanwhile reaches the guest, whose own changes stay.
    ana.do(set={"id": panning, "value": 10})
    for each in (ben, cy):
        each.wait(lambda: each.value(panning) == 10, "for Ana's change")
    ben.has(tempo=150, waiting_for_owner=True)
    rest = ana.session["revision"]
    time.sleep(5)
    ana.has(tempo=133, revision=rest)
    assert ana.value(volume) == 60 and set(waits()) == {"Ben"}
    step(f"Ana is asked first: {waits()['Ben']!r} waits, and Ben has her change too")
    ana.do(decide={"name": "Ben", "take": True})
    for each in copies:
        each.has(tempo=150)
        each.wait(lambda: (each.value(volume), each.value(panning)) == (44, 10), "for what Ana took")
    ben.has("not to wait any more", waiting_for_owner=None)
    time.sleep(4)
    assert waits() == {} and ana.session["revision"] == rest + 1, ana.session
    ben.has(revision=rest + 1)
    step("Ana took it: everyone has it, as one revision")

    ben.do(tempo=155)
    cy.do(set={"id": volume, "value": 20})
    ana.wait(lambda: set(waits()) == {"Ben", "Cy"}, "for both to wait")
    ana.do(decide={"name": "Cy", "take": False})
    cy.wait(lambda: cy.value(volume) == 44, "for the volume to be set back")
    cy.wait(lambda: any(m.get("only_you") and "did not take what you changed" in m["text"] for m in cy.chat), "to be told")
    kept = next(m["text"] for m in cy.chat if "did not take what you changed" in m["text"]).split("is kept in ")[1]
    assert os.path.getsize(kept) > 1000, kept
    ben.has(tempo=155, waiting_for_owner=True)
    assert set(waits()) == {"Ben"}
    step("Ana declined what Cy changed: it is set back in Cy's copy, which kept a file with it. Ben's still waits")
    # The owner changes the same thing herself: hers stands, and nothing is left to decide.
    ana.do(tempo=133)
    ana.has(tempo=133)
    ana.wait(lambda: waits() in ({}, {"Ben": "tempo 150 → 155"}), "for her tempo")
    ana.do(tempo=134)
    ben.has("for Ana's tempo in place of the one that waited", tempo=134, waiting_for_owner=None)
    ana.wait(lambda: waits() == {}, "for nothing to wait")
    ana.do(review=False)
    ben.do(tempo=133)
    ana.has(tempo=133, changed_by="Ben")
    cy.has(tempo=133)
    step("Ana's own change took the place of what waited, and without a review Ben's goes in at once")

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
    PASSED = True
finally:
    # However it ends, every copy this started is stopped. Their folder is removed unless the run failed
    # or SESSION_TEST_KEEP is set.
    for each in copies:
        try:
            each.do(quit=True)
            each.program.wait(5)
        except Exception:
            each.program.kill()
    if PASSED and not os.environ.get("SESSION_TEST_KEEP"):
        shutil.rmtree(HOME, ignore_errors=True)
    else:
        print(f"  kept {HOME}")
