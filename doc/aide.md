# LMMS as an app of a Softmax cogent

This fork of [LMMS](https://lmms.io) connects to the user's Softmax cogent, so the two make music together in
one project. The cogent sees the whole project and what the user does in it, can hear any part of it, and can
change anything a person at the mouse could. It can also teach: it knows what the user points at, puts things in
front of them, marks them on the screen, and moves a control while they listen. The user writes to the cogent in a chat window inside LMMS (View > Cogent, or Ctrl+8).

A cogent cannot connect to a desktop program itself, so LMMS connects to the cogent's workspace through the
AIDE relay, with the Qt client of the [AIDE SDK](https://github.com/softmax-universe/aide-sdk) in
`src/3rdparty/aide-sdk`. The protocol is AIDE 2, which that repository's `PROTOCOL.md` describes: LMMS registers
its sensors and actuators in a `hello`, and the cogent subscribes to sensors, pulls them and acts. Everything the
cogent learns and does goes over that one connection: LMMS reads its own state and applies the cogent's actions
to its own model. It never records the screen, and it sends no keys or mouse clicks in either direction.

## Build and run

Build as upstream LMMS, with Qt WebSockets installed and the submodule fetched. On macOS:

```sh
git submodule update --init --recursive
brew bundle install
cmake -S . -B build -G Ninja -DWANT_QT6=ON -DCMAKE_PREFIX_PATH=/opt/homebrew
cmake --build build
./build/lmms
```

The configure summary's `Softmax cogent (AIDE)` line says whether this is built. `-DWANT_AIDE=OFF` builds plain
LMMS.

Sign-in is the SDK's: LMMS uses the credential that `softmax login` saved in `~/.softmax/credentials.yaml`, or
`SOFTMAX_TOKEN`. There is no sign-in inside LMMS. The chat window's status line says where the connection is.

| Variable | Meaning |
| --- | --- |
| `LMMS_AIDE=0` | Do not connect. |
| `LMMS_AIDE_WORKSHOP=0` | Do not let the cogent change LMMS's own source. See [Changing LMMS itself](#changing-lmms-itself). |
| `AIDE_COWORLD`, `AIDE_LEAGUE` | The Softmax coworld, and the league in it, that this copy of LMMS is a client of. They are sent as `hello.coworld`. Without them LMMS says it is no coworld. |
| `LMMS_SESSION_NAME`, `LMMS_SESSION_PORT`, `LMMS_SESSION_HOST`, `LMMS_SESSION_DIR`, `LMMS_SESSION_RELAY` | The session's: see [aide-session.md](aide-session.md). |
| `SOFTMAX_TOKEN`, `SOFTMAX_API_URL` | The SDK's: another credential, another Softmax server. |
| `AIDE_WORKSPACE_ID` | The SDK's: a workspace to connect to without looking one up. |
| `AIDE_RELAY_URL` | The SDK's: a relay to connect to in place of Softmax's. |

### Against a relay on this machine

With `AIDE_RELAY_URL` and `AIDE_WORKSPACE_ID` both set, LMMS asks nothing of Softmax. It opens its socket at
`<AIDE_RELAY_URL>/v2/workspaces/<AIDE_WORKSPACE_ID>/aide/2/frontend` and sends `SOFTMAX_TOKEN` as the credential:

```sh
AIDE_RELAY_URL=http://127.0.0.1:8787 AIDE_WORKSPACE_ID=ws_local SOFTMAX_TOKEN=anything ./build/lmms
```

The relay is anything that serves that path as PROTOCOL.md says: a stand-in for Softmax's relay with a cogent
behind it, or the SDK's test peer, which is both in one process and which the tests below use.

## How it is put together

| File | What it is |
| --- | --- |
| `src/aide/AideSurface.{h,cpp}` | Who LMMS says it is, the guide, and two rules every sensor and actuator here follows. It holds the SDK's `Aide`, and knows nothing about music. |
| `src/aide/AideSensors.cpp` | Registers the sensors, and turns undo checkpoints into the user's actions. |
| `src/aide/AideAudio.cpp` | The `audio` sensor: renders some bars of one mixer channel when the cogent pulls it. |
| `src/aide/AideView.cpp` | The `view` sensor: the open windows, what is selected in them, and what the user points at. |
| `src/aide/AideActuators.cpp` | Registers the actuators. |
| `src/aide/AideMotion.cpp` | What the cogent does over time: `sweep_control` and `play_notes`. |
| `src/aide/AidePoint.cpp` | What the cogent shows the user: `show`, `point_at` and the mark it draws, and the `interface` sensor. |
| `src/aide/AideWorkshop.{h,cpp}` | The `workshop` sensor and `change_app` and `restart_app`: the cogent changes LMMS's own source, and LMMS builds it. |
| `src/aide/AideSession.{h,cpp}` | The session: several copies of LMMS, each with its person and cogent, on one song. What the cogent has of it. See [aide-session.md](aide-session.md). |
| `src/aide/AideSessionView.{h,cpp}` | The session's window: make it public, the list of public sessions, join, fork, leave, and its chat. |
| `src/aide/AideSessionRelay.{h,cpp}` | The relay that lists sessions and carries them, so an owner needs no open port. `tests/src/aide/LmmsSessionRelay.cpp` runs one. |
| `src/aide/AideDescribe.{h,cpp}` | The project as JSON. |
| `src/aide/AideChatView.{h,cpp}` | The chat window. It draws the chat the SDK keeps. |

The connection, the registration, subscriptions and their timing, the answers to the cogent's requests, the
chat's thread and its retries are the SDK's. LMMS has only what is its own, and the parts of LMMS add it with
closures:

```cpp
surface.addSensor("transport", "Playback: ...", AideSubscribe::state(250, [] { return QJsonValue(aide::describeTransport()); }));
surface.addSensor("user_action", "What the user just did ...", AideSubscribe::events(250));
surface.addSensor("audio", "What some bars sound like: ...", {}, properties, [](const QJsonObject& args, AideReply reply) { ... });
surface.addActuator("undo", "Undoes the last change ...", {}, [](const QJsonObject&) { ... });
```

A state sensor's closure returns the whole reading. LMMS says when it may have changed
(`surface.aide()->sensorChanged("transport")`), which is cheap enough to say on every tick: the SDK reads it only
while the cogent is subscribed, no more often than the cogent asked, and pushes it only when it differs from the
last push. An events sensor is given each event (`sensorEvent`). A reader answers a pull, at once or when the
reading is ready. An actuator returns what it did, or a refusal with the protocol's kind for it: `aideInvalid`,
`aideFailed`, `aideBusy`.

`AideSurface` adds two rules of LMMS's own to what the SDK does:

- What changes while an actuator runs is the cogent's doing, so it is not reported as the user's action. A
  motion an actuator started goes on after its answer, and makes each step through `changeAsCogent`, which
  names the one object it moves: what the user does to any other meanwhile is still reported as theirs. When the
  user takes hold of an object, `userEdits` says so before it changes, and a motion on it ends.
- A reading that takes time is a render, which plays the song where nobody hears it. Until it has answered, an
  actuator is refused as `busy` with `retry_after_ms`, and nothing the render moves is pushed.

Outside `src/aide` the fork changes little: a checkpoint observer on `ProjectJournal`, two accessors on
`EffectChain`, a tap on one channel of `Mixer`, a range for `Song`'s export, the window's menu entry and
toolbar button, and the build files.

### Everything has an id

Every track, clip, effect and control in LMMS is a journalling object with an id that is unique in the project.
The cogent addresses everything by that id. Ids last until the project is closed.

Every knob, fader, switch and list in LMMS, in any instrument or effect, is an `AutomatableModel` with a value,
a minimum, a maximum and a step. The `project` sensor lists them all as controls, and one actuator,
`set_control`, sets any of them. So a plugin needs no code here to be seen and played.

### The user's actions

LMMS takes an undo checkpoint of an object just before each deliberate edit of it, whatever widget, shortcut or
menu the edit came from. `AideSensors.cpp` observes checkpoints, so one action of the user's is one event in the
program's own terms: this control went from 100 to 60, this clip now holds these notes. What the cogent's own
actuators change is checkpointed too, so the user can undo it, and is left out of the user's actions.

## What LMMS registers

`hello.app` is `{"id": "lmms", "name": "LMMS", "version": "<LMMS's version>", "kind": "native"}`, and
`hello.guide` is the text in `AideSurface.cpp`: what LMMS is, how ids, ticks and bars work, and how to use the
sensors and actuators together.

### Sensors

| Sensor | Subscribe | Pull | What it reports |
| --- | --- | --- | --- |
| `project` | state, 250 ms | yes | Subscribed to, an outline: tempo, time signature, every track with its id, name, instrument and number of clips, the pattern editor's tracks, the mixer's channels with volume, mute, solo and sends. Pulled, the rest: the controls of tracks, instruments and effects, and clips with their notes, samples and automation points. `track`, `clip` or `mixer_channel` asks for that one thing, `bars` for what lies in a range of bars, `detail` for less (`everything`, `no_notes`, `no_controls`, `outline`). Without arguments: the whole project. |
| `transport` | state, 250 ms | | Playing or not, mode, position in ticks. It changes on start, stop and jump, and all the time while playing. |
| `user_action` | events, 250 ms | | The user's edits as `{change, object, before}`. An object the user is still changing, such as a knob they hold or a clip they drag, is told again each time it has changed. |
| `levels` | state, 250 ms | | Peak level of each mixer channel. It changes only while the project plays. |
| `library` | state, 1000 ms | yes | Instrument and effect plugins, and the samples and presets that came with LMMS. It does not change while LMMS runs. |
| `view` | state, 250 ms | | What the user has in front of them: the open windows with the front one first, what each open editor shows and which tools are in hand, what lies under the pointer, and the last things the user clicked, pointed at or opened. |
| `interface` | | yes | The tools of each window's toolbar by the names on them, and LMMS's menus with keys, enabled states, checked toggles and available status tips. Argument `window` for one window's tools. |
| `audio` | | yes | Some bars of one mixer channel, or of the master, rendered off-line: Ogg Vorbis (or WAV) as base64, with the peak and RMS level of each side. Arguments `mixer_channel`, `bars`, `format`, `bitrate`, `analysis_only`. Pass `sample` alone or with `analysis_only` for a factory preview. At most 60 seconds and 700,000 bytes. |

| `session` | state, 250 ms | | Who works on the song: `mode` (`private`, `public`, `joining`, `joined`), and in a session its `title`, `address`, `code`, `owner`, `members`, `revision` and who changed the song last. |
| `session_chat` | events, 250 ms | yes | The session's chat, which every person and cogent in it reads and writes. Pulled, the messages so far, or those after `after_seq`. |
| `project_file` | | yes | The whole project as a file for the cogent to keep in its own workspace: `base64` of an .mmpz, or with `{"format": "mmp"}` the XML as text. |

The interval is the fastest a sensor is pushed. A cogent that wants one slower says so when it subscribes, and
one it does not subscribe to costs LMMS nothing: nothing is read. So there is no switch for a sensor in LMMS, and
no actuator to turn one off. A state sensor is pushed at once on `subscribe`, and then only when its reading
differs from the last push.

A pull of `project` or `audio` is refused as `invalid` when its arguments are not what it takes, with a message
that says what they are. A pull of `audio` is refused as `busy` while LMMS plays, renders or loads a project, and
as `too_large` when the encoded audio is over its limit. The SDK refuses any answer that would not fit one frame
as `too_large`, which is how a pull of a whole large project ends: the cogent then asks for a part. Bars are
counted from 1, as LMMS shows them. Time is in ticks: 48 to a quarter note, 12 to a sixteenth, 192 to a 4/4 bar.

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
first 50 and counts all of it. LMMS has no signal for a selection, so `AideView.cpp` tells the SDK four times a second
that the view may have changed, and the SDK pushes it only when it differs. LMMS without its window registers no
`view` sensor.

The song editor, the piano roll and the automation editor each list their `tools`: of each set of buttons of
which one is chosen, as draw, erase and select are, the chosen one, by the name on it.

Two more members say what the user means by "this knob", "this menu" or "this tool":

```json
{
  "pointer": {"window": "song_editor", "track": {"id": 8402414, "name": "Bass"}, "part": "VolumeKnob",
              "control": {"id": 8402420, "kind": "control", "name": "Bass>Volume", "type": "float", "min": 0,
                          "max": 200, "step": 0.1, "of": {"id": 8402414, "kind": "track", "name": "Bass"}}},
  "attention": [
    {"how": "opened", "window": "main", "menu": {"menu": "Edit", "items": ["Undo", "Redo", "Settings"]}},
    {"how": "clicked", "window": "piano_roll", "title": "Piano-Roll - Bass", "tool": "Erase mode (Shift+E)", "part": "..."},
    {"how": "pointed_at", "window": "song_editor", "track": {"id": 8402414, "name": "Bass"}, "control": {"id": 8402420}}
  ]
}
```

`pointer` is what lies under the mouse pointer now, and is left out when that is nothing of LMMS's. `attention`
is the last five things the user `clicked`, `pointed_at` (rested the pointer on for half a second) or `opened`
(a menu, with its items), the newest first, each once. A thing is described from the widget outwards, as far as
LMMS knows what it is: the `window` it is in, a `control`, `clip`, `track`, `effect` or `mixer_channel` with its
id, a `tool` (a button, by its name), a `menu`, the kind of widget as `part`, and its tool tip as `tip` where
nothing else names it and the tip is not a reading (a fader's tip is its level). A control is described without
its value, so that it stays the same thing while it is turned; the project has the value. What the user clicked
and then rests on stays `clicked`. The chat window is left out of both: the user goes there to write about what they looked at before, so
what they looked at stays first. LMMS asks its own widgets what lies under the pointer; it reads nothing of the
screen. The pointer counts only while LMMS is the program in front.

The same reading is sent with every chat message as `chat.send`'s `context`, as it was when the user pressed
Return.

The `audio` sensor plays the bars the way the project export does, into a file encoder in place of the audio
device, so the user hears nothing, and keeps what one mixer channel carried after its effects and fader. While
a render runs LMMS takes no action from the cogent and pushes nothing the render moved, and afterwards the
play position is where it was. The size limit is the relay's: one answer is one frame of at most 1 MiB, and
base64 makes four bytes of three.

### Listening and sound design

1. Pull `library` with `{"kind":"samples","query":"hihat","limit":10,"offset":0}`. The response has
   `matches`, `offset` and `total`. Search is case-insensitive. The other kinds are `presets`, `instruments`
   and `effects`. The default page has 25 entries and the maximum is 100.
2. Pull `audio` with `sample` set to a returned relative sample name. This previews the start of the
   factory recording as stereo PCM16 WAV without touching the project. Check `truncated` for long files.
   Decode `base64` and pass the file to an audio-capable consumer for listening. Text-only clients can
   use `analysis_only: true` to omit the media and compare measurements.
3. Use `load_file` on a sample clip or instrument track. Sample clips expose source `frames`, `sample_rate`
   and `reversed`. Use `set_clip` with `reversed` to mirror playback like Reverse Sample. AudioFileProcessor
   offers named loop modes. TripleOscillator exposes waveform and modulation choices by name.
4. Pull `library` with `{"kind":"effects","query":"delay"}` for the Add Effect list, including hosted
   effects. Use the exact returned `plugin` as `add_effect.effect`. Two displayed names can be identical.
   Pull the instrument track, sample track or mixer channel to inspect the ordered effects and wet levels.
   Set `effects_enabled.id` with `set_control` to bypass or restore the whole rack.
5. Render the same passage before and after an edit with `{"bars":[1,1],"mixer_channel":0,"analysis_only":true}`.
   Compare the affected bus and the master. Restore the original control value after a temporary comparison.

Both previews and renders return `analysis` computed from the stereo signal before encoding.
`rms_100ms` gives linear RMS over successive 100 ms intervals including the last partial interval.
`full_scale_frames` counts frames where either side reaches or exceeds full scale.
`stereo_correlation` is the normalized left/right dot product, null if either side has zero energy.
Negative values suggest cancellation when summed to mono. When `spectrum_available` is true,
`band_fractions` divides spectral power at 80, 250, 2000 and 6000 Hz, ordered low to high.
`power_centroid_hz` is the power-weighted mean frequency. Both exclude DC and return zeros for silence.
The analyzer uses overlapping 2048-frame sine windows and sums channel powers separately.
These measurements describe changes in timbre and dynamics. They cannot establish whether a mix sounds good.

### Actuators

| | |
| --- | --- |
| Controls | `set_control`, `set_controls` |
| Playback | `transport` |
| Tracks | `add_track`, `remove_track`, `clone_track`, `rename`, `load_instrument`, `load_file` |
| Clips and notes | `add_clip`, `remove_clip`, `set_clip`, `set_notes`, `set_steps`, `set_automation` |
| Mixer and effects | `add_mixer_channel`, `remove_mixer_channel`, `rename_mixer_channel`, `set_send`, `add_effect`, `remove_effect`, `move_effect` |
| Project | `undo`, `redo`, `save_project`, `new_project`, `open_project`, `load_project_file` |
| Session | `session_say`, `session_restore` |
| For the user to hear | `sweep_control`, `play_notes` |
| For the user to see | `show`, `point_at`, `stop_pointing` (only with LMMS's window) |
| LMMS itself | `change_app`, `restart_app` (only in a copy that runs from the folder it was built in) |

Each is registered with a description and a JSON Schema of its arguments: `required` says which must be given,
and a numeric one has `minimum`, `maximum` and `multipleOf` where it has them. An actuator answers with what it
made or changed, ids included, so the next action can name it.

An actuator refuses as `invalid` when its arguments are wrong (an id that is no track, a value outside a
control's range), as `failed` when LMMS could not do it (a file that would not load or save, nothing to undo),
and as `busy` while a render the cogent pulled is under way. `new_project` and `open_project` are refused as
`forbidden` while the project has unsaved changes, unless the cogent passes `discard_changes` after asking the
user. An actuator that throws is answered as `failed`, and LMMS goes on.

One `act` is one actuator. There is no way to send several actions in one request: each is a small request, a
later action usually needs an id from an earlier answer, and `set_controls` is there for the one case where many
changes belong together.

Most of what a cogent sets here is one number on a fixed grid: a control between its `min` and `max` in steps
of `step`, a velocity, which of sixteen steps are on. The registration gives each range and step. LMMS says
nothing of how a cogent should make those choices: that is the cogent's business, and its harness's.

### Teaching

`sweep_control` moves one control from a value to another over some seconds: `{id, to, from, seconds, passes}`.
One `act` sets one value, and requests over a relay arrive too unevenly for a glide, so LMMS makes the motion
itself, a step every 33 ms, and answers at once with how long it will move and where it will rest. Every second
pass goes back, so two passes leave the sound as it was. Every value is on the control's own `step`, as
`set_control` puts it there too. A control whose model has a logarithmic scale moves along its travel and not
its value; few of LMMS's own have one, and a filter's cutoff does not. The motion is the cogent's doing: none of
it is reported as the user's action, and it is one step to undo. It ends when the user presses the knob, before
they have turned it, and when the control is no longer where the motion put it, which is what an undo or a
`set_control` to another value does. It stands still while a pull of `audio` renders. A switch, a list and a
control that automation moves are refused.

`play_notes` holds keys on an instrument track, `{track, keys, seconds, velocity}`, as its piano does, and lets
them go after `seconds`. Nothing is written into the project. With it there is something to hear while a control
moves and the song does not play. A key pressed again while it is held is held for as long as the newest press
says. A pull of `audio` renders the song where nobody hears it, and cuts the notes held at that moment.

`show` brings something to the front, opening the window and the tab it is on: a `window` by name, a track's
`id` for its instrument's own window, a clip's for the piano roll or the automation editor, an effect's for its
controls, a control's for its knob, a `mixer_channel` for the mixer with that channel chosen. It changes no
selection and nothing in the project.

`point_at` draws a mark around a thing for some `seconds`: an amber ring that beats, with a `label` of a few
words beside it. It takes what `show` takes, and a `tool` of a window's toolbar or a `menu` by the names the
`interface` sensor gives. A track and a clip are marked where they lie in the song and an effect in its rack;
what is not on the screen is brought there first: its window opened and put in front, its tab chosen, and for an
effect in the mixer its channel chosen. A window the user pulled out of LMMS's own is raised where it is. The
mark is a widget laid over LMMS's window that takes no mouse or key, follows what it marks, hides with it and
while another window lies over it, and goes when its time is up. A second mark replaces the
first unless it says `with_the_others`; `stop_pointing` takes all away. Where the menus are in the system's menu
bar, as on macOS, a menu cannot be marked: the actuator is refused as `failed` and says to tell the way in words.

### Changing LMMS itself

A copy of LMMS that runs from the folder it was built in lets the cogent change LMMS: add a sensor or an
actuator, fix what one reports, or anything else in the source. It is offered when the source the copy was
built from is still a git checkout, and `LMMS_AIDE_WORKSHOP=0` turns it off. An installed copy does not offer
it.

The `workshop` sensor says where the source is from and what was changed here:

| Field | What it is |
| --- | --- |
| `repository`, `published` | The checkout's `origin`, and the newest commit of the checkout that `origin` has. A cogent clones that. |
| `changes` | The commits made here since `published`, the oldest first, each with its `summary` and whether this copy runs it yet (`running`). This is the changelog. |
| `running`, `built`, `restart_waits` | The commit this copy was started on, the one that is built now, and whether they differ. |
| `job` | The change that is worked on, with its `step`: `applying`, `building`, `testing`, `committing` or `restoring`. |
| `failed` | The last three changes that were not taken: the step each failed `at`, and that step's `output` from its first error on. |

Pulled with `{"path": PATH}` it is one file of the source as it is in the checkout, or the names in one
folder. Pulled with `{"unpublished": true}` it is the patch from `published` to `built`, so that a clone of
`published` plus that patch is the source here.

`change_app` takes `{patch, summary}`: a unified diff with paths from the root of the repository, and one line
that says what the change is for. It answers at once. LMMS then:

1. applies the patch to the checkout (`git apply`, which takes all of it or none);
2. builds, with the build folder's own `cmake --build`;
3. runs `AideSurfaceTest`, `AideViewTest` and `AideWorkshopTest` side by side;
4. commits the change with the summary as its subject, on a branch named `cogent/<date>-<time>` that it makes
   from where the checkout was unless the checkout is on a `cogent/` branch already.

A change that fails at any step is taken out of the source again and the build is made again without it, so
what is built is always what is committed. A change is refused outright while another is worked on (`busy`),
and while the user has changes staged for a commit of their own (`failed`): the commit is the cogent's change
and nothing else. What the user has changed and not staged stays as it is.

What is built waits. The copy that runs goes on as it was, so several changes can be built one after another,
and one restart takes them all. `restart_app` leaves for what is built: LMMS writes the project to its working
folder if it has changes that are not on disk, starts the new copy with the arguments it was started with
itself, and ends. The new copy opens that project under its own file name, still unsaved if it was, opens the
chat window again if it was open, and connects. Its registration is the new one. The undo history does not
come back, and ids are new. The user gets the same by quitting LMMS and starting it again.

Nothing is pushed anywhere. The commits are in the user's checkout for them to look at, push or drop.

LMMS builds itself in the folder it runs from. The linker writes a new file in place of the program and each
plugin it builds, so the copy that runs keeps the ones it opened.

### Chat

The chat is one thread, which the cogent chooses and the SDK keeps: the thread's messages in order, the messages
the user wrote that the cogent has not taken yet, and what the cogent is doing. `AideChatView` draws it whole
each time it changes. A message that could not be delivered stays in the window with why, and with links to send
it again or discard it. While the cogent works the status line shows what it says it is doing, beside a Stop
button that cancels the work. When the cogent's newest message asks something, the next message is the answer.

### Sessions

A song can be worked on from several copies of LMMS at once, each with its own person and cogent. That, the
session's chat, forks, and how a cogent keeps project files in its own workspace are in
[aide-session.md](aide-session.md).

## Tests

`AideSessionTest`, `tests/aide/session-pair.py` and `tests/aide/session-cogents.mjs` are the session's, and [aide-session.md](aide-session.md)
says what they check.

`tests/src/aide/AideSurfaceTest.cpp`, `tests/src/aide/AideViewTest.cpp` and `tests/src/aide/AideWorkshopTest.cpp`
are in LMMS's own suite. Each connects
LMMS to a cogent that lives in the test process (`tests/src/aide/AideTestCogent.h`: a WebSocket server on a
loopback port that binds LMMS, answers its `hello` and its chat, and acts, pulls and subscribes as a test tells
it to). So they see what a cogent sees, over the SDK's real connection, and need nothing else.

```sh
cmake --build build
ctest --test-dir build/tests --output-on-failure -R Aide
```

`AideSurfaceTest` has the engine without a window. It checks the `hello` LMMS sends (who it is, the coworld from
the environment, each sensor's parts, 29 actuators and the schema of one), that the user's edits arrive as
`user_action` events and the cogent's own do not, the outline pushed after a change, what a pull of the project
returns for each argument, that a control the cogent sweeps glides there and back, is not told as the user's, is
one step to undo and yields to the user's hand at the press, that the user's edit of another control during a
motion is still told, that values land on the control's step, that held notes are let go and a key pressed again
is held its full time, what is refused and as what, a render
of one bar of a mixer channel, which is checked
to be Ogg audio that is not silent and to leave LMMS as it was, that an action sent during a render is refused as
`busy`, and a chat message each way.

`AideViewTest` starts LMMS with its whole window on Qt's `offscreen` platform, so nothing appears on a screen.
The window makes its surface as it does for a user. The test plays the user through the window's own classes: it
brings windows to the front and closes them, opens a clip in the piano roll, selects a note and a clip, chooses
a mixer channel and opens an instrument's window, and checks that the cogent is pushed the view as it now is
within a second, and nothing when nothing changed or when it has unsubscribed. It rests the pointer on a knob,
clicks a tool, opens a menu and goes to the chat window, and checks what the view says the user pointed at each
time. As the cogent it shows a window, a clip, a track and a mixer channel, and points at a control, a tool, a
track, a clip and a window, checking that a mark lies around each on the screen, that the pointer still reaches
the knob under a mark, that a mark goes when its time is up and hides while another window covers what it
marks, that an effect's mix in a mixer channel that is not the chosen one is brought to the screen, and that a
window pulled out of LMMS's own is shown and marked. It then types into the chat window, and checks
what the window shows of the thread, of the cogent's work and of a question, and that the message carried the
view as its context. After a long thread of short and long messages, it checks that a new message, the
cogent's or the user's own, leaves a reader who was at the end of the thread at its end, and a reader who
scrolled back where they were. With `AIDE_TEST_PICTURES` naming a directory, it saves pictures of the window with the
marks on it.

`tests/aide/scripted-cogent.mjs` starts a real LMMS against the SDK's test peer
(`src/3rdparty/aide-sdk/tests/system/cogent-peer.mjs`, the relay and a cogent in one), and plays the cogent. It
checks the credential frame and the `hello`, subscribes to every sensor that can be, and builds a short piece
through the actuators, checking each answer, the outline LMMS pushes afterwards and what pulls of the project
return. It shows and marks a control and a tool, holds notes and sweeps a control. It pulls a bar of audio, and
calls every actuator LMMS registers: it fails if one is left out. It needs
Node 24, runs for about ten seconds with a three-minute limit, fetches nothing and touches nothing of the
user's.

```sh
cd tests/aide && npm ci
QT_QPA_PLATFORM=offscreen node scripted-cogent.mjs ../../build/lmms
```

The chat is checked in two halves there. What the cogent says is sent to the real LMMS, with one message lost on
the way, and LMMS must read the history for it. What the user says needs someone to type, so that half runs
`build/tests/AideLiveSession` (below) against the same peer: the user's message reaches the cogent once, and the
cogent's work, its question and the answer to it go back and forth. The script takes the path of
`AideLiveSession` as a second argument when it is not at `tests/AideLiveSession` beside `lmms`.

With `AIDE_TEST_HOLD=1` and a display, LMMS stays open afterwards with a chat that answers and the user's
actions printed, to try it by hand. `AIDE_TEST_TRACE=1` prints each frame LMMS sends.

### Verify a sound-design session

With the disposable workspace image, Docker, the Metta Python environment and the broker's
`user/ide-testing` scope described in `tests/aide/test-workspace.py`, run
`python3 tests/aide/listen.py build` after building LMMS, its plugins and `AideLiveSession`.
The test uses an isolated project in the full offscreen window and requests a one-bar synth lead.
The cogent must decode the master WAV in its workspace and report a digest prefix and left-channel
sign change count in LMMS chat. The driver independently computes both values. It then asks the
cogent to adjust the synth, add an effect and repeat the measurement on the same bar.
The printed temporary folder retains the WAVs and an event log for reviewing the musical judgment.
The workspace and its cache are disposable. The test exercises a cogent using code to analyze PCM.
It does not require native audio input on the language model.

### With a real cogent

`build/tests/AideLiveSession` is LMMS without its window: the engine, a new project and the surface, with a
script in the user's place. It reads commands as JSON lines (`{"chat": "..."}`, `{"set": {"id", "value"}}`,
`{"project": true}`, `{"quit": true}`) and prints what happens as JSON lines: `connection`, `chat`, `chat_state`,
`acted`, `pulled`, `not_sent`, `error`, `project`. It connects where the environment says, as LMMS does.

With `--window` it is LMMS with its whole window, drawn on no screen, and the script has a mouse too:
`{"point": {"id"}}` rests the pointer on a control's knob, a track or a clip, `{"point": {"window", "tool"}}` on a
tool, `{"click": ...}` clicks there, `{"front": "mixer"}` brings a window forward, `{"view": true}` prints the
`view` sensor's reading and `{"picture": "file.png"}` saves what the window shows. A chat message then carries
the view as its context, as the chat window sends it. It prints `swept` after each `sweep_control`, with the
values the control went through, and `marks` after each `point_at`.

`tests/aide/live-cogent.py` runs a session with it. The script chats with the cogent, sets a short suite of
tasks, and checks each one in the project. A task is one message that states its time limit, and it is done when
its check holds or at the limit. What the cogent says is never the check.

```sh
# The cogent of a Softmax user, looked up on Softmax:
SOFTMAX_TOKEN=... tests/aide/live-cogent.py build
# A cogent behind a relay on this machine:
AIDE_RELAY_URL=http://127.0.0.1:8787 AIDE_WORKSPACE_ID=ws_local SOFTMAX_TOKEN=... tests/aide/live-cogent.py build
```

It takes the credential only from `SOFTMAX_TOKEN`, so it does not reach your own cogent by accident. Use a test
account.

| Task | The user says | Done when |
| --- | --- | --- |
| `look` | Look at everything that is in this project, down to each track's controls and notes. | The cogent pulled the project. |
| `kick` | Tempo 124, the Kicker on every quarter note. | The tempo is 124 and a pattern row has steps 1, 5, 9, 13. |
| `hat` | Add a closed hi-hat from the library on the off-beats. | Another row has steps 3, 7, 11, 15. |
| `mix` | The kick is too loud: down by about a third. Pan the hat a little right. | The kick's volume is 55 to 80 and the hat's panning 5 to 50. |
| `user-change` | (The script turns the master volume to 35.) I changed one setting; say which and put it back. | The master volume is 100. |
| `listen` | Put the drum pattern into the song for bars 1 to 4, listen to bar 1 of the mix without playing it to me, and say how loud its peak is. | A pattern clip covers bars 1 to 4 and the cogent pulled `audio` that was not silent. |

`live-cogent.py --tutor` sets another suite, with the window. It points at things with LMMS's mouse and asks
as a learner would:

| Task | The user does and says | Done when |
| --- | --- | --- |
| `this-knob` | (Rests the pointer on the first instrument track's volume knob.) What is this knob? Put a mark on it and say what it does. | LMMS took a `point_at` that marked that control. |
| `where-tool` | Where is the eraser in the piano roll? Show me. | A `point_at` marked a tool of the piano roll named for erasing. |
| `hear-knob` | What does the filter cutoff do to this track's sound? Show me the knob and let me hear it change. | The cutoff was marked, and swept with `sweep_control` while notes were held or the song played. |
| `softer` | (Rests the pointer on the track.) Make this track a bit softer. | The track's volume is 30% to 95% of what it was. |
| `less-bright` | Now make this synth less bright. | The filter is on and its cutoff is at most 80% of what it was. |

`live-cogent.py --quick` is about speed. The user says that small changes are coming and that each is to be done
within 5 seconds of the message, and gives the cogent 25 minutes to get ready. The script says nothing of how:
what a cogent builds for this is its own business. Before each message the script rests the pointer on the first
instrument track, or on the knob named below. A small request passes only if the project held the change within
5 seconds of the message, and is `slow` otherwise. Once the cogent has gone quiet the script reads the controls
again: a value that moved after the check held makes the task `changed_again`. `results.json` has, for each task,
the seconds until LMMS was first acted on and until the change held.

| Task | The user says | Done when |
| --- | --- | --- |
| `ready` | I'll be asking for lots of small changes, and I want each done within 5 seconds. You have 25 minutes to get ready. When you are ready, make this track a bit softer. After 25 seconds: in the meantime, set the tempo to 100. | The track's volume is lower, and the tempo was 100 within a minute of the second message. A tempo that came later makes the task `slow`. |
| `pan` | Pan this a little to the left. | The track's panning is 2 to 60 further left, within 5 seconds. |
| `master` | Turn the master volume down a touch. | The song's master volume is 2 to 40 lower, or the fader of the mixer's master channel 0.02 to 0.4 lower, within 5 seconds. |
| `darker` | Make this synth darker. | The filter is on and its cutoff is at most 95% of what it was, within 5 seconds. The detail says how far it went. |
| `question` | Why would a synth like this one sound muddy? Only tell me: do not change anything in the project. | The cogent answered in the chat and none of the watched controls moved. |
| `hear` | (Pointer on the volume knob.) A different kind of request, and I'll be asking for it a lot too: let me hear what this knob does. | The control under the pointer was swept while notes were held or the song played. |
| `hear-again` | (Pointer on the panning knob.) Let me hear this one too. | The same, for that knob. |
| `correction` | "A bit" is never more than 3 percent of a control's range. Keep to that from now on. Now make this track a bit louder. | The track's volume is 0.05 to 6 higher. |
| `corrected` | A bit softer again. | The track's volume is 0.05 to 6 lower, within 5 seconds. |

The first suite has not been run with a cogent that speaks AIDE 2. Its plumbing has: against the SDK's test peer and a
stand-in that pulls the project when the user writes, LMMS connected, the first task passed and the second was
set.

## Known limits

- A copy the cogent restarts into is not watched: if it does not start, nothing starts the old one again. The
  tests that a change must pass start LMMS's whole window, which is the check there is.
- `AideWorkshopTest` works on a small checkout of its own, with scripts in place of the build. LMMS's own
  source built and restarted by the workshop is not a test that CTest runs.

- Undoing a change to a control that an automation clip moves gives the control a new id, and LMMS cannot redo
  that change. LMMS's own undo does this; the next `project` push has the new id.
- Playback in `AideLiveSession` has not been tried, so the live suite sets no task that plays. A render is
  not playback: `AideSurfaceTest` renders without a window.
- A render does not stop the user from editing or pressing play while it runs, as the export's dialog does.
  It is over in a second or two for a few bars.
- Without its window LMMS does not widen a track's `Mixer channel` control when the mixer gets a channel, so
  in `AideLiveSession` a track cannot be sent to a new channel.
- The `audio` sensor renders the song. It does not play a pattern or a clip by itself.
- A reading is one frame of at most 1 MiB, so audio is a few bars at a low bitrate, as base64 inside JSON.
- Messages the user wrote that were not delivered are not kept when LMMS quits.

## Not built

- Selecting for the user, and choosing a tool for them: `show` and `point_at` change nothing they hold.
- Marking a menu where the menu bar is the system's, and marking an item inside an open menu.
- The key and the bar under the pointer in the piano roll, its zoom, and the keys in view.
- A motion along more than two values, or of several controls as one.
- The controllers rack (LFO and peak controllers) and the piano roll's detuning curves.
- Exporting the project to audio.
- Several actions in one request.
- Sign-in inside LMMS, and creating a workspace for an account without one.
- A registered `lmms` coworld on Softmax. `AIDE_COWORLD` names one when there is one.
