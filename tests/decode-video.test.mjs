import T from '@kmamal/testing'
import Fs from 'node:fs'
import M from '../src/javascript/index.js'
import { fixture, sleep, frameNumber, near } from './helpers/common.mjs'

const collect = async (iterator) => {
	const frames = []
	for await (const frame of iterator) {
		frames.push({ number: frameNumber(frame), timestamp: frame.timestamp })
	}
	return frames
}

T.test("decodeVideo reads the whole track", async (t) => {
	t.timeout(10e3)
	const frames = await collect(M.decodeVideo(fixture('vp9.webm'), { format: 'gray' }))
	t.equal(frames.map((x) => x.number), Array.from({ length: 20 }, (_, i) => i))
})

T.test("decodeVideo start and end", async (t) => {
	t.timeout(10e3)
	const frames = await collect(M.decodeVideo(fixture('vp9.webm'), { start: 0.55, end: 1.2, format: 'gray' }))
	t.equal(frames.map((x) => x.number), [ 5, 6, 7, 8, 9, 10, 11 ])
	t.ok(near(frames[0].timestamp, 0.5, 1e-3))
	const tail = await collect(M.decodeVideo(fixture('vp9.webm'), { start: 1.75, format: 'gray' }))
	t.equal(tail.map((x) => x.number), [ 17, 18, 19 ])
})

T.test("decodeVideo stops early", async (t) => {
	t.timeout(10e3)
	const frames = []
	for await (const frame of M.decodeVideo(fixture('vp9.webm'), { format: 'gray', frames: 2 })) {
		frames.push(frame)
		if (frames.length === 3) { break }
	}
	t.equal(frameNumber(frames[2]), 2)
})

T.test("decodeVideo with a thread limit", async (t) => {
	t.timeout(10e3)
	const frames = await collect(M.decodeVideo(fixture('vp9.webm'), { format: 'gray', maxThreads: 1 }))
	t.equal(frames.map((x) => x.number), Array.from({ length: 20 }, (_, i) => i))
})

T.test("decodeFrame with a thread option", async (t) => {
	t.timeout(10e3)
	for (const maxThreads of [ 1, 2, 4 ]) {
		t.equal(frameNumber(await M.decodeFrame(fixture('vp9.webm'), 1.55, { format: 'gray', maxThreads })), 15)
	}
})

T.test("decodeVideo and decodeFrame reject bad arguments", async (t) => {
	t.timeout(10e3)
	const options = [
		[ { start: -1 }, RangeError ],
		[ { start: 1, end: 1 }, RangeError ],
		[ { frames: 1 }, RangeError ],
		[ { frames: 2.5 }, TypeError ],
		[ { frames: 1025 }, RangeError ],
	]
	const shared = [
		[ { format: 'nope' }, RangeError ],
		[ { format: 1 }, TypeError ],
		[ { selectTrack: 1 }, TypeError ],
		[ { selectTrack: 'x' }, TypeError ],
		[ { width: 0 }, RangeError ],
		[ { width: 0.5 }, TypeError ],
		[ { width: 100000, height: 100000 }, RangeError ],
		[ { maxThreads: 0 }, RangeError ],
		[ { maxThreads: -1 }, RangeError ],
		[ { maxThreads: 0.5 }, TypeError ],
		[ { maxThreads: '2' }, TypeError ],
		[ { signal: {} }, TypeError ],
	]
	for (const [ option, type ] of [ ...options, ...shared ]) {
		t.throwsWith(() => M.decodeVideo(fixture('vp9.webm'), option), (error) => { t.equal({ option, name: error.name }, { option, name: type.name }) })
	}
	for (const [ option, type ] of shared) {
		t.throwsWith(() => M.decodeFrame(fixture('vp9.webm'), 0, option), (error) => { t.equal({ option, name: error.name }, { option, name: type.name }) })
	}
	t.throwsWith(() => M.decodeFrame(fixture('vp9.webm'), -1), (error) => { t.ok(error instanceof RangeError) })
	t.throwsWith(() => M.decodeFrame(fixture('vp9.webm'), '1'), (error) => { t.ok(error instanceof TypeError) })
	t.throwsWith(() => M.decodeFrame(fixture('vp9.webm')), (error) => { t.ok(error instanceof TypeError) })
	t.throws(() => M.decodeVideo(new URL('https://example.com/a.webm')))
	t.throws(() => M.decodeFrame(new URL('https://example.com/a.webm'), 0))
	await t.throwsAsync(() => collect(M.decodeVideo(fixture('sine.wav'))))
	await t.throwsAsync(() => M.decodeFrame(fixture('sine.wav'), 0))
})

T.test("decodeFrame", async (t) => {
	t.timeout(10e3)
	const first = await M.decodeFrame(Fs.readFileSync(fixture('vp9.webm')), 0)
	t.equal(first.format, 'rgba')
	t.equal(first.data.length, first.width * first.height * 4)
	t.equal(first.timestamp, 0)
	for (const [ time, expected ] of [ [ 1.55, 15 ], [ 0.33, 3 ], [ 5, 19 ] ]) {
		const frame = await M.decodeFrame(fixture('vp9.webm'), time, { format: 'gray' })
		t.equal(frameNumber(frame), expected, { time })
	}
	const frame = await M.decodeFrame(fixture('vp9.webm'), 0.33, { format: 'gray', frames: 1 })
	t.equal(frameNumber(frame), 3)
	await t.throwsWithAsync(() => M.decodeFrame(fixture('vp9.webm'), 0.33, { signal: null }), (error) => { t.equal({ name: error.name, message: error.message }, { name: 'TypeError', message: "signal must be an AbortSignal" }) })
})

