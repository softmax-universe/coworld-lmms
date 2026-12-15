#!/usr/bin/env node
/**
 * Two people, each in their own LMMS with their own cogent, in one session that the second finds in the
 * session browser.
 *
 *   node session-cogents.mjs BUILD_DIR
 *
 * Ana and Ben each run `BUILD_DIR/tests/AideLiveSession --window`: LMMS with its whole window, drawn on no
 * screen, with a script at the mouse. Each LMMS is connected to a cogent in a workspace of its own, which is the
 * AIDE SDK's test peer (the relay and a cogent in one), and this script plays both cogents. A relay of sessions
 * (`BUILD_DIR/tests/LmmsSessionRelay`) runs beside them. Nothing is asked of Softmax and nothing of the user's
 * is read or written.
 *
 * Done means: Ana clicked Make public and her cogent saw the session's code; Ben's Session window listed her
 * session, he chose it and clicked Join, and his cogent saw that it is in Ana's session; Ana's cogent said in
 * the session's chat what it would try and Ben's cogent read it; the track and notes Ana's cogent wrote were in
 * the project Ben's cogent sees, and the tempo Ben's cogent set was in Ana's; a person's message reached both
 * cogents; Ben's cogent took the project as a file; and when Ana made the session private, Ben's cogent saw that
 * it is in none. It prints PASS or FAIL and takes about half a minute.
 *
 * With SESSION_TEST_PICTURES naming a directory, a picture of each window is saved there.
 */
import assert from 'node:assert/strict'
import { spawn } from 'node:child_process'
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs'
import { registerHooks } from 'node:module'
import { tmpdir } from 'node:os'
import { dirname, join, resolve } from 'node:path'
import { createInterface } from 'node:readline'
import { fileURLToPath } from 'node:url'

registerHooks({
  resolve: (specifier, context, next) => next(specifier, specifier === 'ws' ? { ...context, parentURL: import.meta.url } : context),
})
const { startCogentPeer, testCredential } = await import('../../src/3rdparty/aide-sdk/tests/system/cogent-peer.mjs')

const build = process.argv[2] && resolve(process.argv[2])
assert(build, 'Usage: node session-cogents.mjs BUILD_DIR')
const here = dirname(fileURLToPath(import.meta.url))
const home = mkdtempSync(join(tmpdir(), 'lmms-session-cogents-'))
let code = 1
const children = []
// However it ends, what this started is stopped: the relay, both copies of LMMS and both cogents' workspaces
// (test peers on this machine). Their folder is removed unless the test failed or SESSION_TEST_KEEP is set.
function teardown () {
  for (const child of children) child.kill('SIGKILL')
  if (code === 0 && !process.env.SESSION_TEST_KEEP) rmSync(home, { recursive: true, force: true })
  else console.log(`  kept ${home}`)
  process.exit(code)
}
for (const signal of ['SIGINT', 'SIGTERM', 'SIGHUP']) process.on(signal, teardown)
const pictures = process.env.SESSION_TEST_PICTURES && resolve(process.env.SESSION_TEST_PICTURES)
const started = Date.now()
const step = text => console.log(`${((Date.now() - started) / 1000).toFixed(1).padStart(5)}s  ${text}`)

/** A program whose standard output is JSON lines. */
function run(program, args, env) {
  const child = spawn(program, args, { env, stdio: ['pipe', 'pipe', 'ignore'] })
  children.push(child)
  const lines = []
  createInterface({ input: child.stdout }).on('line', raw => {
    try { lines.push(JSON.parse(raw)) } catch { /* Not a line of this protocol. */ }
  })
  return { child, lines }
}
async function until(read, what, ms = 30_000) {
  const end = Date.now() + ms
  for (;;) {
    const value = read()
    if (value) return value
    if (Date.now() > end) throw new Error(`Waited ${ms / 1000}s for ${what}.`)
    await new Promise(done => setTimeout(done, 50))
  }
}

