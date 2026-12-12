import T from '@kmamal/testing'
import Fs from 'node:fs'
import { Worker } from 'node:worker_threads'
import M from '../src/javascript/index.js'
import { sessionOf } from '../src/javascript/media-file.js'
import { root, fixture, sleep, near, multichannelWav, brokenOpus, wav } from './helpers/common.mjs'
import { readFeed, maxDifference, peak, attachAudio, openTwoTracks } from './helpers/audio-feed.mjs'

for (const [ name, codec, sampleRate ] of [
	[ 'sine.wav', 'pcm_s16le', 44100 ],
	[ 'sine.wav', 'pcm_s16le', 48000 ],
	[ 'sine.ogg', 'vorbis', 44100 ],
	[ 'sine.webm', 'opus', 48000 ],
	[ 'sine.mp3', 'mp3', 48000 ],
	[ 'sine.m4a', 'aac', 44100 ],
]) {
	T.test(`feed matches decodeAudio for ${name} at ${sampleRate}`, async (t) => {
		t.timeout(10e3)
		if (!M.availableCodecs.includes(codec)) { return }
		const expected = await M.decodeAudio(Fs.readFileSync(fixture(name)), { sampleRate })
		const { file, feed } = await attachAudio(name)
		const reader = M.createAudioFeedReader(feed, { sampleRate })
		const samples = await readFeed(reader)
		t.equal(reader.channels, 1)
		t.equal(samples.length, expected.channels[0].length)
		t.ok(maxDifference(samples, expected.channels[0]) < 1e-3)
		t.ok(reader.ended)
		await sleep(20)
		const position = M.getAudioPosition(feed)
		t.ok(position.ended)
		t.equal(position.segment, 0)
		t.ok(near(position.time, 1, 1e-3))
		reader.close()
		file.close()
	})
}

T.test("feed loops gaplessly", async (t) => {
	t.timeout(10e3)
	const expected = await M.decodeAudio(Fs.readFileSync(fixture('sine.wav')))
	const { file, feed } = await attachAudio('sine.wav')
	file.setLoop(true)
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	const samples = await readFeed(reader, { limit: 44100 * 2.5 })
	t.equal(samples.length, 44100 * 2.5)
	const reference = expected.channels[0]
	for (let i = 0; i < 3; i++) {
		const part = samples.subarray(i * 44100, (i + 1) * 44100)
		t.equal(maxDifference(part, reference), 0)
	}
	const position = M.getAudioPosition(feed)
	t.equal(position.segment, 2)
	t.ok(near(position.time, 0.5, 0.01))
	t.ok(!position.ended)
	reader.close()
	file.close()
})

const loopedSamples = (reference, rate, length) => {
	const result = new Float32Array(length)
	const size = reference.length
	let position = 0
	let end = size
	for (let i = 0; i < length; i++) {
		if (Math.floor(position) >= end) {
			position = end
			end += size
		}
		const index = Math.floor(position)
		const fraction = position - index
		const a = reference[index % size]
		result[i] = fraction > 0 && index + 1 < end
			? a + (reference[(index + 1) % size] - a) * fraction
			: a
		position += rate
	}
	return result
}

const checkWholeBlocks = async (t, reader, expected, block, rate = 1) => {
	const channels = [ new Float32Array(block) ]
	let short = 0
	let difference = 0
	for (let offset = 0; offset + block <= expected.length; offset += block) {
		await reader.wait(block, { rate })
		if (reader.readInto(channels, { rate }) !== block) { short += 1 }
		difference = Math.max(difference, maxDifference(channels[0], expected.subarray(offset, offset + block)))
	}
	t.equal(short, 0)
	t.ok(difference < 1e-6, difference)
}

for (const rate of [ 1, 1.5 ]) {
	T.test(`feed reads whole blocks across a loop wrap at rate ${rate}`, async (t) => {
		t.timeout(10e3)
		const reference = (await M.decodeAudio(Fs.readFileSync(fixture('sine.wav')))).channels[0]
		const { file, feed } = await attachAudio('sine.wav')
		file.setLoop(true)
		const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
		await checkWholeBlocks(t, reader, loopedSamples(reference, rate, Math.round(44100 * 2.5 / rate)), 128, rate)
		reader.close()
		file.close()
	})
}

T.test("feed waits for the next loop from a slow writer", async (t) => {
	t.timeout(20e3)
	const bytes = Fs.readFileSync(fixture('sine.wav'))
	const reference = (await M.decodeAudio(bytes)).channels[0]
	let generation = 0
	let source = null
	const load = async (offset) => {
		const current = ++generation
		source.restart(offset)
		for (let position = offset; position < bytes.length; position += 512) {
			await sleep(1)
			if (current !== generation || source.closed) { return }
			if (!source.push(position, bytes.subarray(position, position + 512))) {
				try { await source.drain() }
				catch { return }
			}
		}
		if (current === generation && !source.closed) { source.end() }
	}
	source = M.createByteSource({
		size: bytes.length,
		window: { ahead: 1024, behind: 1024 },
	})
	source.on('request', ({ offset }) => { load(offset) })
	load(0)
	const file = await M.open(source)
	const feed = M.createAudioFeed()
	file.tracks[0].attachFeed(feed)
	file.setLoop(true)
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100, buffer: 2 })
	await checkWholeBlocks(t, reader, loopedSamples(reference, 1, 44100 * 2.5), 32768)
	reader.close()
	file.close()
})

T.test("feed gives one short read at a channel-count change", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('channel-change.mp3')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	const channels = [ new Float32Array(100), new Float32Array(100) ]
	const short = []
	let length = 0
	for (;;) {
		await reader.wait(100)
		const count = reader.readInto(channels)
		if (reader.ended) { break }
		if (count !== 100) {
			short.push({ count, channels: reader.channels })
			t.equal(peak(channels[0], count), 0)
		}
		length += count
	}
	t.equal(short.length, 1)
	t.equal(short[0].channels, 1)
	t.ok(short[0].count > 0 && short[0].count < 100, short[0])
	t.equal(reader.channels, 2)
	t.ok(length > 44100 * 0.9, length)
	reader.close()
	file.close()
})

T.test("feed stops at the end of the current loop", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	file.setLoop(true)
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await readFeed(reader, { limit: 44100 * 1.2 })
	await sleep(50)
	file.setLoop(false)
	await sleep(50)
	const rest = await readFeed(reader)
	t.equal(rest.length, Math.round(44100 * 0.8))
	await sleep(20)
	const position = M.getAudioPosition(feed)
	t.ok(position.ended)
	t.equal(position.segment, 1)
	t.ok(near(position.time, 1, 1e-3))
	reader.close()
	file.close()
})

