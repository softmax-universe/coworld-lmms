#!/usr/bin/env python3
"""A session of two people who each have a real cogent, each in a workspace made for this run.

    tests/aide/session-live.py BUILD_DIR [PICTURES_DIR]

It starts a session relay, two test workspaces (test-workspace.py, through workspaces.py, which says what
that needs) and two copies of LMMS with their windows drawn on no screen (AideLiveSession --window), Ana
and Ben. Ana clicks Make public; Ben finds her session in his window's list and joins. Ana asks her cogent,
in her own chat with it, to say in the session's chat what it will do and then add a bass line. Ben asks
his to answer there and set the tempo. Each ask is done when its check holds in the *other* person's copy,
or it fails at its time limit: what a cogent says it did is never the check.

With PICTURES_DIR it saves a picture of each window on each of its two chat tabs.

Real models answer here, so it takes minutes, costs a little from the test key, and can fail because a
cogent did something else. It is a trial to look at, not a check to gate on. However it ends, it stops the
copies and the relay and removes both workspaces and its temporary folder.
"""
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import workspaces  # noqa: E402

if len(sys.argv) < 2:
    sys.exit(__doc__)
BUILD = os.path.abspath(sys.argv[1])
PICTURES = os.path.abspath(os.path.expanduser(sys.argv[2])) if len(sys.argv) > 2 else None
REPO = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
HOME = tempfile.mkdtemp(prefix="lmms-session-live-")
START = time.time()
LIMIT = int(os.environ.get("SESSION_LIVE_LIMIT", "420"))
programs, cogents, copies = [], [], []


def step(text):
    print(f"{time.time() - START:6.1f}s  {text}", flush=True)


def interrupted(*_):
    raise KeyboardInterrupt


for each in (signal.SIGTERM, signal.SIGHUP):
    signal.signal(each, interrupted)


class Copy:
    """One person's LMMS, and what it printed."""

    def __init__(self, name, relay):
        self.name = name
        self.folder = os.path.join(HOME, name)
        os.makedirs(os.path.join(self.folder, "work"))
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
        workspace, where = workspaces.start(os.path.join(self.folder, "workspace.txt"))
        cogents.append(workspace)
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", LMMS_AIDE_WORKSHOP="0", LMMS_SESSION_NAME=name,
                   LMMS_SESSION_DIR=os.path.join(self.folder, "sessions"), LMMS_SESSION_PORT="0",
                   LMMS_SESSION_HOST="127.0.0.1", LMMS_SESSION_RELAY=relay, **where)
        env.setdefault("LMMS_PLUGIN_DIR", os.path.join(BUILD, "plugins"))
        env.setdefault("LMMS_DATA_DIR", os.path.join(REPO, "data") + "/")
        self.program = subprocess.Popen([os.path.join(BUILD, "tests", "AideLiveSession"), os.path.join(self.folder, "lmmsrc.xml"), "--window"],
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=open(os.path.join(self.folder, "err.txt"), "w"), text=True, env=env)
        programs.append(self.program)
        self.lines = []
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        with open(os.path.join(self.folder, "out.jsonl"), "w") as kept:
            for line in self.program.stdout:
                kept.write(line)
                kept.flush()
                try:
                    self.lines.append(json.loads(line))
                except ValueError:
                    pass

    def do(self, **command):
        self.program.stdin.write(json.dumps(command) + "\n")
        self.program.stdin.flush()

    def wait(self, what, found, limit=60):
        """The first value `found` gives that is not None or False, looking at every line printed so far."""
        until = time.time() + limit
        while time.time() < until:
            if self.program.poll() is not None:
                raise AssertionError(f"{self.name}'s LMMS ended while waiting {what}")
            for line in list(self.lines):
                value = found(line)
                if value not in (None, False):
                    return value
            time.sleep(0.2)
        raise AssertionError(f"{self.name} waited {limit}s {what}")

    def ask(self, key, **command):
        """Does a thing and gives what LMMS printed for it under `key`."""
        seen = len(self.lines)
        self.do(**command)
        until = time.time() + 30
        while time.time() < until:
            for line in self.lines[seen:]:
                if key in line:
                    return line[key]
            time.sleep(0.1)
        raise AssertionError(f"{self.name} got no {key}")

    def newest(self, key):
        for line in reversed(self.lines):
            if key in line:
                return line[key]
        return {}

    def project(self):
        return self.ask("project", project=True)

    def said_in_session(self, by, limit):
        """A cogent's message in the session's chat, from the person named."""
        return self.wait(f"for {by}'s cogent in the session's chat",
                         lambda line: line.get("session_chat", {}).get("kind") == "cogent"
                         and line["session_chat"].get("from") == by and line["session_chat"], limit)

    def pictures(self):
        if not PICTURES:
            return
        os.makedirs(PICTURES, exist_ok=True)
        self.ask("front", front="session")
        for tab, called in ((0, "everyone"), (1, "cogent")):
            self.ask("session_ui", session_ui={"tab": tab})
            time.sleep(0.5)
            path = os.path.join(PICTURES, f"{self.name}-{called}.png")
            assert self.ask("picture", picture=path)["ok"], path
            step(f"saved {path}")


