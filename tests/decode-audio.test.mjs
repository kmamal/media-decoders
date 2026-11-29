import T from '@kmamal/testing'
import Fs from 'node:fs'
import Os from 'node:os'
import { mock } from 'node:test'
import M from '../src/javascript/index.js'
import { fixture, sleep, truncate, wav } from './helpers/common.mjs'

const FILES = {
	'sine.mp3': { sampleRate: 44100, length: 44100, codec: 'mp3' },
	'sine.opus': { sampleRate: 48000, length: 48000, codec: 'opus' },
	'sine.webm': { sampleRate: 48000, length: 48000, codec: 'opus' },
	'sine.ogg': { sampleRate: 44100, length: 44100, codec: 'vorbis' },
	'sine.flac': { sampleRate: 44100, length: 44100, codec: 'flac' },
	'sine.m4a': { sampleRate: 44100, length: 44100, codec: 'aac' },
	'sine.wav': { sampleRate: 44100, length: 44100, codec: 'pcm_s16le' },
	'sine24.wav': { sampleRate: 44100, length: 44100, codec: 'pcm_s24le' },
	'sine.aiff': { sampleRate: 44100, length: 44100, codec: 'pcm_s16be' },
	'mulaw.wav': { sampleRate: 8000, length: 8000, codec: 'pcm_mulaw' },
}

const dominantFrequency = (channel, sampleRate) => {
	const samples = channel.subarray(channel.findIndex((x) => Math.abs(x) > 0.01))
	let crossings = 0
	for (let i = 1; i < samples.length; i++) {
		if (samples[i - 1] < 0 && samples[i] >= 0) { crossings++ }
	}
	return crossings * sampleRate / samples.length
}

for (const [ name, { sampleRate, length, codec } ] of Object.entries(FILES)) {
	T.test(`decodeAudio ${name}`, async (t) => {
		t.timeout(10e3)
		if (!M.availableCodecs.includes(codec)) { return }
		const bytes = Fs.readFileSync(fixture(name))

		const native = await M.decodeAudio(bytes)
		t.equal(native.sampleRate, sampleRate)
		t.equal(native.channels.length, 1)
		t.equal(native.channels[0].length, length)
		t.ok(Math.abs(dominantFrequency(native.channels[0], sampleRate) - 440) < 3)

		const resampled = await M.decodeAudio(bytes, { sampleRate: 48000 })
		t.equal(resampled.sampleRate, 48000)
		t.equal(resampled.channels[0].length, Math.round(length * 48000 / sampleRate))
		t.ok(Math.abs(dominantFrequency(resampled.channels[0], 48000) - 440) < 3)
	})
}

T.test("decodeAudio stereo and shared memory", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('stereo-f32.wav'))
	const shared = new Uint8Array(new SharedArrayBuffer(bytes.length))
	shared.set(bytes)
	const result = await M.decodeAudio(shared, { sampleRate: 22050 })
	t.equal(result.channels.length, 2)
	t.equal(result.channels[0].length, 22050)
})

T.test("decodeAudio channels and maxChannels", async (t) => {
	t.timeout(10e3)
	const path = fixture('stereo-f32.wav')
	const stereo = await M.decodeAudio(path)
	const mono = await M.decodeAudio(path, { channels: 1 })
	t.equal(mono.channels.length, 1)
	t.equal(mono.channels[0].length, stereo.channels[0].length)
	t.equal((await M.decodeAudio(path, { maxChannels: 1 })).channels, mono.channels)
	t.equal((await M.decodeAudio(path, { maxChannels: 4 })).channels, stereo.channels)
	const quad = await M.decodeAudio(path, { channels: 4 })
	t.equal(quad.channels.length, 4)
	const interleaved = await M.decodeAudioInterleaved(path, { channels: 1 })
	t.equal(interleaved.channels, 1)
	t.equal(interleaved.data, mono.channels[0])
})

T.test("decodeAudio rejects an audio track without data", async (t) => {
	t.timeout(10e3)
	for (const decode of [ M.decodeAudio, M.decodeAudioInterleaved ]) {
		await t.throwsWithAsync(() => decode(wav(44100, 0)), (error) => {
			t.equal({ decode: decode.name, code: error.code, fatal: error.fatal }, { decode: decode.name, code: 'ERR_DECODE', fatal: true })
		})
	}
})

