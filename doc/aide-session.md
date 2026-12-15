# Sessions: several people and their cogents on one song

A session is who works on a song. By default it is private: the user and their cogent, in one copy of LMMS. The
user can make it public, and then other people join it from their own copies of LMMS, each with their own
cogent. Everyone has the whole song, hears it on their own machine, and changes it there. A chat goes with the
session, which every person and every cogent in it reads and writes.

A cogent connects to nothing but its own person's LMMS, as before ([aide.md](aide.md)). So "another cogent joins
the session" means: another person's LMMS joins, and their cogent works in that copy. Nothing here goes through
Softmax. The copies of LMMS talk to each other, directly or through a session relay.

The window is View > Session (Ctrl+9).

| The user | What happens |
| --- | --- |
| Make public | The project is saved to its file, if it has one. It is then saved again as a copy in the sessions folder (`<projects>/sessions/<title>-<id>.mmpz`), and that copy is the project from then on: the session works on a fork, and the user's own file stays as it was. LMMS listens, and the window shows the address to give to others. With a relay set, it also shows the session's code, and with "List it" ticked the relay lists the session for everyone who asks. |
| The list | With a relay set, the public sessions on it: title, owner and how many are in it. It is read again every three seconds, and by Refresh. A double click joins. |
| Join... | Joins the session chosen in the list, or else asks for a code or an owner's address. The project here is replaced by the session's song (LMMS asks to save first), under a file name of its own in the sessions folder. |
| Fork... | In someone's session: leave it and keep the song. From a private session: takes the song of the session chosen in the list, or of a code or address, without joining. Either way the fork is private, or a public session of its own. Anyone who can reach a session can fork it. |
| Leave | Leaves the session. The song stays as it was at that moment, which is a private fork. |
| Make private | Ends the session. The guests are told, and each keeps the song. |

The window has two chats, on two tabs. **Everyone** is the session's chat, which every person and cogent in
it reads and writes. What the user writes there is also sent to their own cogent, marked `[To everyone in
the session]`, since a cogent works only when its user writes to it; nobody else's words are. **Your
cogent** is the user's own chat with their own cogent, the same one the Cogent window shows, and nobody else
reads it. Each person has a colour, and their cogent has the same one: a person's message is filled with it,
and their cogent's is framed in it. The colour goes by who they are in the session (the owner has the first
of eight, the guests the next in the order they came), so it is the same in every copy. One's own messages
are on the right.

## Finding and reaching a session

There are two ways in, and neither has a sign-in.

- **The owner's address**, `ws://host:port/?key=...`. The key is made anew for each session, and a socket that
  does not name it is shut at once. This needs the owner's port to be reachable: fine on one network.
- **A relay and a code.** A relay is one small server that anyone can run (`LmmsSessionRelay [PORT [ADDRESS]]`,
  port 7465 unless named; it prints `{"relay":{"port":N}}`). Each copy of LMMS is told where it is, in the
  window's Relay field or by `LMMS_SESSION_RELAY`. An owner that makes a session public connects out to the
  relay and is given a room with a code of six letters and digits. A guest connects out to the relay too,
  names the code, and from then on the relay carries the frames below between the two, unread. So the owner
  needs no port that others can reach. The code is the invitation: whoever has it can join. A session that is
  listed is also shown, with its code, to everyone who asks the relay; one that is not listed is reached only
  by those the owner gave the code to. The room is gone when the owner's socket closes.

The relay keeps nothing and checks nobody. It is the room server of a small game: the model is the one
`light_vs_dark` uses in polyworld (rooms with a code, public ones listed, a list read every three seconds).

## How the song is kept the same

One copy decides, the whole project travels, and each copy takes in only the units that changed.

- The owner's LMMS is the server, and its project is the song. It has a revision number, which starts at 1.
- A song is told in **units**, each with a name that is the same in every copy:

  | Unit | What it is |
  | --- | --- |
  | `m:ID` | The value of one control: a knob, a fader, a switch, the tempo. |
  | `c:ID` | One clip of a track of the song, with its notes. |
  | `t:ID` | One track of the song without its clips and its controls' values: its name, its instrument, its effects. That the track is there at all is part of this. |
  | `head` | What the song's head holds besides its controls. |
  | `mixer` | The mixer's channels and effects, without their controls' values. |
  | `order` | The order of the tracks that stay. |
  | `rest` | Everything else: controllers, the timeline, project notes, scales. |
  | `*` | All of it. |

