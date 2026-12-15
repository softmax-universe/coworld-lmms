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
it reads and writes. **Your cogent** is the user's own chat with their own cogent, the same one the Cogent
window shows, and nobody else reads it. Each person has a colour, and their cogent has the same one: a
person's message is filled with it, and their cogent's is framed in it. The colour goes by who they are in the
session (the owner has the first of eight, the guests the next in the order they came), so it is the same in
every copy. One's own messages are on the right.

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

One copy decides, the whole project travels, and each copy takes in only the parts that changed.

- The owner's LMMS is the server, and its project is the song. It has a revision number, which starts at 1.
- A song is told in **parts**: `head` (tempo, time signature, master volume and pitch), `mixer`, `track:ID` for
  each track of the song, `order` (which tracks there are and in which order), and `rest` (everything else:
  controllers, the timeline, project notes, scales). `*` is all of it.
- A guest that changed the song sends its whole project as a proposal, naming the revision it started from and
  the parts it changed.
- The owner takes a proposal made from the current revision. It also takes one made from an older revision if
  none of the revisions since changed any of the same parts. Then two people who change different parts at
  once, one track and another or a track and the tempo, both keep their change. The owner takes the proposal's
  parts into its song, counts the revision up, tells the proposer and sends the song to everyone else, saying
  which parts are new. Proposals are taken one at a time, in the order they came. The owner remembers which
  parts each of the last 64 revisions changed.
- A proposal that changed a part someone else changed since is refused: the owner sends the current song back,
  and the guest loads it whole. That guest's change is lost.
- The owner's own changes are not proposals. They become the next revision at once, and before the owner looks
  at a proposal it sends what it has changed itself. So when the owner and a guest change the same part at
  once, the owner's change stands.

A project is about 10 kB compressed, so the whole of it is sent with each change, and a copy can always fall
back on loading it. But where it can, a copy that receives a song does not load it. It restores the parts
named, each as an undo restores it, and leaves the rest alone:

- What is open stays open, the undo history stays, and a song that plays goes on playing.
- What was changed here in other parts stays, and is proposed next.
- None of it is an edit of the person's here: nothing is added to their undo history.

The song is loaded whole, as a project file is, when that cannot be done part by part: when `rest` changed,
when tracks changed places, when a pattern track (which holds the patterns' own tracks) was added, removed or
changed, when a song was refused, and on joining. A whole load closes the editors, empties the undo history and
starts a playing song again at the bar it was at.

### Ids that hold

A project file does not keep the ids of its objects, and LMMS gives every object a new one when it loads a
file. In a session that would mean a cogent's ids go stale whenever someone else changes the song, and that
no copy could say "this track" to another. So:

- The song that travels in a session carries the ids of its tracks and clips (`DataFile::s_keepIds`), and a
  copy that loads or restores it takes those ids (`JournallingObject::s_restoreIds`). A track has the same id
  in every copy, and that id is the name of its part.
- A knob is not saved with an id. Before a copy loads the song or restores a part, it notes the id of every
  object by where it is (under its track or clip, or under the song or the mixer), and afterwards what is at
  the same place gets its id back.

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
| owner | `{type: "welcome", you, rev, project, by, session: {id, title, owner}, members, chat}` | The song, who is there, and the chat so far. |
| guest | `{type: "propose", base, project, parts}` | The song as the guest changed it, from revision `base`, and the parts it changed. Without `parts`, all of it. |
| owner | `{type: "accepted", rev}` | To the proposer: its song is revision `rev`. |
| owner | `{type: "rejected", rev, project, by, why}` | To the proposer: the song as it is. |
| owner | `{type: "state", rev, project, by, parts}` | To everyone but the one who made the change: the song as it is now, and the parts that are new in it. |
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
| `session` (sensor, subscribed) | `mode`, and in a session `title`, `address`, `code`, `owner`, `members`, `revision`, `changed_by`. |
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

## Tests

`AideSessionTest` is in LMMS's own suite. It has one engine with its session and a cogent, and plays the other
end of the socket itself: as a guest it joins, is given the song, gets the owner's changes, proposes from the
current and from an old revision, loses to a change the owner made at the same moment, chats, takes the song
without joining, and is sent away when the session is made private; as an owner it welcomes LMMS, takes its
proposals, sends it songs and refuses one. With a relay of its own it checks that an address without its key is
shut, that the relay lists the session and lets a guest in by its code, that the owner says which parts a
change is in, that a change to the mixer made from a song two revisions old stands beside the tempo and the
track that came meanwhile while a change to the tempo from that old song is refused, that taking a part in is
no edit, and that a session that is not listed is still joined by its code. It checks what the cogent is told
and can do throughout, and that a session at rest stays at its revision.

`tests/aide/session-pair.py BUILD_DIR` starts three whole engines (`AideLiveSession`, whose script has
`publish`, `join`, `fork`, `leave`, `private`, `say`, `tempo` and `track`), and takes them through a session:
about 30 seconds. It checks that the tracks have the same ids in every copy, that all of a guest's ids (243
of them) are what they were after the song was loaded whole, and that a tempo set by a guest and a track
added by the owner at the same moment both stand.