T.test("a read across the loop boundary while the loop is turned off ends in a whole loop", async (t) => {
	t.timeout(20e3)
	for (let i = 0; i < 80; i++) {
		const { file, feed } = await attachAudio('sine.wav')
		file.setLoop(true)
		const reader = M.createAudioFeedReader(feed, { sampleRate: 44100, buffer: 1 })
		const head = 22050 + (i * 50)
		await readFeed(reader, { limit: head, block: head })
		await sleep(30)
		file.setLoop(false)
		for (let j = 0; j < i * 40; j++) { Math.sqrt(j) }
		const channels = [ new Float32Array(44100) ]
		const total = head + reader.readInto(channels) + (await readFeed(reader)).length
		const position = M.getAudioPosition(feed)
		t.ok(position.ended, { i, position })
		t.ok(near(position.time, 1, 1e-3), { i, position })
		t.equal(total, 44100 * (position.segment + 1), { i, total, position })
		reader.close()
		file.close()
	}
})

T.test("feed position follows a loop shorter than the log", async (t) => {
	t.timeout(10e3)
	const frames = 500
	const bytes = wav(44100, frames, (i) => i * 40 - 10000)
	const file = await M.open(bytes)
	const feed = M.createAudioFeed()
	file.tracks[0].attachFeed(feed)
	file.setLoop(true)
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await sleep(200)
	for (let loop = 0; loop < 100; loop++) {
		const samples = await readFeed(reader, { limit: frames })
		t.equal(samples.length, frames)
		await sleep(20)
		const position = M.getAudioPosition(feed)
		t.equal(position.segment, loop + 1)
		t.equal(position.time, 0)
	}
	reader.close()
	file.close()
})

T.test("feed follows seeks", async (t) => {
	t.timeout(10e3)
	const expected = await M.decodeAudio(Fs.readFileSync(fixture('sine.wav')))
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await readFeed(reader, { limit: 4410 })
	for (const time of [ 0.6, 0.2, 0.9 ]) {
		const segment = file.seek(time)
		let samples
		for (;;) {
			samples = await readFeed(reader, { limit: 128 })
			if (M.getAudioPosition(feed).segment === segment) { break }
		}
		const position = M.getAudioPosition(feed)
		t.ok(near(position.time, time, 0.01), { time, position })
		t.equal(maxDifference(samples, expected.channels[0], Math.round(time * 44100)), 0)
	}
	const rest = await readFeed(reader)
	t.equal(rest.length, Math.round(0.1 * 44100) - 128)
	reader.close()
	file.close()
})

T.test("feed buffers a seek while the reader is idle", async (t) => {
	t.timeout(10e3)
	const expected = (await M.decodeAudio(Fs.readFileSync(fixture('sine.wav')))).channels[0]
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100, buffer: 0.2 })
	await readFeed(reader, { limit: 1024 })
	await sleep(100)
	const segment = file.seek(0.5)
	await sleep(300)
	const channels = [ new Float32Array(128) ]
	const count = reader.readInto(channels)
	t.equal(count, 128)
	t.equal(M.getAudioPosition(feed).segment, segment)
	t.equal(maxDifference(channels[0], expected, Math.round(0.5 * 44100)), 0)
	reader.close()
	file.close()
})

T.test("feed reads at a playback rate", async (t) => {
	t.timeout(10e3)
	const expected = (await M.decodeAudio(Fs.readFileSync(fixture('sine.wav')))).channels[0]
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })

	let samples = await readFeed(reader, { limit: 1024 })
	t.equal(maxDifference(samples, expected.subarray(0, 1024)), 0)

	samples = await readFeed(reader, { limit: 1024, rate: 2 })
	t.ok(maxDifference(samples, expected.filter((_, i) => i >= 1024 && i < 3072 && i % 2 === 0)) < 1e-6)
	t.ok(near(M.getAudioPosition(feed).time, 3072 / 44100, 1e-9))

	samples = await readFeed(reader, { limit: 100, rate: 1.5 })
	for (let i = 0; i < 100; i++) {
		const p = 3072 + i * 1.5
		const index = Math.floor(p)
		const value = expected[index] + (expected[index + 1] - expected[index]) * (p - index)
		t.ok(Math.abs(samples[i] - value) < 1e-6)
	}

	const channels = [ new Float32Array(128) ]
	t.throwsWith(() => reader.readInto(channels, { rate: 0 }), (error) => { t.ok(error instanceof RangeError) })
	t.throwsWith(() => reader.readInto(channels, { rate: NaN }), (error) => { t.ok(error instanceof RangeError) })
	t.throwsWith(() => reader.readInto(channels, { rate: '1' }), (error) => { t.ok(error instanceof TypeError) })
	t.throwsWith(() => reader.readInto(channels, { rate: null }), (error) => { t.ok(error instanceof TypeError) })
	t.throwsWith(() => reader.readInto(channels, { gain: null }), (error) => { t.ok(error instanceof TypeError) })
	t.throwsWith(() => reader.wait(128, { rate: -1 }), (error) => { t.ok(error instanceof RangeError) })
	reader.close()
	file.close()
})

const zeroCrossings = (samples, from, to) => {
	let count = 0
	for (let i = from + 1; i < to; i++) {
		if ((samples[i - 1] < 0) !== (samples[i] < 0)) { count += 1 }
	}
	return count
}

for (const rate of [ 0.5, 0.75, 1.5, 2 ]) {
	T.test(`feed preserves the pitch at rate ${rate}`, async (t) => {
		t.timeout(10e3)
		const { file, feed } = await attachAudio('sine.wav')
		const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
		const samples = await readFeed(reader, { rate, preservesPitch: true })
		t.ok(reader.ended)
		t.ok(Math.abs(samples.length - 44100 / rate) < 44100 * 0.06)
		const crossings = zeroCrossings(samples, 4410, samples.length - 4410)
		const expected = 2 * 440 * (samples.length - 8820) / 44100
		t.ok(Math.abs(crossings - expected) < expected * 0.03)
		t.ok(peak(samples, 4410, samples.length - 4410) > 0.1)
		await sleep(20)
		const position = M.getAudioPosition(feed)
		t.ok(position.ended)
		t.ok(near(position.time, 1, 1e-3))
		reader.close()
		file.close()
	})
}

