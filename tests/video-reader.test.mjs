import T from '@kmamal/testing'
import M from '../src/javascript/index.js'
import { fixture, readAll, near } from './helpers/common.mjs'

T.test("track that starts late", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('late-video.webm'))
	t.equal(file.startTime, 0)
	t.ok(near(file.duration, 2.5, 0.01), { duration: file.duration })
	const track = file.tracks.find((x) => x.type === 'video')
	t.ok(near(track.startTime, 0.5, 1e-3))
	const frames = await readAll(track.createReader({ format: 'gray' }))
	t.equal(frames.length, 21)
	t.equal(frames[0].timestamp, 0)
	t.ok(near(frames[0].duration, 0.5, 1e-3))
	t.equal(frames[0].luma, 16)
	t.ok(near(frames[1].timestamp, 0.5, 1e-3))
	t.equal(frames[1].number, 0)
	file.close()
})

T.test("createReader rejects a bad frames option", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('vp9.webm'))
	for (const [ frames, type ] of [ [ 0, RangeError ], [ 1, RangeError ], [ 2.5, TypeError ], [ '4', TypeError ] ]) {
		t.throwsWith(() => file.tracks[0].createReader({ frames }), (error) => {
			t.equal({ frames, name: error.name, message: error.message }, { frames, name: type.name, message: "frames must be an integer between 2 and 1024" })
		})
	}
	t.throwsWith(() => file.tracks[0].createReader({ frames: 1025 }), (error) => {
		t.equal({ name: error.name, message: error.message }, { name: 'RangeError', message: "frames must be an integer between 2 and 1024" })
	})
	file.tracks[0].createReader({ frames: 1024 }).close()
	const frames = await readAll(file.tracks[0].createReader({ format: 'gray', frames: 2 }))
	t.equal(frames.length, 20)
	file.close()
})

T.test("video reader read and wait can be aborted", async (t) => {
	t.timeout(10e3)
	const reason = new Error("stop")
	const file = await M.open(fixture('vp9.webm'))
	const reader = file.tracks[0].createReader({ format: 'gray' })
	await t.throwsWithAsync(() => reader.read({ signal: AbortSignal.abort(reason) }), (error) => { t.equal(error, reason) })
	await t.throwsWithAsync(() => reader.wait({ signal: AbortSignal.abort(reason) }), (error) => { t.equal(error, reason) })
	t.throwsWith(() => reader.read({ signal: {} }), (error) => { t.ok(error instanceof TypeError) })
	const frames = await readAll(reader)
	t.equal(frames.length, 20)
	file.close()
})

T.test("a closed video reader rejects its reads", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('vp9.webm'))
	const track = file.tracks[0]
	const reader = track.createReader({ format: 'gray' })
	const frame = await reader.read()
	const pending = (async () => {
		await reader.read()
		return reader.read()
	})()
	reader.close()
	await t.throwsWithAsync(() => pending, (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	t.ok(reader.closed)
	t.ok(reader.ended)
	t.throwsWith(() => reader.tryRead(), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	await t.throwsWithAsync(() => reader.read(), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	await t.throwsWithAsync(() => reader.wait(), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	reader.release(frame)
	t.throwsWith(() => reader.close(), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	file.close()
})

T.test("a new video reader with other options continues where the old one stopped", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('vp9.webm'))
	const track = file.tracks[0]
	const first = track.createReader({ format: 'gray' })
	const before = await readAll(first, 8)
	t.equal(before.at(-1).number, 7)
	t.throws(() => track.createReader())
	first.close()

	const second = track.createReader({ format: 'gray', width: 32, height: 16 })
	t.equal(second.width, 32)
	const frame = await second.read()
	t.equal(frame.planes[0].length, 32 * 16)
	t.ok(near(frame.timestamp, 0.8, 1e-3), { timestamp: frame.timestamp })
	t.ok(frame.segment > before.at(-1).segment)
	second.release(frame)
	const after = await readAll(second)
	t.equal(after.length, 11)
	t.ok(near(after.at(-1).timestamp, 1.9, 1e-3))
	file.close()
})

T.test("a reader closed before reading leaves the file at the start", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('vp9.webm'))
	const track = file.tracks[0]
	track.createReader({ format: 'gray' }).close()
	const frames = await readAll(track.createReader({ format: 'gray' }))
	t.equal(frames.length, 20)
	t.equal(frames[0].number, 0)
	t.equal(frames[0].segment, 0)
	file.close()
})

T.test("closing the video reader leaves the audio reader alone", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('short-audio.webm'))
	const video = file.tracks.find((x) => x.type === 'video').createReader()
	const audio = file.tracks.find((x) => x.type === 'audio').createReader({ sampleRate: 48000 })
	const frame = await video.read()
	video.release(frame)
	let block = await audio.readChannels(12000)
	const { segment } = block
	let end = block.timestamp + block.frames / 48000
	video.close()
	while ((block = await audio.readChannels(12000))) {
		t.equal(block.segment, segment)
		t.ok(near(block.timestamp, end, 1e-6), { timestamp: block.timestamp, end })
		end += block.frames / 48000
	}
	t.ok(near(end, 1, 2e-3) || near(end, file.duration, 2e-3), { end })
	file.close()
})
