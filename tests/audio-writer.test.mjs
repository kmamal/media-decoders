import T from '@kmamal/testing'
import M from '../src/javascript/index.js'
import { fixture } from './helpers/common.mjs'

const sine = (rate, frequency, start, length) => {
	const result = new Float32Array(length)
	for (let i = 0; i < length; i++) {
		result[i] = Math.sin(2 * Math.PI * frequency * (start + i) / rate)
	}
	return result
}

const run = (writer, reader, { writeRate, readRate, blocks, channels = 1 }) => {
	const writeBlock = writeRate / 100
	const readBlock = readRate / 100
	const out = []
	const read = Array.from({ length: Math.max(channels, 1) }, () => new Float32Array(readBlock))
	let counts = 0
	for (let i = 0; i < blocks; i++) {
		writer.write(Array.from({ length: channels }, (_, c) => sine(writeRate, 440 * (c + 1), i * writeBlock, writeBlock)))
		counts += reader.readInto(read)
		out.push(read.map((array) => array.slice()))
	}
	return { out, counts }
}

const frequencyOf = (samples, rate) => {
	let crossings = 0
	for (let i = 1; i < samples.length; i++) {
		if (samples[i - 1] < 0 && samples[i] >= 0) { crossings++ }
	}
	return crossings * rate / samples.length
}

const concat = (arrays) => {
	const result = new Float32Array(arrays.reduce((sum, array) => sum + array.length, 0))
	let offset = 0
	for (const array of arrays) {
		result.set(array, offset)
		offset += array.length
	}
	return result
}

T.test("writer feeds a reader at another rate", (t) => {
	const feed = M.createAudioFeed()
	const reader = M.createAudioFeedReader(feed, { sampleRate: 48000 })
	const writer = M.createAudioFeedWriter(feed, { sampleRate: 44100 })
	t.equal(writer.sampleRate, 44100)
	const { out, counts } = run(writer, reader, { writeRate: 44100, readRate: 48000, blocks: 200 })
	t.equal(counts, 200 * 480)
	t.equal(reader.channels, 1)
	const tail = concat(out.slice(100).map(([ array ]) => array))
	t.ok(Math.abs(frequencyOf(tail, 48000) - 440) < 2)
	let peak = 0
	for (const x of tail) { peak = Math.max(peak, Math.abs(x)) }
	t.ok(peak > 0.95 && peak < 1.05)
	writer.end()
	reader.close()
})

T.test("writer keeps the channels", (t) => {
	const feed = M.createAudioFeed()
	const reader = M.createAudioFeedReader(feed, { sampleRate: 48000 })
	const writer = M.createAudioFeedWriter(feed, { sampleRate: 48000 })
	const { out } = run(writer, reader, { writeRate: 48000, readRate: 48000, blocks: 100, channels: 2 })
	t.equal(reader.channels, 2)
	const left = concat(out.slice(50).map(([ array ]) => array))
	const right = concat(out.slice(50).map(([ , array ]) => array))
	t.ok(Math.abs(frequencyOf(left, 48000) - 440) < 2)
	t.ok(Math.abs(frequencyOf(right, 48000) - 880) < 2)
	writer.end()
	reader.close()
})

T.test("writer serves a reader that opens later", (t) => {
	const feed = M.createAudioFeed()
	const writer = M.createAudioFeedWriter(feed, { sampleRate: 48000 })
	writer.write([ sine(48000, 440, 0, 480) ])
	const reader = M.createAudioFeedReader(feed, { sampleRate: 22050 })
	const { counts } = run(writer, reader, { writeRate: 48000, readRate: 22050, blocks: 100 })
	t.ok(counts >= 99 * 220)
	writer.end()
	reader.close()
})

T.test("writer catches up after the reader stalls", (t) => {
	const feed = M.createAudioFeed()
	const reader = M.createAudioFeedReader(feed, { sampleRate: 48000 })
	const writer = M.createAudioFeedWriter(feed, { sampleRate: 48000 })
	run(writer, reader, { writeRate: 48000, readRate: 48000, blocks: 20 })
	for (let i = 0; i < 300; i++) { writer.write([ sine(48000, 440, 0, 480) ]) }
	const { counts } = run(writer, reader, { writeRate: 48000, readRate: 48000, blocks: 20 })
	t.equal(counts, 20 * 480)
	const position = M.getAudioPosition(feed)
	t.ok(!position.ended)
	writer.end()
	reader.close()
})

T.test("writer starts correcting drift without stalling", (t) => {
	for (const readRate of [ 44100, 48000 ]) {
		const feed = M.createAudioFeed()
		const reader = M.createAudioFeedReader(feed, { sampleRate: readRate })
		const writer = M.createAudioFeedWriter(feed, { sampleRate: 48000 })
		writer.write([ sine(48000, 440, 0, 4800) ])
		const start = performance.now()
		writer.write([ sine(48000, 440, 4800, 480) ])
		const elapsed = performance.now() - start
		t.ok(elapsed < 100, `write took ${elapsed} ms at ${readRate}`)
		writer.end()
		reader.close()
	}
})

T.test("reader ends after the writer ends", async (t) => {
	const feed = M.createAudioFeed()
	const reader = M.createAudioFeedReader(feed, { sampleRate: 48000 })
	const writer = M.createAudioFeedWriter(feed, { sampleRate: 48000 })
	run(writer, reader, { writeRate: 48000, readRate: 48000, blocks: 10 })
	t.ok(!writer.ended)
	writer.end()
	t.ok(writer.ended)
	writer.end()
	t.throws(() => writer.write([ new Float32Array(10) ]), { code: 'ERR_WRITER_ENDED' })
	await reader.wait(1e6)
	const block = [ new Float32Array(48000) ]
	reader.readInto(block)
	t.ok(reader.ended)
	t.ok(M.getAudioPosition(feed).ended)
	reader.close()
})

T.test("writer refuses an attached feed", (t) => {
	const feed = M.createAudioFeed()
	const writer = M.createAudioFeedWriter(feed, { sampleRate: 48000 })
	t.throws(() => M.createAudioFeedWriter(feed, { sampleRate: 48000 }), { code: 'ERR_ALREADY_ATTACHED' })
	writer.end()
	const again = M.createAudioFeedWriter(feed, { sampleRate: 44100 })
	again.end()
})

T.test("writer and file exclude each other", async (t) => {
	const file = await M.open(fixture('sine.wav'))
	const track = file.tracks.find(({ type }) => type === 'audio')
	const feed = M.createAudioFeed()
	const writer = M.createAudioFeedWriter(feed, { sampleRate: 48000 })
	t.throws(() => track.attachFeed(feed), { code: 'ERR_ALREADY_ATTACHED' })
	writer.end()
	track.attachFeed(feed)
	t.throws(() => M.createAudioFeedWriter(feed, { sampleRate: 48000 }), { code: 'ERR_ALREADY_ATTACHED' })
	file.close()
})

T.test("writer validates its arguments", (t) => {
	const feed = M.createAudioFeed()
	t.throws(() => M.createAudioFeedWriter(feed, {}), RangeError)
	t.throws(() => M.createAudioFeedWriter(feed, { sampleRate: 48000, latency: 0 }))
	t.throws(() => M.createAudioFeedWriter(M.createVideoFeed(), { sampleRate: 48000 }))
	const writer = M.createAudioFeedWriter(feed, { sampleRate: 48000 })
	t.throws(() => writer.write([]))
	t.throws(() => writer.write([ new Float64Array(4) ]))
	writer.end()
})
