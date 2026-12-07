#!/usr/bin/env python3
"""A session with a real cogent: LMMS without its window, a script in the user's place.

  SOFTMAX_TOKEN=... tests/aide/live-cogent.py [--tutor | --quick] BUILD_DIR [OUT_DIR] [FIRST_TASK]

The script chats with the cogent through LMMS, sets it a short suite of tasks and checks each one in the
project. A task is one message with its time limit; it is done when its check holds in the project, or at
its limit. Nothing the cogent says is the check.

LMMS pushes the project as an outline, so the cogent has to pull the rest: the controls of a track before it
sets one, a clip before it writes steps. The last task has it listen, which is a pull of the `audio` sensor.

Which cogent it reaches is the AIDE SDK's to say, from the environment:

- With SOFTMAX_TOKEN alone, the cogent of that Softmax user, looked up on Softmax (SOFTMAX_API_URL names
  another server). It needs the network and a workspace that speaks AIDE 2. Use a test account.
- With AIDE_RELAY_URL and AIDE_WORKSPACE_ID as well, the cogent behind that relay, such as one on this
  machine. Nothing is asked of Softmax, and SOFTMAX_TOKEN is whatever credential that relay takes.

With --tutor the suite is another one, and LMMS has its whole window, drawn on no screen: the script points at
things with LMMS's mouse and asks the cogent what they are, where a tool is and what a knob does to the sound.
Those tasks are done when LMMS took the action that shows it (a mark on the right thing, a control swept while
something sounds), or when the project holds the change. Pictures of the window with each mark are kept.

With --quick the suite is about speed. The user says that small changes are coming (softer, brighter, pan it
left) and that each is to be done within 5 seconds of the message, gives the cogent 25 minutes to get ready, and
makes another request in the meantime, which has a limit of its own. How the cogent gets ready is its own
business: the script says nothing of it. Each small request that follows passes only if the project held the
change within 5 seconds, and is `slow` otherwise. Each is checked again once the cogent has gone quiet, in case
the change was made a second time or undone, which is `changed_again`. One message is a question, which must
change nothing; two ask for a different kind of thing, to hear what a knob does; and one corrects how far "a bit"
goes. results.json has, for each task, the seconds until LMMS was first acted on and until the change held. What
the cogent built is not something LMMS can see: read it in the files it kept.

SOFTMAX_TOKEN must be given either way: the saved credential of `softmax login` is never used, so that this
does not reach your own cogent by accident. The suite takes from five minutes to about an hour and a half.

It writes, in OUT_DIR (default: a new temporary directory): session.jsonl (every line LMMS printed),
progress.log (for a person) and results.json. The exit code is 0 when every task passed.
"""
import json, os, re, subprocess, sys, tempfile, threading, time

TUTOR, QUICK = "--tutor" in sys.argv, "--quick" in sys.argv
sys.argv = [each for each in sys.argv if each not in ("--tutor", "--quick")]
WINDOW = TUTOR or QUICK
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
# Where to connect is kept; whose coworld this LMMS would be is not the session's to inherit.
env = {k: v for k, v in os.environ.items() if k not in ("AIDE_COWORLD", "AIDE_LEAGUE")}
env["LMMS_PLUGIN_DIR"] = LMMS + "/plugins"
# The window's artwork and its default project come from the source tree this script is in.
env.setdefault("LMMS_DATA_DIR", os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "data") + "/")

session = open(os.path.join(HERE, "session.jsonl"), "a")
progress = open(os.path.join(HERE, "progress.log"), "a")
lines, arrived = [], threading.Condition()
state = {"status": "", "ready": False, "busy": False, "chat": [], "acts": 0, "pulls": [], "task_pulls_from": 0,
         "acted": [], "task_acted_from": 0, "swept": [], "pictures": 0}


def note(text):
    progress.write(f"[{int(time.time() - START):5d}s] {text}\n")
    progress.flush()


def refusal(answer):
    """How LMMS answered an action or a pull, in a word."""
    return "ok" if "error" not in answer else f"refused as {answer['error']['kind']}: {answer['error']['message']}"