T.test("feed position follows the stretched audio", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await readFeed(reader, { limit: 4410, rate: 2, preservesPitch: true })
	t.ok(near(M.getAudioPosition(feed).time, 0.2, 0.005))
	await readFeed(reader, { limit: 4410, rate: 2, preservesPitch: true })
	t.ok(near(M.getAudioPosition(feed).time, 0.4, 0.005))
	reader.close()
	file.close()
})

T.test("feed plays out the stretched audio when the pitch is no longer preserved", async (t) => {
	t.timeout(10e3)
	const expected = (await M.decodeAudio(Fs.readFileSync(fixture('sine.wav')))).channels[0]
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await readFeed(reader, { limit: 4096, rate: 2, preservesPitch: true })
	const position = M.getAudioPosition(feed).time
	const samples = await readFeed(reader, { limit: 8192 })
	const end = M.getAudioPosition(feed).time
	t.ok(near(end, position + 8192 / 44100, 0.03))
	t.equal(maxDifference(samples.subarray(4096), expected, Math.round(end * 44100) - 4096), 0)
	reader.close()
	file.close()
})

T.test("feed checks preservesPitch", async (t) => {
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	const channels = [ new Float32Array(128) ]
	t.throwsWith(() => reader.readInto(channels, { preservesPitch: 1 }), (error) => { t.ok(error instanceof TypeError) })
	t.throwsWith(() => reader.wait(128, { preservesPitch: null }), (error) => { t.ok(error instanceof TypeError) })
	reader.close()
	file.close()
})

T.test("feed applies a gain and ramps it when it changes", async (t) => {
	t.timeout(10e3)
	const expected = (await M.decodeAudio(Fs.readFileSync(fixture('sine.wav')))).channels[0]
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	const read = async (gain, rate = 1) => {
		const channels = [ new Float32Array(128), new Float32Array(128) ]
		await reader.wait(128, { rate })
		t.equal(reader.readInto(channels, { rate, gain }), 128)
		return channels[0]
	}

	let samples = await read(0.5)
	for (let i = 0; i < 128; i++) { t.ok(Math.abs(samples[i] - expected[i] * 0.5) < 1e-7) }

	samples = await read(0.25)
	for (let i = 0; i < 128; i++) {
		const gain = 0.5 + (0.25 - 0.5) * (i + 1) / 128
		t.ok(Math.abs(samples[i] - expected[128 + i] * gain) < 1e-6)
	}

	samples = await read(0.25, 2)
	for (let i = 0; i < 128; i++) { t.ok(Math.abs(samples[i] - expected[256 + 2 * i] * 0.25) < 1e-6) }

	samples = await read(1)
	t.ok(Math.abs(samples[127] - expected[639]) < 1e-7)

	const channels = [ new Float32Array(128) ]
	t.throwsWith(() => reader.readInto(channels, { gain: NaN }), (error) => { t.ok(error instanceof RangeError) })
	t.throwsWith(() => reader.readInto(channels, { gain: Infinity }), (error) => { t.ok(error instanceof RangeError) })
	t.throwsWith(() => reader.readInto(channels, { gain: '1' }), (error) => { t.ok(error instanceof TypeError) })
	reader.close()
	file.close()
})

T.test("feed position looks back by lagFrames", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await readFeed(reader, { limit: 4410, block: 4410 })
	t.ok(near(M.getAudioPosition(feed).time, 0.1, 1e-9))
	t.ok(near(M.getAudioPosition(feed, 2205).time, 0.05, 1e-9))
	t.equal(M.getAudioPosition(feed, 1e6).time, 0)
	t.throwsWith(() => M.getAudioPosition(feed, NaN), (error) => { t.ok(error instanceof RangeError) })
	t.throwsWith(() => M.getAudioPosition(feed, -Infinity), (error) => { t.ok(error instanceof RangeError) })
	t.throwsWith(() => M.getAudioPosition(feed, '1'), (error) => { t.ok(error instanceof TypeError) })
	reader.close()
	file.close()
})

T.test("feed position looks ahead by a negative lagFrames", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await readFeed(reader, { limit: 22050, block: 4410 })
	while (!M.getAudioPosition(feed, -1e9).ended) { await sleep(1) }
	t.ok(near(M.getAudioPosition(feed, -2205).time, 0.55, 1e-9))
	t.ok(!M.getAudioPosition(feed, -2205).ended)
	t.ok(near(M.getAudioPosition(feed, -1e9).time, 1, 1e-9))
	t.ok(!M.getAudioPosition(feed).ended)

	file.seek(0.25)
	while (M.getAudioPosition(feed, -441).segment !== 1) { await sleep(1) }
	const ahead = M.getAudioPosition(feed, -441)
	t.equal(ahead.file, file.id)
	t.ok(near(ahead.time, 0.26, 1e-3))
	t.equal(M.getAudioPosition(feed).segment, 0)
	t.ok(near(M.getAudioPosition(feed).time, 0.5, 1e-9))
	reader.close()
	file.close()
})

T.test("feed position names the file", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const other = await M.open(fixture('sine.wav'))
	t.equal(typeof file.id, 'number')
	t.ok(file.id !== other.id)
	t.equal(M.getAudioPosition(feed).file, -1)
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await readFeed(reader, { limit: 1024 })
	t.equal(M.getAudioPosition(feed).file, file.id)
	feed.detach()
	other.tracks[0].attachFeed(feed)
	t.equal(M.getAudioPosition(feed).file, file.id)
	await readFeed(reader, { limit: 1024 })
	t.equal(M.getAudioPosition(feed).file, other.id)
	file.close()
	t.equal(file.id, other.id - 1)
	reader.close()
	other.close()
})

T.test("feed reader on a worker thread", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const worker = new Worker(`
		const { parentPort, workerData } = require('node:worker_threads')
		const M = require(workerData.module)
		const reader = M.createAudioFeedReader(workerData.feed, { sampleRate: 48000 })
		const channels = [ new Float32Array(128) ]
		let length = 0
		const step = async () => {
			for (;;) {
				await reader.wait(128)
				length += reader.readInto(channels)
				if (reader.ended) { break }
			}
			reader.close()
			parentPort.postMessage(length)
		}
		step()
	`, { eval: true, workerData: { feed: feed.buffer, module: `${root}/src/javascript/index.js` } })
	const length = await new Promise((resolve, reject) => {
		worker.once('message', resolve)
		worker.once('error', reject)
	})
	t.equal(length, 48000)
	await worker.terminate()
	file.close()
})