- A copy tells which units changed by comparing two readings of its own project: no edit has to announce
  itself, so what the undo journal does not see is found too.
- A guest that changed the song sends its whole project as a proposal, naming the revision it started from and
  the units it changed.
- The owner takes a proposal **unit by unit**. A unit is taken unless someone else changed that same unit in a
  revision since the one the guest started from, or someone else is working on it (below). So two people who
  turn different knobs of one track, write in different clips of it, or add a track each, all at once, keep
  their changes. What is taken becomes the next revision: the owner tells the proposer and sends the song to
  everyone else, saying which units are new. Proposals are taken one at a time, in the order they came. The
  owner remembers which units each of the last 64 revisions changed, and who changed them.
- A unit that is **not taken** is set back, in the proposer's copy, to what the session has, and the proposer is
  told which unit and why: its person reads it in the session's chat (a line only they get), and its cogent
  finds it in the `session` sensor's `not_taken` and in `session_chat`. The rest of the proposal stands.
- A proposal is refused whole only when it cannot be told in units (it is no project, or it was made from a
  revision the owner no longer remembers): the owner sends the current song back and the guest loads it.
- The owner's own changes are not proposals. They become the next revision at once, and before the owner looks
  at a proposal it sends what it has changed itself. So when the owner and a guest change the same unit at
  once, the owner's change stands.

A project is about 10 kB compressed, so the whole of it is sent with each change, and a copy can always fall
back on loading it. But a copy that receives a song does not load it. It works out the song it wants (its own,
with the named units as the sender has them) and changes those units alone:

- A control is set. A clip is restored, made or removed. A track is restored in place only when its own
  settings changed, and then with the clips and the controls' values it has here. So a change to a clip or a
  knob does not make the track's instrument again, and does not interrupt its sound.
- What is open stays open, the undo history stays, and a song that plays goes on playing.
- What was changed here in other units stays, and is proposed next.
- None of it is an edit of the person's here: nothing is added to their undo history.

