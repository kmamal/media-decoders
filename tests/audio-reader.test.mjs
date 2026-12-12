import T from '@kmamal/testing'
import Fs from 'node:fs'
import M from '../src/javascript/index.js'
import { fixture, sleep, readAll, near, multichannelWav, wav, brokenOpus } from './helpers/common.mjs'

const audioReader = async (name, options) => {
	const file = await M.open(fixture(name))
	const track = file.tracks.find((x) => x.type === 'audio')
	const reader = track.createReader(options)
	return { file, reader }
}

T.test("audio reader matches decodeAudio", async (t) => {
	t.timeout(10e3)
	const expected = await M.decodeAudio(Fs.readFileSync(fixture('stereo-f32.wav')), { sampleRate: 48000 })
	const { file, reader } = await audioReader('stereo-f32.wav', { sampleRate: 48000 })
	t.equal(reader.sampleRate, 48000)
	t.equal(reader.channels, 2)
	let length = 0
	let difference = 0
	for (;;) {
		const block = await reader.readChannels(14400)
		if (!block) { break }
		t.equal(block.channels.length, 2)
		t.equal(block.segment, 0)
		t.ok(Math.abs(block.timestamp - length / 48000) < 1e-9)
		for (let c = 0; c < 2; c++) {
			t.equal(block.channels[c].length, block.frames)
			for (let i = 0; i < block.frames; i++) {
				difference = Math.max(difference, Math.abs(block.channels[c][i] - expected.channels[c][length + i]))
			}
		}
		length += block.frames
	}
	t.equal(length, expected.channels[0].length)
	t.equal(difference, 0)
	t.ok(reader.ended)
	t.equal(await reader.readChannels(48000), null)
	file.close()
})

T.test("audio reader blocks", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await audioReader('sine.wav')
	t.equal(reader.sampleRate, 44100)
	const first = await reader.readChannels(44100)
	t.equal(first.frames, 44100)
	t.equal(first.channels[0].length, 44100)
	t.equal(await reader.readChannels(44100), null)
	file.close()

	const second = await audioReader('sine.wav')
	const block = await second.reader.readChannels(33075)
	t.equal(block.frames, Math.round(0.75 * 44100))
	const rest = await second.reader.readChannels(33075)
	t.equal(rest.frames, 44100 - block.frames)
	t.equal(rest.channels[0].length, rest.frames)
	second.file.close()
})

T.test("audio reader fills the arrays it is given", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await audioReader('stereo-f32.wav')
	const channels = [ new Float32Array(30000), new Float32Array(30000), new Float32Array(30000).fill(1) ]
	const block = await reader.readChannelsInto(channels)
	t.equal(block.channels, channels)
	t.equal(block.frames, 30000)
	t.ok(channels[0].some((x) => x !== 0))
	t.ok(channels[2].every((x) => x === 0))
	const rest = await reader.readChannelsInto(channels)
	t.equal(rest.frames, 44100 - 30000)
	t.ok(channels[0].subarray(rest.frames).every((x) => x === 0))
	t.equal(await reader.readChannelsInto(channels), null)
	file.close()
})

T.test("audio reader fills as many frames as the shortest array holds", async (t) => {
	t.timeout(10e3)
	for (const name of [ 'sine.wav', 'stereo-f32.wav' ]) {
		for (const lengths of [ [ 100, 200 ], [ 200, 100 ], [ 200, 100, 50 ] ]) {
			const { file, reader } = await audioReader(name)
			const channels = lengths.map((length) => new Float32Array(length).fill(9))
			const block = await reader.readChannelsInto(channels)
			t.equal(block.frames, Math.min(...lengths), { name, lengths })
			t.ok(channels.every((channel) => channel.subarray(block.frames).every((x) => x === 0)), { name, lengths })
			t.ok(channels.every((channel) => !channel.includes(9)), { name, lengths })
			file.close()
		}
	}
})

