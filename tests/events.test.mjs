import T from '@kmamal/testing'
import M from '../src/javascript/index.js'
import { fixture, corrupt, settle } from './helpers/common.mjs'

T.test("emitters accept only their own events", async (t) => {
	const file = await M.open(fixture('vp9.webm'))
	t.throwsWith(() => file.on('nope', () => {}), (error) => { t.ok(error instanceof TypeError) })
	t.throwsWith(() => file.on('request', () => {}), (error) => { t.ok((/invalid event/u).test(error.message), { message: error.message }) })
	file.on('decodeError', () => {})
	file.on('stall', () => {})
	file.on('close', () => {})
	file.on('error', () => {})
	const source = M.createByteSource()
	t.throwsWith(() => source.on('decodeError', () => {}), (error) => { t.ok((/invalid event/u).test(error.message), { message: error.message }) })
	source.on('request', () => {})
	source.on('drain', () => {})
	source.close()
	file.close()
})

T.test("closing a file emits close on it and on its readers", async (t) => {
	const file = await M.open(fixture('short-audio.webm'))
	const events = []
	file.on('*', (type, event) => { events.push([ 'file', type, event.type ]) })
	const video = file.tracks.find((x) => x.type === 'video').createReader()
	const audio = file.tracks.find((x) => x.type === 'audio').createReader()
	video.on('close', (event) => { events.push([ 'video', event.type ]) })
	audio.on('close', (event) => { events.push([ 'audio', event.type ]) })
	file.close()
	t.throwsWith(() => file.close(), (error) => { t.equal(error.code, 'ERR_FILE_CLOSED') })
	video.close()
	t.throwsWith(() => video.close(), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	t.equal(events, [
		[ 'video', 'close' ],
		[ 'audio', 'close' ],
		[ 'file', 'close', 'close' ],
	])
	t.throwsWith(() => file.on('close', () => {}), (error) => { t.equal(error.code, 'ERR_FILE_CLOSED') })
	t.throwsWith(() => video.on('close', () => {}), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	await settle()
	t.equal(file.listenerCount('*'), 0)
	t.equal(video.listenerCount('close'), 0)
})

T.test("a closed file throws ERR_FILE_CLOSED from its methods", async (t) => {
	const file = await M.open(fixture('short-audio.webm'))
	const feed = M.createAudioFeed()
	file.attachSilentFeed(feed)
	file.close()
	const calls = {
		seek: () => file.seek(0),
		setLoop: () => file.setLoop(true),
		attachSilentFeed: () => file.attachSilentFeed(M.createAudioFeed()),
		attachFeed: () => file.tracks[0].attachFeed(M.createAudioFeed()),
		createReader: () => file.tracks[0].createReader(),
	}
	for (const [ name, call ] of Object.entries(calls)) {
		t.throwsWith(call, (error) => { t.equal({ name, code: error.code }, { name, code: 'ERR_FILE_CLOSED' }) })
	}
	t.equal(file.loop, false)
	t.equal(feed.file, null)
	feed.detach()
	t.throwsWith(() => file.close(), (error) => { t.equal(error.code, 'ERR_FILE_CLOSED') })
})

T.test("closing a reader emits close once", async (t) => {
	const file = await M.open(fixture('vp9.webm'))
	const reader = file.tracks[0].createReader({ format: 'gray' })
	let closes = 0
	reader.on('close', () => { closes += 1 })
	reader.close()
	t.throwsWith(() => reader.close(), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	file.close()
	t.equal(closes, 1)
})

T.test("a throwing listener is re-emitted as an error event", async (t) => {
	t.timeout(10e3)
	const file = await M.open(corrupt('sine.opus', 0.3))
	const thrown = new Error("from listener")
	const errors = []
	file.on('decodeError', () => { throw thrown })
	file.on('error', (error) => { errors.push(error) })
	await settle()
	t.ok(errors.length > 0)
	t.ok(errors.every((error) => error === thrown))
	file.close()
})

T.test("feed readers emit close", (t) => {
	const reader = M.createAudioFeedReader(M.createAudioFeed(), { sampleRate: 48000 })
	const videoReader = M.createVideoFeedReader(M.createVideoFeed(), { format: 'gray', width: 4, height: 4 })
	const events = []
	reader.on('*', (type) => { events.push([ 'audio', type ]) })
	videoReader.on('*', (type) => { events.push([ 'video', type ]) })
	reader.close()
	videoReader.close()
	t.throwsWith(() => reader.close(), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	t.equal(events, [ [ 'audio', 'close' ], [ 'video', 'close' ] ])
})

T.test("closed can't be written", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('sine.wav'))
	const feed = M.createAudioFeed()
	const objects = {
		feedReader: M.createAudioFeedReader(feed, { sampleRate: 44100 }),
		videoFeedReader: M.createVideoFeedReader(M.createVideoFeed(), { format: 'gray', width: 4, height: 4 }),
		trackReader: file.tracks[0].createReader(),
		byteSource: M.createByteSource(),
		file,
	}
	for (const [ name, object ] of Object.entries(objects)) {
		t.throwsWith(() => {
			object.closed = true
		}, (error) => { t.ok(error instanceof TypeError, { name }) })
		t.equal({ name, closed: object.closed }, { name, closed: false })
		object.close()
		t.equal({ name, closed: object.closed }, { name, closed: true })
	}
	feed.destroy()
})