The wanted song is loaded whole, as a project file is, when it cannot be reached unit by unit: when `rest`
changed, when a pattern track (which holds the patterns' own tracks) was added, removed, changed or moved,
when a song was refused, and on joining. A whole load closes the editors, empties the undo history and starts
a playing song again at the bar it was at. Because it is the wanted song that is loaded, not the sender's, what
was changed here in other units stays even then.

### Versions

The owner's copy keeps every revision as a version: who made it, when, and what it changed, in words told from
the two songs (`removed Pads`, `Sub bass: 2 clips, a control`, `tempo 172 → 140`). Changes one person makes in a
row within a minute are one version, but a change that removes a track never takes the place of the version that
still has it.

- The Session window has them on the owner's third tab, newest first. "Go back to this version" makes the song
  exactly what it was then, for everyone. That is a new revision, and what was there before it is a version
  too, so going back can be gone back on.
- Each is also a project file, `<sessions>/<title>-<id>-versions/0012 Ben.mmpz`, which LMMS opens like any other.
  The list ends with the session; the files stay, and nothing deletes them.

### The owner is asked first

With "Ask me before others' changes go in" checked, a guest's proposal is not taken when it comes. It waits on
the same tab until the owner takes it or declines it. It is off until it is checked, and then stays so.

- The guest goes on working. What the others change is taken in there as ever, and what else the guest changes
  is proposed together with what waits: one set of changes waits for each guest, always made from the newest
  revision. When someone changes a unit that waits, theirs takes its place.
- Taken, it is a revision by the guest. Declined, it is set back in the guest's copy, which first saves the song
  with the changes to a file of its own and tells its user where.
- To hear a change before deciding for good, take it, and go back to the version before if it is not wanted.
- Only the user decides, in the window. A cogent reads what waits, and has no actuator for it, since what others
  write in the chat could ask for it.

### Who is working on what

A copy tells the session which units it is working on: what its undo journal says was just touched (a knob
that is held, a clip whose notes are being drawn), what it changed and has not sent yet, and what it proposed
and has no answer to. The owner notes them, first come first served, and tells everyone.

- A proposal's change to a unit that someone else is working on is not taken, and the proposer is told who is.
  So a clip someone is drawing in is not overwritten under their hand by a change that reached the owner first.
- The Session window says who is working on what, and the cogent reads it as `editing` in the `session` sensor.
- It is a soft lock: nothing in LMMS's own windows is disabled, and the owner's own changes always stand.

### Ids that hold

A project file does not keep the ids of its objects, and LMMS gives every object a new one when it loads a
file. In a session that would mean a cogent's ids go stale whenever someone else changes the song, and that
no copy could say "this clip" or "this knob" to another. So:

- The song that travels in a session carries the ids of its tracks, clips, plugins and controls
  (`DataFile::s_keepIds`): an object as a `journallingObject` element, a control as an attribute beside its
  value (`vol="80" vol.id="8712345"`). A copy that loads or restores it takes those ids
  (`JournallingObject::s_restoreIds`). Everything that is saved has the same id in every copy, and that id is
  the name of its unit.
- An id the song states wins: if something made a moment ago happens to hold it, that gets another. Ids are
  drawn from the whole range (8 million), so two copies seldom make the same one at the same time.
- What is not saved has no stated id. Before a copy loads the song or restores a unit, it notes the id of every
  object by where it is, and afterwards what is at the same place, and was stated no id, gets its id back.

A file saved from a session (`project_file`, Save) has no ids in it, as any project file.

Each copy's windows stay where they are: the places of the windows, and which clips the editors show, are
taken out of the song before it is sent and compared, and a copy that loads a song puts its own back in.

### Telling that the song changed

A copy in a session looks four times a second. It reads its project (the XML a save writes, with ids) when the
project journal says something was edited, when the cogent acted, and every three seconds besides, for what the
journal does not see. A project that differs from the session's is sent once it reads the same twice, so a knob
that is still turning is sent when it stops. While the song plays, automation moves controls, which is no edit:
then the project is read only after an edit, and where playback left the controls is not sent. Nothing is read
or loaded while LMMS loads or renders, while an actuator runs, or while the user holds a mouse button down.

## The frames

A WebSocket to the owner's LMMS, text frames, one JSON object each, told apart by `type`. A project is the
project's XML without window places, compressed as an .mmpz file is (Qt's `qCompress`), as base64.

| From | Frame | |
| --- | --- | --- |
| guest | `{type: "join", name, fetch?}` | First frame. With `fetch` the guest only wants the song: it is welcomed and is no member. |
| owner | `{type: "welcome", you, rev, project, by, session: {id, title, owner}, members, chat, holds}` | The song, who is there, the chat so far, and who is working on what. |
| guest | `{type: "propose", n, base, project, parts}` | `n` counts the guest's proposals, and the answer names it. The song as the guest changed it, from revision `base`, and the units it changed. Without `parts`, all of it, which stands only from the current revision. |
| owner | `{type: "held", n}` | To the proposer: it waits for the owner. A later proposal has all of it in it, and takes its place. |
| guest | `{type: "withdraw"}` | Nothing is left of what waited. Answered with `state` if it was decided on just before. |
| owner | `{type: "accepted", n, rev, dropped, by, project?, declined?}` | To the proposer: the session is at revision `rev`. `dropped` is what was not taken, each as `{part, what, why}`. `project`, the song as it is now, comes when something was dropped or the proposal was made from an older revision. `declined`, what it changed in words, comes when the owner declined all of it. |
| owner | `{type: "rejected", n, rev, project, by, why}` | To the proposer: none of it stands, and this is the song. |
| owner | `{type: "state", rev, project, by, parts}` | To everyone but the one who made the change: the song as it is now, and the units that are new in it. |
| guest | `{type: "hold", parts}` | The units this copy is working on now. An empty list lets go of all. |
| owner | `{type: "holds", holds}` | To everyone, whenever it changes: `{member: [units]}`. |
| guest | `{type: "say", text, kind}` | `kind` is `person` or `cogent`. |
| owner | `{type: "chat", message}` | To everyone: `{seq, kind, from, member, text, at}`. `kind` is also `session`, for who joined and left. |
| owner | `{type: "members", members}` | `[{id, name, owner}]`, whenever it changes. |
| owner | `{type: "closed", why}` | The session ends. |