T.test("decodeVideo and decodeFrame take the bytes before they return", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('vp9.webm'))
	const copy = () => bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength)
	const detach = (buffer) => { structuredClone(buffer, { transfer: [ buffer ] }) }
	const videoBuffer = copy()
	const iterator = M.decodeVideo(videoBuffer, { format: 'gray' })
	detach(videoBuffer)
	const frames = await collect(iterator)
	t.equal(frames.map((x) => x.number), Array.from({ length: 20 }, (_, i) => i))
	const frameBuffer = copy()
	const promise = M.decodeFrame(frameBuffer, 1.55, { format: 'gray' })
	detach(frameBuffer)
	t.equal(frameNumber(await promise), 15)
})

T.test("decodeFrame and decodeVideo selectTrack option", async (t) => {
	t.timeout(10e3)
	const frame = await M.decodeFrame(fixture('late-audio.mkv'), 0, { selectTrack: (tracks) => tracks[0], format: 'gray' })
	t.ok(frame)
	const select = () => { throw new Error("called") }
	await t.throwsWithAsync(() => M.decodeFrame(fixture('two-audio.mov'), 0, { selectTrack: select }), (error) => {
		t.equal({ code: error.code, message: error.message }, { code: 'ERR_NO_TRACK', message: "no video track" })
	})
	await t.throwsWithAsync(() => M.decodeVideo(fixture('two-audio.mov'), { selectTrack: select }).next(), (error) => {
		t.equal({ code: error.code, message: error.message }, { code: 'ERR_NO_TRACK', message: "no video track" })
	})
	const frames = await collect(M.decodeVideo(fixture('vp9.webm'), { selectTrack: (tracks) => tracks[0], format: 'gray' }))
	t.equal(frames.length, 20)
})

T.test("decodeFrame and decodeVideo pick the track that FFmpeg picks", async (t) => {
	t.timeout(10e3)
	const frame = await M.decodeFrame(fixture('tagged-tracks.mkv'), 0, { format: 'gray' })
	t.equal([ frame.width, frame.height ], [ 32, 24 ])
	const frames = M.decodeVideo(fixture('tagged-tracks.mkv'), { format: 'gray' })
	const { value } = await frames.next()
	await frames.return()
	t.equal([ value.width, value.height ], [ 32, 24 ])
})

T.test("decodeFrame and decodeVideo selectTrack function", async (t) => {
	t.timeout(10e3)
	const path = fixture('tagged-tracks.mkv')
	const seen = []
	const first = (tracks) => {
		seen.push(tracks.map((x) => x.index))
		return tracks.find((x) => !x.default)
	}
	const frame = await M.decodeFrame(path, 0, { format: 'gray', selectTrack: first })
	t.equal([ frame.width, frame.height ], [ 64, 48 ])
	t.equal(seen, [ [ 0, 1 ] ])
	const frames = M.decodeVideo(path, { format: 'gray', selectTrack: (tracks) => tracks[0] })
	const { value } = await frames.next()
	await frames.return()
	t.equal([ value.width, value.height ], [ 64, 48 ])
	await t.throwsWithAsync(() => M.decodeFrame(path, 0, { selectTrack: () => undefined }), (error) => {
		t.equal(error.code, 'ERR_NO_TRACK')
		t.equal(error.message, "no video track was chosen")
	})
	const other = await M.open(path)
	await t.throwsWithAsync(() => M.decodeFrame(path, 0, { selectTrack: () => other.tracks[3] }), (error) => {
		t.equal({ name: error.name, message: error.message }, { name: 'TypeError', message: "selectTrack must return one of the given video tracks" })
	})
	other.close()
	for (const result of [ 'x', 0, {} ]) {
		await t.throwsWithAsync(() => M.decodeVideo(path, { selectTrack: () => result }).next(), (error) => {
			t.equal({ result, name: error.name, message: error.message }, { result, name: 'TypeError', message: "selectTrack must return one of the given video tracks" })
		})
	}
})

T.test("decodeVideo and decodeFrame can be aborted", async (t) => {
	t.timeout(10e3)
	const reason = new Error("stop")
	await t.throwsWithAsync(() => M.decodeFrame(fixture('vp9.webm'), 0, { signal: AbortSignal.abort(reason) }), (error) => { t.equal(error, reason) })
	await t.throwsWithAsync(() => M.decodeVideo(fixture('vp9.webm'), { signal: AbortSignal.abort(reason) }).next(), (error) => { t.equal(error, reason) })

	const controller = new AbortController()
	const frames = []
	await t.throwsWithAsync(async () => {
		for await (const frame of M.decodeVideo(fixture('vp9.webm'), { format: 'gray', signal: controller.signal })) {
			frames.push(frameNumber(frame))
			if (frames.length === 3) { controller.abort(reason) }
		}
	}, (error) => { t.equal(error, reason) })
	t.equal(frames, [ 0, 1, 2 ])

	const bytes = Fs.readFileSync(fixture('vp9.webm'))
	const source = M.createByteSource({ size: bytes.length })
	source.push(0, bytes.subarray(0, 200))
	const waiting = new AbortController()
	const promise = M.decodeFrame(source, 0, { signal: waiting.signal })
	await sleep(20)
	waiting.abort(reason)
	await t.throwsWithAsync(() => promise, (error) => { t.equal(error, reason) })
	t.equal(source.closed, true)

	const frame = await M.decodeFrame(fixture('vp9.webm'), 0, { format: 'gray', signal: new AbortController().signal })
	t.equal(frameNumber(frame), 0)
})