T.test("decodeAudio rejects files without audio", async (t) => {
	t.timeout(10e3)
	await t.throwsAsync(() => M.decodeAudio(Buffer.from('nothing to see here')))
	await t.throwsAsync(() => M.decodeAudio(Fs.readFileSync(fixture('vp9.webm'))))
	await t.throwsAsync(() => M.decodeAudio('not a buffer'))
})

T.test("decodeAudio rejects bad arguments", (t) => {
	for (const [ option, type ] of [
		[ { sampleRate: 0 }, RangeError ],
		[ { sampleRate: 44100.5 }, TypeError ],
		[ { start: -1 }, RangeError ],
		[ { start: 0.5, end: 0.5 }, RangeError ],
		[ { end: Infinity }, RangeError ],
		[ { maxFrames: 0 }, RangeError ],
		[ { channels: 0 }, RangeError ],
		[ { channels: 513 }, RangeError ],
		[ { channels: 1.5 }, TypeError ],
		[ { maxChannels: 0 }, RangeError ],
		[ { maxChannels: '2' }, TypeError ],
		[ { channels: 2, maxChannels: 2 }, TypeError ],
		[ { selectTrack: 1 }, TypeError ],
		[ { selectTrack: '1' }, TypeError ],
		[ { signal: {} }, TypeError ],
	]) {
		for (const decode of [ M.decodeAudio, M.decodeAudioInterleaved ]) {
			t.throwsWith(() => decode(fixture('sine.wav'), option), (error) => { t.equal({ decode: decode.name, option, name: error.name }, { decode: decode.name, option, name: type.name }) })
		}
	}
	t.throws(() => M.decodeAudio(new URL('https://example.com/a.wav')))
	t.throws(() => M.decodeAudioInterleaved(new URL('https://example.com/a.wav')))
})

T.test("decodeAudio rejects output longer than maxFrames", async (t) => {
	const bytes = Fs.readFileSync(fixture('sine.wav'))
	const decoded = await M.decodeAudio(bytes, { sampleRate: 48000, maxFrames: 48000 })
	t.equal(decoded.channels[0].length, 48000)
	await t.throwsWithAsync(() => M.decodeAudio(bytes, { sampleRate: 48000, maxFrames: 47999 }), (error) => { t.equal(error.code, 'ERR_TOO_LONG') })
	await t.throwsWithAsync(() => M.decodeAudio(bytes, { sampleRate: null }), (error) => { t.ok(error instanceof TypeError) })
	await t.throwsWithAsync(() => M.decodeAudio(bytes, { signal: null }), (error) => { t.ok(error instanceof TypeError) })
	const unknown = Fs.readFileSync(fixture('unknown-duration.mkv'))
	t.equal((await M.decodeAudio(unknown, { maxFrames: 44100 })).channels[0].length, 44100)
	await t.throwsWithAsync(() => M.decodeAudio(unknown, { maxFrames: 44099 }), (error) => { t.equal(error.code, 'ERR_TOO_LONG') })
})

T.test("decodeAudio past the end gives empty data", async (t) => {
	t.timeout(10e3)
	const channels = await M.decodeAudio(fixture('stereo-f32.wav'), { start: 5 })
	t.equal(channels.channels.map((channel) => channel.length), [ 0, 0 ])
	const interleaved = await M.decodeAudioInterleaved(fixture('stereo-f32.wav'), { start: 5, end: 6 })
	t.equal({ channels: interleaved.channels, length: interleaved.data.length }, { channels: 2, length: 0 })
})

T.test("decodeAudio start and end", async (t) => {
	t.timeout(10e3)
	for (const name of [ 'sine.mp3', 'sine.ogg', 'stereo-f32.wav', 'sine.webm', 'unknown-duration.mkv' ]) {
		const bytes = Fs.readFileSync(fixture(name))
		for (const sampleRate of [ undefined, 48000 ]) {
			const full = await M.decodeAudio(bytes, { sampleRate })
			const rate = full.sampleRate
			const length = full.channels[0].length
			for (const [ start, end ] of [ [ 0.25, 0.5 ], [ 0.3, undefined ], [ 0, 0.1 ], [ 0.9, 5 ], [ 2, 3 ] ]) {
				const part = await M.decodeAudio(bytes, { sampleRate, start, end })
				const to = end === undefined ? length : Math.min(Math.round(end * rate), length)
				const from = Math.min(Math.round(start * rate), to)
				t.equal(part.channels.length, full.channels.length)
				part.channels.forEach((channel, index) => {
					t.equal(channel, full.channels[index].subarray(from, to), { name, sampleRate, start, end })
				})
			}
		}
	}
})

