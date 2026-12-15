# Sessions: several people and their cogents on one song

A session is who works on a song. By default it is private: the user and their cogent, in one copy of LMMS. The
user can make it public, and then other people join it from their own copies of LMMS, each with their own
cogent. Everyone has the whole song, hears it on their own machine, and changes it there. A chat goes with the
session, which every person and every cogent in it reads and writes.

A cogent connects to nothing but its own person's LMMS, as before ([aide.md](aide.md)). So "another cogent joins
the session" means: another person's LMMS joins, and their cogent works in that copy. Nothing here goes through
Softmax. The copies of LMMS talk to each other directly.

The window is View > Session (Ctrl+9).

| The user | What happens |
| --- | --- |
| Make public | The project is saved to its file, if it has one. It is then saved again as a copy in the sessions folder (`<projects>/sessions/<title>-<id>.mmpz`), and that copy is the project from then on: the session works on a fork, and the user's own file stays as it was. LMMS listens, and the window shows the address to give to others. |
| Join... | Asks for an owner's address. The project here is replaced by the session's song (LMMS asks to save first), under a file name of its own in the sessions folder. |
| Fork... | In someone's session: leave it and keep the song. From a private session: asks for an address and takes that session's song without joining. Either way the fork is private, or a public session of its own. Anyone who can reach a session can fork it. |
| Leave | Leaves the session. The song stays as it was at that moment, which is a private fork. |
| Make private | Ends the session. The guests are told, and each keeps the song. |

## How the song is kept the same

It is the simplest thing that works: the whole project travels, and one copy decides.

- The owner's LMMS is the server, and its project is the song. It has a revision number, which starts at 1.
- A guest that changed the song sends its whole project as a proposal, naming the revision it started from.
- The owner takes a proposal made from the current revision: it loads that project, counts the revision up,
  tells the proposer and sends the song to everyone else. Proposals are taken one at a time, in the order they
  came.
- A proposal from an older revision is refused: the owner sends the current song back, and the guest loads it.
  That guest's change is lost.
- The owner's own changes are not proposals. They become the next revision at once, and before the owner looks
  at a proposal it sends what it has changed itself. So when the owner and a guest change the song at once, the
  owner's change stands.

A project is about 10 kB compressed, so sending all of it for each change costs little. What it does cost is
that a copy that receives a song loads it as a project, with all that a load does:

- Every `id` is new. A cogent reads `project` again before it goes on; the `session` sensor and the guide say so.
- The undo history is empty.
- Editors that showed a clip are closed, since the clip they showed is gone.
- A song that was playing starts again at the bar it was at.
- Changes made here and not yet taken by the owner are lost. That is at most the quarter of a second or so
  between an edit and its proposal.

Each copy's windows stay where they are: the places of the windows are taken out of the song before it is sent
and compared, and a copy that loads a song puts its own back in.

### Telling that the song changed

A copy in a session looks four times a second. It reads its project (the same XML a save writes) when the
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
| guest | `{type: "propose", base, project}` | The song as the guest changed it, from revision `base`. |
| owner | `{type: "accepted", rev}` | To the proposer: its song is revision `rev`. |
| owner | `{type: "rejected", rev, project, by, why}` | To the proposer: the song as it is. |
| owner | `{type: "state", rev, project, by}` | To everyone but the one who made the change: the song as it is now. |
| guest | `{type: "say", text, kind}` | `kind` is `person` or `cogent`. |
| owner | `{type: "chat", message}` | To everyone: `{seq, kind, from, member, text, at}`. `kind` is also `session`, for who joined and left. |
| owner | `{type: "members", members}` | `[{id, name, owner}]`, whenever it changes. |
| owner | `{type: "closed", why}` | The session ends. |

## What the cogent has

| | |
| --- | --- |
| `session` (sensor, subscribed) | `mode`, and in a session `title`, `address`, `owner`, `members`, `revision`, `changed_by`. |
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

## Tests

`AideSessionTest` is in LMMS's own suite. It has one engine with its session and a cogent, and plays the other
end of the socket itself: as a guest it joins, is given the song, gets the owner's changes, proposes from the
current and from an old revision, loses to a change the owner made at the same moment, chats, takes the song
without joining, and is sent away when the session is made private; as an owner it welcomes LMMS, takes its
proposals, sends it songs and refuses one. It checks what the cogent is told and can do throughout, and that a
session at rest stays at its revision.

`tests/aide/session-pair.py BUILD_DIR` starts three whole engines (`AideLiveSession`, whose script has
`publish`, `join`, `fork`, `leave`, `private`, `say` and `tempo`), and takes them through a session: about 25
seconds.

```sh
ctest --test-dir build/tests --output-on-failure -R AideSession
tests/aide/session-pair.py build
```

## Known limits

- **Anyone who can reach the port can join, fork and change the song.** There is no sign-in and no invitation,
  and the socket is not encrypted. A guest's project is loaded by the owner as a project file is, with the
  checks a file gets. Use it on a network you trust.
- **Reaching the owner is the network's business.** The address is the owner's machine and port. On one network
  that works as it is; across the internet the owner needs a forwarded port or a tunnel. There is no directory
  of sessions: the owner gives the address to people.
- **A load for every change.** See above: new ids, no undo, editors closed. A cogent in the middle of several
  actions when someone else's change arrives finds its ids gone. This is what sending changes instead of songs
  would mend.
- **Samples and plugins do not travel.** A project names its sample files and VSTs by path. A guest without
  them hears those tracks silent.
- **LMMS adds to a project by itself**, as when the pattern editor first shows a pattern and makes its clips.
  That is a change like any other and is sent as a revision.
- **A change made while a guest's own proposal is on its way** is proposed after the answer, from the new
  revision.
- The name is fixed while in a session, and the chat is not kept when the session ends.

## Not built

- Changes sent as changes: a delta of the project, or the edit itself, with ids that hold across copies, so
  that nothing is loaded again and two changes to different tracks both stand.
- Sign-in, invitations, a read-only guest, and a list of public sessions to find one in.
- A relay, so that the owner needs no reachable port.
- A copy of LMMS without a person: a cogent's own LMMS, run in its workspace, as a guest.
- Hearing the same playback: each copy plays for itself.
