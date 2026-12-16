/**
 * A scripted cogent for LMMS. It starts the AIDE SDK's test peer, which is a relay and a cogent in one, and a
 * real LMMS that connects to it, and then does what a cogent does: reads LMMS's registration, subscribes to its
 * sensors, pulls what they hold back, works every actuator and talks in the chat.
 *
 *   node scripted-cogent.mjs /path/to/lmms [/path/to/AideLiveSession]
 *
 * Done means: LMMS sent its credential and its `hello` (who it is, its guide, eleven sensors and every actuator
 * with the schema of its arguments) and read the chat's history; each sensor that can be subscribed to was, and
 * pushed; the script built a short piece through the actuators (an instrument track with notes, a mixer channel
 * with an effect, a drum pattern, tempo, playback, undo, save and open), using every actuator LMMS registered,
 * with every answer, the next `project` push and what a pull of the project returns agreeing; it heard a bar
 * through a pull of `audio`; and a chat went both ways. It prints PASS and exits 0, or says what differed and
 * exits 1. The whole run is limited to three minutes.
 *
 * The chat's two directions are checked where each can be. What the cogent says is sent to the real LMMS, which
 * must read the history when it misses a message. What the user says needs someone to type it, which a window
 * on no screen has not: that half runs AideLiveSession, LMMS without its window, which takes the user's part
 * from its standard input. It is looked for at tests/AideLiveSession beside the lmms given. (AideViewTest types
 * into the chat window itself.)
 *
 * The peer is the SDK's own (src/3rdparty/aide-sdk/tests/system), so this script and the SDK's tests agree on
 * what the protocol is. Nothing is fetched and nothing is asked of Softmax: LMMS is pointed at the peer with
 * AIDE_RELAY_URL and AIDE_WORKSPACE_ID.
 *
 * LMMS runs with its own configuration and working directory under a temporary directory, with no audio or MIDI
 * device, so the run touches nothing of the user's and makes no sound. QT_QPA_PLATFORM=offscreen runs it with
 * no display. AIDE_TEST_TRACE=1 prints each frame LMMS sends. AIDE_TEST_HOLD=1 keeps LMMS open after the checks,
 * with a chat that answers and the user's actions printed, to try LMMS by hand.
 */