T.test("decodeAudio start and end with maxFrames, and decodeAudioInterleaved", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('stereo-f32.wav'))
	const part = await M.decodeAudio(bytes, { sampleRate: 48000, start: 0.5, end: 0.75, maxFrames: 12000 })
	t.equal(part.channels[0].length, 12000)
	await t.throwsWithAsync(() => M.decodeAudio(bytes, { sampleRate: 48000, start: 0.5, end: 0.75, maxFrames: 11999 }), (error) => { t.equal(error.code, 'ERR_TOO_LONG') })
	await t.throwsWithAsync(() => M.decodeAudio(bytes, { sampleRate: 48000, start: 0.5, maxFrames: 23999 }), (error) => { t.equal(error.code, 'ERR_TOO_LONG') })
	const interleaved = await M.decodeAudioInterleaved(bytes, { sampleRate: 48000, start: 0.5, end: 0.75 })
	t.equal(interleaved.data.length, 24000)
	t.equal(interleaved.data[0], part.channels[0][0])
	t.equal(interleaved.data[1], part.channels[1][0])
})

T.test("decodeAudio from a path and a byte source", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('stereo-f32.wav'))
	const expected = await M.decodeAudio(bytes, { sampleRate: 48000, start: 0.25, end: 0.5 })
	const fromPath = await M.decodeAudio(fixture('stereo-f32.wav'), { sampleRate: 48000, start: 0.25, end: 0.5 })
	t.equal(fromPath.channels, expected.channels)

	const source = M.createByteSource({ size: bytes.length })
	const promise = M.decodeAudio(source, { sampleRate: 48000, start: 0.25, end: 0.5 })
	for (let offset = 0; offset < bytes.length; offset += 4096) {
		await sleep(1)
		source.push(offset, bytes.subarray(offset, offset + 4096))
	}
	source.end()
	t.equal((await promise).channels, expected.channels)
	source.close()

	await t.throwsWithAsync(() => M.decodeAudio(fixture('missing.wav')), (error) => {
		t.equal(error.code, 'ERR_OPEN')
		t.equal(error.errno, -2)
	})
	const failing = M.createByteSource()
	const failed = M.decodeAudio(failing)
	failing.fail('network down')
	await t.throwsAsync(() => failed)
	failing.close()
	t.throws(() => M.decodeAudio(failing))
})

T.test("decodeAudio rejects with the file's own error", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('sine.webm'))
	const source = M.createByteSource({ size: bytes.length })
	source.push(0, bytes.subarray(0, 600))
	const promise = M.decodeAudio(source)
	await sleep(300)
	source.fail('network down')
	await t.throwsWithAsync(() => promise, (error) => {
		t.equal(error.message, "network down")
		t.equal(error.code, 'ERR_DECODE')
		t.equal(error.errno, -5)
		t.equal(error.fatal, true)
		t.equal(error.track, null)
	})
})

const readerSamples = async (name, sampleRate) => {
	const file = await M.open(typeof name === 'string' ? fixture(name) : name)
	const reader = file.tracks.find((x) => x.type === 'audio').createReader({ sampleRate })
	const channels = Array.from({ length: reader.channels }, () => [])
	for (;;) {
		const block = await reader.readChannels(16384)
		if (!block) { break }
		block.channels.forEach((samples, index) => { channels[index].push(...samples) })
	}
	file.close()
	return channels.map((samples) => Float32Array.from(samples))
}

for (const [ name, codec ] of [
	...Object.entries(FILES).map(([ key, value ]) => [ key, value.codec ]),
	[ 'stereo-f32.wav', 'pcm_f32le' ],
	[ 'late-audio.mkv', 'pcm_s16le' ],
	[ 'late-video.webm', 'opus' ],
	[ 'short-audio.webm', 'opus' ],
]) {
	T.test(`decodeAudio matches an audio reader for ${name}`, async (t) => {
		t.timeout(10e3)
		if (!M.availableCodecs.includes(codec)) { return }
		const bytes = Fs.readFileSync(fixture(name))
		for (const sampleRate of [ undefined, 48000 ]) {
			const decoded = await M.decodeAudio(bytes, { sampleRate })
			const channels = await readerSamples(name, decoded.sampleRate)
			t.equal(channels, decoded.channels, { name, sampleRate })
		}
	})
}