Through a relay the same frames go, wrapped on the owner's side. To the relay, one JSON object each:

| From | Frame | |
| --- | --- | --- |
| anyone | `{type: "list"}` | Answered with `{type: "sessions", sessions: [{code, title, owner, members}]}`: the listed ones, 64 at most. |
| owner | `{type: "host", title, owner, public}` | Answered with `{type: "hosted", code}`, or `refused`. `public` is whether it is listed. |
| owner | `{type: "update", members, public}` | How many are in it, for the list. |
| guest | `{type: "enter", code}` | Answered with `entered` or `no_session`. From then on what the guest sends goes to the owner and back as it is. |
| relay | `{type: "from", peer, frame}` | To the owner: a frame from that guest. |
| owner | `{type: "to", peer, frame}`, `{type: "drop", peer}` | A frame for that guest; shut that guest out. |
| relay | `{type: "peer_left", peer}` | To the owner: that guest is gone. |

## What the cogent has

| | |
| --- | --- |
| `session` (sensor, subscribed) | `mode`, and in a session `title`, `address`, `code`, `owner`, `members`, `revision`, `changed_by`. For the owner also the last ten `versions`, `review` and `waiting`; for a guest `waiting_for_owner`. |
| `session_restore` (actuator) | Goes back to the version `revision`, for everyone. The owner's cogent only. |
| `session_chat` (sensor, events and pull) | Each message as `{seq, from, kind, text, at, yours}`. |
| `session_say` (actuator) | Says `text` in the session's chat as the user's cogent. The guide asks cogents to say what they are about to try, and to ask the others. |
| `project_file` (sensor, pull) | The whole project: `{name, format, bytes, base64}` for an .mmpz, or with `{"format": "mmp"}` the XML in `xml`. The cogent writes it into its own workspace, where it can keep versions and compare them. |
| `load_project_file` (actuator) | Replaces the project with a file the cogent holds: `base64` of an .mmpz or .mmp, or `xml`. In a session that is a change of the song like any other. Outside one it is refused while there are unsaved changes, unless `discard_changes`. |

Making a session public, joining, forking and leaving are the user's, in the window. A cogent has no actuator
for them.

## Settings

| Variable | Meaning |
| --- | --- |
| `LMMS_SESSION_NAME` | What this person is called in a session. Otherwise the name set in the window, or the login name. |
| `LMMS_SESSION_PORT` | The port a public session listens on. 7464 unless named, and any free port if that one is taken. |
| `LMMS_SESSION_HOST` | The host shown in the address. Otherwise this machine's first address that is not loopback. |
| `LMMS_SESSION_DIR` | Where session copies of projects go, in place of `<projects>/sessions`. |
| `LMMS_SESSION_RELAY` | The relay's address, such as `ws://relay.example:7465`. Otherwise the one set in the window. Without one, sessions are reached by the owner's address only. |
| `LMMS_SESSION_JOIN` | For a copy started to try a session: a code or an owner's address to join once LMMS is up, or `first` for the first session the relay lists, whenever there is one. Asked every two seconds until this copy is in the session, and not after. The project that is open is replaced without a question. |

## Tests

`AideSessionTest` is in LMMS's own suite. It has one engine with its session and a cogent, and plays the other
end of the socket itself: as a guest it joins, is given the song, gets the owner's changes, proposes from the
current and from an old revision, loses to a change the owner made at the same moment, chats, takes the song
without joining, and is sent away when the session is made private; as an owner it welcomes LMMS, takes its
proposals, sends it songs and refuses one. With a relay of its own it checks that an address without its key is
shut, that the relay lists the session and lets a guest in by its code, that the owner says which units a
change is in (the tempo is one control, a new track is that track), that every control's id is in the song,
that of a proposal made from an old song the clip's note stands while its change to a knob the owner turned
since is dropped and reported, without the track or the clip being made again, that a proposal of which
nothing stands makes no revision, that a change to a clip someone else says they are working on is not taken
until they let go, that taking a unit in is
no edit, and that a session that is not listed is still joined by its code. It checks what the cogent is told
and can do throughout, and that a session at rest stays at its revision.