T.test("audio reader mixes interleaved and channel reads", async (t) => {
	t.timeout(10e3)
	const expected = await M.decodeAudio(Fs.readFileSync(fixture('stereo-f32.wav')))
	const { file, reader } = await audioReader('stereo-f32.wav')
	const first = await reader.readInterleaved(22050)
	t.equal(first.channels, 2)
	t.equal(first.data.length, first.frames * 2)
	const data = new Float32Array(1000 * 2)
	const second = await reader.readInterleavedInto(data)
	t.equal(second.data, data)
	t.equal(second.frames, 1000)
	let same = true
	for (let i = 0; i < first.frames; i++) {
		if (first.data[2 * i] !== expected.channels[0][i] || first.data[2 * i + 1] !== expected.channels[1][i]) { same = false }
	}
	for (let i = 0; i < second.frames; i++) {
		const at = first.frames + i
		if (data[2 * i] !== expected.channels[0][at] || data[2 * i + 1] !== expected.channels[1][at]) { same = false }
	}
	const third = await reader.readChannels(4410)
	t.equal(third.channels.length, 2)
	for (let i = 0; i < third.frames; i++) {
		const at = first.frames + second.frames + i
		if (third.channels[0][i] !== expected.channels[0][at] || third.channels[1][i] !== expected.channels[1][at]) { same = false }
	}
	t.ok(same)
	file.close()
})

T.test("audio reader blocks end at segment boundaries", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await audioReader('sine.wav')
	file.setLoop(true)
	const blocks = []
	for (let i = 0; i < 4; i++) {
		const { frames, timestamp, segment } = await reader.readChannels(17640)
		blocks.push({ frames, timestamp, segment })
	}
	t.equal(blocks[2].frames, 44100 - 2 * 17640)
	t.equal(blocks[2].segment, 0)
	t.equal(blocks[3].segment, 1)
	t.equal(blocks[3].timestamp, 0)
	t.equal(blocks[3].frames, 17640)

	const segment = file.seek(0.5)
	let block
	do { block = await reader.readChannels(4410) } while (block.segment !== segment)
	t.ok(Math.abs(block.timestamp - 0.5) < 1e-3)
	file.close()
})

T.test("audio reader loops a file of unknown duration", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await audioReader('unknown-duration.mkv')
	t.equal(file.duration, 0)
	file.setLoop(true)
	const segments = new Set()
	let frames = 0
	while (frames < 3 * 44100) {
		const block = await reader.readChannels(11025)
		frames += block.frames
		segments.add(block.segment)
	}
	t.ok(segments.size >= 3)
	t.ok(!reader.ended)
	file.setLoop(false)
	let block
	do { block = await reader.readChannels(11025) } while (block)
	t.ok(reader.ended)
	file.close()
})

T.test("audio reader loops a file of unknown duration after a seek past its end", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await audioReader('unknown-duration.mkv')
	file.setLoop(true)
	await reader.readChannels(4410)
	const segment = file.seek(5)
	const segments = new Set()
	for (let i = 0; i < 12; i++) {
		const block = await reader.readChannels(11025)
		t.ok(block)
		if (block.segment >= segment) { segments.add(block.segment) }
	}
	t.ok(segments.size >= 2)
	file.close()
})

T.test("audio reader loops a file of unknown duration that has ended", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await audioReader('unknown-duration.mkv')
	let block
	do { block = await reader.readChannels(22050) } while (block)
	t.ok(reader.ended)
	file.setLoop(true)
	for (let i = 0; i < 6; i++) {
		block = await reader.readChannels(22050)
		t.ok(block)
		t.ok(block.segment >= 1)
	}
	t.ok(!reader.ended)
	file.close()
})