T.test("feed readInto fills arrays of different lengths", async (t) => {
	t.timeout(10e3)
	for (const lengths of [ [ 100, 50 ], [ 50, 100 ], [ 100, 200, 30 ] ]) {
		const { file, feed } = await attachAudio('sine.wav')
		const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
		await reader.wait(1000)
		const channels = lengths.map((length) => new Float32Array(length).fill(9))
		const frames = reader.readInto(channels)
		t.equal(frames, Math.min(...lengths), { lengths })
		t.ok(channels[0].subarray(1, frames).some((x) => x !== 0), { lengths })
		t.ok(channels[0].subarray(frames).every((x) => x === 0), { lengths })
		t.ok(channels.slice(1).every((channel) => channel.every((x) => x === 0)), { lengths })
		reader.close()
		file.close()
	}
})

T.test("a closed feed reader throws", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await reader.wait(1000)
	reader.close()
	t.throwsWith(() => reader.readInto([ new Float32Array(100), new Float32Array(100) ]), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	await t.throwsWithAsync(() => reader.wait(1), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	t.throwsWith(() => reader.on('close', () => {}), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	file.close()
})

T.test("feed allows up to 8 readers at a time", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const readers = Array.from({ length: 8 }, () => M.createAudioFeedReader(feed, { sampleRate: 44100 }))
	t.throwsWith(() => M.createAudioFeedReader(feed, { sampleRate: 44100 }), (error) => { t.equal(error.code, 'ERR_FEED_BUSY') })
	readers.pop().close()
	readers.push(M.createAudioFeedReader(feed, { sampleRate: 44100 }))
	await Promise.all(readers.map((reader) => reader.wait(128)))
	const results = await Promise.all(readers.map((reader) => readFeed(reader)))
	for (const samples of results) { t.equal(samples.length, 44100) }
	for (const reader of readers) { reader.close() }
	file.close()
})

T.test("readers of one feed hear the same sound", async (t) => {
	t.timeout(10e3)
	const expected = await M.decodeAudio(Fs.readFileSync(fixture('sine.wav')), { sampleRate: 44100 })
	const { file, feed } = await attachAudio('sine.wav')
	const first = M.createAudioFeedReader(feed, { sampleRate: 44100, buffer: 0.1 })
	const second = M.createAudioFeedReader(feed, { sampleRate: 48000, buffer: 0.1 })
	await Promise.all([ first.wait(128), second.wait(128) ])
	const [ a, b ] = await Promise.all([ readFeed(first), readFeed(second) ])
	t.equal(a.length, 44100)
	t.ok(near(b.length, 48000, 2), b.length)
	t.ok(maxDifference(a, expected.channels[0]) < 1e-6)
	const tail = b.subarray(24000)
	t.ok(peak(tail) > 0.1)
	first.close()
	second.close()
	file.close()
})

T.test("closing one reader leaves the others alone", async (t) => {
	t.timeout(10e3)
	const expected = await M.decodeAudio(Fs.readFileSync(fixture('sine.wav')), { sampleRate: 44100 })
	const { file, feed } = await attachAudio('sine.wav')
	const first = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	const second = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	const head = await readFeed(first, { limit: 4410 })
	await readFeed(second, { limit: 4410 })
	second.close()
	const rest = await readFeed(first)
	t.equal(head.length + rest.length, 44100)
	t.ok(maxDifference(rest, expected.channels[0], 4410) < 1e-6)
	first.close()
	file.close()
})

T.test("a reader that joins starts at the primary's position", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const first = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await readFeed(first, { limit: 22050 })
	const second = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await second.wait(128)
	const [ a, b ] = await Promise.all([ readFeed(first), readFeed(second) ])
	t.equal(a.length, 22050)
	t.equal(b.length, 22050)
	t.equal(M.getAudioPosition(feed).ended, true)
	first.close()
	second.close()
	file.close()
})

T.test("the primary role passes on when the primary reader closes", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const first = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await readFeed(first, { limit: 4410 })
	const second = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	t.equal(first.primary, true)
	t.equal(second.primary, false)
	await readFeed(second, { limit: 4410 })
	first.close()
	t.equal(first.primary, false)
	for (let i = 0; i < 100 && !second.primary; i++) { await sleep(10) }
	t.equal(second.primary, true)
	const before = M.getAudioPosition(feed).time
	await readFeed(second, { limit: 4410 })
	t.ok(M.getAudioPosition(feed).time > before)
	second.close()
	file.close()
})

T.test("a reader opened with primary takes the role", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const first = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await readFeed(first, { limit: 4410 })
	const second = M.createAudioFeedReader(feed, { sampleRate: 44100, primary: true })
	t.throws(() => M.createAudioFeedReader(feed, { sampleRate: 44100, primary: 1 }))
	await Promise.all([ readFeed(first, { limit: 4410 }), readFeed(second, { limit: 4410 }) ])
	for (let i = 0; i < 100 && !second.primary; i++) { await sleep(10) }
	t.equal(second.primary, true)
	t.equal(first.primary, false)
	first.close()
	second.close()
	file.close()
})

T.test("a reader that stops reading is overrun and loses the primary role", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const stalled = M.createAudioFeedReader(feed, { sampleRate: 44100, buffer: 0.1, primary: true })
	await readFeed(stalled, { limit: 4410 })
	const playing = M.createAudioFeedReader(feed, { sampleRate: 44100, buffer: 0.1 })
	await playing.wait(128)
	t.equal(stalled.primary, true)
	const samples = await readFeed(playing)
	t.ok(playing.ended)
	t.ok(samples.length > 30000)
	t.equal(playing.primary, true)
	t.equal(stalled.primary, false)
	t.ok(near(M.getAudioPosition(feed).time, 1, 1e-2))
	const rest = await readFeed(stalled)
	t.ok(stalled.ended)
	t.ok(4410 + rest.length < 44100 / 2)
	stalled.close()
	playing.close()
	file.close()
})

T.test("feed reopens at a new segment when the rate changes", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await readFeed(reader, { limit: 22050 })
	reader.close()
	const second = M.createAudioFeedReader(feed, { sampleRate: 48000 })
	const first = await readFeed(second, { limit: 128 })
	t.equal(first.length, 128)
	const position = M.getAudioPosition(feed)
	t.equal(position.segment, 1)
	t.ok(near(position.time, 0.5, 5e-3))
	const rest = await readFeed(second)
	t.equal(rest.length + 128, 24000)
	second.close()
	file.close()
})

