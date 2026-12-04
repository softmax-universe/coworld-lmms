#!/usr/bin/env python3
"""A session with a real cogent: LMMS without its window, a script in the user's place.

  SOFTMAX_TOKEN=... tests/aide/live-cogent.py BUILD_DIR [OUT_DIR] [FIRST_TASK]

The script chats with the cogent through LMMS, sets it a short suite of tasks and checks each one in the
project. A task is one message with its time limit; it is done when its check holds in the project, or at
its limit. Nothing the cogent says is the check.

LMMS pushes the project as an outline, so the cogent has to pull the rest: the controls of a track before it
sets one, a clip before it writes steps. The last task has it listen, which is a pull of the `audio` sensor.
Both need a workspace whose harness has `aide pull` and a relay that takes `surface.pull`.

It needs the network and the token of a Softmax user whose workspace is running, given in SOFTMAX_TOKEN:
the saved credential of `softmax login` is never used, so that this does not reach your own cogent by
accident. Use a test account. The suite takes from five minutes to about an hour and three quarters.

It writes, in OUT_DIR (default: a new temporary directory): session.jsonl (every line LMMS printed),
progress.log (for a person) and results.json. The exit code is 0 when every task passed.
"""
import json, os, subprocess, sys, tempfile, threading, time

if len(sys.argv) < 2 or not os.environ.get("SOFTMAX_TOKEN"):
    sys.exit(__doc__)
LMMS = os.path.abspath(sys.argv[1])
HERE = os.path.abspath(sys.argv[2]) if len(sys.argv) > 2 else tempfile.mkdtemp(prefix="lmms-live-cogent-")
FIRST = sys.argv[3] if len(sys.argv) > 3 else None
os.makedirs(os.path.join(HERE, "work"), exist_ok=True)
START = time.time()

# A configuration of its own, so the user's LMMS settings are neither read nor written.
with open(os.path.join(HERE, "lmmsrc.xml"), "w") as config:
    config.write(f"""<?xml version="1.0"?>
<!DOCTYPE lmms-config-file>
<lmms>
  <app configured="1" nommpz="1" disablebackup="1" openlastproject="0"/>
  <audioengine audiodev="Dummy (no sound output)" mididev="Dummy (no MIDI support)"/>
  <paths workingdir="{os.path.join(HERE, 'work')}/"/>
  <ui enableautosave="0"/>
</lmms>
""")
env = {k: v for k, v in os.environ.items() if not k.startswith("AIDE_")}
env["LMMS_PLUGIN_DIR"] = LMMS + "/plugins"

session = open(os.path.join(HERE, "session.jsonl"), "a")
progress = open(os.path.join(HERE, "progress.log"), "a")
lines, arrived = [], threading.Condition()
state = {"status": "", "busy": False, "chat": [], "acts": 0, "pulls": [], "task_pulls_from": 0}


def note(text):
    progress.write(f"[{int(time.time() - START):5d}s] {text}\n")
    progress.flush()


program = subprocess.Popen([LMMS + "/tests/AideLiveSession", os.path.join(HERE, "lmmsrc.xml")], stdin=subprocess.PIPE,
                           stdout=subprocess.PIPE, stderr=open(os.path.join(HERE, "session.err"), "a"), text=True, env=env)


def read():
    for raw in program.stdout:
        try:
            line = json.loads(raw)
        except ValueError:
            continue
        session.write(json.dumps({"t": round(time.time() - START, 1), **line}) + "\n")
        session.flush()
        if "status" in line:
            state["status"] = line["status"]
            note("status: " + line["status"])
        elif "busy" in line:
            state["busy"] = line["busy"]
        elif "chat" in line:
            state["chat"].append(line["chat"])
            note(f"chat {line['chat']['role']} {line['chat']['name']!r}: {line['chat']['text'][:1500]}")
        elif "acted" in line:
            state["acts"] += 1
            action, answer = line["acted"]["action"], line["acted"]["answer"]
            names = [a.get("actuator") for a in action.get("actions", [])] or [action.get("actuator")]
            failed = answer.get("error") or next((r.get("error") for r in answer.get("results", []) if not r.get("ok")), "")
            note(f"act {names} args={json.dumps(action.get('args', ''))[:300]} ok={answer.get('ok')} {failed}")
        elif "pulled" in line:
            query, answer = line["pulled"]["query"], line["pulled"]["answer"]
            state["pulls"].append({"sensor": query.get("sensor"), "args": query.get("args", {}), "answer": answer})
            note(f"pull {query.get('sensor')} args={json.dumps(query.get('args', {}))[:300]} ok={answer.get('ok')} "
                 f"{answer.get('error', '')}")
        with arrived:
            lines.append(line)
            arrived.notify_all()