const relay = run(join(build, 'tests', 'LmmsSessionRelay'), ['0'], process.env)
const relayPort = (await until(() => relay.lines.find(line => line.relay), 'the relay')).relay.port

/** One person: their LMMS, the script at its mouse, and their cogent. */
async function person(name) {
  const folder = join(home, name)
  mkdirSync(join(folder, 'work'), { recursive: true })
  writeFileSync(join(folder, 'lmmsrc.xml'), `<?xml version="1.0"?>
<!DOCTYPE lmms-config-file>
<lmms>
  <app configured="1" disablebackup="1" openlastproject="0"/>
  <audioengine audiodev="Dummy (no sound output)" mididev="Dummy (no MIDI support)"/>
  <paths workingdir="${join(folder, 'work')}/"/>
  <ui enableautosave="0"/>
</lmms>
`)
  const cogent = await startCogentPeer({ token: testCredential, timeoutMs: 30_000 })
  const lmms = run(join(build, 'tests', 'AideLiveSession'), [join(folder, 'lmmsrc.xml'), '--window'], {
    ...process.env, QT_QPA_PLATFORM: 'offscreen', LMMS_AIDE_WORKSHOP: '0',
    LMMS_PLUGIN_DIR: process.env.LMMS_PLUGIN_DIR ?? join(build, 'plugins'), LMMS_DATA_DIR: process.env.LMMS_DATA_DIR ?? join(here, '..', '..', 'data') + '/',
    // The workspace of this person's cogent, on this machine.
    AIDE_RELAY_URL: `http://127.0.0.1:${cogent.port}`, AIDE_WORKSPACE_ID: `ws_${name.toLowerCase()}`, SOFTMAX_TOKEN: testCredential,
    SOFTMAX_API_URL: 'http://127.0.0.1:1',
    LMMS_SESSION_NAME: name, LMMS_SESSION_DIR: join(folder, 'sessions'), LMMS_SESSION_PORT: '0', LMMS_SESSION_HOST: '127.0.0.1',
    LMMS_SESSION_RELAY: `ws://127.0.0.1:${relayPort}`,
  })
  await cogent.hello({ timeoutMs: 90_000 })
  for (const sensor of ['session', 'session_chat', 'project']) assert((await cogent.subscribe(sensor)).result, sensor)
  const newest = sensor => cogent.senses(sensor).at(-1)?.frame.params.value
  return {
    name, cogent,
    /** What the user does, and LMMS's answer to it when it prints one under `answer`. */
    async user(command, answer) {
      const from = lmms.lines.length
      lmms.child.stdin.write(JSON.stringify(command) + '\n')
      return answer ? (await until(() => lmms.lines.slice(from).find(line => answer in line), `${name}'s LMMS to answer ${JSON.stringify(command)}`))[answer] : undefined
    },
    /** The newest reading of a state sensor for which `test` holds. */
    sees: (sensor, what, test) => until(() => (newest(sensor) && test(newest(sensor)) ? newest(sensor) : false), `${name}'s cogent to see ${what}`),
    /** A message of the session's chat, as the cogent was pushed it. */
    hears: (what, test) => until(() => cogent.senses('session_chat').flatMap(each => each.frame.params.events).find(test), `${name}'s cogent to hear ${what}`),
    async acts(actuator, args) {
      const frame = await cogent.act(actuator, args)
      assert(frame.result, `${name}'s cogent: ${actuator} was refused: ${JSON.stringify(frame.error)}`)
      return frame.result.result
    },
    async pulls(sensor, args) {
      const frame = await cogent.pull(sensor, args)
      assert(frame.result, `${name}'s cogent: the pull of ${sensor} was refused: ${JSON.stringify(frame.error)}`)
      return frame.result.value
    },
  }
}

