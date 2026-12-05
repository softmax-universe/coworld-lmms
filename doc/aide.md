# LMMS as a surface of a Softmax cogent

This fork of [LMMS](https://lmms.io) connects to the user's Softmax cogent, so the two make music together in
one project. The cogent sees the whole project and what the user does in it, can hear any part of it, and can
change anything a person at the mouse could. The user writes to the cogent in a chat window inside LMMS (View > Cogent, or Ctrl+8).

A cogent cannot connect to a desktop program itself, so LMMS connects to the cogent's workspace through the
AIDE relay, with the Qt client of the [AIDE SDK](https://github.com/softmax-universe/aide-sdk) in
`src/3rdparty/aide-sdk`. Everything the cogent learns and does goes over that one connection: LMMS reads its own
state and applies the cogent's actions to its own model. It never records the screen, and it sends no keys or
mouse clicks in either direction.

## Build and run

Build as upstream LMMS, with Qt WebSockets installed and the submodule fetched. On macOS:

```sh
git submodule update --init --recursive
brew bundle install
cmake -S . -B build -G Ninja -DWANT_QT6=ON -DCMAKE_PREFIX_PATH=/opt/homebrew
cmake --build build
./build/lmms
```

The configure summary's `Softmax cogent (AIDE)` line says whether the surface is built. `-DWANT_AIDE=OFF`
builds plain LMMS.

Sign-in is the SDK's: LMMS uses the credential that `softmax login` saved in `~/.softmax/credentials.yaml`, or
`SOFTMAX_TOKEN`. There is no sign-in inside LMMS. The chat window's status line says where the connection is.

| Variable | Meaning |
| --- | --- |
| `SOFTMAX_API_URL`, `SOFTMAX_TOKEN` | The SDK's: another server, another credential. |
| `AIDE_COWORLD`, `AIDE_LEAGUE` | The coworld upload and league the sessions are about. Without them the sessions are about the workspace, and the cogent's policy for LMMS lives in its general area. |
| `AIDE_WORKSPACE_ID` | A workspace to connect to without looking one up. |
| `LMMS_AIDE=0` | Do not connect. |

## How it is put together

| File | What it is |
| --- | --- |
| `src/aide/AideSurface.{h,cpp}` | The connection, the two sessions, the chat, and a registry of sensors and actuators. It knows nothing about music. |
| `src/aide/AideSensors.cpp` | Registers the sensors, and turns undo checkpoints into the user's actions. |
| `src/aide/AideAudio.cpp` | The `audio` sensor: renders some bars of one mixer channel when the cogent pulls it. |
| `src/aide/AideView.cpp` | The `view` sensor: the open windows and what is selected in them. |
| `src/aide/AideActuators.cpp` | Registers the actuators. |
| `src/aide/AideDescribe.{h,cpp}` | The project as JSON. |
| `src/aide/AideChatView.{h,cpp}` | The chat window. The user's messages are on the right in the theme's selection colour, the cogent's on the left. On each connection the chat is read back from the workspace, the newest thousand records of it, oldest at the top. |

The parts of LMMS offer what they have with closures:

```cpp
surface.registerSensor("transport", "Playback: ...", 1000, [] { return aide::describeTransport(); });
surface.registerReader("project", params, [](const QJsonObject& args, AideSurface::Answer answer) { ... });
surface.registerPulledSensor("audio", "What some bars sound like: ...", params, reader);
surface.registerActuator("undo", "Undoes the last change ...", {}, [](const QJsonObject&) { ... });
```

A sensor's closure returns what is pushed. A reader answers a pull of that sensor with arguments, at once or
when the reading is ready, and a pulled sensor has only a reader.

Outside `src/aide` the fork changes little: a checkpoint observer on `ProjectJournal`, two accessors on
`EffectChain`, a tap on one channel of `Mixer`, a range for `Song`'s export, the window's menu entry and
toolbar button, and the build files.

### Everything has an id

Every track, clip, effect and control in LMMS is a journalling object with an id that is unique in the project.
The surface addresses everything by that id. Ids last until the project is closed.

Every knob, fader, switch and list in LMMS, in any instrument or effect, is an `AutomatableModel` with a value,
a minimum, a maximum and a step. The `project` sensor lists them all as controls, and one actuator,
`set_control`, sets any of them. So a plugin needs no code here to be seen and played.

### The user's actions

LMMS takes an undo checkpoint of an object just before each deliberate edit of it, whatever widget, shortcut or
menu the edit came from. The surface observes checkpoints, so one action of the user's is one event in the
program's own terms: this control went from 100 to 60, this clip now holds these notes. What the cogent's own
actuators change is checkpointed too, so the user can undo it, and is left out of the user's actions.

## On the wire

LMMS opens a `user` session for the chat and a `surface` session for the rest, registers a `client_guide`, and
then sends `surface.event`s and takes `surface.act`s and `surface.pull`s, as the AIDE 1.0.0 contract has them.
A pull reads and an action changes. LMMS refuses either sent as the other.

Events, in `data`:

```json
{"kind": "affordances", "app": "lmms",
 "sensors": [{"name", "description", "reports", "enabled", "min_interval_ms", "pull", "args"}],
 "actuators": [{"name", "description", "params"}]}
{"kind": "sensor", "sensor": "project", "seq": 3, "reports": "state", "value": {}}
{"kind": "sensor", "sensor": "user_action", "seq": 7, "reports": "events", "value": {"events": [{}]}}
```

`affordances` is both lists, sent once per connection and again when the workspace's backend returns. An
actuator's `params` are JSON Schema properties; a numeric one has `minimum`, `maximum` and `multipleOf`. A
sensor's `reports` is `state`, `events`, or `request` for one that is never pushed. `pull` is true when the
cogent can ask for it, and `args` are the arguments such a pull takes, described as an actuator's `params` are.

Actions, in `data`, answered in the result's `data`:

```json
{"kind": "actuate", "actuator": "set_control", "args": {"id": 1234, "value": 80}}
{"ok": true, "result": {"id": 1234, "name": "Bass > Volume", "value": 80, "min": 0, "max": 200, "step": 0.1}}

{"kind": "actuate", "actions": [{"actuator": "...", "args": {}}, {"actuator": "...", "args": {}}]}
{"ok": true, "results": [{"actuator": "...", "ok": true, "result": {}}]}
```

A failed actuator answers `{"ok": false, "error": "why"}`; a list of actions stops at the first that fails. An
action that is not an `actuate` is answered with a JSON-RPC error.

Pulls, in `data`, answered in the result's `data`:

```json
{"sensor": "project", "args": {"track": 1234, "bars": [5, 8]}}
{"ok": true, "sensor": "project", "value": {}}

{"sensor": "audio", "args": {"mixer_channel": 0, "bars": [1, 2]}}
{"ok": true, "sensor": "audio", "value": {"format": "ogg", "mime": "audio/ogg", "seconds": 3.4, "bytes": 21034,
 "base64": "T2dnUw...", "peak": {"left": 0.87, "right": 0.87}, "rms": {"left": 0.4, "right": 0.4}, "silent": false}}
```

The reading is the reply to the request: nothing is delivered later as an event. A pull that cannot be
answered gets `{"ok": false, "sensor", "error": "why"}`, and data that is not a pull gets a JSON-RPC error. A
pull changes nothing in the project, so the cogent may send one again. A reading over the relay's message
limit is refused as `too_large`, never cut short. A sensor that reports a state and takes no arguments, such
as `transport`, is pulled for what it would push. Bars are counted from 1, as LMMS shows them.

### Sensors

| Sensor | Reports | When |
| --- | --- | --- |
| `project` | Pushed as an outline: tempo, time signature, every track with its id, name, instrument and number of clips, the pattern editor's tracks, the mixer's channels with volume, mute, solo and sends. | On connection and after any change, at most four times a second. |
| `project`, pulled | The rest: the controls of tracks, instruments and effects, and clips with their notes, samples and automation points. `track`, `clip` or `mixer_channel` asks for that one thing, `bars` for what lies in a range of bars, `detail` for less (`everything`, `no_notes`, `no_controls`, `outline`). Without arguments: the whole project. | When asked. |
| `audio` | Some bars of one mixer channel, or of the master, rendered off-line: Ogg Vorbis (or WAV) as base64, with the peak and RMS level of each side. At most 60 seconds and 700,000 bytes. Refused while LMMS plays. | When asked. Never pushed. |
| `user_action` | The user's edits as `{change, object, before}`. An object the user is still changing, such as a knob they hold or a clip they drag, is told again each time it has changed. | In batches, at most four times a second. |
| `transport` | Playing or not, mode, position in ticks. | On start, stop and jump, and once a second while playing. |
| `levels` | Peak level of each mixer channel. Off until `configure_sensor` turns it on. | Once a second while playing, or as often as four times a second when `configure_sensor` says so. |
| `library` | Instrument and effect plugins, and the samples and presets that came with LMMS. | Once per connection. |
| `view` | What the user has in front of them: the open windows with the front one first, and what each open editor shows. | Each time it changes, at most four times a second. |

The `view` sensor is what "this clip" or "what I selected" in the chat refers to. Its value, for example:

```json
{
  "windows": [
    {"window": "cogent_chat", "title": "Cogent"},
    {"window": "piano_roll", "title": "Piano-Roll - Bass"},
    {"window": "song_editor", "title": "Song-Editor"},
    {"window": "mixer", "title": "Mixer"}
  ],
  "song_editor": {"bars": [1, 12], "selected_clips": [], "selected_clip_count": 0},
  "piano_roll": {
    "clip": {"id": 8417471, "kind": "midi", "form": "melody", "start": 0, "length": 192, "muted": false,
             "note_count": 3, "track": {"id": 8402414, "name": "Bass"}},
    "selected_notes": [{"pos": 48, "len": 48, "key": 39}],
    "selected_note_count": 1
  },
  "mixer": {"channel": {"index": 0, "name": "Master"}}
}
```

A window is `song_editor`, `pattern_editor`, `piano_roll`, `automation_editor`, `mixer`, `project_notes`,
`controller_rack`, `microtuner`, `cogent_chat`, an `instrument` or `sample_track` with its `track`, or `other`
with only a `title` (an effect's controls, a plugin's own window). The chat is a window too, so when the user
has just written to the cogent, what they were looking at is the window after it. An editor has an entry only
while its window is open: `pattern_editor` gives its `pattern`, `automation_editor` its `clip`, and `mixer` the
selected `channel`. Clips, tracks and channels carry the ids the project gives them. A selection lists its
first 50 and counts all of it. LMMS has no signal for a selection, so `AideView.cpp` looks four times a second
and marks the sensor when what it saw differs. LMMS without its window has no `view` sensor.

A sensor has at most one push under way, and a value that changes meanwhile is read again afterwards, so a burst
of changes is one event. Time is in ticks: 48 to a quarter note, 12 to a sixteenth, 192 to a 4/4 bar.

The `audio` sensor plays the bars the way the project export does, into a file encoder in place of the audio
device, so the user hears nothing, and keeps what one mixer channel carried after its effects and fader. While
a render runs LMMS takes no action from the cogent and pushes nothing the render moved, and afterwards the
play position is where it was. The size limit is the relay's: one answer is one message of at most 1 MiB, and
base64 makes four bytes of three.

### Actuators

| | |
| --- | --- |
| Controls | `set_control`, `set_controls` |
| Playback | `transport` |
| Tracks | `add_track`, `remove_track`, `clone_track`, `rename`, `load_instrument`, `load_file` |
| Clips and notes | `add_clip`, `remove_clip`, `set_clip`, `set_notes`, `set_steps`, `set_automation` |
| Mixer and effects | `add_mixer_channel`, `remove_mixer_channel`, `rename_mixer_channel`, `set_send`, `add_effect`, `remove_effect`, `move_effect` |
| Project | `undo`, `redo`, `save_project`, `new_project`, `open_project` |
| Sensors | `configure_sensor` |

`new_project` and `open_project` are refused while the project has unsaved changes, unless the cogent passes
`discard_changes` after asking the user.

Most of what a cogent decides here is one number on a fixed grid: a control between its `min` and `max` in steps
of `step`, a velocity, which of sixteen steps are on. The client guide tells the cogent to make those with a
decision model, a small fast model called once per decision, and to keep its slow agent for what to build.

## What this shows about sensors and actuators in the SDK

LMMS is a large, deep surface, so it finds the edges of the current contract.

- **The registry is not LMMS's.** `AideSurface`'s registry, coalescing and act dispatch know nothing about
  music. They are what a `registerSensor` / `registerActuator` in the SDK would be, and should move there.
- **State needs a pull.** While sensors were push-only, the `project` sensor sent everything again after each
  change: about 27 KB for two tracks, which would pass the relay's 1 MiB message limit on a real project. With
  `surface.pull` the push is an outline, about 2 KB for the same project, and the cogent asks for one track,
  one clip or a range of bars when it needs them.
- **Hearing is a pull too.** `levels` says how loud each channel is. What a channel or the master sounds like
  is a rendered clip of some bars, which is asked for and never pushed. It is a sensor with arguments, not an
  actuator that answers with a push.
- **A reading is one message.** A pull's answer is one reply of at most 1 MiB, so audio is a few bars at a low
  bitrate, as base64 inside JSON. Longer or better audio needs the contract to carry a reading in parts or as
  bytes.
- **A pull can take seconds.** A render is answered when it is done, inside the relay's 30 seconds for a
  request. The registry's reader takes a callback for that, and answers only on the connection that asked.
- **Pushed as often as it changes.** A push is cheap for LMMS: one message, and never a second one of the same
  sensor before the first is answered. So every sensor reports when it changes, at most four times a second.
  The position of the playback is the one exception: it moves all the time, and is told once a second.
  Receiving them cheaply is the cogent's part. In the harness, a policy with `on: "surface.event"` alone is
  started once for each event, in a sandbox of its own, which is too costly for this. A daemon with
  `on: "surface.event"` is one program that reads each event as a line, and drops what it does not want. The
  guide tells the cogent so, and `configure_sensor` slows a sensor or turns it off at the source.
- **A push says what its sensor reports.** `reports` is `state` or `events` on every push, as in the list of
  sensors. The harness keeps only the newest waiting push of a state when the cogent's program reads slower
  than they arrive, and keeps every batch of events: the user's edits are events, and none may be lost that
  way.
- **An agent cannot act or pull directly.** Only a policy can send `surface.act` (`aide act`) and
  `surface.pull` (`aide pull`). The chat's agent has to work through a policy to change or read the project.
- **A list that changes.** The lists are pushed once, but they are not fixed: the library differs between
  installs, and a sensor can be turned on later.

## Tests

`tests/src/aide/AideSurfaceTest.cpp` is a unit test in LMMS's own suite, with no connection: what the surface
gathers of the user's actions, what a pull of the project returns for each argument, and a render of one bar of
a mixer channel, which is checked to be Ogg audio that is not silent and to leave LMMS as it was.

```sh
cmake --build build && ./build/tests/AideSurfaceTest
```

`tests/src/aide/AideViewTest.cpp` is the test of the `view` sensor. It starts LMMS with its whole window on
Qt's `offscreen` platform, so nothing appears on a screen, and plays the user through the window's own classes:
it brings windows to the front and closes them, opens a clip in the piano roll, selects a note and a clip,
chooses a mixer channel and opens an instrument's window, and checks the sensor's value and that the change
was noticed within a second. It connects to nothing.

```sh
cmake --build build && ./build/tests/AideViewTest
```

`tests/aide/scripted-cogent.mjs` starts a real LMMS against a stand-in for Softmax and a workspace's relay, and
plays a cogent's policy: it takes the sensors' pushes, the `view` among them, and builds a short piece through the actuators, checking
each answer, the outline LMMS pushes afterwards and what pulls of the project return, and it pulls a bar of
audio. It calls every actuator LMMS offers, and fails if one is left out. Every frame LMMS sends is checked
against the AIDE contract softmax.com publishes, fetched at the start. It needs Node 24 and the network, runs
for about half a minute with a two-minute limit, and touches nothing of the user's.

```sh
cd tests/aide && npm ci
QT_QPA_PLATFORM=offscreen node scripted-cogent.mjs ../../build/lmms
```

`AIDE_CONTRACT=/path/to/asyncapi.json` names a contract to check against in place of the published one, such
as the file in a checkout of the monorepo. No copy is kept here.

With `AIDE_TEST_HOLD=1` and a display, LMMS stays open afterwards with a chat that answers and the user's
actions printed, to try the surface by hand.

### With a real cogent

`tests/aide/live-cogent.py` runs a session with a real cogent. `build/tests/AideLiveSession` is LMMS without
its window: the engine, a new project and the surface, with a script in the user's place. The script chats
with the cogent through it, sets a short suite of tasks, and checks each one in the project. A task is one
message that states its time limit, and it is done when its check holds or at the limit. What the cogent says
is never the check.

```sh
SOFTMAX_TOKEN=... tests/aide/live-cogent.py build
```

It takes the token of a Softmax user whose workspace is running, and only from `SOFTMAX_TOKEN`, so it does not
reach your own cogent by accident. Use a test account.

| Task | The user says | Done when |
| --- | --- | --- |
| `setup` | Set yourself up to see and change this project, and use a decision model for numbers on a grid. | LMMS's events are accepted. |
| `kick` | Tempo 124, the Kicker on every quarter note. | The tempo is 124 and a pattern row has steps 1, 5, 9, 13. |
| `hat` | Add a closed hi-hat from the library on the off-beats. | Another row has steps 3, 7, 11, 15. |
| `mix` | The kick is too loud: down by about a third. Pan the hat a little right. | The kick's volume is 55 to 80 and the hat's panning 5 to 50. |
| `user-change` | (The script turns the master volume to 35.) I changed one setting; say which and put it back. | The master volume is 100. |
| `listen` | Put the drum pattern into the song for bars 1 to 4, listen to bar 1 of the mix without playing it to me, and say how loud its peak is. | A pattern clip covers bars 1 to 4 and the cogent pulled `audio` that was not silent. |

Since the push became an outline, `kick` and `mix` need a pull of the project too: the Kicker's row and the
controls of a track are not in the outline. The suite needs a workspace whose harness has `aide pull` and a
relay that takes `surface.pull`.

#### What a fresh cogent did, on 2026-12-03

One run of the first five tasks, with a new test account on softmax.com, so a cogent that had never seen LMMS.
This was before pulls: LMMS pushed the whole project then. The suite has not been run with a real cogent since
the push became an outline, because softmax.com does not take `surface.pull` yet.

| Task | Result | Time | Actions |
| --- | --- | --- | --- |
| `setup` | passed | 47 s until the first event was accepted | |
| `kick` | passed | 45 s | `set_control` (tempo), `set_steps` |
| `hat` | passed on the second run, after a fix here | | `add_track`, `set_steps`, `load_file` |
| `mix` | passed | 15 s | `set_control` twice: volume 66.7, panning 25 |
| `user-change` | passed | 15 s | `set_control` (master volume back to 100) |

- **What it built.** Two policies, 201 lines of Python: an `on: surface.event` policy that keeps each sensor's
  latest value in its data directory, and a daemon that takes requests the agent publishes as files and sends
  them with `aide act`. It needed the daemon because only a policy can act.
- **Decision models.** A request may hold a number as `{"$grid": {control, min, max, step, current, ask}}`, and
  the daemon asks a small model (`aide complete --model`, Claude Haiku 4.5) for that one number. Its own log
  shows the model chose 66.7 for "down by about a third" from 100, and 25 for "a little to the right". The
  range and step came from the control as the `project` sensor describes it.
- **The user's action.** It named the master volume and its old value, with no hint from the user.
- **Two defects it found here.** The first `hat` attempt crashed LMMS: `load_file` handed the sample loader
  LMMS's own name for a library file (`data:/samples/...`), which only Qt's file classes understand. That is
  fixed, an actuator that throws now fails instead of taking LMMS down, and the scripted test, which had
  called 11 of the 28 actuators, calls them all. Doing that found that `remove_track` crashed LMMS with its
  window open.
- **After the crash**, with LMMS restarted on a new project, the cogent applied the tempo, the kick and the
  hat again by itself before it was asked, with the new project's ids.

## Known limits

- Undoing a change to a control that an automation clip moves gives the control a new id, and LMMS cannot redo
  that change. LMMS's own undo does this; the next `project` push has the new id.
- Playback in `AideLiveSession` has not been tried, so the live suite sets no task that plays. A render is
  not playback: `AideSurfaceTest` renders without a window.
- A render does not stop the user from editing or pressing play while it runs, as the export's dialog does.
  It is over in a second or two for a few bars.
- Without its window LMMS does not widen a track's `Mixer channel` control when the mixer gets a channel, so
  in `AideLiveSession` a track cannot be sent to a new channel.
- The `audio` sensor renders the song. It does not play a pattern or a clip by itself.

## Not built yet

- Showing the user something: no actuator opens a clip in the piano roll, brings a window to the front or
  selects for them. The `view` sensor only reads.
- The tool in hand, the zoom, and the keys in view in the piano roll.
- Sub-plugin effects (LADSPA, LV2, VST), which need a key naming the plugin inside its host.
- The controllers rack (LFO and peak controllers) and the piano roll's detuning curves.
- Exporting the project to audio.
- A registered `lmms` coworld on Softmax, so the cogent keeps LMMS's policies and notes in their own area.