T.test("closing the file rejects a pending audio read", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await audioReader('sine.wav')
	const pending = reader.readChannels(44100)
	file.close()
	await t.throwsWithAsync(() => pending, (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	t.ok(reader.ended)
	await t.throwsWithAsync(() => reader.readChannels(100), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	await t.throwsWithAsync(() => reader.readInterleavedInto(new Float32Array(200)), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
})

T.test("audio reader validation", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await audioReader('sine.wav')
	const track = file.tracks.find((x) => x.type === 'audio')
	t.throws(() => track.createReader())
	t.throws(() => track.attachFeed(M.createAudioFeed()))
	t.throws(() => reader.readChannels(0))
	t.throws(() => reader.readChannels([ new Float32Array(10) ]))
	t.throws(() => reader.readInterleaved(0))
	t.throws(() => reader.readChannels(0.5))
	t.throws(() => reader.readInterleaved(100.5))
	t.throws(() => reader.readChannels())
	t.throws(() => reader.readChannelsInto([]))
	t.throws(() => reader.readChannelsInto(new Float32Array(10)))
	t.throws(() => reader.readInterleavedInto([ new Float32Array(10) ]))
	t.throws(() => reader.readInterleavedInto(new Float32Array(0)))
	file.close()

	const other = await M.open(fixture('sine.wav'))
	const otherTrack = other.tracks.find((x) => x.type === 'audio')
	t.throwsWith(() => otherTrack.createReader({ sampleRate: 100 }), (error) => { t.ok(error instanceof RangeError) })
	t.throwsWith(() => otherTrack.createReader({ sampleRate: null }), (error) => { t.ok(error instanceof TypeError) })
	other.close()
	t.throws(() => otherTrack.createReader())
})

T.test("audio reader channels and maxChannels", async (t) => {
	t.timeout(10e3)
	for (const [ options, channels ] of [ [ {}, 2 ], [ { channels: 1 }, 1 ], [ { channels: 4 }, 4 ], [ { maxChannels: 1 }, 1 ], [ { maxChannels: 4 }, 2 ] ]) {
		const { file, reader } = await audioReader('stereo-f32.wav', options)
		t.equal({ options, channels: reader.channels }, { options, channels })
		const block = await reader.readChannels(1000)
		t.equal({ options, channels: block.channels.length }, { options, channels })
		t.ok(block.channels.slice(0, Math.min(channels, 2)).every((channel) => channel.some((x) => x !== 0)), { options })
		file.close()
	}
	const file = await M.open(fixture('stereo-f32.wav'))
	const track = file.tracks.find((x) => x.type === 'audio')
	for (const [ options, type ] of [
		[ { channels: 0 }, RangeError ],
		[ { channels: 513 }, RangeError ],
		[ { channels: 1.5 }, TypeError ],
		[ { maxChannels: 0 }, RangeError ],
		[ { channels: 1, maxChannels: 1 }, TypeError ],
	]) {
		t.throwsWith(() => track.createReader(options), (error) => { t.equal({ options, name: error.name }, { options, name: type.name }) })
	}
	t.ok(track.createReader({ channels: 1 }))
	file.close()
})

T.test("audio reader reads can be aborted", async (t) => {
	t.timeout(10e3)
	const reason = new Error("stop")
	const bytes = Fs.readFileSync(fixture('short-audio.webm'))
	const half = bytes.length >> 1
	const source = M.createByteSource({ size: bytes.length })
	source.push(0, bytes.subarray(0, half))
	const file = await M.open(source)
	const reader = file.tracks.find((x) => x.type === 'audio').createReader({ sampleRate: 48000 })
	const aborted = { signal: AbortSignal.abort(reason) }
	for (const read of [
		() => reader.readChannels(128, aborted),
		() => reader.readInterleaved(128, aborted),
		() => reader.readChannelsInto([ new Float32Array(128) ], aborted),
		() => reader.readInterleavedInto(new Float32Array(128), aborted),
	]) {
		await t.throwsWithAsync(read, (error) => { t.equal(error, reason) })
	}
	t.throwsWith(() => reader.readChannels(128, { signal: {} }), (error) => { t.ok(error instanceof TypeError) })
	const controller = new AbortController()
	const reading = reader.readChannels(96000, { signal: controller.signal })
	await sleep(50)
	controller.abort(reason)
	await t.throwsWithAsync(() => reading, (error) => { t.equal(error, reason) })
	source.push(half, bytes.subarray(half))
	source.end()
	const block = await reader.readChannels(96000, { signal: new AbortController().signal })
	t.ok(block.frames > 0, block.frames)
	t.ok(near(block.timestamp + block.frames / 48000, 1, 1e-3), block)
	file.close()
})

T.test("audio reader resumes after a seek past the end", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await audioReader('sine.wav')
	let drained = await reader.readChannels(44100)
	while (drained) { drained = await reader.readChannels(44100) }
	t.ok(reader.ended)
	const segment = file.seek(0.5)
	let block
	do { block = await reader.readChannels(4410) } while (block && block.segment !== segment)
	t.ok(block)
	t.ok(Math.abs(block.timestamp - 0.5) < 1e-3)
	file.close()
})

T.test("audio reader ends after a seek to the end", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await audioReader('sine.wav')
	await reader.readChannels(4410)
	const segment = file.seek(file.duration + 1)
	t.equal(await reader.readChannels(44100), null)
	t.ok(reader.ended)
	t.equal(file.lastSegment, segment)
	file.close()
})

T.test("audio reader ends after a seek past the end of its track but not of the file", async (t) => {
	t.timeout(20e3)
	for (let i = 0; i < 30; i++) {
		const { file, reader } = await audioReader('short-audio.webm', { sampleRate: 48000 })
		file.seek(1.5)
		t.equal(await reader.readChannels(4800), null)
		t.ok(reader.ended)
		file.close()
	}
})