T.test("feed reopens at a new segment at the same rate", async (t) => {
	t.timeout(10e3)
	const expected = await M.decodeAudio(fixture('sine.wav'))
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	const head = await readFeed(reader, { limit: 22050 })
	reader.close()
	const second = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	const tail = await readFeed(second)
	t.equal(M.getAudioPosition(feed).segment, 1)
	t.equal(head.length + tail.length, 44100)
	t.ok(maxDifference(head, expected.channels[0]) < 1e-6)
	t.ok(maxDifference(tail, expected.channels[0], head.length) < 1e-6)
	second.close()
	file.close()
})

T.test("feed keeps working after a reader dies with its worker", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const worker = new Worker(`
		const { parentPort, workerData } = require('node:worker_threads')
		const M = require(workerData.module)
		const reader = M.createAudioFeedReader(workerData.feed, { sampleRate: 44100 })
		const channels = [ new Float32Array(128) ]
		const step = async () => {
			let length = 0
			while (length < 4410) {
				await reader.wait(128)
				length += reader.readInto(channels)
			}
			parentPort.postMessage(length)
			setInterval(() => {}, 1000)
		}
		step()
	`, { eval: true, workerData: { feed: feed.buffer, module: `${root}/src/javascript/index.js` } })
	const consumed = await new Promise((resolve, reject) => {
		worker.once('message', resolve)
		worker.once('error', reject)
	})
	await worker.terminate()
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	const samples = await readFeed(reader)
	t.equal(samples.length + consumed, 44100)
	reader.close()
	file.close()
})

T.test("each attach starts a new generation of the feed", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	t.equal(M.getAudioPosition(feed).generation, -1)
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	file.seek(0.5)
	await readFeed(reader, { limit: 1024 })
	const first = M.getAudioPosition(feed)
	t.equal(first.generation, 1)
	t.equal(first.segment, 1)
	file.close()

	const second = await M.open(fixture('sine.wav'))
	t.equal(second.tracks[0].attachFeed(feed), 2)
	const stale = M.getAudioPosition(feed)
	t.equal(stale.generation, 1)
	t.equal(stale.segment, 1)
	await readFeed(reader, { limit: 1024 })
	const fresh = M.getAudioPosition(feed)
	t.equal(fresh.generation, 2)
	t.equal(fresh.segment, 0)
	t.ok(fresh.time < first.time)
	feed.detach()
	t.equal(second.tracks[0].attachFeed(feed), 3)
	reader.close()
	second.close()
})

T.test("compareAudioPositions orders positions by generation, segment and time", (t) => {
	const position = (generation, segment, time) => ({ file: 1, generation, segment, time, ended: false })
	const none = position(-1, -1, 0)
	const ordered = [ none, position(1, 0, 0.5), position(1, 1, 0.1), position(1, 1, 0.2), position(2, 0, 0) ]
	for (let i = 0; i < ordered.length; i++) {
		for (let j = 0; j < ordered.length; j++) {
			t.equal({ i, j, order: M.compareAudioPositions(ordered[i], ordered[j]) }, { i, j, order: Math.sign(i - j) })
		}
	}
	t.equal(M.compareAudioPositions(position(1, 1, 0.2), { ...position(1, 1, 0.2), file: 2, ended: true }), 0)
})

T.test("feed writes silence for files without audio", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('vp9.webm'))
	const feed = M.createAudioFeed()
	file.attachSilentFeed(feed)
	const reader = M.createAudioFeedReader(feed, { sampleRate: 48000 })
	const samples = await readFeed(reader)
	t.equal(reader.channels, 1)
	t.equal(samples.length, Math.round(file.duration * 48000))
	t.equal(peak(samples), 0)
	await sleep(20)
	t.ok(M.getAudioPosition(feed).ended)
	reader.close()
	file.close()
})

T.test("feed pads short audio to the video duration", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('short-audio.webm')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 48000 })
	const samples = await readFeed(reader)
	t.ok(near(samples.length / 48000, file.duration, 0.01))
	t.ok(peak(samples, 0, 40000) > 0.1)
	t.equal(peak(samples, 49000), 0)
	reader.close()
	file.close()
})

for (const before of [ 24000, 48000 ]) {
	T.test(`feed keeps padding when video is enabled after ${before} frames`, async (t) => {
		t.timeout(10e3)
		const { file, feed } = await attachAudio('short-audio.webm')
		const reader = M.createAudioFeedReader(feed, { sampleRate: 48000 })
		const head = await readFeed(reader, { limit: before })
		await sleep(50)
		t.equal(reader.ended, false)
		const video = file.tracks.find((track) => track.type === 'video').createReader({ format: 'gray' })
		video.release(await video.read())
		const frames = (async () => {
			for (;;) {
				const frame = await video.read()
				if (!frame) { return }
				video.release(frame)
			}
		})()
		const tail = await readFeed(reader)
		await frames
		t.ok(near((head.length + tail.length) / 48000, file.duration, 0.01))
		if (before < 48000) { t.ok(peak(tail, 0, 1000) > 0.1) }
		t.equal(peak(tail, tail.length - 38400), 0)
		reader.close()
		file.close()
	})
}

T.test("feed fills a late audio start with silence", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('late-audio.mkv')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 48000 })
	const samples = await readFeed(reader)
	t.equal(samples.length, 48000)
	t.equal(peak(samples, 0, 12000), 0)
	t.ok(peak(samples, 12000, 13000) > 0.1)
	reader.close()
	file.close()
})

const readChannels = async (reader, count, block = 128) => {
	const planes = Array.from({ length: count }, () => new Float32Array(block))
	const chunks = []
	const counts = []
	for (;;) {
		await reader.wait(block)
		const read = reader.readInto(planes)
		if (read > 0) { chunks.push(planes.map((plane) => plane.slice(0, read))) }
		counts.push({ read, channels: reader.channels })
		if (reader.ended) { break }
		if (read === 0) { await sleep(1) }
	}
	const length = chunks.reduce((sum, chunk) => sum + chunk[0].length, 0)
	const channels = Array.from({ length: count }, () => new Float32Array(length))
	let offset = 0
	for (const chunk of chunks) {
		for (let c = 0; c < count; c++) { channels[c].set(chunk[c], offset) }
		offset += chunk[0].length
	}
	return { channels, counts }
}

