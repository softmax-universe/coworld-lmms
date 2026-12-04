/**
 * A scripted cogent for LMMS: a stand-in for Softmax and for a workspace's relay that starts a real LMMS,
 * takes what its sensors push, pulls what they hold back and works its actuators, as a cogent's policy would
 * with `aide pull` and `aide act`.
 *
 *   node scripted-cogent.mjs /path/to/lmms
 *
 * Done means: LMMS bound, registered its guide, offered its sensors and actuators, pushed the project as an
 * outline, and the script built a short piece through the actuators (an instrument track with notes, a mixer
 * channel with an effect, a drum pattern, tempo, playback, undo) with every answer, the next `project` push and
 * what a pull of the project returns agreeing, and heard a bar of it through a pull of `audio`. It prints PASS
 * and exits 0, or says what differed and exits 1. The whole run is limited to two minutes.
 *
 * Every frame LMMS sends is checked against the AIDE contract softmax.com publishes, fetched when the script
 * starts (AIDE_CONTRACT names a file to read instead). No copy of the contract is kept here.
 *
 * LMMS runs with its own configuration and working directory under a temporary directory, with no audio or MIDI
 * device, so the run touches nothing of the user's and makes no sound. QT_QPA_PLATFORM=offscreen runs it with
 * no display. AIDE_TEST_TRACE=1 prints each frame's kind. AIDE_TEST_HOLD=1 keeps LMMS open after the checks, with
 * a chat that answers and the user's actions printed, to try the surface by hand.
 */
import assert from 'node:assert/strict'
import { spawn } from 'node:child_process'
import { randomUUID } from 'node:crypto'
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { createServer } from 'node:http'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import Ajv from 'ajv/dist/2020.js'
import addFormats from 'ajv-formats'
import { WebSocketServer } from 'ws'

const lmms = process.argv[2]
assert(lmms, 'Usage: node scripted-cogent.mjs /path/to/lmms')
const TOKEN = 'test-credential'
const WORKSPACE = '58bda2da-38b3-4d5e-9f3a-0c1d2e3f4a5b'
const LIMIT_MS = 120_000

const published = 'https://softmax.com/docs/static/aide/1.0.0/asyncapi.json'
const contract = JSON.parse(
  process.env.AIDE_CONTRACT
    ? readFileSync(process.env.AIDE_CONTRACT, 'utf8')
    : await fetch(published, { signal: AbortSignal.timeout(30_000) }).then(response => {
        assert(response.ok, `The published AIDE contract returned HTTP ${response.status}`)
        return response.text()
      })
)
assert(contract.components.schemas.surface_pullResult,
  'This contract has no surface.pull. Name one that defines it with AIDE_CONTRACT=/path/to/asyncapi.json.')
const ajv = addFormats(new Ajv({ strict: false, allErrors: true }))
ajv.addSchema({ components: { schemas: contract.components.schemas } }, 'aide')

/** `value` is what the contract's schema `name` describes. */
function inContract(name, value) {
  const valid = ajv.getSchema(`aide#/components/schemas/${name}`)
  assert(valid, `The contract has no ${name}`)
  assert(valid(value), `LMMS sent a frame outside ${name}: ${ajv.errorsText(valid.errors)}\n${JSON.stringify(value).slice(0, 2000)}`)
}

// What LMMS has sent, and who is waiting for it.
const seen = { guide: null, affordances: null, sensors: {}, sessions: [], methods: [], history: [] }
const waiters = []
function arrived() {
  for (const waiter of [...waiters]) {
    const value = waiter.test()
    if (value) {
      waiters.splice(waiters.indexOf(waiter), 1)
      waiter.resolve(value)
    }
  }
}
/** Resolves with the first truthy value of `test`, checked each time LMMS sends something. */
function until(what, test, seconds = 30) {
  return new Promise((resolve, reject) => {
    const waiter = { test, resolve }
    waiters.push(waiter)
    const timer = setTimeout(() => reject(new Error(`LMMS did not send ${what} within ${seconds} seconds`)), seconds * 1000)
    waiter.resolve = value => (clearTimeout(timer), resolve(value))
    arrived()
  })
}