import assert from 'node:assert/strict'
import { spawn } from 'node:child_process'
import { existsSync, mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs'
import { registerHooks } from 'node:module'
import { tmpdir } from 'node:os'
import { dirname, join, resolve } from 'node:path'
import { createInterface } from 'node:readline'

// The peer imports `ws` from where it lies, in the submodule, where nothing is installed: it gets this
// directory's instead.
registerHooks({
  resolve: (specifier, context, next) => next(specifier, specifier === 'ws' ? { ...context, parentURL: import.meta.url } : context),
})
const { startCogentPeer, testCredential } = await import('../../src/3rdparty/aide-sdk/tests/system/cogent-peer.mjs')

const lmms = process.argv[2] && resolve(process.argv[2])
assert(lmms, 'Usage: node scripted-cogent.mjs /path/to/lmms [/path/to/AideLiveSession]')
const liveSession = resolve(process.argv[3] ?? join(dirname(lmms), 'tests', 'AideLiveSession'))
assert(existsSync(liveSession), `There is no ${liveSession}: build it, or give its path after the path of lmms.`)
const WORKSPACE = 'ws_test'
const LIMIT_MS = 180_000

// A render may take a few seconds, and a first start of a new build most of a minute.
const peer = await startCogentPeer({ token: testCredential, timeoutMs: 30_000 })

/** The pushes of a sensor so far, as the `params` of each `sense`. */
const pushes = sensor => peer.senses(sensor).map(each => each.frame.params)
/** The newest reading pushed of a state sensor for which `test` holds, once there is one. */
const pushed = (what, sensor, test) =>
  peer.until(() => {
    const value = pushes(sensor).at(-1)?.value
    return value !== undefined && test(value) ? value : false
  }, { what })
/** One pull, expected to work: resolves with the reading. */
async function pull(sensor, args = {}) {
  const frame = await peer.pull(sensor, args)
  assert(frame.result, `the pull of ${sensor} was refused: ${JSON.stringify(frame.error)}`)
  return frame.result.value
}
/** One pull, expected to be refused as `kind`: resolves with why. */
async function unread(sensor, args, kind) {
  const frame = await peer.pull(sensor, args)
  assert.equal(frame.error?.data?.code, kind, `the pull of ${sensor} should have been refused as ${kind}: ${JSON.stringify(frame).slice(0, 300)}`)
  assert.match(frame.error.message, /\S/)
  return frame.error.message
}
/** One actuator, expected to work: resolves with its result. */
const called = new Set()
async function actuate(actuator, args = {}) {
  called.add(actuator)
  const frame = await peer.act(actuator, args)
  assert(frame.result, `${actuator} was refused: ${JSON.stringify(frame.error)}`)
  return frame.result.result
}
/** One actuator, expected to be refused as `kind`: resolves with why. */
async function refused(actuator, args, kind) {
  const frame = await peer.act(actuator, args)
  assert.equal(frame.error?.data?.code, kind, `${actuator} should have been refused as ${kind}: ${JSON.stringify(frame).slice(0, 300)}`)
  assert.match(frame.error.message, /\S/)
  return frame.error.message
}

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
// The relay and the workspace are named, so nothing is looked up: the server named here does not exist.
const env = {
  ...process.env, AIDE_RELAY_URL: `http://127.0.0.1:${peer.port}`, AIDE_WORKSPACE_ID: WORKSPACE, SOFTMAX_TOKEN: testCredential,
  SOFTMAX_API_URL: 'http://127.0.0.1:1', AIDE_COWORLD: 'cow_lmms', AIDE_LEAGUE: 'league_test', LMMS_AIDE: '1',
  // The source this copy was built from is not this script's to change.
  LMMS_AIDE_WORKSHOP: '0',
}
const program = spawn(lmms, ['--config', join(home, 'lmmsrc.xml')], { env, stdio: ['ignore', 'ignore', 'pipe'] })
let errors = ''
program.stderr.on('data', chunk => (errors = (errors + chunk).slice(-4000)))
let session = null
function finish(code, message) {
  console.log(message)
  program.kill('SIGKILL')
  session?.kill('SIGKILL')
  rmSync(home, { recursive: true, force: true })
  process.exit(code)
}
const limit = setTimeout(() => finish(1, `FAIL: not done within ${LIMIT_MS / 1000} seconds`), LIMIT_MS)
let held = false
program.on('exit', code => finish(held ? 0 : 1, held ? 'LMMS was quit.' : `FAIL: LMMS exited with ${code} before the script was done\n${errors}`))
if (process.env.AIDE_TEST_TRACE) {
  let printed = 0
  setInterval(() => {
    for (const { connection, at, frame } of peer.received.slice(printed)) {
      console.error('[trace]', connection, at, JSON.stringify(frame).slice(0, 240))
    }
    printed = peer.received.length
  }, 100).unref()
}

const control = (owner, name) => {
  const found = owner.controls.find(each => each.name === name)
  assert(found, `no control named ${name} among: ${owner.controls.map(each => each.name).join(', ')}`)
  return found
}

try {
  // LMMS gives its credential as the first frame, on the path of the workspace it was told, and says what it is.
  const hello = (await peer.hello({ timeoutMs: 90_000 })).frame.params
  const link = peer.connections[0]
  assert.deepEqual([link.path, link.token, peer.state.handshakes], [`/v2/workspaces/${WORKSPACE}/aide/2/frontend`, testCredential, 1])
  assert.deepEqual({ ...hello.app, version: '' }, { id: 'lmms', name: 'LMMS', version: '', kind: 'native' })
  assert.match(hello.app.version, /^\d+\.\d+/)
  assert.deepEqual(hello.coworld, { id: 'cow_lmms', league: 'league_test' })
  assert.match(hello.guide, /LMMS/)
  assert(Buffer.byteLength(hello.guide) <= 32 * 1024, 'a guide is at most 32 KiB')

  // What it registers: which sensors are pushed and how often at most, which are pulled and with what.
  const offered = Object.fromEntries(hello.sensors.map(each => [each.name, each]))
  assert.deepEqual(Object.keys(offered), ['project', 'transport', 'user_action', 'levels', 'library', 'audio', 'view', 'interface',
    'session', 'session_chat', 'project_file'])
  const state = min_interval_ms => ({ reports: 'state', min_interval_ms })
  assert.deepEqual(hello.sensors.map(each => each.subscribe),
    [state(250), state(250), { reports: 'events', min_interval_ms: 250 }, state(250), state(1000), undefined, state(250), undefined,
      state(250), { reports: 'events', min_interval_ms: 250 }, undefined])
  assert.deepEqual(hello.sensors.filter(each => each.pull).map(each => each.name), ['project', 'library', 'audio', 'interface', 'session_chat', 'project_file'])
  assert.deepEqual(Object.keys(offered.project.pull.args.properties).sort(), ['bars', 'clip', 'detail', 'mixer_channel', 'track'])
  assert.deepEqual(Object.keys(offered.audio.pull.args.properties).sort(), ['analysis_only', 'bars', 'bitrate', 'format', 'mixer_channel', 'sample'])
  assert.equal(offered.project.pull.args.required, undefined, 'every argument of a pull may be left out')
  const actuators = hello.actuators.map(each => each.name)
  assert.equal(actuators.length, 35)
  for (const each of [...hello.sensors, ...hello.actuators]) assert.match(each.description, /\S/, `${each.name} has no description`)
  for (const each of hello.actuators.filter(each => each.args)) assert.equal(each.args.type, 'object', `the arguments of ${each.name}`)
  assert.deepEqual(hello.actuators.find(each => each.name === 'add_track').args.required, ['type'])
  assert.deepEqual(hello.actuators.find(each => each.name === 'set_control').args.required.sort(), ['id', 'value'])

  // The chat: LMMS reads what was said while it was away, which is nothing yet.
  const history = await peer.waitFor(frame => frame.method === 'chat.history', { what: 'chat.history after the hello' })
  assert.equal(history.frame.params.after_seq ?? 0, 0)

  // A cogent subscribes to what it wants to watch. Each state sensor is pushed at once, as it is.
  for (const sensor of ['project', 'transport', 'user_action', 'library', 'view']) {
    assert.deepEqual((await peer.subscribe(sensor)).result, { interval_ms: offered[sensor].subscribe.min_interval_ms }, sensor)
  }
  // The levels move all the time while the project plays: this cogent asks for them twice a second.
  assert.deepEqual((await peer.subscribe('levels', 500)).result, { interval_ms: 500 })
  assert.equal((await peer.subscribe('audio')).error?.data.code, 'not_found', 'audio is pulled, not subscribed to')

  const library = await pushed('its library', 'library', () => true)
  assert(library.instruments.some(each => each.plugin === 'tripleoscillator'))
  assert(library.effects.some(each => each.plugin === 'amplifier'))
  assert.deepEqual((await pushed('its transport', 'transport', () => true)).playing, false)
  assert.equal((await pushed('its levels', 'levels', () => true)).playing, false)
  // LMMS connects while it starts: the project is pushed again once the new project's tracks are in it.
  const first = await pushed('the project', 'project', value => value.tracks.length)
  assert.equal(first.tempo.value, 140)
  assert.equal(first.mixer[0].master, true)
  // The push is an outline; the rest is there when it is asked for.
  assert.equal(first.detail, 'outline')
  assert(first.tracks.every(each => !('controls' in each) && !('clips' in each)), 'the pushed project is an outline')
  // What the user has in front of them: a new project opens on the song editor, with nothing selected.
  const view = await pushed('the view', 'view', value => value.windows.length)
  assert.equal(view.windows[0].window, 'song_editor')
  assert(!view.windows.some(each => each.window === 'piano_roll'), 'the piano roll starts closed')
  assert.deepEqual([view.song_editor.bars[0], view.song_editor.selected_clip_count], [1, 0])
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

  // A cogent that teaches. It puts a thing in front of the user and marks it, by the names LMMS gives its tools.
  assert.equal((await actuate('show', { id: lead.id })).showing.window, 'instrument')
  await pushed('the instrument\'s window in front', 'view', value => value.windows[0].window === 'instrument')
  const marked = await actuate('point_at', { id: volume.id, label: 'Volume: how loud this track is', seconds: 5 })
  assert.deepEqual([marked.pointing_at.control.id, marked.on_screen, marked.seconds], [volume.id, true, 5])
  const menus = (await pull('interface')).menus
  assert(menus.find(m => m.menu === 'View').items.some(i => i.item === 'Mixer' && i.enabled && i.keys === 'Ctrl+5'))
  assert(menus.flatMap(m => m.items).some(i => typeof i.checked === 'boolean'))
  const tools = await pull('interface', { window: 'song_editor' })
  assert(tools.tools.some(each => /^Draw mode/.test(each.tool) && each.chosen), JSON.stringify(tools))
  const tool = await actuate('point_at', { window: 'song_editor', tool: 'draw', with_the_others: true })
  assert.match(tool.pointing_at.tool, /^Draw mode/)
  assert.equal((await actuate('stop_pointing')).removed, 2)
  assert.match(await refused('point_at', { window: 'song_editor', tool: 'teleporter' }, 'invalid'), /interface/)
  // And lets them hear what a control does: notes held, and the control moved there and back while they sound.
  assert.deepEqual((await actuate('play_notes', { track: lead.id, keys: [60, 67], seconds: 0.5 })).keys, [60, 67])
  const glide = await actuate('sweep_control', { id: volume.id, to: 40, seconds: 0.2, passes: 2 })
  assert.deepEqual([glide.from, glide.to, glide.rests_at, glide.moves_for_ms], [100, 40, 100, 400])
  await new Promise(resolve => setTimeout(resolve, 800))
  assert.equal(control(await pull('project', { track: lead.id }), 'Volume').value, 100, 'two passes end where they began')
  assert.match(await refused('sweep_control', { id: volume.id, to: 900, seconds: 1 }, 'invalid'), /between/)
  assert.equal((await actuate('set_control', { id: volume.id, value: 80 })).value, 80)
  assert.match(await refused('set_control', { id: volume.id, value: 500 }, 'invalid'), /from 0 to 200/)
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
  assert.match(await unread('project', { track: 987654321 }, 'invalid'), /id of a track/)
  assert.match(await unread('project', { track: lead.id, clip: clip.id }, 'invalid'), /Name one of/)
  // What is only subscribed to is not pulled, and what LMMS does not have is not there.
  for (const sensor of ['transport', 'user_action', 'levels', 'view', 'spectrum']) await unread(sensor, {}, 'not_found')

  // The first bar, heard: the lead's own mixer channel, and the whole mix. Nothing is played to the user for it.
  const heard = await pull('audio', { mixer_channel: channel.index, bars: [1, 1] })
  assert.deepEqual([heard.name, heard.format, heard.mime, heard.silent], ['Lead bus', 'ogg', 'audio/ogg', false])
  assert.deepEqual([heard.bars, heard.start, heard.end], [[1, 1], 0, 192])
  assert(Math.abs(heard.seconds - 240 / 140) < 0.1, `a bar at 140 is ${240 / 140} seconds, not ${heard.seconds}`)
  assert(heard.peak.left > 0.01 && heard.rms.left > 0.001, JSON.stringify([heard.peak, heard.rms]))
  assert(heard.analysis.power_centroid_hz > 0)
  assert(Math.abs(heard.analysis.band_fractions.reduce((a, b) => a + b) - 1) < 0.001)
  assert(heard.analysis.rms_100ms.some(x => x > 0))
  const shape = lead.controls.find(c => c.options?.includes('White noise'))
  assert(shape)
  await actuate('set_control', { id: shape.id, value: 'White noise' })
  const noisy = await pull('audio', { mixer_channel: channel.index, bars: [1, 1], analysis_only: true })
  assert(noisy.analysis.power_centroid_hz > heard.analysis.power_centroid_hz)
  console.log('Power centroid in Hz, original and white noise', heard.analysis.power_centroid_hz, noisy.analysis.power_centroid_hz)
  await actuate('set_control', { id: shape.id, value: shape.value })
  const dry = await pull('audio', { bars: [9, 9], analysis_only: true })
  assert.equal(dry.base64, undefined)
  assert.deepEqual(dry.analysis.band_fractions, [0, 0, 0, 0, 0])
  assert.equal(dry.analysis.stereo_correlation, null)
  const audio = Buffer.from(heard.base64, 'base64')
  assert.equal(audio.length, heard.bytes)
  assert.equal(audio.subarray(0, 4).toString('latin1'), 'OggS')
  assert.equal((await pull('audio', { bars: [1, 1] })).silent, false)
  assert.equal((await pull('audio', { mixer_channel: channel.index, bars: [9, 9] })).silent, true)
  assert.match(await unread('audio', { bars: [1, 200] }, 'invalid'), /fewer bars/)
  assert.match(await unread('audio', { mixer_channel: 99 }, 'invalid'), /index of a mixer channel/)
  assert(!pushes('transport').some(each => each.value.playing), 'a render is not playback')
  // Until a render has answered, nothing is changed: an action is refused as one worth sending again.
  const rendering = peer.pull('audio', { bars: [1, 2] })
  const during = await peer.act('rename', { id: lead.id, name: 'Too soon' })
  assert.deepEqual([during.error?.data.code, during.error?.data.retry_after_ms], ['busy', 1000], JSON.stringify(during).slice(0, 300))
  assert.equal((await rendering).result?.value.silent, false)
  assert.equal((await pull('project', { track: lead.id, detail: 'no_controls' })).name, 'Lead')

  // A drum row in the pattern editor: four on the floor, as sixteen steps.
  const kick = await actuate('add_track', { type: 'instrument', instrument: 'kicker', name: 'Kick', in: 'patterns' })
  const steps = Array.from({ length: 16 }, (_, step) => step % 4 === 0)
  const row = await actuate('set_steps', { clip: kick.clips[0].id, steps })
  assert.deepEqual(row.notes.map(note => note.pos), [0, 48, 96, 144])

  // Playback, seen through the transport sensor and, at the slower interval asked for, the mixer's levels.
  assert.equal((await actuate('set_control', { id: first.tempo.id, value: 128 })).value, 128)
  assert.equal((await actuate('transport', { action: 'play' })).playing, true)
  await pushed('that it plays', 'transport', value => value.playing && value.position > 0)
  await pushed('its levels', 'levels', value => value.playing && value.channels.length === 2)
  await peer.until(() => pushes('levels').length >= 4, { what: 'four pushes of the levels' })
  assert.match(await unread('audio', { bars: [1, 1] }, 'busy'), /LMMS is playing/)
  assert.equal((await actuate('transport', { action: 'stop' })).playing, false)
  const levelTimes = peer.senses('levels').map(each => each.at)
  assert(levelTimes.slice(1).every((at, index) => at - levelTimes[index] >= 450), `levels asked for every 500 ms came at ${levelTimes}`)
  await pushed('that it stopped', 'transport', value => !value.playing)

  // What LMMS refuses, and how.
  assert.match(await refused('no_such_actuator', {}, 'not_found'), /no actuator/)
  assert.match(await refused('new_project', {}, 'forbidden'), /unsaved changes/)
  // LMMS had an actuator to turn a sensor off. A cogent unsubscribes instead.
  await refused('configure_sensor', { sensor: 'levels', enabled: false }, 'not_found')
  assert.deepEqual((await peer.unsubscribe('levels')).result, {})

  // The project LMMS pushes afterwards is the one that was built, in outline, and a pull has it whole.
  await actuate('rename', { id: lead.id, name: 'Lead synth' })
  const outline = await pushed('the built project', 'project',
    value => value.tracks.some(each => each.name === 'Lead synth') && !value.transport.playing)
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
  assert.deepEqual(pushes('user_action'), [])
  assert(Buffer.byteLength(JSON.stringify(project)) < 1024 * 1024)
  assert(Buffer.byteLength(JSON.stringify(outline)) * 4 < Buffer.byteLength(JSON.stringify(project)), 'the outline is the smaller')

  // The rest of the actuators, each once and each checked in its answer.

  // A sample from the library, by the name the library gives it, on a row of the pattern editor.
  const sample = library.samples.find(each => /hihat_closed/.test(each)) ?? library.samples[0]
  assert(sample, 'the library lists no samples')
  const found = await pull('library', { kind: 'samples', query: sample.toUpperCase(), limit: 1 })
  assert.equal(found.matches[0], sample)
  await unread('library', { kind: 'samples', limit: 0 }, 'invalid')
  await unread('audio', { sample: '../config.xml' }, 'invalid')
  const preview = await pull('audio', { sample })
  const wave = Buffer.from(preview.base64, 'base64')
  assert.equal(wave.subarray(0, 4).toString(), 'RIFF')
  assert.equal(wave.readUInt32LE(40), wave.length - 44)
  assert(preview.analysis.power_centroid_hz > 0)
  const sampleTrack = await actuate('add_track', { type: 'sample' })
  const hit = await actuate('add_clip', { track: sampleTrack.id, start: 0 })
  await actuate('load_file', { target: hit.id, file: sample })
  const reversed = await actuate('set_clip', { id: hit.id, reversed: true })
  assert(reversed.reversed && reversed.frames > 0)
  const rack = await pull('library', { kind: 'effects', query: 'ladspaeffect' })
  const fx = await actuate('add_effect', { track: sampleTrack.id, effect: rack.matches[0]?.plugin ?? 'amplifier' })
  const equipped = await pull('project', { track: sampleTrack.id })
  assert.equal(equipped.effects[0].id, fx.id)
  assert.equal(equipped.effects_enabled.value, true)
  await actuate('set_control', { id: equipped.effects_enabled.id, value: false })
  assert.equal((await pull('project', { track: sampleTrack.id })).effects_enabled.value, false)
  console.log('Sample rack tested with', fx.plugin, fx.name, 'of', rack.total, 'LADSPA entries')
  await actuate('remove_track', { id: sampleTrack.id })
  const hat = await actuate('add_track', { type: 'instrument', name: 'Hat', in: 'patterns' })
  const hatLoaded = await actuate('load_file', { target: hat.id, file: sample })
  assert.equal(hatLoaded.instrument, 'audiofileprocessor')
  const loopMode = hatLoaded.controls.find(c => c.options?.includes('Ping-pong'))
  assert.equal((await actuate('set_control', { id: loopMode.id, value: 'Ping-pong' })).value, 2)
  assert(hatLoaded.file.endsWith(sample), `the track plays ${hatLoaded.file}`)
  assert.match(await refused('load_file', { target: hat.id, file: 'no/such/sample.ogg' }, 'invalid'), /no file/)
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
  const mixed = await pushed('the mixer as it was built', 'project',
    value => value.mixer[channel.index]?.effect_count === 2 && value.mixer[second_channel.index]?.name === 'Room')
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
  await pushed('the new project', 'project', value => value.file === '' && !value.tracks.some(each => each.name === 'Lead synth'))
  const opened = await actuate('open_project', { file: saved })
  assert.equal(opened.file, saved)
  const reopened = await pushed('the opened project', 'project',
    value => value.file === saved && value.tracks.some(each => each.name === 'Lead synth'))
  assert.equal(reopened.tempo.value, 128)
  // A loaded project has new ids: the outline says which.
  const reopenedLead = reopened.tracks.find(each => each.name === 'Lead synth')
  assert.equal((await pull('project', { track: reopenedLead.id })).clips[0].notes.length, 4)
  assert.match(await refused('open_project', { file: join(home, 'work', 'none.mmp') }, 'invalid'), /no file/)

  // The project as a file the cogent keeps in its own workspace, and gives back.
  const kept = await pull('project_file', { format: 'mmp' })
  assert.match(kept.xml, /<lmms-project/)
  assert.equal(kept.name, 'built.mmp')
  assert((await pull('project_file')).base64.length > 100)
  await actuate('load_project_file', { xml: kept.xml.replace(/bpm="\d+"/, 'bpm="97"'), discard_changes: true })
  await pushed('the project given back', 'project', value => value.tempo.value === 97 && value.file === saved)
  // The session is private: there is nobody to say anything to.
  assert.match(await refused('session_say', { text: 'Anyone?' }, 'failed'), /no session/)
  called.add('session_say')
  assert.match(await refused('session_restore', { revision: 1 }, 'failed'), /owner/)
  called.add('session_restore')

  // Nothing LMMS registered is left untried.
  assert.deepEqual([...called].sort(), [...actuators].sort())

  // Each sensor's pushes count on from 1, and a state is not pushed twice the same.
  for (const sensor of Object.keys(offered)) {
    const sent = pushes(sensor)
    assert.deepEqual(sent.map(each => each.seq), sent.map((_, index) => index + 1), `the pushes of ${sensor}`)
    for (const [index, each] of sent.entries()) {
      assert(index === 0 || JSON.stringify(each.value) !== JSON.stringify(sent[index - 1].value), `${sensor} was pushed twice the same`)
    }
  }
  assert(pushes('view').length >= 1 && pushes('library').length === 1)

  // The chat, from the cogent to LMMS. One message is lost on the way: LMMS sees that it missed one when the
  // next arrives, and reads the thread on from the last message it has.
  peer.say('Hello from the scripted cogent.')
  peer.say('This one is lost on the way.', { push: false })
  const mark = peer.mark()
  peer.say('And this one arrives.')
  const caughtUp = await peer.waitFor(frame => frame.method === 'chat.history', { from: mark, what: 'chat.history after a missed message' })
  assert.equal(caughtUp.frame.params.after_seq, 1)

  // The chat, from the user to the cogent and back, through LMMS without its window.
  const lmmsHellos = peer.received.filter(each => each.frame.method === 'hello').length
  session = spawn(liveSession, [join(home, 'lmmsrc.xml')], {
    env: { ...env, LMMS_PLUGIN_DIR: process.env.LMMS_PLUGIN_DIR ?? join(dirname(lmms), 'plugins') }, stdio: ['pipe', 'pipe', 'ignore'],
  })
  const printed = []
  createInterface({ input: session.stdout }).on('line', line => {
    try { printed.push(JSON.parse(line)) } catch { /* Not one of its lines. */ }
  })
  const line = (what, test) => peer.until(() => printed.find(test), { what: `AideLiveSession to print ${what}` })
  const type = command => session.stdin.write(`${JSON.stringify(command)}\n`)
  await line('that it is connected', each => each.connection?.ready)
  // It reads what was said before it came, the lost message included.
  await line('the thread so far', each => each.chat?.seq === 3)
  assert.deepEqual(printed.filter(each => each.chat).map(each => each.chat.text),
    ['Hello from the scripted cogent.', 'This one is lost on the way.', 'And this one arrives.'])
  type({ chat: 'Make the bass louder.' })
  const said = await peer.until(() => peer.thread.messages.find(each => each.role === 'user'), { what: 'the user\'s message' })
  assert.deepEqual([said.seq, said.text, peer.state.effects], [4, 'Make the bass louder.', 1])
  await line('the user\'s own message', each => each.chat?.seq === 4 && each.chat.role === 'user')
  peer.setChatState({ busy: true, activity: 'Listening to the bass' })
  await line('that the cogent works', each => each.chat_state?.busy && each.chat_state.activity === 'Listening to the bass')
  peer.say('By how much?', { asks: true })
  peer.setChatState({ busy: false })
  await line('the cogent\'s question', each => each.chat?.seq === 5 && each.chat.role === 'cogent' && each.chat.asks === true)
  await line('that the cogent rests', each => each.chat_state?.busy === false)
  type({ chat: 'A little.' })
  await peer.until(() => peer.thread.messages.at(-1).text === 'A little.', { what: 'the user\'s answer' })
  type({ quit: true })
  await new Promise(done => session.on('exit', done))
  session = null
  assert.equal(peer.received.filter(each => each.frame.method === 'hello').length, lmmsHellos + 1)
  assert.deepEqual(printed.filter(each => each.error || each.not_sent), [])
  // LMMS, still connected, was pushed all of it too, and missed nothing more.
  assert.equal(peer.received.filter(each => each.connection === link.index && each.frame.method === 'chat.history').length, 2)

  clearTimeout(limit)
  const verdict = `PASS scripted cogent: ${hello.actuators.length} actuators, ${hello.sensors.length} sensors, ` +
    `${pushes('project').length} project pushes of ${Buffer.byteLength(JSON.stringify(outline))} bytes for a project of ` +
    `${Buffer.byteLength(JSON.stringify(project))}, a bar heard in ${heard.bytes} bytes, and ${peer.thread.messages.length} chat messages`
  if (process.env.AIDE_TEST_HOLD) {
    console.log(`${verdict}\nHolding: LMMS stays open, the chat is answered and the user's actions are printed. Quit LMMS to end.`)
    held = true
    // Only what comes from now on: the checks' own messages are not the person's.
    const forever = { timeoutMs: 2 ** 31 - 1, from: peer.mark() }
    ;(async () => {
      for (;;) {
        const sent = await peer.waitFor(frame => frame.method === 'chat.send', forever)
        console.log(`chat.send: ${sent.frame.params.text}`)
        peer.say(`The scripted cogent heard: ${sent.frame.params.text}`)
      }
    })()
    for (;;) console.log(`user_action: ${JSON.stringify((await peer.sense('user_action', forever)).frame.params.events)}`)
  } else {
    finish(0, verdict)
  }
} catch (error) {
  finish(1, `FAIL: ${error.stack}\n--- LMMS said ---\n${errors}`)
}