T.test("feed mixes tracks with more than maxChannels down", async (t) => {
	t.timeout(10e3)
	const bytes = multichannelWav(48000, 1, 10)
	const expected = await M.decodeAudio(bytes)
	for (const [ maxChannels, count ] of [ [ undefined, 8 ], [ 2, 2 ], [ 12, 10 ] ]) {
		const file = await M.open(bytes)
		const feed = M.createAudioFeed()
		file.tracks[0].attachFeed(feed)
		const reader = M.createAudioFeedReader(feed, { sampleRate: 48000, maxChannels })
		const { channels } = await readChannels(reader, 12)
		t.equal(reader.channels, count)
		t.equal(channels[0].length, 48000)
		t.ok(channels[count - 1].some((x) => x !== 0))
		t.ok(channels[count].every((x) => x === 0))
		if (count === 10) {
			let difference = 0
			for (let c = 0; c < 10; c++) { difference = Math.max(difference, maxDifference(channels[c], expected.channels[c])) }
			t.equal(difference, 0)
		}
		reader.close()
		file.close()
	}
})

T.test("feed mixes every track to a fixed channel count", async (t) => {
	t.timeout(10e3)
	const mono = (await M.decodeAudio(Fs.readFileSync(fixture('sine.wav')))).channels[0]
	{
		const { file, feed } = await attachAudio('sine.wav')
		const reader = M.createAudioFeedReader(feed, { sampleRate: 44100, channels: 2 })
		const { channels } = await readChannels(reader, 2)
		t.equal(reader.channels, 2)
		t.equal(channels[0].length, mono.length)
		t.equal(maxDifference(channels[0], channels[1]), 0)
		t.ok(maxDifference(channels[0], mono.map((x) => x * Math.SQRT1_2)) < 1e-6)
		reader.close()
		file.close()
	}
	{
		const { file, feed } = await attachAudio('stereo-f32.wav')
		const reader = M.createAudioFeedReader(feed, { sampleRate: 48000, channels: 1 })
		const { channels } = await readChannels(reader, 2)
		t.equal(reader.channels, 1)
		t.ok(peak(channels[0]) > 0.1)
		t.equal(peak(channels[1]), 0)
		reader.close()
		file.close()
	}
	{
		const { file, feed } = await attachAudio('channel-change.mp3')
		const reader = M.createAudioFeedReader(feed, { sampleRate: 44100, channels: 2 })
		const { counts } = await readChannels(reader, 2, 100)
		t.equal(counts.slice(0, -1).filter(({ read }) => read > 0 && read < 100).length, 0)
		t.ok(counts.every(({ read, channels }) => read === 0 || channels === 2))
		reader.close()
		file.close()
	}
	{
		const file = await M.open(fixture('vp9.webm'))
		const feed = M.createAudioFeed()
		file.attachSilentFeed(feed)
		const reader = M.createAudioFeedReader(feed, { sampleRate: 48000, channels: 2 })
		const { channels } = await readChannels(reader, 2)
		t.equal(reader.channels, 2)
		t.equal(channels[0].length, Math.round(file.duration * 48000))
		reader.close()
		file.close()
	}
})

T.test("feed sizes its ring from buffer", async (t) => {
	t.timeout(10e3)
	const expected = (await M.decodeAudio(Fs.readFileSync(fixture('sine.wav')))).channels[0]
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100, buffer: 0.01 })
	const samples = await readFeed(reader, { block: 4096 })
	t.equal(samples.length, expected.length)
	t.equal(maxDifference(samples, expected), 0)
	reader.close()
	file.close()
})

T.test("feed rejects bad arguments", (t) => {
	t.throws(() => M.createAudioFeedReader(new SharedArrayBuffer(16), { sampleRate: 48000 }))
	t.throws(() => M.createAudioFeedReader(M.createAudioFeed(), { sampleRate: 100 }))
	t.throws(() => M.createAudioFeedReader(M.createAudioFeed(), {}))
	t.throws(() => M.createAudioFeedReader(M.createAudioFeed(), { sampleRate: 48000, channels: 2, maxChannels: 2 }))
	for (const channels of [ 0, 1.5, 513, '2' ]) {
		t.throws(() => M.createAudioFeedReader(M.createAudioFeed(), { sampleRate: 48000, channels }))
		t.throws(() => M.createAudioFeedReader(M.createAudioFeed(), { sampleRate: 48000, maxChannels: channels }))
	}
	for (const buffer of [ 0, -1, NaN, Infinity, '1', 1e6 ]) {
		t.throws(() => M.createAudioFeedReader(M.createAudioFeed(), { sampleRate: 48000, buffer }))
	}
	t.throws(() => M.getAudioPosition(new ArrayBuffer(16)))
	const feed = M.createAudioFeed()
	const create = (options) => M.createAudioFeedReader(feed, { sampleRate: 48000, ...options })
	for (const [ options, type, message ] of [
		[ { sampleRate: 1e6 }, RangeError, "sampleRate must be an integer between 3000 and 768000" ],
		[ { channels: 513 }, RangeError, "channels must be an integer between 1 and 512" ],
		[ { maxChannels: 0 }, RangeError, "maxChannels must be an integer between 1 and 512" ],
		[ { maxChannels: null }, TypeError, "maxChannels must be an integer between 1 and 512" ],
		[ { sampleRate: null }, TypeError, "sampleRate must be an integer between 3000 and 768000" ],
		[ { buffer: '1' }, TypeError, "buffer must be a positive number" ],
		[ { buffer: 0 }, RangeError, "buffer must be a positive number" ],
		[ { channels: 512, buffer: 20 }, RangeError, "buffer is too large" ],
	]) {
		t.throwsWith(() => create(options), (error) => { t.equal({ options, name: error.name, message: error.message }, { options, name: type.name, message }) })
	}
	const reader = create({ channels: 2 })
	for (const channels of [ new Float32Array(4), [ new Float32Array(4), [] ], [], 'x' ]) {
		t.throwsWith(() => reader.readInto(channels), (error) => { t.equal({ name: error.name, message: error.message }, { name: 'TypeError', message: "channels must be an array of Float32Arrays" }) })
	}
	for (const [ frames, type ] of [ [ -1, RangeError ], [ NaN, RangeError ], [ '1', TypeError ] ]) {
		t.throwsWith(() => reader.wait(frames), (error) => { t.equal({ frames, name: error.name, message: error.message }, { frames, name: type.name, message: "frames must be a non-negative number" }) })
	}
	t.throwsWith(() => reader.wait(128, { signal: {} }), (error) => { t.ok(error instanceof TypeError) })
	t.throwsWith(() => reader.wait(0, { signal: null }), (error) => { t.equal({ name: error.name, message: error.message }, { name: 'TypeError', message: "signal must be an AbortSignal" }) })
	t.throwsWith(() => reader.wait(null), (error) => { t.ok(error instanceof TypeError) })
	reader.wait(0)
	reader.close()
	feed.destroy()
})