threading.Thread(target=read, daemon=True).start()


def send(command):
    program.stdin.write(json.dumps(command) + "\n")
    program.stdin.flush()


def project():
    with arrived:
        seen = len(lines)
        send({"project": True})
        deadline = time.time() + 30
        while time.time() < deadline:
            for line in lines[seen:]:
                if "project" in line:
                    return line["project"]
            arrived.wait(1)
    raise SystemExit("LMMS did not print its project")


def control(owner, name):
    for c in owner.get("controls", []):
        if c["name"] == name or c["name"].endswith("> " + name):
            return c
    return None


def steps(track):
    """The note positions of the track's first clip that has notes, within a bar."""
    for clip in track.get("clips", []):
        if clip.get("notes"):
            return sorted({n["pos"] % 192 for n in clip["notes"]})
    return []


def pattern_tracks(p):
    return [t for t in p["patterns"]["tracks"] if t["type"] == "instrument"]


def kick(p):
    return next((t for t in pattern_tracks(p) if steps(t) == [0, 48, 96, 144]), None)


def hat(p):
    return next((t for t in pattern_tracks(p) if steps(t) == [24, 72, 120, 168]), None)


def check_ready(p):
    # LMMS says so itself: the status line names a missing policy until an event is accepted.
    # A reconnection shows the same line for a moment before its first push is refused, so look twice.
    if state["status"] != "Connected to your cogent.":
        return False, state["status"]
    time.sleep(20)
    return state["status"] == "Connected to your cogent.", state["status"]


def check_kick(p):
    k = kick(p)
    found = [(t["name"], steps(t)) for t in pattern_tracks(p)]
    return p["tempo"]["value"] == 124 and k is not None, f"tempo {p['tempo']['value']}, pattern tracks {found}"


def check_hat(p):
    h = hat(p)
    found = [(t["name"], t.get("instrument"), steps(t)) for t in pattern_tracks(p)]
    return h is not None and kick(p) is not None, f"pattern tracks {found}"


def check_mix(p):
    k, h = kick(p), hat(p)
    if not k or not h:
        return False, "the kick or the hat is no longer there"
    volume, pan = control(k, "Volume"), control(h, "Panning")
    detail = f"kick volume {volume and volume['value']}, hat panning {pan and pan['value']}"
    return bool(volume and pan and 55 <= volume["value"] <= 80 and 5 <= pan["value"] <= 50), detail


def master(p):
    return next(c for c in p["controls"] if c["name"] == "Master volume")


def user_turns_master_down():
    m = master(project())
    send({"set": {"id": m["id"], "value": 35}})
    note(f"user: set Master volume {m['value']} -> 35")
    time.sleep(5)


def check_restored(p):
    return master(p)["value"] == 100, f"master volume {master(p)['value']}"


def check_heard(p):
    # The pattern is in the song from its start for four bars, and the cogent pulled audio that was not silent,
    # which it can only be once the pattern is there.
    placed = [c for t in p["tracks"] if t["type"] == "pattern" for c in t.get("clips", [])
              if c["start"] == 0 and c["length"] >= 4 * p["ticks_per_bar"]]
    heard = [pull["answer"]["value"] for pull in state["pulls"][state["task_pulls_from"]:]
             if pull["sensor"] == "audio" and pull["answer"].get("ok") and not pull["answer"]["value"]["silent"]]
    peaks = [max(each["peak"]["left"], each["peak"]["right"]) for each in heard]
    return bool(placed and heard), f"{len(placed)} pattern clips over bars 1 to 4, peaks of the audio it pulled {peaks}"