T.test("audio reader blocks longer than the feed", async (t) => {
	t.timeout(10e3)
	const bytes = wav(96000, 384000, (i) => 10000 * Math.sin(i / 10))
	const expected = await M.decodeAudio(bytes)
	const file = await M.open(bytes)
	const reader = file.tracks[0].createReader()
	const first = await reader.readChannels(96000)
	t.equal(first.frames, 96000)
	const second = await reader.readChannels(240000)
	t.equal(second.frames, 96000 * 2.5)
	t.ok(Math.abs(second.timestamp - 1) < 1e-9)
	const target = [ new Float32Array(96000) ]
	const third = await reader.readChannelsInto(target)
	t.equal(third.frames, 96000 / 2)
	let difference = 0
	for (let i = 0; i < second.frames; i++) {
		difference = Math.max(difference, Math.abs(second.channels[0][i] - expected.channels[0][96000 + i]))
	}
	t.equal(difference, 0)
	t.equal(await reader.readChannels(96000), null)
	file.close()
})

T.test("loop turned off after the decoder wrapped", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('late-audio.mkv'))
	const video = file.tracks.find((x) => x.type === 'video').createReader()
	const audio = file.tracks.find((x) => x.type === 'audio').createReader({ sampleRate: 48000 })
	file.setLoop(true)
	let frame = await video.read()
	const { segment } = frame
	video.release(frame)
	do {
		frame = await video.read()
		video.release(frame)
	} while (frame.segment <= segment)
	file.setLoop(false)
	await sleep(100)
	t.equal(await video.read(), null)
	t.ok(video.ended)
	let frames = 0
	let block
	while ((block = await audio.readChannels(12000))) {
		t.equal(block.segment, segment)
		frames += block.frames
	}
	t.equal(frames, 48000)
	t.ok(audio.ended)

	file.setLoop(true)
	frame = await video.read()
	t.ok(frame.segment >= 1)
	video.release(frame)
	block = await audio.readChannels(4800)
	t.ok(block.segment >= 1)
	file.close()
})

T.test("readers end when a decoder fails to open", async (t) => {
	t.timeout(10e3)
	const file = await M.open(brokenOpus())
	const errors = []
	file.on('decodeError', ({ error }) => { errors.push(error) })
	const audio = file.tracks.find((x) => x.type === 'audio').createReader({ sampleRate: 48000 })
	const video = file.tracks.find((x) => x.type === 'video').createReader()
	await t.throwsWithAsync(() => audio.readChannels(48000), (error) => {
		t.ok(error instanceof Error)
		t.equal(error.fatal, true)
		t.ok(errors.includes(error))
	})
	t.ok(audio.ended)
	let frames = 0
	let frame
	while ((frame = await video.read())) {
		frames += 1
		video.release(frame)
	}
	t.equal(frames, 20)
	t.equal(file.seek(0.5), 1)
	await t.throwsWithAsync(() => audio.readChannels(48000), (error) => { t.equal(error.fatal, true) })
	file.close()
})

T.test("audio reader keeps more than 8 channels", async (t) => {
	t.timeout(10e3)
	const bytes = multichannelWav(48000, 1, 10)
	const expected = await M.decodeAudio(bytes)
	t.equal(expected.channels.length, 10)
	const file = await M.open(bytes)
	t.equal(file.tracks[0].channels, 10)
	const reader = file.tracks[0].createReader()
	t.equal(reader.channels, 10)
	const block = await reader.readChannels(24000)
	t.equal(block.channels.length, 10)
	const interleaved = await reader.readInterleaved(24000)
	t.equal(interleaved.channels, 10)
	t.equal(interleaved.data.length, interleaved.frames * 10)
	let difference = 0
	for (let c = 0; c < 10; c++) {
		for (let i = 0; i < block.frames; i++) {
			difference = Math.max(difference, Math.abs(block.channels[c][i] - expected.channels[c][i]))
		}
		for (let i = 0; i < interleaved.frames; i++) {
			difference = Math.max(difference, Math.abs(interleaved.data[i * 10 + c] - expected.channels[c][block.frames + i]))
		}
	}
	t.equal(difference, 0)
	const peak = (channel) => Math.max(...channel.map(Math.abs))
	t.ok(Math.abs(peak(block.channels[9]) / peak(block.channels[0]) - 10) < 0.01)
	t.equal(await reader.readChannels(48000), null)
	file.close()
})