T.test("feed reader wait can be aborted", async (t) => {
	t.timeout(10e3)
	const reason = new Error("stop")
	const bytes = Fs.readFileSync(fixture('short-audio.webm'))
	const half = bytes.length >> 1
	const source = M.createByteSource({ size: bytes.length })
	source.push(0, bytes.subarray(0, half))
	const file = await M.open(source)
	const feed = M.createAudioFeed()
	const reader = M.createAudioFeedReader(feed, { sampleRate: 48000, channels: 1, buffer: 3 })
	file.tracks.find((x) => x.type === 'audio').attachFeed(feed)
	await t.throwsWithAsync(() => reader.wait(128, { signal: AbortSignal.abort(reason) }), (error) => { t.equal(error, reason) })
	const controller = new AbortController()
	const waiting = reader.wait(96000, { signal: controller.signal })
	await sleep(50)
	controller.abort(reason)
	await t.throwsWithAsync(() => waiting, (error) => { t.equal(error, reason) })
	source.push(half, bytes.subarray(half))
	source.end()
	await reader.wait(96000, { signal: new AbortController().signal })
	t.ok(reader.readInto([ new Float32Array(96000) ]) > 0)
	reader.close()
	file.close()
})

T.test("feed reports the new segment after a seek to the end", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await readFeed(reader, { limit: 4410 })
	const segment = file.seek(file.duration)
	let position
	for (let i = 0; i < 1000; i++) {
		await readFeed(reader, { limit: 128 })
		position = M.getAudioPosition(feed)
		if (position.segment === segment) { break }
		await sleep(1)
	}
	t.equal(position.segment, segment)
	t.ok(position.ended)
	t.ok(near(position.time, file.duration, 1e-3), position)
	reader.close()
	file.close()
})

T.test("a seek behind a pending forward seek plays the sound at its target", async (t) => {
	t.timeout(20e3)
	const bytes = multichannelWav(8000, 600, 1)
	for (const delay of [ 0, 1, 2, 5, 10 ]) {
		const file = await M.open(bytes)
		const feed = M.createAudioFeed()
		file.tracks[0].attachFeed(feed)
		const reader = M.createAudioFeedReader(feed, { sampleRate: 8000, buffer: 0.006 })
		await readFeed(reader, { limit: 128 })
		file.seek(590)
		await sleep(delay)
		const segment = file.seek(5)
		let samples
		for (;;) {
			samples = await readFeed(reader, { limit: 128 })
			if (M.getAudioPosition(feed).segment === segment) { break }
		}
		const start = Math.round(M.getAudioPosition(feed).time * 8000) - samples.length
		let worst = 0
		for (let i = 0; i < samples.length; i++) { worst = Math.max(worst, Math.abs(samples[i] - Math.round(1000 * Math.sin((start + i) / 10)) / 32768)) }
		t.ok(worst < 1e-4, { delay, start, worst })
		reader.close()
		file.close()
	}
})

T.test("two feeds play two audio tracks of one file", async (t) => {
	t.timeout(10e3)
	const expected = (await M.decodeAudio(Fs.readFileSync(fixture('sine.wav')))).channels[0]
	const { file, tracks } = await openTwoTracks()
	const feeds = tracks.map((track) => {
		const feed = M.createAudioFeed()
		track.attachFeed(feed)
		return feed
	})
	const readers = feeds.map((feed) => M.createAudioFeedReader(feed, { sampleRate: 44100 }))
	const [ first, second ] = await Promise.all(readers.map((reader) => readFeed(reader)))
	t.equal(first.length, 44100)
	t.equal(second.length, 44100)
	t.ok(maxDifference(first, expected) < 1e-3)
	t.ok(maxDifference(second, expected.map((x) => -x)) < 1e-3)
	await sleep(20)
	for (const feed of feeds) {
		const position = M.getAudioPosition(feed)
		t.ok(position.ended)
		t.equal(position.segment, 0)
	}
	for (const reader of readers) { reader.close() }
	file.close()
})

T.test("two feeds follow a seek and a loop together", async (t) => {
	t.timeout(10e3)
	const { file, tracks } = await openTwoTracks()
	const feeds = tracks.map((track) => {
		const feed = M.createAudioFeed()
		track.attachFeed(feed)
		return feed
	})
	const readers = feeds.map((feed) => M.createAudioFeedReader(feed, { sampleRate: 44100 }))
	await Promise.all(readers.map((reader) => readFeed(reader, { limit: 4410 })))
	const segment = file.seek(0.5)
	file.setLoop(true)
	await sleep(50)
	const parts = await Promise.all(readers.map((reader) => readFeed(reader, { limit: 44100 })))
	for (const part of parts) { t.equal(part.length, 44100) }
	await sleep(20)
	for (const feed of feeds) {
		const position = M.getAudioPosition(feed)
		t.equal(position.segment, segment + 1)
		t.ok(near(position.time, 0.5, 0.01), position)
	}
	file.setLoop(false)
	const rest = await Promise.all(readers.map((reader) => readFeed(reader)))
	for (const part of rest) { t.ok(part.length <= 22050) }
	for (const reader of readers) { t.ok(reader.ended) }
	for (const reader of readers) { reader.close() }
	file.close()
})

T.test("a feed without a track can share a file with a track feed", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const silent = M.createAudioFeed()
	file.attachSilentFeed(silent)
	const readers = [ feed, silent ].map((x) => M.createAudioFeedReader(x, { sampleRate: 44100 }))
	const [ sound, silence ] = await Promise.all(readers.map((reader) => readFeed(reader)))
	t.equal(sound.length, 44100)
	t.equal(silence.length, 44100)
	t.ok(peak(sound) > 0.1)
	t.equal(peak(silence), 0)
	for (const reader of readers) { reader.close() }
	file.close()
})

T.test("a feed without a track attached mid-play starts at the current time", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('vp9.webm'))
	const video = file.tracks.find((track) => track.type === 'video').createReader({ format: 'gray' })
	for (;;) {
		const frame = await video.read()
		const { timestamp } = frame
		video.release(frame)
		if (timestamp >= 0.5) { break }
	}
	const feed = M.createAudioFeed()
	file.attachSilentFeed(feed)
	const reader = M.createAudioFeedReader(feed, { sampleRate: 48000 })
	await reader.wait(128)
	const frames = (async () => {
		for (;;) {
			const frame = await video.read()
			if (!frame) { return }
			video.release(frame)
		}
	})()
	const samples = await readFeed(reader)
	await frames
	t.ok(samples.length < 1.6 * 48000 && samples.length > 1.2 * 48000, samples.length)
	reader.close()
	video.close()
	file.close()
})