try {
  const [ana, ben] = await Promise.all([person('Ana'), person('Ben')])
  await ana.sees('session', 'a private session', value => value.mode === 'private')
  step('Ana and Ben each have LMMS open, with a cogent in a workspace of their own')

  // Ana makes her session public, in the window.
  assert((await ana.user({ front: 'session' }, 'front')).ok)
  assert((await ana.user({ session_ui: { click: 'publish' } }, 'session_ui')).ok)
  const published = await ana.sees('session', 'a public session with a code', value => value.mode === 'public' && value.code)
  assert.match(published.code, /^[A-Z0-9]{6}$/)
  assert.match(published.address, /\?key=/)
  step(`Ana made her session public: code ${published.code}`)

  // Ben finds it in the session browser and joins it.
  assert((await ben.user({ front: 'session' }, 'front')).ok)
  const listed = await until(async () => {
    await ben.user({ session_ui: { click: 'refresh' } }, 'session_ui')
    await new Promise(done => setTimeout(done, 300))
    const ui = await ben.user({ session_ui: { list: true } }, 'session_ui')
    return ui.list.length ? ui : false
  }, "Ana's session in Ben's list")
  assert.equal(listed.list.length, 1)
  assert.match(listed.list[0], /by Ana \(1 in it\)/)
  assert((await ben.user({ session_ui: { choose: 'by Ana' } }, 'session_ui')).ok)
  assert((await ben.user({ session_ui: { click: 'join' } }, 'session_ui')).ok)
  const joined = await ben.sees('session', "that it is in Ana's session", value => value.mode === 'joined')
  assert.deepEqual([joined.owner, joined.members.map(each => each.name)], ['Ana', ['Ana', 'Ben']])
  await ana.sees('session', 'Ben among the members', value => value.members?.length === 2)
  step(`Ben's Session window listed "${listed.list[0]}"; he chose it and joined`)

  // Ana's cogent says what it will try, and tries it.
  await ana.acts('session_say', { text: "I'll add a bass line under the first bar. Tell me if it is too busy." })
  const announced = await ben.hears("Ana's cogent", message => message.kind === 'cogent' && message.from === 'Ana')
  assert.equal(announced.yours, false)
  const bass = await ana.acts('add_track', { type: 'instrument', name: 'Bass', instrument: 'tripleoscillator' })
  const clip = await ana.acts('add_clip', { track: bass.id, start: 0 })
  await ana.acts('set_notes', { clip: clip.id, notes: [0, 48, 96, 144].map(pos => ({ pos, len: 24, key: 36 })) })
  const theirs = await ben.sees('project', 'the bass track', value => value.tracks.some(each => each.name === 'Bass'))
  const heard = await until(async () => {
    const track = await ben.pulls('project', { track: theirs.tracks.find(each => each.name === 'Bass').id }).catch(() => null)
    return track?.clips?.[0]?.notes?.length === 4 ? track : false
  }, 'the four bass notes in the project Ben has')
  assert.deepEqual(heard.clips[0].notes.map(note => note.pos), [0, 48, 96, 144])
  step("Ana's cogent announced a bass line and wrote it; Ben's cogent read the message and has the notes")

  // Ben's cogent answers, and changes the song too.
  await ben.acts('session_say', { text: 'Not too busy. I am lifting the tempo to 132 to see how it sits.' })
  await ana.hears("Ben's cogent", message => message.kind === 'cogent' && message.from === 'Ben' && /132/.test(message.text))
  const outline = await ben.sees('project', 'the project', value => value.tempo)
  await ben.acts('set_control', { id: outline.tempo.id, value: 132 })
  // A project is pushed while it loads, too: the tempo comes before the tracks.
  await ana.sees('project', 'the tempo Ben set, with the bass line still there',
    value => value.tempo.value === 132 && value.tracks.some(each => each.name === 'Bass'))
  await ana.sees('session', "that Ben's change was the last", value => value.changed_by === 'Ben')
  step("Ben's cogent answered and set the tempo to 132; Ana's project has it, with the bass line")

  // A person speaks in the same chat.
  assert.equal(await ben.user({ say: 'Keep the tempo. Can the bass go an octave down?' }, 'said'), true)
  const asked = await ana.hears('Ben', message => message.kind === 'person' && message.from === 'Ben')
  assert.match(asked.text, /octave/)
  await ben.hears('his own user', message => message.kind === 'person' && message.yours)

  // What a person writes in the window's chat with everyone also reaches their own cogent, as a message from
  // them: a cogent works only when its user writes to it. It does not reach the other person's cogent that way.
  const words = 'Ben, can you thin out the drums? My cogent, please tidy the empty tracks.'
  assert((await ana.user({ session_ui: { write: words } }, 'session_ui')).ok)
  await ben.hears('Ana', message => message.kind === 'person' && message.from === 'Ana' && message.text === words)
  const passed = await ana.cogent.waitFor(frame => frame.method === 'chat.send', { timeoutMs: 30_000, what: "Ana's words in her own chat with her cogent" })
  assert.equal(passed.frame.params.text, `[To everyone in the session] ${words}`)
  assert.equal(passed.frame.params.context.said_in, 'session_chat')
  assert(!ben.cogent.received.some(({ frame }) => frame.method === 'chat.send'), "Ben's cogent was not given work by Ana")
  step("What Ana wrote to everyone reached her own cogent as a message, and was not sent to Ben's as one")

  // The Session window has two chats: everyone's, and the user's with their own cogent. In everyone's, a
  // person and their cogent share a colour, and it is the same colour in every copy: a cogent's message is
  // framed in it. Ana, the owner, has the first colour and Ben the second.
  for (const person of [ana, ben]) {
    const ui = await person.user({ session_ui: { list: true } }, 'session_ui')
    assert.deepEqual(ui.tabs.slice(0, 2), ['Everyone', 'Your cogent'])
    const everyone = ui.chats[0]
    const framed = accent => everyone.split(`bgcolor="${accent}"`).length - 1
    assert.equal(framed('#4f9dff'), 1, `${person.name} sees Ana's cogent framed in Ana's colour`)
    assert.equal(framed('#ff8a3d'), 1, `${person.name} sees Ben's cogent framed in Ben's colour`)
    assert.match(everyone, person === ben ? /Your cogent/ : /Ben's cogent/)
    assert.match(everyone, person === ben ? /Ben \(you\)/ : /Ana's cogent|Your cogent/)
  }
  step('Both windows show the chat on two tabs, with a colour for each person that their cogent shares')

  // Ben's cogent keeps the song as a file of its own.
  const file = await ben.pulls('project_file', { format: 'mmp' })
  assert.match(file.xml, /name="Bass"/)
  assert.match(file.xml, /bpm="132"/)
  step('A person spoke in the chat, and Ben\'s cogent took the project as a file')

  if (pictures) {
    mkdirSync(pictures, { recursive: true })
    for (const each of [ana, ben]) assert((await each.user({ picture: join(pictures, `${each.name}.png`) }, 'picture')).ok)
  }

  // Ana ends it. Ben keeps the song.
  assert((await ana.user({ session_ui: { click: 'publish' } }, 'session_ui')).ok)
  await ben.sees('session', 'that it is in no session', value => value.mode === 'private')
  const kept = await ben.sees('project', 'the song still', value => value.tempo.value === 132 && value.tracks.some(each => each.name === 'Bass'))
  assert(kept)
  step('Ana made the session private; Ben kept the song')
  console.log(`PASS session with cogents: two people, two cogents, one relay, in ${((Date.now() - started) / 1000).toFixed(0)}s`)
  code = 0
} catch (error) {
  console.log(`FAIL: ${error.message}\n${error.stack?.split('\n').slice(1, 4).join('\n')}\n  see ${home}`)
} finally {
  teardown()
}