let socket = null
let sequence = 0
const pending = new Map()
const scope = { scope: 'workspace', coworld: null, league: null }

/** The requests LMMS makes of its cogent, answered as a workspace would. */
function answer(method, params, id) {
  inContract(`${method.replace('.', '_')}Params`, params)
  seen.methods.push(method)
  if (method === 'session.open') {
    const session = {
      id: `session-${params.source}`, parent_session_id: null, title: '', started_at: new Date().toISOString(),
      ended_at: null, active_request_ids: [], pending: [], scope: params.scope ?? scope, revision: 0,
    }
    seen.sessions.push({ id, source: params.source, client: params.client })
    return { session }
  }
  if (method === 'chat.history') {
    // As the harness answers: the newest page first, each page oldest first, and the cursor of the page before.
    seen.history.push(params)
    const said = sequence => ({
      id: randomUUID(), session_id: params.session_id, request_id: randomUUID(), sequence, kind: 'message',
      message: { role: sequence % 2 ? 'user' : 'assistant', content: `Said ${sequence}` }, created_at: new Date().toISOString(),
    })
    const result = params.cursor === undefined ? { items: [said(3), said(4)], next_cursor: '3' } : { items: [said(1), said(2)], next_cursor: null }
    inContract('chat_historyResult', result)
    return result
  }
  if (method === 'chat.send') {
    // With AIDE_TEST_HOLD the script stays up after its checks and answers the chat, for a person to try.
    const text = params.messages[0].content
    console.log(`chat.send: ${text}`)
    setTimeout(() => {
      const record = {
        id: randomUUID(), session_id: params.session_id, request_id: id, sequence: ++sequence, kind: 'message',
        message: { role: 'assistant', content: `The scripted cogent heard: ${text}` },
      }
      inContract('chat_messageParams', record)
      socket.send(JSON.stringify({ jsonrpc: '2.0', method: 'chat.message', params: record }))
      socket.send(JSON.stringify({ jsonrpc: '2.0', method: 'chat.finished', params: { session_id: params.session_id, request_id: id, status: 'completed' } }))
    }, 500)
    return { accepted: true, session_id: params.session_id, request_id: id }
  }
  if (method === 'surface.event') {
    const { data } = params
    if (data.kind === 'client_guide') {
      seen.guide = data.guide
      return { data: { registered: true } }
    }
    if (data.kind === 'affordances') seen.affordances = data
    else if (data.kind === 'sensor') {
      ;(seen.sensors[data.sensor] ??= []).push(data)
      if (data.sensor === 'user_action' && process.env.AIDE_TEST_HOLD) console.log(`user_action: ${JSON.stringify(data.value.events)}`)
    }
    else assert.fail(`LMMS sent an event of an unknown kind: ${JSON.stringify(data).slice(0, 300)}`)
    return { data: {} }
  }
  assert.fail(`LMMS made a request this script has no answer to: ${method}`)
}

