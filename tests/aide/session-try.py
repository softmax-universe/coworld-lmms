#!/usr/bin/env python3
"""Two copies of LMMS and a session relay on this machine, for a person to try a session by hand.

    tests/aide/session-try.py BUILD_DIR [--keep]

Ana and Ben each get a window, a configuration and a projects folder of their own, under a temporary
folder: your own LMMS settings are neither read nor written. Both are told of the relay, so Ana's
Make public shows in Ben's list.

Whose cogent each has:
  Ana  yours, as `./build/lmms` has it (the credential `softmax login` saved, or SOFTMAX_TOKEN).
       With ANA_SOFTMAX_TOKEN, that account's; with ANA_SOFTMAX_TOKEN=none, no cogent.
  Ben  none (his Cogent window and Your cogent tab say "not connected"), unless BEN_SOFTMAX_TOKEN is the credential of another account (a test user): then that
       account's cogent, in its workspace.
Two copies must not share an account: a workspace has one LMMS at a time.

It ends when both windows are closed, or at Ctrl-C. Either way the relay and both copies are stopped
and the temporary folder is removed (kept with --keep, and its path printed).
"""
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import json
import time

if len(sys.argv) < 2 or sys.argv[1].startswith("-"):
    sys.exit(__doc__)
BUILD = os.path.abspath(sys.argv[1])
KEEP = "--keep" in sys.argv[2:]
HOME = tempfile.mkdtemp(prefix="lmms-session-try-")
programs = []


def teardown(*_):
    """Stops everything this started, and removes what it wrote."""
    signal.signal(signal.SIGINT, signal.SIG_IGN)
    for program in programs:
        if program.poll() is None:
            program.terminate()
    for program in programs:
        try:
            program.wait(5)
        except subprocess.TimeoutExpired:
            program.kill()
    if KEEP:
        print(f"kept {HOME}")
    else:
        shutil.rmtree(HOME, ignore_errors=True)
    sys.exit(0)


signal.signal(signal.SIGINT, teardown)
signal.signal(signal.SIGTERM, teardown)
signal.signal(signal.SIGHUP, teardown)

try:
    relay = subprocess.Popen([os.path.join(BUILD, "tests", "LmmsSessionRelay"), "0"], stdout=subprocess.PIPE, text=True)
    programs.append(relay)
    port = json.loads(relay.stdout.readline())["relay"]["port"]
    print(f"relay at ws://127.0.0.1:{port}")

    def copy(name, token):
        folder = os.path.join(HOME, name)
        os.makedirs(os.path.join(folder, "work"))
        with open(os.path.join(folder, "lmmsrc.xml"), "w") as config:
            config.write(f"""<?xml version="1.0"?>
<!DOCTYPE lmms-config-file>
<lmms>
  <app configured="1" disablebackup="1" openlastproject="0"/>
  <paths workingdir="{os.path.join(folder, 'work')}/"/>
  <ui enableautosave="0"/>
</lmms>
""")
        env = dict(os.environ, LMMS_SESSION_NAME=name, LMMS_SESSION_DIR=os.path.join(folder, "sessions"),
                   LMMS_SESSION_PORT="0", LMMS_SESSION_HOST="127.0.0.1",
                   LMMS_SESSION_RELAY=f"ws://127.0.0.1:{port}", LMMS_AIDE_WORKSHOP="0")
        if token == "none":
            # The Session window is part of the cogent's surface, so that stays on. It is pointed at a place
            # where nothing listens: the Cogent window says it is not connected, and nothing is asked of Softmax.
            env.update(AIDE_RELAY_URL="http://127.0.0.1:9", AIDE_WORKSPACE_ID="ws_none", SOFTMAX_TOKEN="none")
            cogent = "no cogent (its Cogent window says it is not connected)"
        elif token:
            env["SOFTMAX_TOKEN"] = token
            cogent = "the cogent of the account whose credential was given"
        else:
            cogent = "your own cogent"
        programs.append(subprocess.Popen([os.path.join(BUILD, "lmms"), "-c", os.path.join(folder, "lmmsrc.xml")],
                                         env=env, stderr=open(os.path.join(folder, "err.txt"), "w")))
        print(f"{name}: {cogent}")

    copy("Ana", os.environ.get("ANA_SOFTMAX_TOKEN", ""))
    copy("Ben", os.environ.get("BEN_SOFTMAX_TOKEN", "none"))
    print("In each: View > Session (Ctrl+9). Close both windows, or Ctrl-C here, to end.")
    while any(program.poll() is None for program in programs[1:]):
        time.sleep(0.5)
finally:
    teardown()