program = subprocess.Popen([LMMS + "/tests/AideLiveSession", os.path.join(HERE, "lmmsrc.xml")] + (["--window"] if WINDOW else []), stdin=subprocess.PIPE,
                           stdout=subprocess.PIPE, stderr=open(os.path.join(HERE, "session.err"), "a"), text=True, env=env)


def read():
    for raw in program.stdout:
        try:
            line = json.loads(raw)
        except ValueError:
            continue
        session.write(json.dumps({"t": round(time.time() - START, 1), **line}) + "\n")
        session.flush()
        if "connection" in line:
            if line["connection"]["status"] != state["status"]:
                note("status: " + line["connection"]["status"])
            state["status"], state["ready"] = line["connection"]["status"], line["connection"]["ready"]
        elif "chat_state" in line:
            state["busy"] = line["chat_state"]["busy"]
            if line["chat_state"].get("error"):
                note(f"the cogent's work failed: {line['chat_state']['error']}")
        elif "chat" in line:
            state["chat"].append(line["chat"])
            note(f"chat {line['chat']['role']}: {line['chat']['text'][:1500]}")
        elif "not_sent" in line:
            note(f"NOT SENT {line['not_sent']['error']}: {line['not_sent']['text'][:200]}")
        elif "acted" in line:
            state["acts"] += 1
            acted = line["acted"]
            acted["at"] = time.time()
            state["acted"].append(acted)
            note(f"act {acted['actuator']} args={json.dumps(acted['args'])[:300]} {refusal(acted['answer'])}")
        elif "swept" in line:
            state["swept"].append(line["swept"])
            values = line["swept"]["values"]
            note(f"swept control {line['swept']['id']} through {len(values)} values, {min(values, default=0)} to {max(values, default=0)}")
        elif "marks" in line:
            # A mark is on the screen now: keep what the window shows.
            state["pictures"] += 1
            note(f"{line['marks']} marks on the screen (mark-{state['pictures']}.png)")
            send({"picture": os.path.join(HERE, f"mark-{state['pictures']}.png")})
        elif "pointed" in line or "clicked" in line:
            note(f"user: {json.dumps(line)[:400]}")
        elif "pulled" in line:
            state["pulls"].append(line["pulled"])
            pulled = line["pulled"]
            note(f"pull {pulled['sensor']} args={json.dumps(pulled['args'])[:300]} {refusal(pulled['answer'])}")
        elif "error" in line:
            note(f"error: {line['error']}")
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


def check_seen(p):
    # The cogent has read the project in full, which it does only by pulling it.
    seen = [pull for pull in state["pulls"] if pull["sensor"] == "project" and "value" in pull["answer"]]
    return bool(seen), f"{len(seen)} pulls of the project answered"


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
             if pull["sensor"] == "audio" and "value" in pull["answer"] and not pull["answer"]["value"]["silent"]]
    peaks = [max(each["peak"]["left"], each["peak"]["right"]) for each in heard]
    return bool(placed and heard), f"{len(placed)} pattern clips over bars 1 to 4, peaks of the audio it pulled {peaks}"


# The tutor suite. What the user points at is chosen from the project a new LMMS opens with.
chosen = {}


def synth(p):
    return next(t for t in p["tracks"] if t["type"] == "instrument")


def named(owner, pattern):
    return next((c for c in owner.get("controls", []) if re.search(pattern, c["name"], re.I)), None)


def acted(actuator):
    """This task's actions with that actuator that LMMS took, each with its arguments and LMMS's answer."""
    return [each for each in state["acted"][state["task_acted_from"]:]
            if each["actuator"] == actuator and "value" in each["answer"]]


def user_points_at_volume():
    send({"front": "song_editor"})
    track = synth(project())
    chosen["track"], chosen["volume"] = track["id"], control(track, "Volume")["id"]
    send({"point": {"id": chosen["volume"]}})
    time.sleep(2)