/** One `surface.act`, as a policy's `aide act` sends it. Resolves with the frame LMMS answers. */
function act(data) {
  const id = randomUUID()
  socket.send(JSON.stringify({ jsonrpc: '2.0', id, method: 'surface.act', params: { scope, data } }))
  return new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(new Error(`LMMS did not answer ${JSON.stringify(data).slice(0, 200)}`)), 30_000)
    pending.set(id, frame => (clearTimeout(timer), resolve(frame)))
  })
}
/** One `surface.pull`, as a policy's `aide pull` sends it. Resolves with the frame LMMS answers. */
function pullFrame(data) {
  const id = randomUUID()
  const params = { scope, data }
  inContract('surface_pullParams', params)
  socket.send(JSON.stringify({ jsonrpc: '2.0', id, method: 'surface.pull', params }))
  return new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(new Error(`LMMS did not answer the pull ${JSON.stringify(data).slice(0, 200)}`)), 30_000)
    pending.set(id, frame => (clearTimeout(timer), resolve(frame)))
  })
}
/** One sensor read with arguments, expected to work: resolves with its value. */
async function pull(sensor, args = {}) {
  const frame = await pullFrame({ sensor, args })
  assert(frame.result, `the pull of ${sensor} was answered with an error: ${JSON.stringify(frame.error)}`)
  inContract('surface_pullResult', frame.result)
  assert.equal(frame.result.data.ok, true, `the pull of ${sensor} failed: ${frame.result.data.error}`)
  assert.equal(frame.result.data.sensor, sensor)
  return frame.result.data.value
}
/** One pull, expected to be refused by LMMS with a reason. */
async function unread(sensor, args = {}) {
  const frame = await pullFrame({ sensor, args })
  assert.equal(frame.result?.data.ok, false, `the pull of ${sensor} should have failed: ${JSON.stringify(frame).slice(0, 300)}`)
  assert.match(frame.result.data.error, /\S/)
  return frame.result.data.error
}
/** One actuator, expected to work: resolves with its result. */
const called = new Set()
async function actuate(actuator, args = {}) {
  called.add(actuator)
  const frame = await act({ kind: 'actuate', actuator, args })
  assert(frame.result, `${actuator} was answered with an error: ${JSON.stringify(frame.error)}`)
  inContract('surface_actResult', frame.result)
  assert.equal(frame.result.data.ok, true, `${actuator} failed: ${frame.result.data.error}`)
  return frame.result.data.result
}
/** One actuator, expected to be refused by LMMS with a reason. */
async function refused(actuator, args = {}) {
  const frame = await act({ kind: 'actuate', actuator, args })
  assert.equal(frame.result?.data.ok, false, `${actuator} should have failed: ${JSON.stringify(frame)}`)
  assert.match(frame.result.data.error, /\S/)
  return frame.result.data.error
}

// The platform's two routes: the account's workspace, and the upgrade to its relay.
const trace = process.env.AIDE_TEST_TRACE ? (...parts) => console.error('[trace]', ...parts) : () => {}
const http = createServer((request, response) => {
  trace(request.method, request.url)
  assert.equal(request.headers.authorization, `Bearer ${TOKEN}`)
  assert.equal(`${request.method} ${request.url}`, 'GET /api/observatory/v2/hermes')
  response.setHeader('content-type', 'application/json')
  response.end(JSON.stringify({ provisioning_id: WORKSPACE, player_id: 'ply_1', status: 'ready' }))
})
const relay = new WebSocketServer({ server: http, handleProtocols: protocols => (protocols.has('aide.1.0.0') ? 'aide.1.0.0' : false) })
relay.on('connection', (connection, request) => {
  assert.equal(request.url, `/api/observatory/v2/workspaces/${WORKSPACE}/aide/1.0.0/frontend`)
  let bound = false
  connection.on('message', raw => {
    const frame = JSON.parse(raw.toString())
    trace(frame.method ?? (frame.auth ? 'auth' : 'answer'), frame.params?.data?.kind ?? '', frame.params?.data?.sensor ?? '')
    if (!bound) {
      // LMMS sends no header: its first frame says whose it is.
      assert.deepEqual(frame, { auth: { token: TOKEN } })
      bound = true
      socket = connection
      connection.send(JSON.stringify({ binding: { max_message_bytes: 1024 * 1024 } }))
      connection.send(JSON.stringify({ jsonrpc: '2.0', method: 'aide.presence', params: { present: true } }))
      return
    }
    if (frame.method) {
      connection.send(JSON.stringify({ jsonrpc: '2.0', id: frame.id, result: answer(frame.method, frame.params, frame.id) }))
    } else {
      pending.get(frame.id)?.(frame)
      pending.delete(frame.id)
    }
    arrived()
  })
})
await new Promise(resolve => http.listen(0, '127.0.0.1', resolve))
const { port } = http.address()