PASSED = False
try:
    relay = subprocess.Popen([os.path.join(BUILD, "tests", "LmmsSessionRelay"), "0"], stdout=subprocess.PIPE, text=True)
    programs.append(relay)
    address = f"ws://127.0.0.1:{json.loads(relay.stdout.readline())['relay']['port']}"
    ana, ben = Copy("Ana", address), Copy("Ben", address)
    copies += [ana, ben]
    for each in copies:
        each.wait("for its cogent", lambda line: line.get("connection", {}).get("ready"), 120)
    step("Ana and Ben each have LMMS open, with a real cogent in a workspace made for this run")

    assert ana.ask("session_ui", session_ui={"click": "publish"})["ok"]
    ana.wait("to be public", lambda line: line.get("session", {}).get("code"))
    listed = None
    for _ in range(40):
        ben.ask("session_ui", session_ui={"click": "refresh"})
        listed = ben.ask("session_ui", session_ui={"list": True})["list"]
        if any("by Ana" in line for line in listed):
            break
        time.sleep(0.5)
    assert ben.ask("session_ui", session_ui={"choose": "by Ana"})["ok"], listed
    assert ben.ask("session_ui", session_ui={"click": "join"})["ok"]
    ben.wait("to be in Ana's session", lambda line: line.get("session", {}).get("mode") == "joined")
    step(f'Ben found "{listed[0]}" in his list and joined')
    before = len(ben.project()["tracks"])

    ana.do(chat="Ben and his cogent have joined our session. First say in the session's chat, in one sentence, what you are "
                f"about to try. Then add an instrument track named Bass with a short bass line in the first bar. You have {LIMIT // 60} minutes.")
    told = ben.said_in_session("Ana", LIMIT)
    step(f"Ana's cogent said in the session's chat: {told['text'][:140]!r}")
    until = time.time() + LIMIT
    while len(ben.project()["tracks"]) <= before:
        assert time.time() < until, "Ben's copy never got a track from Ana's cogent"
        time.sleep(2)
    names = [track["name"] for track in ben.project()["tracks"]]
    step(f"Ben's copy has the track Ana's cogent added: {names}")

    ben.do(chat="Ana's cogent wrote in the session's chat and added a track. Read the session's chat, answer there in one "
                f"sentence with what you think of it, and then set the tempo to 132. You have {LIMIT // 60} minutes.")
    answered = ana.said_in_session("Ben", LIMIT)
    step(f"Ben's cogent answered in the session's chat: {answered['text'][:140]!r}")
    until = time.time() + LIMIT
    while ana.project()["tempo"]["value"] != 132:
        assert time.time() < until, f"Ana's copy never got the tempo: {ana.project()['tempo']['value']}"
        time.sleep(2)
    assert len(ana.project()["tracks"]) > before
    step("Ana's copy has the tempo Ben's cogent set, and still has the track")

    assert ben.ask("said", say="Nice. Keep it this sparse.") is True
    ana.wait("for Ben in the chat", lambda line: line.get("session_chat", {}).get("kind") == "person"
             and line["session_chat"].get("from") == "Ben")
    # Each cogent's last words to its own person, for the other tab.
    time.sleep(5)
    for each in copies:
        each.pictures()
    PASSED = True
    print(f"PASS session with real cogents: two people, two test workspaces, in {time.time() - START:.0f}s")
except AssertionError as error:
    print(f"FAIL: {error}")
    for each in copies:
        try:
            each.pictures()
        except Exception:
            pass
finally:
    for each in copies:
        try:
            each.do(quit=True)
            each.program.wait(5)
        except Exception:
            pass
    for program in programs:
        if program.poll() is None:
            program.kill()
    workspaces.stop(cogents)
    if PASSED and not os.environ.get("SESSION_TEST_KEEP"):
        shutil.rmtree(HOME, ignore_errors=True)
    else:
        print(f"  kept {HOME}")
    sys.exit(0 if PASSED else 1)
