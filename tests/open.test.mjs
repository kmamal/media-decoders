import T from '@kmamal/testing'
import Fs from 'node:fs'
import M from '../src/javascript/index.js'
import { fixture, sleep, readAll } from './helpers/common.mjs'

T.test("available codecs list", (t) => {
	for (const codec of [ 'vp8', 'vp9', 'av1', 'theora', 'opus', 'vorbis', 'flac', 'mp3', 'pcm_s16le' ]) {
		t.ok(M.availableCodecs.includes(codec), { codec })
	}
	t.ok(!M.availableCodecs.includes('mpeg2video'))
	t.equal(typeof M.versions.ffmpeg, 'string')
})

T.test("open from buffer", async (t) => {
	t.timeout(10e3)
	const file = await M.open(Fs.readFileSync(fixture('vp9.webm')))
	const frames = await readAll(file.tracks[0].createReader({ format: 'gray' }))
	t.equal(frames.map((x) => x.number), Array.from({ length: 20 }, (_, i) => i))
	file.close()
})

T.test("open rejects URLs", async (t) => {
	const { pathToFileURL } = await import('node:url')
	t.throwsWith(() => M.open(pathToFileURL(fixture('vp9.webm'))), (error) => {
		t.equal({ name: error.name, message: error.message }, { name: 'TypeError', message: "source must be a path, a buffer or a byte source" })
	})
})

T.test("open errors", async (t) => {
	t.timeout(10e3)
	await t.throwsWithAsync(() => M.open(fixture('does-not-exist.webm')), (error) => {
		t.equal(error.code, 'ERR_OPEN')
		t.equal(error.errno, -2)
	})
	await t.throwsWithAsync(() => M.open(Buffer.from('definitely not a media file')), (error) => {
		t.equal(error.code, 'ERR_OPEN')
		t.ok(Number.isInteger(error.errno) && error.errno < 0, error.errno)
	})
	for (const source of [ 123, null, {} ]) {
		t.throwsWith(() => M.open(source), (error) => {
			t.equal({ source, name: error.name, message: error.message }, { source, name: 'TypeError', message: "source must be a path, a buffer or a byte source" })
		})
	}
})

T.test("only audio and video tracks have createReader and attachFeed", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('subtitles.mkv'))
	t.equal(file.tracks.map((track) => track.type), [ 'audio', 'other' ])
	const [ audio, other ] = file.tracks
	t.equal(typeof audio.createReader, 'function')
	t.equal(other.createReader, undefined)
	t.equal(other.attachFeed, undefined)
	const video = await M.open(fixture('vp9.webm'))
	t.equal(typeof video.tracks[0].createReader, 'function')
	video.close()
	file.close()
})

T.test("track language, title and default", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('tagged-tracks.mkv'))
	t.equal(file.tracks.map(({ index, type, language, title, default: isDefault }) => ({ index, type, language, title, isDefault })), [
		{ index: 0, type: 'video', language: null, title: null, isDefault: false },
		{ index: 1, type: 'video', language: null, title: null, isDefault: true },
		{ index: 2, type: 'audio', language: 'eng', title: 'Commentary', isDefault: false },
		{ index: 3, type: 'audio', language: 'deu', title: null, isDefault: true },
	])
	t.equal(file.tracks.map((x) => x.id), [ 0, 0, 0, 0 ])
	file.close()
	const mov = await M.open(fixture('two-audio.mov'))
	t.equal(mov.tracks.map((x) => x.language), [ null, null ])
	t.equal(mov.tracks.map((x) => x.id), [ 1, 2 ])
	mov.close()
})

T.test("byte source from shared memory", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('vp9.webm'))
	const shared = new Uint8Array(new SharedArrayBuffer(bytes.length))
	shared.set(bytes)
	const file = await M.open(shared)
	t.equal(file.duration, 2)
	file.close()
})

T.test("open can be aborted", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('vp9.webm'))
	const reason = new Error("stop")
	t.throwsWith(() => M.open(fixture('vp9.webm'), { signal: {} }), (error) => { t.ok(error instanceof TypeError) })

	const aborted = M.createByteSource({ size: bytes.length })
	await t.throwsWithAsync(() => M.open(aborted, { signal: AbortSignal.abort(reason) }), (error) => { t.equal(error, reason) })
	t.equal(aborted.closed, true)

	const source = M.createByteSource({ size: bytes.length })
	source.push(0, bytes.subarray(0, 200))
	const controller = new AbortController()
	const promise = M.open(source, { signal: controller.signal })
	await sleep(20)
	controller.abort(reason)
	await t.throwsWithAsync(() => promise, (error) => { t.equal(error, reason) })
	t.equal(source.closed, true)

	const late = new AbortController()
	const file = await M.open(fixture('vp9.webm'), { signal: late.signal })
	late.abort(reason)
	t.equal(file.closed, false)
	t.equal((await readAll(file.tracks[0].createReader({ format: 'gray' }))).length, 20)
	file.close()
})

T.test("maxQueuedBytes must be a positive number", (t) => {
	for (const [ maxQueuedBytes, type ] of [ [ 0, RangeError ], [ -1, RangeError ], [ NaN, RangeError ], [ '1', TypeError ], [ null, TypeError ] ]) {
		t.throwsWith(() => M.open(fixture('vp9.webm'), { maxQueuedBytes }), (error) => { t.equal({ maxQueuedBytes, name: error.name }, { maxQueuedBytes, name: type.name }) })
	}
})

T.test("loop must be a boolean", (t) => {
	for (const loop of [ 1, 'true', null ]) {
		t.throwsWith(() => M.open(fixture('vp9.webm'), { loop }), (error) => { t.equal({ loop, name: error.name, message: error.message }, { loop, name: 'TypeError', message: "loop must be a boolean" }) })
	}
})

T.test("open with loop", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('vp9.webm'), { loop: true })
	t.equal(file.loop, true)
	const reader = file.tracks[0].createReader({ format: 'gray' })
	const segments = new Set()
	for (let i = 0; i < 30; i++) {
		const frame = await reader.read()
		segments.add(frame.segment)
		reader.release(frame)
	}
	t.equal([ ...segments ], [ 0, 1 ])
	file.close()
})