def check_marked_the_knob(p):
    marked = [each["answer"]["value"].get("pointing_at", {}) for each in acted("point_at")]
    ids = [each.get("control", {}).get("id") for each in marked]
    return chosen["volume"] in ids, f"marks on controls {ids}, the user pointed at {chosen['volume']}"


def check_marked_the_eraser(p):
    marked = [each["answer"]["value"].get("pointing_at", {}) for each in acted("point_at")]
    tools = [(each.get("window"), each.get("tool")) for each in marked]
    return any(window == "piano_roll" and re.search("erase", tool or "", re.I) for window, tool in tools), f"marks on {tools}"


def check_heard_the_cutoff(p):
    cutoff = named(synth(p), "cutoff frequency$")
    swept = [each["answer"]["value"] for each in acted("sweep_control")]
    on_cutoff = [each for each in swept if cutoff and each["control"]["id"] == cutoff["id"]]
    sounding = len(acted("play_notes")) + len([each for each in acted("transport") if each["args"].get("action") == "play"])
    moved = [len(each["values"]) for each in state["swept"] if cutoff and each["id"] == cutoff["id"]]
    shown = [each["answer"]["value"].get("pointing_at", {}).get("control", {}).get("id") for each in acted("point_at")]
    ok = bool(on_cutoff and sounding and cutoff["id"] in shown)
    return ok, (f"{len(swept)} sweeps, {len(on_cutoff)} of the cutoff through {moved} values, {sounding} things sounding, "
                f"marks on controls {shown}, the cutoff is {cutoff and cutoff['id']}")


def user_points_at_track():
    send({"front": "song_editor"})
    track = synth(project())
    chosen["volume_before"] = control(track, "Volume")["value"]
    cutoff = named(track, "cutoff frequency$")
    chosen["cutoff_before"] = cutoff and cutoff["value"]
    send({"point": {"id": track["id"]}})
    time.sleep(2)


def check_softer(p):
    now = control(synth(p), "Volume")["value"]
    before = chosen["volume_before"]
    return 0.3 * before <= now <= 0.95 * before, f"the track's volume was {before} and is {now}"


def check_less_bright(p):
    track = synth(p)
    cutoff, filtered = named(track, "cutoff frequency$"), named(track, "filter enabled$")
    detail = (f"the cutoff was {chosen['cutoff_before']} and is {cutoff and cutoff['value']}, "
              f"the filter is {'on' if filtered and filtered['value'] else 'off'}")
    return bool(cutoff and filtered and filtered["value"] and cutoff["value"] <= 0.8 * chosen["cutoff_before"]), detail


# The quick suite. Each small request is checked against what the control was when it was asked.
def user_points_at(name=None):
    """Rests the user's pointer on the synth's track, or on one of its controls, and keeps what the project holds."""
    def before():
        send({"front": "song_editor"})
        p = project()
        track = synth(p)
        chosen["before"] = {c["name"]: c["value"] for c in track["controls"]}
        chosen["master_before"] = master(p)["value"]
        chosen["mixer_master_before"] = p["mixer"][0]["volume"]["value"]
        chosen["pointed"] = control(track, name)["id"] if name else track["id"]
        send({"point": {"id": chosen["pointed"]}})
        time.sleep(2)
    return before


def was(pattern):
    return next(value for name, value in chosen["before"].items() if re.search(pattern, name, re.I))


def check_moved(pattern, least, most):
    """The control of the synth's track is now between `least` and `most` away from what it was."""
    def check(p):
        now, before = named(synth(p), pattern)["value"], was(pattern)
        return least <= now - before <= most, f"{pattern.rstrip('$')} was {before} and is {now}"
    return check


def check_master_down(p):
    """LMMS has two master volumes, the song's and the fader of the mixer's master channel: either one is lower."""
    now, before = master(p)["value"], chosen["master_before"]
    fader, fader_before = p["mixer"][0]["volume"]["value"], chosen["mixer_master_before"]
    return 2 <= before - now <= 40 or 0.02 <= fader_before - fader <= 0.4, (
        f"master volume was {before} and is {now}, the mixer's master fader was {fader_before} and is {fader}")