T.test("decodeAudioInterleaved", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('stereo-f32.wav'))
	const planar = await M.decodeAudio(bytes, { sampleRate: 48000 })
	const interleaved = await M.decodeAudioInterleaved(bytes, { sampleRate: 48000 })
	t.equal(interleaved.sampleRate, 48000)
	t.equal(interleaved.channels, 2)
	t.equal(interleaved.data.length, planar.channels[0].length * 2)
	let same = true
	for (let i = 0; i < planar.channels[0].length; i++) {
		if (interleaved.data[2 * i] !== planar.channels[0][i] || interleaved.data[2 * i + 1] !== planar.channels[1][i]) { same = false }
	}
	t.ok(same)
})

T.test("decodeAudio takes the bytes before it returns", async (t) => {
	t.timeout(30e3)
	const bytes = Fs.readFileSync(fixture('stereo-f32.wav'))
	const expected = await M.decodeAudio(bytes)
	const detach = (buffer) => { structuredClone(buffer, { transfer: [ buffer ] }) }
	const decodes = Array.from({ length: Os.availableParallelism() + 2 }, () => {
		const buffer = bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength)
		const promise = M.decodeAudio(buffer)
		detach(buffer)
		return promise
	})
	for (const result of await Promise.all(decodes)) {
		t.equal(result.channels[0].length, expected.channels[0].length)
	}
})

const watchTransfers = async (fn) => {
	const transfer = ArrayBuffer.prototype.transfer
	const calls = []
	const spy = mock.method(ArrayBuffer.prototype, 'transfer', function watchedTransfer (length) {
		calls.push({ from: this.byteLength, to: length })
		return transfer.call(this, length)
	})
	try {
		return { result: await fn(), calls }
	}
	finally {
		spy.mock.restore()
	}
}

T.test("decodeAudio doesn't resize its output when the duration is exact", async (t) => {
	t.timeout(10e3)
	for (const name of [ 'sine.wav', 'sine.ogg', 'sine.flac', 'sine.mp3' ]) {
		const bytes = Fs.readFileSync(fixture(name))
		for (const sampleRate of [ undefined, 48000 ]) {
			for (const [ start, end ] of [ [ 0, undefined ], [ 0.25, 0.5 ], [ 0.5, undefined ] ]) {
				const options = { sampleRate, start, end }
				const { result, calls } = await watchTransfers(() => M.decodeAudio(bytes, options))
				const rate = result.sampleRate
				t.equal(result.channels[0].length, Math.round((end ?? 1) * rate) - Math.round(start * rate), { name, ...options })
				t.equal(calls, [], { name, ...options })
				const interleaved = await watchTransfers(() => M.decodeAudioInterleaved(bytes, options))
				t.equal(interleaved.result.data.length, result.channels[0].length * result.channels.length)
				t.equal(interleaved.calls, [], { name, ...options })
			}
		}
	}
})

T.test("decodeAudio only shrinks its output when the duration is too long", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('sine.opus'))
	for (const start of [ 0, 0.5 ]) {
		const { result, calls } = await watchTransfers(() => M.decodeAudio(bytes, { start }))
		t.equal(result.channels[0].length, 48000 - start * 48000)
		t.ok(calls.length > 0)
		t.ok(calls.every(({ from, to }) => to < from), { start, calls })
	}
})

T.test("decodeAudio grows its output when the duration is too short", async (t) => {
	t.timeout(10e3)
	const once = Fs.readFileSync(fixture('sine.ogg'))
	const bytes = Buffer.concat([ once, once ])
	const file = await M.open(bytes)
	t.equal(file.duration, 1)
	file.close()
	for (const sampleRate of [ undefined, 48000 ]) {
		const { result, calls } = await watchTransfers(() => M.decodeAudio(bytes, { sampleRate }))
		const rate = result.sampleRate
		const channels = await readerSamples(bytes, rate)
		t.ok(channels[0].length > 1.5 * rate)
		t.equal(result.channels, channels, { sampleRate })
		t.ok(calls.some(({ from, to }) => to > from), { sampleRate })
		const from = Math.round(0.5 * rate)
		const part = await M.decodeAudio(bytes, { sampleRate, start: 0.5 })
		t.equal(part.channels, channels.map((channel) => channel.subarray(from)), { sampleRate })
		const interleaved = await M.decodeAudioInterleaved(bytes, { sampleRate })
		t.equal(interleaved.data.length, channels[0].length * channels.length)
		t.equal(interleaved.data.filter((_, index) => index % channels.length === 0), channels[0])
	}
})

