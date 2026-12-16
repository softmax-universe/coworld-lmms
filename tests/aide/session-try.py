#!/usr/bin/env python3
"""Two copies of LMMS and a session relay on this machine, for a person to try a session by hand.

    tests/aide/session-try.py BUILD_DIR [--test-cogent | --test-cogents] [--keep]
    tests/aide/session-try.py BUILD_DIR --join ws://HOST:PORT [--name NAME] [--no-cogent] [--keep]

Ana and Ben each get a window, a configuration and a projects folder of their own, under a temporary
folder: your own LMMS settings are neither read nor written. Both are told of the relay, so Ana's
Make public shows in Ben's list.

Whose cogent each has:
  Ana  yours, as `./build/lmms` has it (the credential `softmax login` saved, or SOFTMAX_TOKEN).
       With ANA_SOFTMAX_TOKEN, that account's; with ANA_SOFTMAX_TOKEN=none, no cogent.
  Ben  none (his Cogent window and Your cogent tab say "not connected"), unless BEN_SOFTMAX_TOKEN is the credential of another account (a test user): then that
       account's cogent, in its workspace.
  --test-cogent   Ben has a real cogent in a workspace made for this run, which belongs to no account
                  (test-workspace.py; see workspaces.py for what that needs).
  --test-cogents  Ana has one too, and your own cogent is left alone.
Two copies must not share an account: a workspace has one LMMS at a time.

With --join it adds one person to a relay that is already there, as the one an earlier run printed: one
copy of LMMS, called Ben unless --name says otherwise, with a test cogent in a workspace made for this run
(none with --no-cogent). It joins the first session that relay lists, as soon as there is one. It starts no
relay and stops only what it started: that copy, its workspace and its temporary folder.

It ends when both windows are closed, or at Ctrl-C. Either way the relay and both copies are stopped
and the temporary folder is removed (kept with --keep, and its path printed). A test cogent's workspace
is removed with it: its container, its volume and all the cogent wrote there.
"""
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import json
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import workspaces  # noqa: E402

if len(sys.argv) < 2 or sys.argv[1].startswith("-"):
    sys.exit(__doc__)
BUILD = os.path.abspath(sys.argv[1])
KEEP = "--keep" in sys.argv[2:]


def named(option):
    """What follows `option` on the command line, or nothing."""
    rest = sys.argv[2:]
    if option not in rest:
        return ""
    if rest.index(option) + 1 == len(rest):
        sys.exit(__doc__)
    return rest[rest.index(option) + 1]


JOIN = named("--join")
TEST_BEN = "--test-cogent" in sys.argv[2:] or "--test-cogents" in sys.argv[2:]
TEST_ANA = "--test-cogents" in sys.argv[2:]
cogents = []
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
    workspaces.stop(cogents)
    if KEEP:
        print(f"kept {HOME}")
    else:
        shutil.rmtree(HOME, ignore_errors=True)
    sys.exit(0)


signal.signal(signal.SIGINT, teardown)
signal.signal(signal.SIGTERM, teardown)
signal.signal(signal.SIGHUP, teardown)

try:
    if JOIN:
        address = JOIN
    else:
        relay = subprocess.Popen([os.path.join(BUILD, "tests", "LmmsSessionRelay"), "0"], stdout=subprocess.PIPE, text=True)
        programs.append(relay)
        address = f"ws://127.0.0.1:{json.loads(relay.stdout.readline())['relay']['port']}"
    print(f"relay at {address}", flush=True)
    copies = []

    def copy(name, token, test=False, join=""):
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
                   LMMS_SESSION_RELAY=address, LMMS_AIDE_WORKSHOP="0")
        if join:
            env["LMMS_SESSION_JOIN"] = join
        if test:
            print(f"{name}: starting a test cogent's workspace...", flush=True)
            workspace, where = workspaces.start(os.path.join(folder, "workspace.txt"))
            cogents.append(workspace)
            env.update(where)
            cogent = "a test cogent in a workspace of its own, made for this run"
        elif token == "none":
            # The Session window is part of the cogent's surface, so that stays on. It is pointed at a place
            # where nothing listens: the Cogent window says it is not connected, and nothing is asked of Softmax.
            env.update(AIDE_RELAY_URL="http://127.0.0.1:9", AIDE_WORKSPACE_ID="ws_none", SOFTMAX_TOKEN="none")
            cogent = "no cogent (its Cogent window says it is not connected)"
        elif token:
            env["SOFTMAX_TOKEN"] = token
            cogent = "the cogent of the account whose credential was given"
        else:
            cogent = "your own cogent"
        copies.append(subprocess.Popen([os.path.join(BUILD, "lmms"), "-c", os.path.join(folder, "lmmsrc.xml")],
                                       env=env, stderr=open(os.path.join(folder, "err.txt"), "w")))
        programs.append(copies[-1])
        print(f"{name}: {cogent}; LMMS is process {copies[-1].pid}, and what it says is in {folder}/err.txt", flush=True)

    if JOIN:
        copy(named("--name") or "Ben", "none", "--no-cogent" not in sys.argv[2:], "first")
        print("It joins the first session the relay lists. Close its window, or end this, to end.", flush=True)
    else:
        copy("Ana", os.environ.get("ANA_SOFTMAX_TOKEN", ""), TEST_ANA)
        copy("Ben", os.environ.get("BEN_SOFTMAX_TOKEN", "none"), TEST_BEN)
        print("In each: View > Session (Ctrl+9). Close both windows, or Ctrl-C here, to end.")
    while any(program.poll() is None for program in copies):
        time.sleep(0.5)
finally:
    teardown()