// LMMS, with nothing of the user's: its own configuration, working directory and no devices.
const home = mkdtempSync(join(tmpdir(), 'lmms-aide-'))
mkdirSync(join(home, 'work'))
writeFileSync(join(home, 'lmmsrc.xml'), `<?xml version="1.0"?>
<!DOCTYPE lmms-config-file>
<lmms>
  <app configured="1" nommpz="1" disablebackup="1" openlastproject="0"/>
  <audioengine audiodev="Dummy (no sound output)" mididev="Dummy (no MIDI support)"/>
  <paths workingdir="${join(home, 'work')}/"/>
  <ui enableautosave="0"/>
</lmms>
`)
const program = spawn(lmms, ['--config', join(home, 'lmmsrc.xml')], {
  env: {
    ...process.env, SOFTMAX_API_URL: `http://127.0.0.1:${port}/api`, SOFTMAX_TOKEN: TOKEN, AIDE_COWORLD: '', AIDE_LEAGUE: '',
  },
  stdio: ['ignore', 'ignore', 'pipe'],
})
let errors = ''
program.stderr.on('data', chunk => (errors = (errors + chunk).slice(-4000)))
const exited = new Promise(resolve => program.on('exit', code => resolve(code)))
function finish(code, message) {
  console.log(message)
  program.kill('SIGKILL')
  rmSync(home, { recursive: true, force: true })
  process.exit(code)
}
const limit = setTimeout(() => finish(1, `FAIL: not done within ${LIMIT_MS / 1000} seconds`), LIMIT_MS)
let held = false
exited.then(code => finish(held ? 0 : 1, held ? 'LMMS was quit.' : `FAIL: LMMS exited with ${code} before the script was done\n${errors}`))

const control = (owner, name) => {
  const found = owner.controls.find(each => each.name === name)
  assert(found, `no control named ${name} among: ${owner.controls.map(each => each.name).join(', ')}`)
  return found
}
/** The next `project` push after the ones seen so far. */
const nextProject = () => {
  const before = seen.sensors.project?.length ?? 0
  return until('the project again', () => seen.sensors.project?.length > before && seen.sensors.project.at(-1).value)
}

