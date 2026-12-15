#!/usr/bin/env python3
"""A session to try by hand in which the other person is already played: you are Ana, and Ben is a script.

    tests/aide/session-demo.py BUILD_DIR [--song FILE] [--ben-offscreen] [--keep]

It starts a session relay and two copies of LMMS, each with a real cogent in a test workspace made for this
run (test-workspace.py; workspaces.py says what that needs), so your own cogent is left alone:

  Ana  LMMS as it is, in a window, for you, with FILE open if it is named. View > Session (Ctrl+9) > Make public.
  Ben  LMMS with a script in his place (AideLiveSession --window), in a window too unless --ben-offscreen.
       He joins the first session the relay lists as soon as there is one (LMMS_SESSION_JOIN=first), says
       hello in the session's chat, and asks his cogent, in his own chat with it, to say a line there too.

What happens is printed as it happens, and Ben's own lines are kept in Ben/out.jsonl under the temporary
folder it names. It ends when Ana's window is closed, or at Ctrl-C or a kill. Either way it stops the relay
and both copies, removes both workspaces, and removes the temporary folder (kept with --keep).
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

if len(sys.argv) < 2 or sys.argv[1].startswith("-"):
    sys.exit(__doc__)
BUILD = os.path.abspath(sys.argv[1])
SONG = [os.path.abspath(sys.argv[sys.argv.index("--song") + 1])] if "--song" in sys.argv else []
REPO = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
HOME = tempfile.mkdtemp(prefix="lmms-session-demo-")
START = time.time()
programs, cogents, lines = [], [], []


def step(text):
    print(f"{time.time() - START:6.1f}s  {text}", flush=True)


def interrupted(*_):
    raise KeyboardInterrupt


for each in (signal.SIGTERM, signal.SIGHUP):
    signal.signal(each, interrupted)


def person(name, relay, audio=""):
    """A folder and an environment of their own for one person, with a test cogent."""
    folder = os.path.join(HOME, name)
    os.makedirs(os.path.join(folder, "work"))
    with open(os.path.join(folder, "lmmsrc.xml"), "w") as config:
        config.write(f"""<?xml version="1.0"?>
<!DOCTYPE lmms-config-file>
<lmms>
  <app configured="1" disablebackup="1" openlastproject="0"/>{audio}
  <paths workingdir="{os.path.join(folder, 'work')}/"/>
  <ui enableautosave="0"/>