T.test("an audio reader matches decodeAudio after a seek back", async (t) => {
	t.timeout(10e3)
	const { sampleRate, channels } = await M.decodeAudio(fixture('chirp.ogg'))
	const file = await M.open(fixture('chirp.ogg'))
	const reader = file.tracks.find((x) => x.type === 'audio').createReader()
	await reader.readChannels(110250)
	const segment = file.seek(1.5)
	let block
	do { block = await reader.readChannels(22050) } while (block.segment !== segment)
	const from = Math.round(block.timestamp * sampleRate)
	t.equal(block.channels[0], channels[0].subarray(from, from + block.frames))
	file.close()
})

T.test("a new audio reader continues where the old one stopped", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('sine.wav'))
	const track = file.tracks[0]
	const first = track.createReader()
	const block = await first.readChannels(17640)
	t.equal(block.frames, 17640)
	const pending = first.readChannels(441000)
	first.close()
	await t.throwsWithAsync(() => pending, (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	t.ok(first.ended)
	await t.throwsWithAsync(() => first.readChannels(44100), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })

	const second = track.createReader({ sampleRate: 48000 })
	let frames = 0
	let start = -1
	let next
	while ((next = await second.readChannels(4800))) {
		if (start < 0) { start = next.timestamp }
		frames += next.frames
	}
	t.ok(start >= 0.4 - 1e-3 && start <= 0.4 + 0.1, { start })
	t.ok(near(frames / 48000, 1 - start, 2e-3), { frames, start })
	file.close()
})

const readAudio = async (reader, blocks = []) => {
	let block
	while ((block = await reader.readChannels(4800))) { blocks.push(block) }
	return blocks
}

const joinChannel = (blocks) => {
	const samples = new Float32Array(blocks.reduce((sum, block) => sum + block.frames, 0))
	let offset = 0
	for (const block of blocks) {
		samples.set(block.channels[0], offset)
		offset += block.frames
	}
	return samples
}

const checkUnbroken = (t, blocks, reference, tolerance) => {
	let end = blocks[0].timestamp
	for (const block of blocks) {
		t.equal(block.segment, 0)
		t.ok(near(block.timestamp, end, 1e-6), { timestamp: block.timestamp, end })
		end += block.frames / 48000
	}
	const samples = joinChannel(blocks)
	let worst = 0
	for (let i = 0; i < reference.length; i++) { worst = Math.max(worst, Math.abs(samples[i] - reference[i])) }
	t.ok(worst <= tolerance, { worst })
}

const referenceAudio = async (name) => {
	const file = await M.open(fixture(name))
	const blocks = await readAudio(file.tracks.find((x) => x.type === 'audio').createReader({ sampleRate: 48000 }))
	file.close()
	return joinChannel(blocks)
}

T.test("an audio reader keeps its sound when a video reader opens mid-playback", async (t) => {
	t.timeout(10e3)
	const reference = await referenceAudio('late-video.webm')
	const file = await M.open(fixture('late-video.webm'))
	const audio = file.tracks.find((x) => x.type === 'audio').createReader({ sampleRate: 48000 })
	const blocks = [ await audio.readChannels(28800) ]
	const video = file.tracks.find((x) => x.type === 'video').createReader({ format: 'gray' })
	const [ first ] = await readAll(video, 1)
	t.equal(first.segment, 0)
	t.ok(near(first.timestamp, 0.6, 1e-3), { timestamp: first.timestamp })
	const frames = readAll(video)
	await readAudio(audio, blocks)
	checkUnbroken(t, blocks, reference, 0.02)
	t.ok((await frames).every((frame) => frame.segment === 0))
	t.equal(file.lastSegment, 0)
	file.close()
})

T.test("an audio reader keeps its sound when the video reader is replaced", async (t) => {
	t.timeout(10e3)
	for (const name of [ 'short-audio.webm', 'late-audio.mkv' ]) {
		const reference = await referenceAudio(name)
		const file = await M.open(fixture(name))
		const track = file.tracks.find((x) => x.type === 'video')
		const first = track.createReader({ format: 'gray' })
		const audio = file.tracks.find((x) => x.type === 'audio').createReader({ sampleRate: 48000 })
		const before = await readAll(first, 2)
		const blocks = [ await audio.readChannels(12000) ]
		first.close()
		const second = track.createReader({ format: 'gray', width: 32, height: 16 })
		const [ head ] = await readAll(second, 1)
		t.equal(head.segment, before[0].segment)
		t.ok(near(head.timestamp, 0.2, 1e-3), { timestamp: head.timestamp })
		const frames = readAll(second)
		await readAudio(audio, blocks)
		checkUnbroken(t, blocks, reference, name === 'late-audio.mkv' ? 0 : 1e-3)
		const after = await frames
		t.ok(after.every((frame) => frame.segment === 0))
		file.close()
	}
})