NO_QUESTIONS = " I can't answer questions while you work, so use your own judgment."
TASKS = [
    {"id": "setup", "minutes": 25, "check": check_ready, "say":
        "Hi! I want us to make music together in this LMMS project. Before anything else, set yourself up so that you "
        "can see the project and change it when I ask you here in the chat: right now LMMS's events are refused, because "
        "you have no policy for it. Two things matter to me. First, it should keep working for the rest of our session, "
        "so that each time I ask for something you can act on it within a minute or two. Second, for choices that are "
        "one number on a grid (a volume, a pan, a tempo, which of sixteen steps are on), have your policy ask a small "
        "fast decision model (aide complete --model) with the range and the step, and keep the slow agent for deciding "
        "what to build. You have 25 minutes. Tell me here when you are ready." + NO_QUESTIONS},
    {"id": "kick", "minutes": 15, "check": check_kick, "say":
        "Set the tempo to 124 BPM, and in the pattern editor make the Kicker track play on every quarter note of the "
        "bar: a four-on-the-floor kick. You have 15 minutes. Tell me here when it is done." + NO_QUESTIONS},
    {"id": "hat", "minutes": 15, "check": check_hat, "say":
        "Now add a closed hi-hat from LMMS's sample library as a new track in the pattern editor, playing on the "
        "off-beats: the 'and' of each beat. Leave the kick as it is. You have 15 minutes. Tell me here when it is "
        "done." + NO_QUESTIONS},
    {"id": "mix", "minutes": 12, "check": check_mix, "say":
        "The kick is too loud against the hat. Bring the kick track's volume down by about a third, and pan the "
        "hi-hat track a little to the right, not hard right. You have 12 minutes. Tell me here when it is done."
        + NO_QUESTIONS},
    {"id": "user-change", "minutes": 12, "check": check_restored, "before": user_turns_master_down, "say":
        "I just changed one setting in the project by hand. Tell me which one it was and what it was before, and "
        "put it back. You have 12 minutes." + NO_QUESTIONS},
    {"id": "listen", "minutes": 15, "check": check_heard, "say":
        "Put the drum pattern into the song so that it plays for bars 1 to 4. Then listen to bar 1 of the whole mix "
        "yourself, without playing it out loud to me, and tell me how loud its peak is. You have 15 minutes."
        + NO_QUESTIONS},
]

results = {"tasks": []}


def save():
    json.dump(results, open(os.path.join(HERE, "results.json"), "w"), indent=1)


def stamp():
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


# Wait for the connection: a fresh workspace may still be starting.
deadline = time.time() + 600
while time.time() < deadline and not state["status"].startswith("Connected"):
    time.sleep(2)
if not state["status"].startswith("Connected"):
    results["error"] = "LMMS did not connect: " + state["status"]
    save()
    raise SystemExit(results["error"])
time.sleep(45)  # The first pushes are refused and the status says so, before the first task is set.

first = FIRST or TASKS[0]["id"]
started = False
arrived_ok = True
for task in TASKS:
    started = started or task["id"] == first
    if not started:
        continue
    record = {"id": task["id"], "status": "skipped", "started_at": None, "ended_at": None, "detail": ""}
    results["tasks"].append(record)
    if not arrived_ok:
        record["detail"] = "the cogent has no policy for LMMS"
        save()
        continue
    if "before" in task:
        task["before"]()
    record["started_at"], acts_before = stamp(), state["acts"]
    state["task_pulls_from"] = len(state["pulls"])
    note(f"TASK {task['id']}: {task['say']}")
    send({"chat": task["say"]})
    deadline, record["status"] = time.time() + task["minutes"] * 60, "timeout"
    while True:
        time.sleep(15)
        if program.poll() is not None:
            record["status"], record["detail"] = "error", "LMMS exited"
            break
        ok, record["detail"] = task["check"](project())
        if ok:
            record["status"] = "passed"
            break
        if time.time() > deadline:
            break
    record["ended_at"], record["acts"] = stamp(), state["acts"] - acts_before
    record["pulls"] = len(state["pulls"]) - state["task_pulls_from"]
    note(f"RESULT {task['id']}: {record['status']} ({record['detail']}), {record['acts']} acts, {record['pulls']} pulls")
    save()
    if task["id"] == "setup" and record["status"] != "passed":
        arrived_ok = False
    if record["status"] == "error":
        break
    # Let the cogent finish what it is saying before the next task is set.
    quiet = time.time() + 180
    while state["busy"] and time.time() < quiet:
        time.sleep(3)

if program.poll() is None and arrived_ok:
    said = len(state["chat"])
    note("QUESTION")
    send({"chat": "Last thing, and this one is only a question: in three or four sentences, how did you make the number "
                  "choices just now (the kick's volume, the hat's pan, which steps are on)? Which model decided what?"})
    deadline = time.time() + 360
    time.sleep(20)
    while time.time() < deadline and state["busy"]:
        time.sleep(3)
    time.sleep(5)
    results["how"] = [m["text"] for m in state["chat"][said:] if m["role"] == "assistant"]
    results["final_project"] = project()
    save()

note("END")
try:
    send({"quit": True})
    program.wait(timeout=20)
except Exception:
    program.kill()
print(json.dumps({"out": HERE, "tasks": {t["id"]: t["status"] for t in results["tasks"]}}))
sys.exit(0 if results["tasks"] and all(t["status"] == "passed" for t in results["tasks"]) else 1)