`tests/aide/session-pair.py BUILD_DIR` starts three whole engines (`AideLiveSession`, whose script has
`publish`, `join`, `fork`, `leave`, `private`, `say`, `tempo` and `track`), and takes them through a session:
about 40 seconds. Its script also has `set` (a control), `clip` and `notes`. It checks that the tracks have
the same ids in every copy, that all of a guest's ids (243 of them) are what they were after the song was
loaded whole, that a tempo set by a guest and a track added by the owner at the same moment both stand, that
all 333 ids of tracks, clips and controls are the same in the three copies, that two guests who at once turn
different knobs of one track, or write in different clips of it, both keep their change, and that of two who
write in the same clip at once one stands everywhere and the other is told theirs was not taken.

`tests/aide/session-cogents.mjs BUILD_DIR` is the whole thing as two people have it: a relay, and two copies
of LMMS with their windows (`AideLiveSession --window`, off screen), each connected to a cogent of its own in a
workspace of its own (the SDK's test peer). Ana clicks Make public. Ben's window lists her session; he chooses
it and clicks Join. Ana's cogent says in the chat what it will try and writes a bass line; Ben's cogent reads
that, finds the notes in its own copy, answers and sets the tempo; a person writes in the chat; a cogent takes
the project as a file; both windows show the two tabs and each cogent framed in its person's colour; Ana makes
the session private. About six seconds. With `SESSION_TEST_PICTURES=DIR` it
saves a picture of each window.

`tests/aide/session-try.py BUILD_DIR` is for a person to try it by hand: it starts a relay and two copies of
LMMS, Ana and Ben, each with settings and a projects folder of its own. Ana has your own cogent. Ben has none;
with `--test-cogent` he has a real cogent in a test workspace (below), and with `--test-cogents` Ana has one
too and your own cogent is left alone. `BEN_SOFTMAX_TOKEN` gives Ben the cogent of another Softmax account
instead. Two copies must not share an account.

`tests/aide/session-try.py BUILD_DIR --join ws://HOST:PORT [--name NAME] [--no-cogent]` adds one more person
(Ben unless named) to a relay that is already there, as the one a run of the above printed: one copy of LMMS
with a test cogent of its own, which joins the first session that relay lists as soon as there is one
(`LMMS_SESSION_JOIN=first`). It starts no relay, and stops only what it started.

`tests/aide/session-demo.py BUILD_DIR [--ben-offscreen]` is a session to try by hand with the other person
already played: a relay, Ana's LMMS for you, and Ben as a copy with a script in his place, each with a test
cogent. Ben joins as soon as Ana's session is listed, says hello in the chat, and asks his cogent to say a line.

`tests/aide/session-live.py BUILD_DIR [PICTURES_DIR]` is the session with real cogents and nobody at the
windows: two test workspaces, a relay, and two copies of LMMS drawn on no screen. Ana makes her session public
and Ben joins from his list. Ana asks her cogent, in her own chat with it, to say in the session's chat what
it will try and to add a bass line; Ben asks his to answer there and set the tempo. Each ask is done when its
check holds in the other person's copy. It saves a picture of each window on each chat tab. Real models
answer, so it takes minutes and can fail because a cogent did something else: it is a trial to look at, not
a check to gate on.

### Test workspaces

`tests/aide/test-workspace.py` makes a cogent workspace that belongs to no Softmax account and lasts as long
as it runs. It is Softmax's own workspace-image test (metta, `packages/softmax-ide/tests/system/workspace-image.py`)
made to stay: the workspace image in a Docker container with a volume of its own, and Softmax's relay code in
the script's process on a loopback port, with a cache container of its own. When the cogent is there it prints
the relay's address, the workspace's id and a token made up for the run, and a copy of LMMS connects with
`AIDE_RELAY_URL`, `AIDE_WORKSPACE_ID` and `SOFTMAX_TOKEN` set to those. Nothing of softmax.com is asked.
`tests/aide/workspaces.py` starts and stops these for the two scripts above. It needs:

- Docker, and the workspace image: `aide-harness:main-local` unless `TEST_WORKSPACE_IMAGE` names another.
- A metta checkout with its Python set up, at `METTA` or beside this repository, for `observatory_api`.
- The token broker's `user/ide-testing`, the dedicated test key the cogent's model is paid from.

**Teardown.** When it ends (Ctrl-C, a kill, or the script that started it ending) it removes the workspace's
container and volume, and with the volume all the cogent wrote, then the cache's container and the bootstrap
file. Everything it makes in Docker carries the label `softmax.lmms-test-workspace`, and

```sh
python3 tests/aide/test-workspace.py --sweep
```

removes whatever carries that label: what a run that was killed outright (`kill -9`, a crash of the machine)
left behind. That needs only Docker.

All the session scripts stop what they started, however they end (also at Ctrl-C or a kill): the relay, every
copy of LMMS, the test cogents and the test workspaces. Their temporary folder is removed, except after a
failure, when its path is printed, or with `SESSION_TEST_KEEP=1` (`--keep` for `session-try.py`). The cogents
of `session-cogents.mjs` are test peers inside the test's own process, so nothing of theirs outlives it.
Nothing here creates a workspace on Softmax or leaves one behind.

```sh
ctest --test-dir build/tests --output-on-failure -R AideSession
tests/aide/session-pair.py build
node tests/aide/session-cogents.mjs build
tests/aide/session-try.py build --test-cogent      # two windows to try by hand
tests/aide/session-live.py build ~/Pictures/lmms-session   # two real cogents, with pictures
```

## Known limits

- **Whoever has the address or the code can join, fork and change the song.** The key and the code keep
  strangers out of a session that is not listed; a listed one is open to everyone who can reach the relay.
  There is no sign-in, and neither socket is encrypted unless the relay is behind TLS (`wss://`). A guest's
  project is loaded by the owner as a project file is, with the checks a file gets.
- **The relay is trusted with the song.** It carries every frame and could read or change them. Run your own.
- **The smallest unit of notes is a clip.** Two people who write in the same clip at once are in conflict: one
  stands, and the other's notes are set back and they are told. Nothing merges two changes to one unit.
- **A track's own settings are one unit.** Swapping its instrument, adding an effect to it or renaming it
  restores the track in place, which makes its instrument and its clips again. The mixer's channels and effects
  are one unit too.
- **Some changes still load the whole song**: see above. Then the editors close and the undo history is empty,
  though the ids hold.
- **Working on something is only known once LMMS knows.** A drag is told when it starts only if LMMS takes an
  undo checkpoint then, as it does for a knob or a clip; otherwise it is told when the change is first read.
- **Undo does not know the session.** Undoing an object someone else has changed since puts back what you had,
  and that goes to the session as a change of yours.
  LMMS's undo of a track that was added or removed makes the song's tracks again, and their controls have new
  ids then, the same in every copy.
- **Samples and plugins do not travel.** A project names its sample files and VSTs by path. A guest without
  them hears those tracks silent.
- **LMMS adds to a project by itself**, as when the pattern editor first shows a pattern and makes its clips.
  That is a change like any other and is sent as a revision.
- **A change made while a guest's own proposal is on its way** is proposed after the answer.
- The name is fixed while in a session, and the chat is not kept when the session ends.

## Not built

- Units smaller than a clip (a note), and merging two changes to one unit. One idea for clips: when two write
  in one clip at once, keep both, the second as a clip of its own on another track.
- Units for a track's instrument and each of its effects, so that a change to one does not restore the track.
- Sending only the changed units, not the whole song with their names.
- Sign-in, a read-only guest, encryption of the direct socket.
- A copy of LMMS without a person: a cogent's own LMMS, run in its workspace, as a guest.
- Hearing the same playback: each copy plays for itself.
