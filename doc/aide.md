# LMMS as a surface of a Softmax cogent

This fork of [LMMS](https://lmms.io) connects to the user's Softmax cogent, so the two make music together in
one project. The cogent sees the whole project and what the user does in it, and can change anything a person
at the mouse could. The user writes to the cogent in a chat window inside LMMS (View > Cogent, or Ctrl+8).

A cogent cannot connect to a desktop program itself, so LMMS connects to the cogent's workspace through the
AIDE relay, with the Qt client of the [AIDE SDK](https://github.com/softmax-universe/aide-sdk) in
`src/3rdparty/aide-sdk`. Everything the cogent learns and does goes over that one connection: LMMS reads its own
state and applies the cogent's actions to its own model. It never records the screen, and it sends no keys or
mouse clicks in either direction.

## Build and run

Build as upstream LMMS, with Qt WebSockets installed and the submodule fetched. On macOS:

```sh
git submodule update --init --recursive
brew bundle install && brew install qtwebsockets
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
| `src/aide/AideActuators.cpp` | Registers the actuators. |
| `src/aide/AideDescribe.{h,cpp}` | The project as JSON. |
| `src/aide/AideChatView.{h,cpp}` | The chat window. |

The parts of LMMS offer what they have with closures:

```cpp
surface.registerSensor("transport", "Playback: ...", 1000, [](int) { return aide::describeTransport(); });
surface.registerActuator("undo", "Undoes the last change ...", {}, [](const QJsonObject&) { ... });
```

Outside `src/aide` the fork changes little: a checkpoint observer on `ProjectJournal`, two accessors on
`EffectChain`, the window's menu entry and toolbar button, and the build files.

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
then sends `surface.event`s and takes `surface.act`s, as the AIDE 1.0.0 contract has them.

Events, in `data`:

```json
{"kind": "affordances", "app": "lmms", "sensors": [{"name", "description", "reports", "enabled", "min_interval_ms"}],
 "actuators": [{"name", "description", "params"}]}
{"kind": "sensor", "sensor": "project", "seq": 3, "value": {}}
```

`affordances` is both lists, sent once per connection and again when the workspace's backend returns. An
actuator's `params` are JSON Schema properties; a numeric one has `minimum`, `maximum` and `multipleOf`.

Actions, in `data`, answered in the result's `data`:

```json
{"kind": "actuate", "actuator": "set_control", "args": {"id": 1234, "value": 80}}
{"ok": true, "result": {"id": 1234, "name": "Bass > Volume", "value": 80, "min": 0, "max": 200, "step": 0.1}}

{"kind": "actuate", "actions": [{"actuator": "...", "args": {}}, {"actuator": "...", "args": {}}]}
{"ok": true, "results": [{"actuator": "...", "ok": true, "result": {}}]}
```

A failed actuator answers `{"ok": false, "error": "why"}`; a list of actions stops at the first that fails. An
action that is not an `actuate` is answered with a JSON-RPC error.

### Sensors

| Sensor | Reports | When |
| --- | --- | --- |
| `project` | The whole project: tempo, time signature, every track with its instrument, controls, effects and clips (notes, samples, automation points), the pattern editor, the mixer with sends and effects. | On connection and after any change, at most every 1.5 s. |
| `user_action` | The user's edits as `{change, object, before}`. | In batches, at most once a second. |
| `transport` | Playing or not, mode, position in ticks. | On start, stop and jump, and once a second while playing. |
| `levels` | Peak level of each mixer channel. Off until `configure_sensor` turns it on. | Once a second while playing. |
| `library` | Instrument and effect plugins, and the samples and presets that came with LMMS. | Once per connection. |

A sensor has at most one push under way, and a value that changes meanwhile is read again afterwards, so a burst
of changes is one event. Time is in ticks: 48 to a quarter note, 12 to a sixteenth, 192 to a 4/4 bar.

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
- **State needs a pull.** Sensors are push-only, so the `project` sensor sends everything again after each
  change: about 27 KB for two tracks, which will pass the relay's 1 MiB message limit on a real project. When it
  does, the sensor leaves out notes, then controls, then clips, and says so in `omitted`; the cogent then has no
  way to ask for the part it needs. A pull of one sensor with arguments (one track, one clip, a bar range) is
  the missing piece.
- **Hearing needs a pull too.** `levels` says how loud each channel is. What a channel or the master sounds like
  is a rendered clip of some bars, which is asked for, not pushed. It is not built, and it is not modelled as an
  actuator that answers with a push.
- **An event costs a policy run.** In the harness each `surface.event` starts the coworld's policy once, so the
  surface keeps its events few and large. A cheaper path for frequent small ones would let `levels` and
  `transport` report more often.
- **An agent cannot act directly.** Only a policy can send `surface.act` (`aide act`). The chat's agent has to
  work through a policy to change the project.
- **A list that changes.** The lists are pushed once, but they are not fixed: the library differs between
  installs, and a sensor can be turned on later.

## Tests

`tests/src/aide/AideSurfaceTest.cpp` is a unit test in LMMS's own suite: what the surface gathers of the user's
actions, with no connection.

```sh
cmake --build build && ./build/tests/AideSurfaceTest
```

`tests/aide/scripted-cogent.mjs` starts a real LMMS against a stand-in for Softmax and a workspace's relay, and
plays a cogent's policy: it takes the sensors' pushes and builds a short piece through the actuators, checking
each answer and the project LMMS pushes afterwards. Every frame LMMS sends is checked against the AIDE contract
softmax.com publishes, fetched at the start. It needs Node 24 and the network, runs for about fifteen seconds
with a two-minute limit, and touches nothing of the user's.

```sh
cd tests/aide && npm ci
QT_QPA_PLATFORM=offscreen node scripted-cogent.mjs ../../build/lmms
```

With `AIDE_TEST_HOLD=1` and a display, LMMS stays open afterwards with a chat that answers and the user's
actions printed, to try the surface by hand.

## Not built yet

- Audio: rendered clips of a channel or the master, once the contract has a pull.
- Sub-plugin effects (LADSPA, LV2, VST), which need a key naming the plugin inside its host.
- The controllers rack (LFO and peak controllers) and the piano roll's detuning curves.
- Exporting the project to audio.
- A registered `lmms` coworld on Softmax, so the cogent keeps LMMS's policies and notes in their own area.