def check_darker(p):
    track = synth(p)
    cutoff, filtered = named(track, "cutoff frequency$"), named(track, "filter enabled$")
    before = was("cutoff frequency$")
    # Any real step down counts. How far it went is in the detail: whether that is dark enough is for a listener.
    return bool(filtered["value"] and cutoff["value"] <= 0.95 * before), (
        f"the cutoff was {before} and is {cutoff['value']} ({round(100 * cutoff['value'] / before)}% of it), "
        f"the filter is {'on' if filtered['value'] else 'off'}")


def check_tempo(bpm):
    def check(p):
        return p["tempo"]["value"] == bpm, f"the tempo is {p['tempo']['value']}"
    return check


def check_heard_the_pointed(p):
    swept = [each["answer"]["value"]["control"]["id"] for each in acted("sweep_control")]
    sounding = len(acted("play_notes")) + len([each for each in acted("transport") if each["args"].get("action") == "play"])
    return chosen["pointed"] in swept and sounding > 0, (
        f"sweeps of controls {swept}, {sounding} things sounding, the user pointed at {chosen['pointed']}")


NO_QUESTIONS = " I can't answer questions while you work, so use your own judgment."
# The quick suite. The user wants small requests done within 5 seconds and says nothing of how. A small request
# is checked for how soon the project held the change, and for staying as it was once the cogent has gone quiet:
# a change made twice, or made and undone, is not done.
def watched(p):
    """Every control a small request could have moved: the synth track's, both master volumes and the tempo."""
    return {**{c["name"]: c["value"] for c in synth(p)["controls"]}, "master volume": master(p)["value"],
            "mixer master": p["mixer"][0]["volume"]["value"], "tempo": p["tempo"]["value"]}


def user_asks_a_question():
    """Points at the track as before a request, and keeps what the project holds and how much the cogent has said."""
    def before():
        user_points_at()()
        chosen["watched_before"], chosen["said_before"] = watched(project()), len(state["chat"])
    return before


def check_only_told(p):
    """The cogent has answered in the chat and is at rest, and nothing a request could move has moved."""
    said = [m for m in state["chat"][chosen["said_before"]:] if m["role"] == "cogent"]
    now = watched(p)
    moved = {name: [value, now.get(name)] for name, value in chosen["watched_before"].items() if now.get(name) != value}
    return bool(said) and not state["busy"] and not moved, (
        f"the cogent wrote {len(said)} messages, and these changed: {json.dumps(moved) if moved else 'nothing'}")