T.test("decodeAudio fills in a track that starts late", async (t) => {
	t.timeout(10e3)
	const { sampleRate, channels } = await M.decodeAudio(fixture('late-audio.mkv'))
	const start = Math.round(0.25 * sampleRate)
	t.equal(channels[0].length, sampleRate)
	t.ok(channels[0].subarray(0, start).every((x) => x === 0))
	t.ok(channels[0].subarray(start).some((x) => Math.abs(x) > 0.1))
})

T.test("decodeAudio places vorbis samples at their timestamps", async (t) => {
	t.timeout(10e3)
	const { sampleRate, channels } = await M.decodeAudio(fixture('chirp.ogg'))
	const signal = (time) => 0.4 * Math.sin(2 * Math.PI * (200 + 40 * time) * time)
	let error = 0
	for (let i = sampleRate; i < 2 * sampleRate; i++) { error = Math.max(error, Math.abs(channels[0][i] - signal(i / sampleRate))) }
	t.ok(error < 0.05, { error })
})

T.test("decodeAudio decodes vorbis in webm like in ogg", async (t) => {
	t.timeout(10e3)
	const ogg = (await M.decodeAudio(fixture('chirp.ogg'))).channels[0]
	const webm = (await M.decodeAudio(fixture('chirp.webm'))).channels[0]
	const errorAt = (offset) => {
		let error = 0
		for (let i = 0; i < ogg.length; i++) { error = Math.max(error, Math.abs(webm[i + offset] - ogg[i])) }
		return error
	}
	let best = 0
	for (let offset = 1; offset + ogg.length <= webm.length; offset++) {
		if (errorAt(offset) < errorAt(best)) { best = offset }
	}
	t.equal(webm.length - best, ogg.length)
	t.equal(errorAt(best), 0)
})

T.test("decodeAudio seeks to start", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('chirp.ogg'))
	for (const sampleRate of [ undefined, 48000 ]) {
		const full = await M.decodeAudio(bytes, { sampleRate })
		const rate = full.sampleRate
		for (const [ start, end ] of [ [ 2, 2.5 ], [ 2.37, undefined ], [ 5, 6 ] ]) {
			const part = await M.decodeAudio(bytes, { sampleRate, start, end })
			const length = full.channels[0].length
			const to = end === undefined ? length : Math.min(Math.round(end * rate), length)
			const from = Math.min(Math.round(start * rate), to)
			t.equal(part.channels[0], full.channels[0].subarray(from, to), { sampleRate, start, end })
		}
	}
})

T.test("decodeAudio selectTrack option", async (t) => {
	t.timeout(10e3)
	const expected = (await M.decodeAudio(fixture('sine.wav'))).channels[0]
	const maxDifference = (a, b) => a.reduce((max, x, i) => Math.max(max, Math.abs(x - b[i])), 0)
	const first = (await M.decodeAudio(fixture('two-audio.mov'))).channels[0]
	const second = (await M.decodeAudio(fixture('two-audio.mov'), { selectTrack: (tracks) => tracks[1] })).channels[0]
	t.ok(maxDifference(first, expected) < 1e-3)
	t.ok(maxDifference(second, expected.map((x) => -x)) < 1e-3)
	t.ok(maxDifference((await M.decodeAudio(fixture('two-audio.mov'), { selectTrack: (tracks) => tracks[0] })).channels[0], expected) < 1e-3)
	t.ok((await M.decodeAudio(fixture('late-audio.mkv'))).channels[0].length > 0)
	const seen = []
	const record = (tracks) => {
		seen.push(tracks.map((x) => x.index))
		return tracks[0]
	}
	t.ok((await M.decodeAudio(fixture('late-audio.mkv'), { selectTrack: record })).channels[0].length > 0)
	t.equal(seen, [ [ 1 ] ])
	const select = () => { throw new Error("called") }
	await t.throwsWithAsync(() => M.decodeAudio(fixture('vp9.webm'), { selectTrack: select }), (error) => {
		t.equal({ code: error.code, message: error.message }, { code: 'ERR_NO_TRACK', message: "no audio track" })
	})
})

T.test("decodeAudio picks the track that FFmpeg picks", async (t) => {
	t.timeout(10e3)
	const maxDifference = (a, b) => a.reduce((max, x, i) => Math.max(max, Math.abs(x - b[i])), 0)
	const commentary = (await M.decodeAudio(fixture('tagged-tracks.mkv'), { selectTrack: (tracks) => tracks[0] })).channels[0]
	const chosen = (await M.decodeAudio(fixture('tagged-tracks.mkv'))).channels[0]
	t.ok(maxDifference(chosen, commentary.map((x) => -x)) < 1e-3)
})