try {
  // LMMS says what it is, opens its two sessions and offers what it has.
  // A first start of a new build can take most of a minute.
  await until('its guide', () => seen.guide, 90)
  assert.match(seen.guide, /LMMS/)
  assert(Buffer.byteLength(seen.guide) <= 32 * 1024, 'the harness takes a guide of at most 32 KiB')
  const affordances = await until('its sensors and actuators', () => seen.affordances)
  // The chat is read back to its start: the newest page, then the one before it by its cursor.
  await until('the whole chat asked for', () => seen.history.length >= 2)
  assert.deepEqual(seen.history.slice(0, 2).map(each => each.cursor), [undefined, '3'])
  assert.equal(seen.history[0].after_sequence, undefined)
  assert.deepEqual(seen.sessions.map(each => each.source).sort(), ['surface', 'user'])
  assert.deepEqual(affordances.sensors.map(each => each.name), ['project', 'transport', 'user_action', 'levels', 'library', 'audio', 'view'])
  // Which sensors come by themselves, which can be asked for, and with what arguments.
  const offered = Object.fromEntries(affordances.sensors.map(each => [each.name, each]))
  assert.deepEqual(Object.keys(offered.project.args).sort(), ['bars', 'clip', 'detail', 'mixer_channel', 'track'])
  assert.deepEqual([offered.project.pull, offered.transport.pull, offered.user_action.pull, offered.audio.pull], [true, true, undefined, true])
  assert.equal(offered.audio.min_interval_ms, undefined, 'a sensor that is only pulled has no interval')
  assert.deepEqual(Object.keys(offered.audio.args).sort(), ['bars', 'bitrate', 'format', 'mixer_channel'])
  const actuators = affordances.actuators.map(each => each.name)
  for (const name of ['set_control', 'add_track', 'set_notes', 'set_steps', 'add_effect', 'transport', 'undo']) {
    assert(actuators.includes(name), `no actuator ${name}`)
  }
  for (const each of affordances.actuators) assert.match(each.description, /\S/, `${each.name} has no description`)

  const library = (await until('its library', () => seen.sensors.library?.[0])).value
  assert(library.instruments.some(each => each.plugin === 'tripleoscillator'))
  assert(library.effects.some(each => each.plugin === 'amplifier'))
  // LMMS connects while it starts: the project is pushed again once the new project's tracks are in it.
  const first = (await until('the project', () => seen.sensors.project?.find(each => each.value.tracks.length))).value
  assert.equal(first.tempo.value, 140)
  assert.equal(first.mixer[0].master, true)
  // The push is an outline; the rest is there when it is asked for.
  assert.equal(first.detail, 'outline')
  assert(first.tracks.every(each => !('controls' in each) && !('clips' in each)), 'the pushed project is an outline')
  // What the user has in front of them: a new project opens on the song editor, with nothing selected.
  // LMMS connects while it starts, so the first push may come before its window is up: the next one has it.
  const view = (await until('the view', () => seen.sensors.view?.find(each => each.value.windows.length))).value
  assert.equal(view.windows[0].window, 'song_editor')
  assert(!view.windows.some(each => each.window === 'piano_roll'), 'the piano roll starts closed')
  assert.deepEqual([view.song_editor.bars[0], view.song_editor.selected_clip_count], [1, 0])
  assert.deepEqual((await pull('view')).windows, view.windows)
  const whole = await pull('project')
  assert.equal(whole.detail, 'everything')
  assert.deepEqual(whole.tracks.map(each => each.id), first.tracks.map(each => each.id))
  assert(whole.tracks.every(each => each.controls.length > 0 && Array.isArray(each.clips)))
  assert(whole.mixer[0].effects)

  // An instrument track, a clip on it, and a melody in the clip.
  const lead = await actuate('add_track', { type: 'instrument', instrument: 'tripleoscillator', name: 'Lead' })
  assert.equal(lead.name, 'Lead')
  assert.equal(lead.instrument, 'tripleoscillator')
  const clip = await actuate('add_clip', { track: lead.id, start: 0 })
  assert.equal(clip.kind, 'midi')
  const notes = [60, 64, 67, 72].map((key, index) => ({ pos: index * 48, len: 48, key, vel: 90 }))
  const written = await actuate('set_notes', { clip: clip.id, notes })
  assert.deepEqual(written.notes.map(({ pos, len, key, vel }) => ({ pos, len, key, vel })), notes)

  // A control is one number on a grid: set it, and be refused outside its range.
  const volume = control(lead, 'Volume')
  assert.deepEqual([volume.min, volume.max, volume.value], [0, 200, 100])
  assert.equal((await actuate('set_control', { id: volume.id, value: 80 })).value, 80)
  assert.match(await refused('set_control', { id: volume.id, value: 500 }), /from 0 to 200/)
  await actuate('undo')

  // A mixer channel with an effect, and the track sent to it.
  const channel = await actuate('add_mixer_channel', { name: 'Lead bus' })
  assert.equal(channel.name, 'Lead bus')
  assert.equal((await actuate('set_control', { id: control(lead, 'Mixer channel').id, value: channel.index })).value, channel.index)
  const effect = await actuate('add_effect', { mixer_channel: channel.index, effect: 'amplifier' })
  assert.equal(effect.plugin, 'amplifier')
  assert.equal((await actuate('set_control', { id: control(effect, 'Volume').id, value: 150 })).value, 150)

  // What was built, pulled a part at a time: one track, one clip, some bars, one mixer channel.
  const leadNow = await pull('project', { track: lead.id })
  assert.deepEqual([leadNow.name, leadNow.in, leadNow.mixer_channel], ['Lead', 'song', channel.index])
  assert.equal(leadNow.clips[0].notes.length, 4)
  assert.equal((await pull('project', { track: lead.id, detail: 'no_notes' })).clips[0].notes, undefined)
  const half = await pull('project', { clip: clip.id, bars: [1, 1] })
  assert.deepEqual([half.track.name, half.notes.length, half.range.start, half.range.end], ['Lead', 4, 0, 192])
  assert.equal((await pull('project', { clip: clip.id, bars: [2, 4] })).notes.length, 0)
  const bus = await pull('project', { mixer_channel: channel.index })
  assert.deepEqual([bus.name, bus.effects[0].plugin, control(bus.effects[0], 'Volume').value], ['Lead bus', 'amplifier', 150])
  assert.equal((await pull('transport')).playing, false)
  assert.match(await unread('project', { track: 987654321 }), /id of a track/)
  assert.match(await unread('project', { track: lead.id, clip: clip.id }), /Name one of/)
  assert.match(await unread('user_action'), /nothing to pull/)
  assert.match(await unread('spectrum'), /no sensor named spectrum/)
  // A request that is not a pull is refused as one, and a pull is never an action.
  assert.equal((await pullFrame({ kind: 'actuate', actuator: 'undo' })).error?.code, -32602)
  const pullAsAction = await act({ sensor: 'project' })
  assert.equal(pullAsAction.error?.code, -32602, JSON.stringify(pullAsAction).slice(0, 300))
  assert.match(pullAsAction.error.message, /surface\.pull/)

  // The first bar, heard: the lead's own mixer channel, and the whole mix. Nothing is played to the user for it.
  const heard = await pull('audio', { mixer_channel: channel.index, bars: [1, 1] })
  assert.deepEqual([heard.name, heard.format, heard.mime, heard.silent], ['Lead bus', 'ogg', 'audio/ogg', false])
  assert.deepEqual([heard.bars, heard.start, heard.end], [[1, 1], 0, 192])
  assert(Math.abs(heard.seconds - 240 / 140) < 0.1, `a bar at 140 is ${240 / 140} seconds, not ${heard.seconds}`)
  assert(heard.peak.left > 0.01 && heard.rms.left > 0.001, JSON.stringify([heard.peak, heard.rms]))
  const audio = Buffer.from(heard.base64, 'base64')
  assert.equal(audio.length, heard.bytes)
  assert.equal(audio.subarray(0, 4).toString('latin1'), 'OggS')
  assert.equal((await pull('audio', { bars: [1, 1] })).silent, false)
  assert.equal((await pull('audio', { mixer_channel: channel.index, bars: [9, 9] })).silent, true)
  assert.match(await unread('audio', { bars: [1, 200] }), /fewer bars/)
  assert.match(await unread('audio', { mixer_channel: 99 }), /index of a mixer channel/)
  assert(!seen.sensors.transport?.some(each => each.value.playing), 'a render is not playback')

  // A drum row in the pattern editor: four on the floor, as sixteen steps.
  const kick = await actuate('add_track', { type: 'instrument', instrument: 'kicker', name: 'Kick', in: 'patterns' })
  const steps = Array.from({ length: 16 }, (_, step) => step % 4 === 0)
  const row = await actuate('set_steps', { clip: kick.clips[0].id, steps })
  assert.deepEqual(row.notes.map(note => note.pos), [0, 48, 96, 144])

  // Several actions in one request, then playback seen through the transport sensor.
  called.add('transport')
  const batch = await act({ kind: 'actuate', actions: [
    { actuator: 'set_control', args: { id: first.tempo.id, value: 128 } },
    { actuator: 'transport', args: { action: 'play' } },
  ] })
  assert.equal(batch.result.data.ok, true, JSON.stringify(batch))
  assert.equal(batch.result.data.results.length, 2)
  await until('that it plays', () => seen.sensors.transport?.some(each => each.value.playing && each.value.position > 0))
  await actuate('configure_sensor', { sensor: 'levels', enabled: true })
  await until('its levels', () => seen.sensors.levels?.at(-1)?.value.channels.length === 2)
  assert.match(await unread('audio', { bars: [1, 1] }), /LMMS is playing/)
  assert.equal((await actuate('transport', { action: 'stop' })).playing, false)

  // What LMMS refuses, and how.
  assert.match(await refused('no_such_actuator'), /no actuator/)
  assert.match(await refused('new_project'), /unsaved changes/)
  const wrongKind = await act({ kind: 'display_view', view: {} })
  assert.equal(wrongKind.error?.code, -32602, JSON.stringify(wrongKind))

  // The project LMMS pushes afterwards is the one that was built, in outline, and a pull has it whole.
  await actuate('rename', { id: lead.id, name: 'Lead synth' })
  const outline = await until('the built project', () => {
    const latest = seen.sensors.project.at(-1).value
    return latest.tracks.some(each => each.name === 'Lead synth') && !latest.transport.playing && latest
  })
  assert.deepEqual([outline.detail, outline.tempo.value], ['outline', 128])
  assert.deepEqual(outline.tracks.find(each => each.id === lead.id).clip_count, 1)
  assert.equal(outline.mixer[channel.index].effect_count, 1)
  const project = await pull('project')
  assert.deepEqual(project.tracks.map(each => each.id), outline.tracks.map(each => each.id))
  // A track of the pattern editor needs a pattern, which the song holds as a pattern track.
  assert(project.patterns.count >= 1 && project.tracks.some(each => each.type === 'pattern'))
  const built = project.tracks.find(each => each.id === lead.id)
  assert.equal(control(built, 'Volume').value, 100, 'the undo put the volume back')
  assert.equal(built.mixer_channel, channel.index)
  assert.equal(built.clips[0].notes.length, 4)
  assert.equal(project.tempo.value, 128)
  assert.equal(project.mixer[channel.index].effects[0].plugin, 'amplifier')
  assert.equal(project.patterns.tracks.find(each => each.id === kick.id).clips[0].note_count, 4)
  // The cogent's own actions are not told back to it as the user's.
  assert.equal(seen.sensors.user_action, undefined)
  assert(Buffer.byteLength(JSON.stringify(project)) < 1024 * 1024)
  assert(Buffer.byteLength(JSON.stringify(outline)) * 4 < Buffer.byteLength(JSON.stringify(project)), 'the outline is the smaller')

  // The rest of the actuators, each once and each checked in its answer.

  // A sample from the library, by the name the library gives it, on a row of the pattern editor.
  const sample = library.samples.find(each => /hihat_closed/.test(each)) ?? library.samples[0]
  assert(sample, 'the library lists no samples')
  const hat = await actuate('add_track', { type: 'instrument', name: 'Hat', in: 'patterns' })
  const hatLoaded = await actuate('load_file', { target: hat.id, file: sample })
  assert.equal(hatLoaded.instrument, 'audiofileprocessor')
  assert(hatLoaded.file.endsWith(sample), `the track plays ${hatLoaded.file}`)
  assert.match(await refused('load_file', { target: hat.id, file: 'no/such/sample.ogg' }), /no file/)
  assert.equal((await actuate('load_instrument', { track: hat.id, instrument: 'kicker' })).instrument, 'kicker')

  // Two controls at once.
  const [hatVolume, hatPanning] = [control(hatLoaded, 'Volume'), control(hatLoaded, 'Panning')]
  const both = await actuate('set_controls', { controls: [{ id: hatVolume.id, value: 70 }, { id: hatPanning.id, value: 30 }] })
  assert.deepEqual(both.map(each => each.value), [70, 30])

  // A copy of a track, and its removal.
  const copy = await actuate('clone_track', { id: lead.id })
  assert.notEqual(copy.id, lead.id)
  assert.equal(copy.clips[0].notes.length, 4)
  await actuate('remove_track', { id: copy.id })

  // A clip moved, stretched and muted; then removed.
  const second = await actuate('add_clip', { track: lead.id, start: 192 })
  const moved = await actuate('set_clip', { id: second.id, start: 384, length: 384, muted: true })
  assert.deepEqual([moved.start, moved.length, moved.muted], [384, 384, true])
  await actuate('remove_clip', { id: second.id })

  // An automation clip that moves the lead's volume over a bar.
  const lane = await actuate('add_track', { type: 'automation', name: 'Fade' })
  const curve = await actuate('add_clip', { track: lane.id, start: 0 })
  assert.equal(curve.kind, 'automation')
  const drawn = await actuate('set_automation', { clip: curve.id, control: volume.id,
    points: [{ pos: 0, value: 40 }, { pos: 192, value: 120 }] })
  assert.deepEqual(drawn.points.map(({ pos, value }) => [pos, value]), [[0, 40], [192, 120]])

  // The mixer: a second channel, a send between the two, the effects' order.
  const second_channel = await actuate('add_mixer_channel', { name: 'Reverb' })
  assert.equal((await actuate('rename_mixer_channel', { index: second_channel.index, name: 'Room' })).name, 'Room')
  await actuate('set_send', { from: channel.index, to: second_channel.index, amount: 0.5 })
  const later = await actuate('add_effect', { mixer_channel: channel.index, effect: 'amplifier' })
  await actuate('move_effect', { id: later.id, direction: 'earlier' })
  const mixed = await until('the mixer as it was built', () => {
    const latest = seen.sensors.project.at(-1).value
    return latest.mixer[channel.index]?.effect_count === 2 && latest.mixer[second_channel.index]?.name === 'Room' && latest
  })
  assert.equal((await pull('project', { mixer_channel: channel.index })).effects[0].id, later.id)
  const send = mixed.mixer[channel.index].sends.find(each => each.to === second_channel.index)
  assert(send && Math.abs(send.amount.value - 0.5) < 0.01, JSON.stringify(mixed.mixer[channel.index].sends))
  await actuate('remove_effect', { id: later.id })
  await actuate('set_send', { from: channel.index, to: second_channel.index, remove: true })
  await actuate('remove_mixer_channel', { index: second_channel.index })

  // Undo and redo of one change. (The volume is the automation clip's now, so another control.)
  const panning = control(lead, 'Panning')
  const panningNow = async () => control(await pull('project', { track: lead.id, detail: 'no_notes' }), 'Panning').value
  await actuate('set_control', { id: panning.id, value: -40 })
  assert.equal(await panningNow(), -40)
  await actuate('undo')
  assert.equal(await panningNow(), 0)
  await actuate('redo')
  assert.equal(await panningNow(), -40)

  // The project saved to a file, a new one started, and the saved one opened again.
  const saved = join(home, 'work', 'built.mmp')
  assert.equal((await actuate('save_project', { file: saved })).file, saved)
  await actuate('new_project')
  await until('the new project', () => {
    const latest = seen.sensors.project.at(-1).value
    return latest.file === '' && !latest.tracks.some(each => each.name === 'Lead synth')
  })
  const opened = await actuate('open_project', { file: saved })
  assert.equal(opened.file, saved)
  const reopened = await until('the opened project', () => {
    const latest = seen.sensors.project.at(-1).value
    return latest.file === saved && latest.tracks.some(each => each.name === 'Lead synth') && latest
  })
  assert.equal(reopened.tempo.value, 128)
  // A loaded project has new ids: the outline says which.
  const reopenedLead = reopened.tracks.find(each => each.name === 'Lead synth')
  assert.equal((await pull('project', { track: reopenedLead.id })).clips[0].notes.length, 4)
  assert.match(await refused('open_project', { file: join(home, 'work', 'none.mmp') }), /no file/)

  // Nothing LMMS offers is left untried.
  assert.deepEqual([...called].sort(), [...actuators].sort())

  // Every push says what its sensor reports, as the list does: what takes the events may keep only the newest
  // of a state, and must keep every batch of events.
  assert.deepEqual([offered.project.reports, offered.view.reports, offered.user_action.reports], ['state', 'state', 'events'])
  for (const [name, pushes] of Object.entries(seen.sensors)) {
    for (const each of pushes) assert.equal(each.reports, offered[name].reports, `a push of ${name}`)
  }
  // A sensor is pushed as often as it changes.
  assert.deepEqual([offered.project.min_interval_ms, offered.transport.min_interval_ms, offered.user_action.min_interval_ms,
    offered.view.min_interval_ms], [250, 250, 250, 250])

  clearTimeout(limit)
  const verdict = `PASS scripted cogent: ${affordances.actuators.length} actuators, ${affordances.sensors.length} sensors, ` +
    `${seen.sensors.project.length} project pushes of ${Buffer.byteLength(JSON.stringify(outline))} bytes for a project of ` +
    `${Buffer.byteLength(JSON.stringify(project))}, and a bar heard in ${heard.bytes} bytes`
  if (process.env.AIDE_TEST_HOLD) {
    console.log(`${verdict}\nHolding: LMMS stays open, the chat is answered and the user's actions are printed. Quit LMMS to end.`)
    held = true
  } else {
    finish(0, verdict)
  }
} catch (error) {
  finish(1, `FAIL: ${error.stack}\n--- LMMS said ---\n${errors}`)
}