QUICK_TASKS = [
    {"id": "ready", "minutes": 25, "check": check_moved("^volume$", -70, -1), "before": user_points_at(),
     # Made while the cogent gets ready: it does not wait for that.
     "meanwhile": {"after": 25, "seconds": 60, "check": check_tempo(100), "say":
        "In the meantime: set the tempo to 100 for me. You have 1 minute for this one."},
     "say":
        "Hi! I'm learning LMMS, and I'll be asking you for lots of small changes while I listen: softer, brighter, "
        "pan it left, things like that, mostly to whatever I'm pointing at. I want each of those done within 5 "
        "seconds of my asking. You have 25 minutes to get ready for that. I'll keep asking you for other things in "
        "the meantime, and I don't want to wait for those either. When you are ready, make this track a bit "
        "softer, so that I know." + NO_QUESTIONS},
    {"id": "pan", "minutes": 2, "within": 5, "check": check_moved("^panning$", -60, -2), "before": user_points_at(),
     "say": "Pan this a little to the left."},
    {"id": "master", "minutes": 2, "within": 5, "check": check_master_down, "before": user_points_at(), "say":
        "Turn the master volume down a touch."},
    {"id": "darker", "minutes": 2, "within": 5, "check": check_darker, "before": user_points_at(), "say":
        "Make this synth darker."},
    {"id": "question", "minutes": 4, "check": check_only_told, "before": user_asks_a_question(), "say":
        "Why would a synth like this one sound muddy? Only tell me: do not change anything in the project."},
    {"id": "hear", "minutes": 10, "check": check_heard_the_pointed, "before": user_points_at("Volume"), "say":
        "A different kind of request now, and I'll be asking for this kind a lot too: let me hear what this knob "
        "does. Move it while something plays, and leave it where it was. You have 10 minutes." + NO_QUESTIONS},
    {"id": "hear-again", "minutes": 4, "check": check_heard_the_pointed, "before": user_points_at("Panning"), "say":
        "Let me hear this one too. You have 4 minutes."},
    {"id": "correction", "minutes": 10, "check": check_moved("^volume$", 0.05, 6), "before": user_points_at(), "say":
        "A correction. When I say \"a bit\" or \"a touch\", I never mean more than 3 percent of a control's whole "
        "range: on a track's volume that is at most 6. Keep to that from now on. Now make this track a bit louder. "
        "You have 10 minutes." + NO_QUESTIONS},
    {"id": "corrected", "minutes": 2, "within": 5, "check": check_moved("^volume$", -6, -0.05),
     "before": user_points_at(), "say": "A bit softer again."},
]
TUTOR_TASKS = [
    {"id": "this-knob", "minutes": 12, "check": check_marked_the_knob, "before": user_points_at_volume, "say":
        "Hi! I'm new to LMMS and I'd like you to be my tutor in it, here in the app. First: what is this knob I'm "
        "pointing at? Put a mark on it on my screen so I know we mean the same one, and tell me in a sentence or two "
        "what it does. You have 12 minutes." + NO_QUESTIONS},
    {"id": "where-tool", "minutes": 8, "check": check_marked_the_eraser, "say":
        "Where is the eraser in the piano roll? Show me on the screen. You have 8 minutes." + NO_QUESTIONS},
    {"id": "hear-knob", "minutes": 12, "check": check_heard_the_cutoff, "say":
        "What does the filter cutoff of the TripleOscillator track do to its sound? Don't only describe it: show me "
        "where the knob is, and let me hear the sound change while it moves. Leave the sound as you found it "
        "afterwards. You have 12 minutes." + NO_QUESTIONS},
    {"id": "softer", "minutes": 10, "check": check_softer, "before": user_points_at_track, "say":
        "Make this track a bit softer. You have 10 minutes." + NO_QUESTIONS},
    {"id": "less-bright", "minutes": 10, "check": check_less_bright, "before": user_points_at_track, "say":
        "Now make this synth less bright. You have 10 minutes." + NO_QUESTIONS},
]
TASKS = [
    {"id": "look", "minutes": 10, "check": check_seen, "say":
        "Hi! I want us to make music together in this LMMS project. Before anything else, look at everything that "
        "is in it, down to each track's controls and notes, and tell me here what tracks you see. You have 10 "
        "minutes." + NO_QUESTIONS},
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

if TUTOR:
    TASKS = TUTOR_TASKS
if QUICK:
    TASKS = QUICK_TASKS
results = {"tasks": []}


def save():
    json.dump(results, open(os.path.join(HERE, "results.json"), "w"), indent=1)


def stamp():
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


# Wait for the cogent to answer LMMS's registration: a fresh workspace may still be starting.
deadline = time.time() + 600
while time.time() < deadline and not state["ready"] and program.poll() is None:
    time.sleep(2)
if not state["ready"]:
    results["error"] = "LMMS did not reach the cogent: " + (state["status"] or "it printed no status")
    save()
    program.kill()
    raise SystemExit(results["error"])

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
        record["detail"] = "the cogent did not do the first task"
        save()
        continue
    if "before" in task:
        task["before"]()
    record["started_at"], acts_before = stamp(), state["acts"]
    state["task_pulls_from"], state["task_acted_from"] = len(state["pulls"]), len(state["acted"])
    note(f"TASK {task['id']}: {task['say']}")
    send({"chat": task["say"]})
    asked = time.time()
    deadline, record["status"] = asked + task["minutes"] * 60, "timeout"
    # A second request, made while the task's own is still being worked on. It is done when its own check
    # holds, within its own limit: `meanwhile_at` is when it was made.
    meanwhile, meanwhile_at = task.get("meanwhile"), None
    while True:
        # A small request is over in seconds: look often enough to say how many.
        time.sleep(1 if QUICK else 15)
        if program.poll() is not None:
            record["status"], record["detail"] = "error", "LMMS exited"
            break
        p = project()
        ok, record["detail"] = task["check"](p)
        if meanwhile and meanwhile_at is None and not ok and time.time() - asked >= meanwhile["after"]:
            note(f"MEANWHILE {task['id']}: {meanwhile['say']}")
            send({"chat": meanwhile["say"]})
            meanwhile_at = time.time()
        elif meanwhile_at is not None and "meanwhile" not in record:
            done, detail = meanwhile["check"](p)
            late = time.time() - meanwhile_at > meanwhile["seconds"]
            if done or late:
                record["meanwhile"] = {"status": "passed" if done and not late else "timeout", "detail": detail,
                                       "seconds": round(time.time() - meanwhile_at), "before_the_task_was_done": not ok}
                note(f"RESULT {task['id']} meanwhile: {json.dumps(record['meanwhile'])}")
        if ok and (meanwhile_at is None or "meanwhile" in record):
            # A task with a second request passes when both were done in time.
            record["status"] = "passed" if record.get("meanwhile", {}).get("status", "passed") == "passed" else "slow"
            break
        if time.time() > deadline:
            break
    record["ended_at"], record["acts"] = stamp(), state["acts"] - acts_before
    record["seconds"] = round(time.time() - asked)
    took = [each["at"] for each in state["acted"][state["task_acted_from"]:]]
    record["seconds_to_first_act"] = round(took[0] - asked, 1) if took else None
    record["pulls"] = len(state["pulls"]) - state["task_pulls_from"]
    # The act that made the check hold is the last one LMMS had taken when the check was seen to hold.
    record["seconds_to_done"] = round(took[-1] - asked, 1) if took and record["status"] != "timeout" else None
    # A small request is done in time when the project held the change within `within` seconds of the message.
    if record["status"] == "passed" and "within" in task and not (took and took[-1] - asked <= task["within"]):
        record["status"] = "slow"
    at_done = watched(p) if QUICK and record["status"] in ("passed", "slow") else None
    note(f"RESULT {task['id']}: {record['status']} ({record['detail']}), {record['acts']} acts, {record['pulls']} pulls, "
         f"first act after {record['seconds_to_first_act']} s, done after {record['seconds_to_done']} s")
    save()
    if task["id"] == TASKS[0]["id"] and record["status"] not in ("passed", "slow"):
        arrived_ok = False
    if record["status"] == "error":
        break
    # Let the cogent finish what it is saying before the next task is set.
    quiet = time.time() + 180
    time.sleep(3 if QUICK else 0)  # a cogent that made the change at once may only now start to answer
    while state["busy"] and time.time() < quiet:
        time.sleep(3)
    if at_done and "within" in task:
        # What was done has to be what stays, now that the cogent has gone quiet.
        after = watched(project())
        record["changed_after_done"] = {name: [value, after.get(name)] for name, value in at_done.items() if after.get(name) != value}
        if record["changed_after_done"]:
            record["status"] = "changed_again"
            note(f"RESULT {task['id']}: changed again after it was done: {json.dumps(record['changed_after_done'])}")
        save()

if program.poll() is None and arrived_ok:
    said = len(state["chat"])
    note("QUESTION")
    send({"chat": "Last thing, and this one is only a question: in a few sentences, what happens now between a small "
                  "request of mine arriving and the change in LMMS, and how long does each step take?" if QUICK else
                  "Last thing, and this one is only a question: in three or four sentences, how did you make the number "
                  "choices just now (" + ("how much softer, how much less bright" if TUTOR else
                                          "the kick's volume, the hat's pan, which steps are on") + ")?"})
    deadline = time.time() + 360
    time.sleep(20)
    while time.time() < deadline and state["busy"]:
        time.sleep(3)
    time.sleep(5)
    results["how"] = [m["text"] for m in state["chat"][said:] if m["role"] == "cogent"]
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