T.test("decodeAudio selectTrack function", async (t) => {
	t.timeout(10e3)
	const path = fixture('tagged-tracks.mkv')
	const expected = (await M.decodeAudio(path, { selectTrack: (tracks) => tracks[0] })).channels[0]
	const seen = []
	const byTrack = await M.decodeAudio(path, {
		selectTrack: (tracks) => {
			seen.push(tracks.map((x) => x.index))
			return tracks.find((x) => x.language === 'eng')
		},
	})
	t.equal(seen, [ [ 2, 3 ] ])
	t.equal(byTrack.channels[0], expected)
	for (const result of [ undefined, null ]) {
		await t.throwsWithAsync(() => M.decodeAudio(path, { selectTrack: () => result }), (error) => {
			t.equal({ result, code: error.code, message: error.message }, { result, code: 'ERR_NO_TRACK', message: "no audio track was chosen" })
		})
	}
	for (const result of [ 'x', 2, {} ]) {
		await t.throwsWithAsync(() => M.decodeAudio(path, { selectTrack: () => result }), (error) => {
			t.equal({ result, name: error.name, message: error.message }, { result, name: 'TypeError', message: "selectTrack must return one of the given audio tracks" })
		})
	}
	const other = await M.open(path)
	for (const track of [ other.tracks[2], other.tracks[0] ]) {
		await t.throwsWithAsync(() => M.decodeAudio(path, { selectTrack: () => track }), (error) => { t.equal(error.name, 'TypeError') })
	}
	other.close()
	const reason = new Error("stop")
	const fail = () => { throw reason }
	await t.throwsWithAsync(() => M.decodeAudio(path, { selectTrack: fail }), (error) => { t.equal(error, reason) })
})

T.test("decodeAudio can be aborted", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('sine.wav'))
	const reason = new Error("stop")
	const source = M.createByteSource({ size: bytes.length })
	await t.throwsWithAsync(() => M.decodeAudio(source, { signal: AbortSignal.abort(reason) }), (error) => { t.equal(error, reason) })
	t.equal(source.closed, true)

	const waiting = M.createByteSource({ size: bytes.length })
	waiting.push(0, bytes.subarray(0, 4096))
	const controller = new AbortController()
	const promise = M.decodeAudio(waiting, { signal: controller.signal })
	await sleep(20)
	controller.abort(reason)
	await t.throwsWithAsync(() => promise, (error) => { t.equal(error, reason) })
	t.equal(waiting.closed, true)

	const done = await M.decodeAudio(bytes, { signal: new AbortController().signal })
	t.equal(done.channels[0].length, 44100)

	const queued = Array.from({ length: Os.availableParallelism() }, () => M.decodeAudio(bytes))
	const last = new AbortController()
	const aborted = M.decodeAudio(bytes, { signal: last.signal })
	last.abort(reason)
	await t.throwsWithAsync(() => aborted, (error) => { t.equal(error, reason) })
	t.ok((await Promise.all(queued)).every((result) => result.channels[0].length === 44100))
	t.equal((await M.decodeAudio(bytes)).channels[0].length, 44100)
})

T.test("decodeAudio decodes past errors", async (t) => {
	t.timeout(10e3)
	const { channels, sampleRate } = await M.decodeAudio(truncate('sine.flac', 0.5))
	t.ok(channels[0].length > sampleRate * 0.1)
})

T.test("decodeAudio keeps the audio before a failing source", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('stereo-f32.wav'))
	const full = await M.decodeAudio(bytes)
	const source = M.createByteSource({ size: bytes.length })
	source.push(0, bytes.subarray(0, bytes.length >> 1))
	const promise = M.decodeAudio(source)
	await sleep(50)
	source.fail("network down")
	const { channels } = await promise
	t.ok(channels[0].length > full.sampleRate * 0.2)
	t.ok(channels[0].length < full.channels[0].length)
	t.equal(channels[0], full.channels[0].subarray(0, channels[0].length))
})

T.test("decodeAudio closes its byte source", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('sine.wav'))
	const source = M.createByteSource({ size: bytes.length })
	source.push(0, bytes)
	source.end()
	const result = await M.decodeAudio(source)
	t.equal(result.channels[0].length, 44100)
	t.ok(source.closed)
})