`tests/aide/session-cogents.mjs BUILD_DIR` is the whole thing as two people have it: a relay, and two copies
of LMMS with their windows (`AideLiveSession --window`, off screen), each connected to a cogent of its own in a
workspace of its own (the SDK's test peer). Ana clicks Make public. Ben's window lists her session; he chooses
it and clicks Join. Ana's cogent says in the chat what it will try and writes a bass line; Ben's cogent reads
that, finds the notes in its own copy, answers and sets the tempo; a person writes in the chat; a cogent takes
the project as a file; both windows show the two tabs and each cogent framed in its person's colour; Ana makes
the session private. About six seconds. With `SESSION_TEST_PICTURES=DIR` it
saves a picture of each window.

`tests/aide/session-try.py BUILD_DIR` is for a person to try it by hand: it starts a relay and two copies of
LMMS, Ana and Ben, each with settings and a projects folder of its own. Ana has your own cogent. Ben has none,
unless `BEN_SOFTMAX_TOKEN` is the credential of a second account (a test user), and then he has that account's
cogent in its workspace. Two copies must not share an account.

All of these stop what they started, however they end (also at Ctrl-C or a kill): the relay, every copy of
LMMS and the test cogents. Their temporary folder is removed, except after a failure, when its path is
printed, or with `SESSION_TEST_KEEP=1` (`--keep` for `session-try.py`). The cogents of `session-cogents.mjs`
are test peers inside the test's own process, so nothing of theirs outlives it. Nothing here creates a
workspace on Softmax or leaves one behind; what a real cogent wrote into its own workspace stays there.

```sh
ctest --test-dir build/tests --output-on-failure -R AideSession
tests/aide/session-pair.py build
node tests/aide/session-cogents.mjs build
```

## Known limits

- **Whoever has the address or the code can join, fork and change the song.** The key and the code keep
  strangers out of a session that is not listed; a listed one is open to everyone who can reach the relay.
  There is no sign-in, and neither socket is encrypted unless the relay is behind TLS (`wss://`). A guest's
  project is loaded by the owner as a project file is, with the checks a file gets.
- **The relay is trusted with the song.** It carries every frame and could read or change them. Run your own.
- **A part is a whole track.** Two people who change the same track at once, even different clips of it, are
  in conflict, and one change is lost. So are two who both add a track at once (both change `order`).
- **Some changes still load the whole song**: see above. Then the editors close and the undo history is empty,
  though the ids hold.
- **Samples and plugins do not travel.** A project names its sample files and VSTs by path. A guest without
  them hears those tracks silent.
- **LMMS adds to a project by itself**, as when the pattern editor first shows a pattern and makes its clips.
  That is a change like any other and is sent as a revision.
- **A change made while a guest's own proposal is on its way** is proposed after the answer.
- The name is fixed while in a session, and the chat is not kept when the session ends.

## Not built

- Parts smaller than a track (a clip, a note), and merging two changes to one part.
- Sending only the changed parts, not the whole song with their names.
- Sign-in, a read-only guest, encryption of the direct socket.
- A copy of LMMS without a person: a cogent's own LMMS, run in its workspace, as a guest.
- Hearing the same playback: each copy plays for itself.