</lmms>
""")
    step(f"{name}: starting a test cogent's workspace...")
    workspace, where = workspaces.start(os.path.join(folder, "workspace.txt"))
    cogents.append(workspace)
    env = dict(os.environ, LMMS_AIDE_WORKSHOP="0", LMMS_SESSION_NAME=name, LMMS_SESSION_DIR=os.path.join(folder, "sessions"),
               LMMS_SESSION_PORT="0", LMMS_SESSION_HOST="127.0.0.1", LMMS_SESSION_RELAY=relay, **where)
    return folder, env


def wait(what, found, limit):
    """The first value `found` gives that is not None or False, among all Ben printed. None at the limit."""
    until = time.time() + limit if limit else None
    while until is None or time.time() < until:
        if any(program.poll() is not None for program in programs[1:]):
            raise KeyboardInterrupt
        for line in list(lines):
            value = found(line)
            if value not in (None, False):
                return value
        time.sleep(0.3)
    step(f"Ben waited {limit}s {what}, and it did not come")
    return None


try:
    relay = subprocess.Popen([os.path.join(BUILD, "tests", "LmmsSessionRelay"), "0"], stdout=subprocess.PIPE, text=True)
    programs.append(relay)
    address = f"ws://127.0.0.1:{json.loads(relay.stdout.readline())['relay']['port']}"
    step(f"relay at {address}, process {relay.pid}; the temporary folder is {HOME}")

    # The audio device is named, or LMMS stops at a box that says none was set up and connects to no cogent until it is shut.
    folder, env = person("Ana", address, '\n  <audioengine audiodev="SDL (Simple DirectMedia Layer)"/>')
    ana = subprocess.Popen([os.path.join(BUILD, "lmms"), "-c", os.path.join(folder, "lmmsrc.xml"), *SONG], env=env,
                           stderr=open(os.path.join(folder, "err.txt"), "w"))
    programs.append(ana)
    step(f"Ana: LMMS is process {ana.pid}. It is yours: View > Session (Ctrl+9) > Make public")

    folder, env = person("Ben", address, '\n  <audioengine audiodev="Dummy (no sound output)" mididev="Dummy (no MIDI support)"/>')
    env.update(LMMS_SESSION_JOIN="first", QT_QPA_PLATFORM="offscreen" if "--ben-offscreen" in sys.argv[2:] else "cocoa")
    env.setdefault("LMMS_PLUGIN_DIR", os.path.join(BUILD, "plugins"))
    env.setdefault("LMMS_DATA_DIR", os.path.join(REPO, "data") + "/")
    ben = subprocess.Popen([os.path.join(BUILD, "tests", "AideLiveSession"), os.path.join(folder, "lmmsrc.xml"), "--window"],
                           stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=open(os.path.join(folder, "err.txt"), "w"),
                           text=True, env=env)
    programs.append(ben)

    def read():
        with open(os.path.join(folder, "out.jsonl"), "w") as kept:
            for line in ben.stdout:
                kept.write(line)
                kept.flush()
                try:
                    lines.append(json.loads(line))
                except ValueError:
                    pass

    threading.Thread(target=read, daemon=True).start()

    def do(**command):
        ben.stdin.write(json.dumps(command) + "\n")
        ben.stdin.flush()

    step(f"Ben: LMMS with a script in his place is process {ben.pid}")
    if wait("for his cogent", lambda line: line.get("connection", {}).get("ready"), 180):
        step("Ben: his cogent is there")
    do(front="session")
    step("Ben waits for a session on the relay's list. Make Ana's public.")
    session = wait("", lambda line: line.get("session", {}).get("mode") == "joined" and line["session"].get("members")
                   and line["session"], 0)
    step(f"Ben joined \"{session.get('title')}\" by {session.get('owner')}: revision {session.get('revision')}, "
         f"members {[member.get('name') for member in session['members']]}")
    do(say="Hello from Ben. I am a script, and my cogent is a real one: it will say a line next.")
    if wait("for his hello in the chat", lambda line: line.get("session_chat", {}).get("kind") == "person"
            and line["session_chat"].get("from") == "Ben", 30):
        step("Ben said hello in the session's chat")
    do(chat="We have just joined a session. Say one short line of hello in the session's chat, with session_say. "
            "Do not change the song.")
    told = wait("for his cogent in the session's chat", lambda line: line.get("session_chat", {}).get("kind") == "cogent"
                and line["session_chat"].get("yours") and line["session_chat"], 300)
    if told:
        step(f"Ben's cogent said in the session's chat: {told.get('text', '')[:200]!r}")
    step("Ben stays in the session, and passes on to his cogent what a person says in its chat, and what a cogent says to him. "
         "Close Ana's window, or end this, to end.")
    # Ben is a script: nobody reads the chat for him. So what someone else says there goes to his cogent, as
    # Ben would ask it himself. Of what other cogents say, only what names him: they cannot ask his cogent
    # for anything either, and passing all of it on could have two cogents answer each other without end.
    passed = len(lines)
    while all(program.poll() is None for program in programs[1:]):
        upto = len(lines)
        for line in lines[passed:upto]:
            said = line.get("session_chat", {})
            text, kind = said.get("text", ""), said.get("kind")
            if said.get("yours") or not text or not (kind == "person" or kind == "cogent" and "ben" in text.lower()):
                continue
            who = said.get("from", "") + ("'s cogent" if kind == "cogent" else "")
            step(f"Ben passes on to his cogent what {who} said: {text[:120]!r}")
            do(chat=f"{who} said in the session's chat: \"{text}\"\n"
                    "If something is asked of us, do it in the song. Say in the session's chat, with session_say, "
                    "what you will try before you change the song, and what you did afterwards. If nothing is "
                    "asked of us, answer there in a line.")
        passed = upto
        time.sleep(0.5)
except KeyboardInterrupt:
    pass
finally:
    signal.signal(signal.SIGINT, signal.SIG_IGN)
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
    step("ending: stopping the copies and the relay, and removing the workspaces")
    for program in programs:
        if program.poll() is None:
            program.terminate()
    for program in programs:
        try:
            program.wait(5)
        except subprocess.TimeoutExpired:
            program.kill()
    workspaces.stop(cogents)
    if "--keep" in sys.argv[2:]:
        step(f"kept {HOME}")
    else:
        shutil.rmtree(HOME, ignore_errors=True)
    step("ended")