T.test("a track feed attached after a feed without a track starts at the current time", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('sine.wav'))
	const silent = M.createAudioFeed()
	file.attachSilentFeed(silent)
	const silence = M.createAudioFeedReader(silent, { sampleRate: 44100 })
	await readFeed(silence, { limit: 22050 })
	const feed = M.createAudioFeed()
	file.tracks.find((track) => track.type === 'audio').attachFeed(feed)
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await reader.wait(128)
	const [ sound ] = await Promise.all([ readFeed(reader), readFeed(silence) ])
	t.ok(sound.length > 0.4 * 44100 && sound.length < 0.6 * 44100, sound.length)
	reader.close()
	silence.close()
	file.close()
})

T.test("a feed detached right after a seek resumes at the seek target", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('sine.wav'))
	const track = file.tracks.find((x) => x.type === 'audio')
	const first = M.createAudioFeed()
	track.attachFeed(first)
	const firstReader = M.createAudioFeedReader(first, { sampleRate: 44100 })
	await readFeed(firstReader, { limit: 33075 })
	file.seek(0.1)
	first.detach()
	firstReader.close()
	const second = M.createAudioFeed()
	track.attachFeed(second)
	const reader = M.createAudioFeedReader(second, { sampleRate: 44100 })
	const samples = await readFeed(reader)
	t.ok(samples.length > 0.85 * 44100 && samples.length < 0.95 * 44100, samples.length)
	reader.close()
	file.close()
})

T.test("a video track enabled right after a seek starts at the seek target", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('late-audio.mkv'))
	const feed = M.createAudioFeed()
	file.tracks.find((x) => x.type === 'audio').attachFeed(feed)
	const reader = M.createAudioFeedReader(feed, { sampleRate: 48000 })
	await readFeed(reader, { limit: 36000 })
	file.seek(0.1)
	while (reader._seeking) { await sleep(1) }
	const video = file.tracks.find((x) => x.type === 'video').createReader({ format: 'gray' })
	const frame = await video.read()
	t.ok(near(frame.timestamp, 0.1, 0.05), frame.timestamp)
	video.release(frame)
	video.close()
	reader.close()
	file.close()
})

T.test("feed reader reports the failure of its track", async (t) => {
	t.timeout(10e3)
	const file = await M.open(brokenOpus())
	const errors = []
	file.on('decodeError', ({ error }) => { errors.push(error) })
	const feed = M.createAudioFeed()
	file.tracks.find((x) => x.type === 'audio').attachFeed(feed)
	const reader = M.createAudioFeedReader(feed, { sampleRate: 48000 })
	await reader.wait(128)
	t.ok(reader.ended)
	const { error } = reader
	t.ok(error instanceof Error)
	t.equal(error.fatal, true)
	t.ok(Number.isInteger(error.errno) && error.errno < 0, error.errno)
	t.equal(error.code, 'ERR_DECODE')
	t.equal(reader.error, error)
	await sleep(10)
	t.equal(errors.length, 1)
	t.equal(error.message, errors[0].message)
	t.notEqual(error, errors[0])
	feed.detach()
	const other = await M.open(fixture('sine.wav'))
	other.tracks[0].attachFeed(feed)
	t.equal(reader.error, null)
	t.equal((await readFeed(reader)).length, 48000)
	t.equal(reader.error, null)
	reader.close()
	other.close()
	file.close()
})

T.test("feed reader on a worker thread sees a failing source", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('short-audio.webm'))
	const source = M.createByteSource({ size: bytes.length })
	source.push(0, bytes.subarray(0, bytes.length >> 1))
	const file = await M.open(source)
	file.on('decodeError', () => {})
	const feed = M.createAudioFeed()
	file.tracks.find((x) => x.type === 'audio').attachFeed(feed)
	source.fail("network down")
	const worker = new Worker(`
		const { parentPort, workerData } = require('node:worker_threads')
		const M = require(workerData.module)
		const reader = M.createAudioFeedReader(workerData.feed, { sampleRate: 48000 })
		const channels = [ new Float32Array(128) ]
		const step = async () => {
			let length = 0
			for (;;) {
				await reader.wait(128)
				length += reader.readInto(channels)
				if (reader.ended) { break }
			}
			const { message, errno, fatal } = reader.error
			reader.close()
			parentPort.postMessage({ length, message, errno, fatal })
		}
		step()
	`, { eval: true, workerData: { feed: feed.buffer, module: `${root}/src/javascript/index.js` } })
	const result = await new Promise((resolve, reject) => {
		worker.once('message', resolve)
		worker.once('error', reject)
	})
	t.ok(result.length > 0)
	t.equal(result.message, "network down")
	t.equal(result.fatal, true)
	t.ok(result.errno < 0)
	await worker.terminate()
	file.close()
})

T.test("feed does not end while a loop is pending", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	t.equal((await readFeed(reader)).length, 44100)
	t.ok(reader.ended)
	file.setLoop(true)
	t.ok(!reader.ended)
	const channels = [ new Float32Array(128) ]
	await reader.wait(128)
	t.equal(reader.readInto(channels), 128)
	t.ok(!reader.ended)
	file.setLoop(false)
	reader.close()
	file.close()
})

T.test("a track attached past its end does not fail", async (t) => {
	t.timeout(20e3)
	for (let i = 0; i < 15; i++) {
		const file = await M.open(fixture('late-video.webm'))
		const errors = []
		file.on('decodeError', ({ error }) => { errors.push(error) })
		const silent = M.createAudioFeed()
		const silentReader = M.createAudioFeedReader(silent, { sampleRate: 48000 })
		file.attachSilentFeed(silent)
		file.seek(2.4)
		const feed = M.createAudioFeed()
		const reader = M.createAudioFeedReader(feed, { sampleRate: 48000 })
		file.tracks.find((x) => x.type === 'audio').attachFeed(feed)
		const channels = [ new Float32Array(480) ]
		for (let k = 0; k < 20; k++) {
			silentReader.readInto(channels)
			await sleep(5)
		}
		await reader.wait()
		sessionOf(file).poll()
		t.equal(errors, [])
		reader.close()
		silentReader.close()
		file.close()
		feed.destroy()
		silent.destroy()
	}
})
