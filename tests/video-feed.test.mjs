import T from '@kmamal/testing'
import Fs from 'node:fs'
import Os from 'node:os'
import { Worker } from 'node:worker_threads'
import M from '../src/javascript/index.js'
import { root, fixture, frameNumber, near, sleep, threadCount } from './helpers/common.mjs'

const GRAY = { format: 'gray', width: 64, height: 48 }

const readNext = async (reader, limit = Infinity) => {
	const frames = []
	while (frames.length < limit) {
		const frame = await reader.read()
		if (!frame) { break }
		frames.push({ number: frameNumber(frame), timestamp: frame.timestamp, segment: frame.segment, file: frame.file })
		reader.release(frame)
	}
	return frames
}

const attachVideo = async (name, options = GRAY, create = M.createVideoFeedReader) => {
	const file = await M.open(fixture(name))
	const feed = M.createVideoFeed()
	const reader = create(feed, options)
	file.tracks.find((x) => x.type === 'video').attachFeed(feed)
	return { file, feed, reader }
}

T.test("video feed reads every frame in order with tryRead()", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await attachVideo('vp9.webm')
	const first = await reader.read()
	t.equal(first.planes.length, 1)
	t.equal(first.data.length, 64 * 48)
	t.equal(first.displayWidth, file.tracks[0].displayWidth)
	t.equal(first.colorMatrix, file.tracks[0].colorMatrix)
	t.equal(first.file, file.id)
	t.equal(first.segment, 0)
	reader.release(first)
	const frames = await readNext(reader)
	t.equal(frames.map((x) => x.number), Array.from({ length: 19 }, (_, i) => i + 1))
	t.ok(near(frames.at(-1).timestamp, 1.9, 1e-3))
	t.ok(reader.ended)
	t.equal(reader.tryRead(), null)
	reader.close()
	file.close()
})

T.test("video feed reader opened after the attach", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('vp9.webm'))
	const feed = M.createVideoFeed()
	file.tracks[0].attachFeed(feed)
	await sleep(20)
	const reader = M.createVideoFeedReader(feed, { format: 'rgba', width: 8, height: 6 })
	const frame = await reader.read()
	t.equal(frame.data.length, 8 * 6 * 4)
	t.equal(frame.colorMatrix, undefined)
	reader.release(frame)
	t.equal((await readNext(reader)).length, 19)
	reader.close()
	file.close()
})

T.test("video feed at() returns the frame for a time", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await attachVideo('vp9.webm', { ...GRAY, frames: 3 }, M.createVideoFeedSampler)
	const results = []
	for (const time of [ 0, 0.05, 0.25, 0.25, 0.71, 1, 1.95, 2, 2.5 ]) {
		await reader.wait({ time })
		const { frame, ended } = reader.at({ time })
		results.push([ frameNumber(frame), ended ])
	}
	t.equal(results, [
		[ 0, false ],
		[ 0, false ],
		[ 2, false ],
		[ 2, false ],
		[ 7, false ],
		[ 10, false ],
		[ 19, false ],
		[ 19, true ],
		[ 19, true ],
	])
	const a = reader.at({ time: 2.5 }).frame
	t.equal(reader.at({ time: 2.5, file: file.id, segment: 0 }).frame, a)
	reader.close()
	file.close()
})

T.test("a closed video feed reader throws from at()", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await attachVideo('vp9.webm', GRAY, M.createVideoFeedSampler)
	await reader.wait({ time: 0.3 })
	const frame = reader.at({ time: 0.3 }).frame
	t.equal(frameNumber(frame), 3)
	reader.close()
	t.throwsWith(() => reader.at({ time: 0.3 }), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	reader.release(frame)
	file.close()
})

T.test("video feed at() repeats its frame until the next one is due", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await attachVideo('vp9.webm', GRAY, M.createVideoFeedSampler)
	await reader.wait({ time: 0.3 })
	const frame = reader.at({ time: 0.3 }).frame
	t.equal(frameNumber(frame), 3)
	t.equal(reader.at({ time: 0.35 }).frame, frame)
	t.equal(reader.at({ time: 0.2 }).frame, frame)
	await reader.wait({ time: 0.4 })
	const later = reader.at({ time: 0.4 }).frame
	t.equal(frameNumber(later), 4)
	t.notEqual(later, frame)
	reader.close()
	file.close()
})

T.test("video feed at() keeps its frame for another file and follows the latest segment", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await attachVideo('vp9.webm', GRAY, M.createVideoFeedSampler)
	await reader.wait({ time: 0.5 })
	const frame = reader.at({ time: 0.5 }).frame
	t.equal(frameNumber(frame), 5)
	t.equal(reader.at({ file: file.id + 1000, time: 1.5 }).frame, frame)
	t.equal(reader.at({ file: -1, segment: -1, time: 0 }).frame, frame)
	t.equal(reader.at({ file: file.id, segment: -1, time: 1.5 }).frame, frame)

	const segment = file.seek(1.2)
	await reader.wait({ time: 1.3, segment })
	t.equal(frameNumber(reader.at({ time: 1.3, segment }).frame), 13)
	t.equal(reader.at({ time: 1.3, segment }).frame.segment, segment)
	await reader.wait({ time: 1.5 })
	const latest = reader.at({ time: 1.5 }).frame
	t.equal(frameNumber(latest), 15)
	t.equal(latest.segment, segment)
	reader.close()
	file.close()
})

T.test("video feed at() follows an audio feed", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('short-audio.webm'))
	const audioFeed = M.createAudioFeed()
	const videoFeed = M.createVideoFeed()
	const audio = M.createAudioFeedReader(audioFeed, { sampleRate: 48000 })
	const video = M.createVideoFeedSampler(videoFeed, GRAY)
	file.tracks.find((x) => x.type === 'audio').attachFeed(audioFeed)
	file.tracks.find((x) => x.type === 'video').attachFeed(videoFeed)
	const channels = [ new Float32Array(4800) ]
	let position
	let frame = null
	while (!frame) {
		await audio.wait(4800)
		audio.readInto(channels)
		position = M.getAudioPosition(audioFeed)
		await video.wait(position)
		frame = video.at(position).frame
	}
	t.equal(position.file, file.id)
	t.ok(position.time > 0, position)
	t.equal(frame.file, file.id)
	t.equal(frame.segment, position.segment)
	t.ok(frame.timestamp <= position.time && position.time < frame.timestamp + frame.duration, frame)
	audio.close()
	video.close()
	file.close()
})

T.test("video feed at() follows an audio feed when the video is attached mid-playback", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('short-audio.webm'))
	const audioFeed = M.createAudioFeed()
	const audio = M.createAudioFeedReader(audioFeed, { sampleRate: 48000 })
	file.tracks.find((x) => x.type === 'audio').attachFeed(audioFeed)
	const channels = [ new Float32Array(4800) ]
	let read = 0
	while (read < 14400) {
		await audio.wait(4800)
		read += audio.readInto(channels)
	}
	const videoFeed = M.createVideoFeed()
	const video = M.createVideoFeedSampler(videoFeed, GRAY)
	file.tracks.find((x) => x.type === 'video').attachFeed(videoFeed)
	let position
	let frame = null
	while (!frame) {
		await audio.wait(4800)
		read += audio.readInto(channels)
		position = M.getAudioPosition(audioFeed)
		await video.wait(position)
		frame = video.at(position).frame
	}
	t.equal(position.segment, 0)
	t.ok(near(position.time, read / 48000, 1e-6), { position, read })
	t.equal(frame.segment, 0)
	t.ok(frame.timestamp <= position.time && position.time < frame.timestamp + frame.duration, frame)
	audio.close()
	video.close()
	file.close()
})

T.test("video feed at() catches up without losing the frames it shows", async (t) => {
	t.timeout(10e3)
	for (const name of [ 'h264.mp4', 'vp9.mp4', 'vp9.webm' ]) {
		const file = await M.open(fixture(name))
		const feed = M.createVideoFeed()
		const reader = M.createVideoFeedSampler(feed, GRAY)
		reader.at({ time: 1.55 })
		file.tracks.find((x) => x.type === 'video').attachFeed(feed)
		const numbers = []
		for (const time of [ 1.55, 1.65, 1.75, 1.85, 1.95 ]) {
			await reader.wait({ time })
			numbers.push(frameNumber(reader.at({ time }).frame))
		}
		t.equal({ name, numbers }, { name, numbers: [ 15, 16, 17, 18, 19 ] })
		reader.close()
		file.close()
	}
})

T.test("video feed at() keeps the decoded frames that a short seek reuses", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await attachVideo('vp9.webm', { ...GRAY, frames: 6 }, M.createVideoFeedSampler)
	await reader.wait({ time: 0 })
	t.equal(frameNumber(reader.at({ time: 0 }).frame), 0)
	await sleep(200)
	for (let number = 2; number < 12; number++) {
		const time = number / 10
		const segment = file.seek(time)
		const until = performance.now() + 20
		while (performance.now() < until) { reader.at({ segment, time }) }
		await reader.wait({ segment, time })
		const { frame } = reader.at({ segment, time })
		t.equal({ time, number: frameNumber(frame), segment: frame.segment }, { time, number, segment })
		await sleep(200)
	}
	reader.close()
	file.close()
})

T.test("a video feed reader and a sampler read one feed together", async (t) => {
	t.timeout(10e3)
	const { file, feed, reader } = await attachVideo('vp9.webm')
	const first = await reader.read()
	t.equal(frameNumber(first), 0)
	reader.release(first)
	const sampler = M.createVideoFeedSampler(feed, { format: 'yuv420p', width: 32, height: 16 })
	const numbers = []
	for (;;) {
		const frame = await reader.read()
		if (!frame) { break }
		numbers.push(frameNumber(frame))
		if (frame.segment > first.segment) {
			const position = { segment: frame.segment, time: frame.timestamp }
			await sampler.wait(position)
			t.equal(frameNumber(sampler.at(position).frame), frameNumber(frame))
		}
		reader.release(frame)
	}
	t.equal(numbers, Array.from({ length: 19 }, (_, index) => index + 1))
	t.ok(reader.ended)
	sampler.close()
	t.throwsWith(() => sampler.at({ time: 0.5 }), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	await t.throwsWithAsync(() => sampler.wait({ time: 0.5 }), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	reader.close()
	file.close()
})

T.test("a video feed allows up to 8 samplers at a time", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('vp9.webm'))
	const feed = M.createVideoFeed()
	const samplers = Array.from({ length: 8 }, () => M.createVideoFeedSampler(feed, GRAY))
	t.throwsWith(() => M.createVideoFeedSampler(feed, GRAY), (error) => { t.equal(error.code, 'ERR_FEED_BUSY') })
	t.throwsWith(() => M.createVideoFeedReader(feed, GRAY), (error) => { t.equal(error.code, 'ERR_FEED_BUSY') })
	file.tracks.find((x) => x.type === 'video').attachFeed(feed)
	for (let number = 0; number < 20; number += 3) {
		const time = number / 10
		await Promise.all(samplers.map((sampler) => sampler.wait({ time })))
		for (const sampler of samplers) { t.equal(frameNumber(sampler.at({ time }).frame), number) }
	}
	samplers.pop().close()
	samplers.push(M.createVideoFeedSampler(feed, { format: 'yuv420p', width: 32, height: 16 }))
	for (const sampler of samplers) { sampler.close() }
	file.close()
})

T.test("a video feed sampler that joins another one shows the same frame while the sound keeps playing", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('vp9.webm'))
	const audioFeed = M.createAudioFeed()
	const videoFeed = M.createVideoFeed()
	const audio = M.createAudioFeedReader(audioFeed, { sampleRate: 48000 })
	const first = M.createVideoFeedSampler(videoFeed, GRAY)
	file.attachSilentFeed(audioFeed)
	file.tracks.find((x) => x.type === 'video').attachFeed(videoFeed)
	const channels = [ new Float32Array(4800) ]
	for (let read = 0; read < 24000;) {
		await audio.wait(4800)
		read += audio.readInto(channels)
	}
	const position = M.getAudioPosition(audioFeed)
	await first.wait(position)
	const shown = frameNumber(first.at(position).frame)
	t.equal(shown, Math.floor(position.time * 10))

	const second = M.createVideoFeedSampler(videoFeed, { format: 'yuv420p', width: 32, height: 16 })
	await second.wait(position)
	const { frame } = second.at(position)
	t.equal({ number: frameNumber(frame), segment: frame.segment }, { number: shown, segment: position.segment })
	t.equal(M.getAudioPosition(audioFeed).segment, position.segment)

	for (let read = 0; read < 9600;) {
		await audio.wait(4800)
		read += audio.readInto(channels)
	}
	const later = M.getAudioPosition(audioFeed)
	await Promise.all([ first.wait(later), second.wait(later) ])
	t.equal(later.segment, position.segment)
	t.equal(frameNumber(first.at(later).frame), Math.floor(later.time * 10))
	t.equal(frameNumber(second.at(later).frame), Math.floor(later.time * 10))
	audio.close()
	first.close()
	second.close()
	file.close()
})

T.test("video feed frames wait for a release", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await attachVideo('vp9.webm', { ...GRAY, frames: 2 })
	const a = await reader.read()
	const b = await reader.read()
	t.equal([ frameNumber(a), frameNumber(b) ], [ 0, 1 ])
	await sleep(50)
	t.equal(reader.tryRead(), null)
	t.equal(reader.ended, false)
	reader.release(a)
	t.throwsWith(() => reader.release(a), (error) => { t.equal(error.code, 'ERR_FRAME_RELEASED') })
	const c = await reader.read()
	t.equal(frameNumber(c), 2)
	t.equal(frameNumber(b), 1)
	reader.release(b)
	reader.release(c)
	t.equal((await readNext(reader)).length, 17)
	reader.close()
	file.close()
})

T.test("video feed follows a seek and a loop", async (t) => {
	t.timeout(10e3)
	const { file, reader } = await attachVideo('vp9.webm')
	await readNext(reader, 3)
	const segment = file.seek(1.5)
	let frame = await reader.read()
	while (frame.segment !== segment) {
		reader.release(frame)
		frame = await reader.read()
	}
	t.equal(frameNumber(frame), 15)
	reader.release(frame)
	file.setLoop(true)
	const frames = await readNext(reader, 10)
	t.equal(frames.map((x) => x.number), [ 16, 17, 18, 19, 0, 1, 2, 3, 4, 5 ])
	t.ok(frames[4].segment > segment)
	file.setLoop(false)
	const rest = await readNext(reader)
	t.equal(rest.at(-1).number, 19)
	t.ok(reader.ended)
	reader.close()
	file.close()
})

T.test("a reopened video feed reader continues where the old one stopped", async (t) => {
	t.timeout(10e3)
	const { file, feed, reader } = await attachVideo('vp9.webm')
	const before = await readNext(reader, 8)
	reader.close()
	t.throwsWith(() => reader.tryRead(), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	await t.throwsWithAsync(() => reader.read(), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })
	await t.throwsWithAsync(() => reader.wait(), (error) => { t.equal(error.code, 'ERR_READER_CLOSED') })

	const second = M.createVideoFeedReader(feed, { format: 'yuv420p', width: 32, height: 16 })
	const frame = await second.read()
	t.equal(frame.planes.map((x) => x.length), [ 32 * 16, 16 * 8, 16 * 8 ])
	t.ok(near(frame.timestamp, 0.8, 1e-3), { timestamp: frame.timestamp })
	t.ok(frame.segment > before.at(-1).segment)
	second.release(frame)
	const after = await readNext(second)
	t.equal(after.length, 11)
	second.close()
	file.close()
})

T.test("detaching a video feed wakes its reader, and another file can take over", async (t) => {
	t.timeout(10e3)
	const { file, feed, reader } = await attachVideo('vp9.webm', { ...GRAY, frames: 2 })
	const held = await reader.read()
	await reader.read()
	const waiting = reader.wait()
	const reading = reader.read()
	feed.detach()
	await waiting
	t.equal(await reading, null)
	t.equal(reader.tryRead(), null)
	t.equal(reader.ended, false)
	t.equal(frameNumber(held), 0)
	reader.release(held)

	const other = await M.open(fixture('vp8.webm'))
	other.tracks[0].attachFeed(feed)
	const frames = await readNext(reader)
	t.equal(frames.length, 20)
	t.ok(frames.every((x) => x.file === other.id))
	t.ok(reader.ended)
	t.equal(file.tracks[0].createReader({ format: 'gray' }).width, file.tracks[0].width)
	reader.close()
	other.close()
	file.close()
})

T.test("a video feed can be attached to another file right after its file closes mid-decode", async (t) => {
	t.timeout(30e3)
	for (let i = 0; i < 40; i++) {
		const { file, feed, reader } = await attachVideo('vp9.webm', { format: 'rgba', width: 1280, height: 960, frames: 2 })
		reader.release(await reader.read())
		await sleep(Math.random() * 10)
		file.close()

		const other = await M.open(fixture('vp8.webm'))
		other.tracks[0].attachFeed(feed)
		const frames = await readNext(reader)
		t.equal(frames.length, 20)
		t.ok(frames.every((x) => x.file === other.id))
		reader.close()
		other.close()
	}
})

T.test("video feed reports a failing source", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('short-audio.webm'))
	const source = M.createByteSource({ size: bytes.length })
	source.push(0, bytes.subarray(0, bytes.length >> 1))
	const file = await M.open(source)
	file.on('decodeError', () => {})
	const feed = M.createVideoFeed()
	const reader = M.createVideoFeedReader(feed, GRAY)
	file.tracks.find((x) => x.type === 'video').attachFeed(feed)
	source.fail("network down")
	let count = 0
	await t.throwsWithAsync(async () => {
		for (;;) {
			reader.release(await reader.read())
			count++
		}
	}, (error) => { t.equal(error, reader.error) })
	t.ok(count > 0, count)
	t.ok(reader.ended)
	t.equal(reader.error.message, "network down")
	t.equal(reader.error.fatal, true)
	t.ok(reader.error.errno < 0)
	reader.close()
	file.close()
})

T.test("video feed reader on a worker thread", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('vp9.webm'))
	const feed = M.createVideoFeed()
	file.tracks[0].attachFeed(feed)
	const worker = new Worker(`
		const { parentPort, workerData } = require('node:worker_threads')
		const M = require(workerData.module)
		const reader = M.createVideoFeedReader(workerData.feed, { format: 'gray', width: 64, height: 48 })
		const step = async () => {
			const numbers = []
			for (;;) {
				const frame = reader.tryRead()
				if (frame) {
					numbers.push(Math.round((frame.planes[0][0] - 16) / 10))
					reader.release(frame)
					continue
				}
				if (reader.ended) { break }
				await reader.wait()
			}
			reader.close()
			parentPort.postMessage(numbers)
		}
		step()
	`, { eval: true, workerData: { feed: feed.buffer, module: `${root}/src/javascript/index.js` } })
	const numbers = await new Promise((resolve, reject) => {
		worker.once('message', resolve)
		worker.once('error', reject)
	})
	t.equal(numbers, Array.from({ length: 20 }, (_, i) => i))
	await worker.terminate()
	file.close()
})

T.test("video feed keeps working after a reader dies with its worker", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('vp9.webm'))
	const feed = M.createVideoFeed()
	file.tracks[0].attachFeed(feed)
	const worker = new Worker(`
		const { parentPort, workerData } = require('node:worker_threads')
		const M = require(workerData.module)
		const reader = M.createVideoFeedReader(workerData.feed, { format: 'rgba', width: 640, height: 480 })
		const step = async () => {
			let count = 0
			while (count < 5) {
				const frame = reader.tryRead()
				if (frame) {
					count += 1
					reader.release(frame)
					continue
				}
				await reader.wait()
			}
			parentPort.postMessage(count)
			setInterval(() => {}, 1000)
		}
		step()
	`, { eval: true, workerData: { feed: feed.buffer, module: `${root}/src/javascript/index.js` } })
	const consumed = await new Promise((resolve, reject) => {
		worker.once('message', resolve)
		worker.once('error', reject)
	})
	await worker.terminate()
	const reader = M.createVideoFeedReader(feed, GRAY)
	const frames = await readNext(reader)
	t.ok(frames[0].number >= consumed, frames[0])
	t.equal(frames.at(-1).number, 19)
	reader.close()
	file.close()
})

T.test("video feed validation", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('short-audio.webm'))
	const video = file.tracks.find((x) => x.type === 'video')
	const audio = file.tracks.find((x) => x.type === 'audio')
	const feed = M.createVideoFeed()
	t.throwsWith(() => file.attachSilentFeed(feed), (error) => { t.ok((/needs a video track/u).test(error.message), { message: error.message }) })
	t.throwsWith(() => audio.attachFeed(feed), (error) => { t.ok((/not an audio track|not a video track/u).test(error.message), { message: error.message }) })
	t.throwsWith(() => video.attachFeed(M.createAudioFeed()), (error) => { t.ok((/not an audio track/u).test(error.message), { message: error.message }) })
	t.throwsWith(() => M.createAudioFeedReader(feed, { sampleRate: 48000 }), (error) => { t.ok((/not a feed/u).test(error.message), { message: error.message }) })
	t.throwsWith(() => M.getAudioPosition(feed), (error) => { t.ok((/not a feed/u).test(error.message), { message: error.message }) })
	t.throwsWith(() => M.createVideoFeedReader(M.createAudioFeed(), GRAY), (error) => { t.ok((/not a video feed/u).test(error.message), { message: error.message }) })
	t.throwsWith(() => M.createVideoFeedReader(feed), (error) => { t.ok((/options/u).test(error.message), { message: error.message }) })
	t.throwsWith(() => M.createVideoFeedReader(feed, { width: 4, height: 4 }), (error) => { t.ok((/invalid format/u).test(error.message), { message: error.message }) })
	t.throwsWith(() => M.createVideoFeedReader(feed, { format: 'gray', height: 4 }), (error) => { t.ok((/width/u).test(error.message), { message: error.message }) })
	t.throwsWith(() => M.createVideoFeedReader(feed, { ...GRAY, frames: 1 }), (error) => { t.ok((/frames/u).test(error.message), { message: error.message }) })
	t.throwsWith(() => M.createVideoFeedSampler(M.createAudioFeed(), GRAY), (error) => { t.ok((/not a video feed/u).test(error.message), { message: error.message }) })
	t.throwsWith(() => M.createVideoFeedSampler(feed, { width: 4, height: 4 }), (error) => { t.ok((/invalid format/u).test(error.message), { message: error.message }) })
	t.throwsWith(() => M.createVideoFeedReader(feed, { ...GRAY, width: 0 }), (error) => { t.ok(error instanceof RangeError) })
	t.throwsWith(() => M.createVideoFeedReader(feed, { ...GRAY, width: 1.5 }), (error) => { t.ok(error instanceof TypeError) })
	t.throwsWith(() => M.createVideoFeedReader(feed, { ...GRAY, frames: 1025 }), (error) => { t.equal({ name: error.name, message: error.message }, { name: 'RangeError', message: "frames must be an integer between 2 and 1024" }) })
	t.throwsWith(() => M.createVideoFeedReader(feed, { ...GRAY, width: 100000, height: 100000 }), (error) => { t.equal({ name: error.name, message: error.message }, { name: 'RangeError', message: "width and height are too large" }) })

	const sampler = M.createVideoFeedSampler(M.createVideoFeed(), GRAY)
	t.throwsWith(() => sampler.at({}), (error) => { t.ok((/time/u).test(error.message), { message: error.message }) })
	for (const position of [ undefined, null, 5 ]) {
		t.throwsWith(() => sampler.at(position), (error) => { t.equal({ position, name: error.name, message: error.message }, { position, name: 'TypeError', message: "position must be an object" }) })
		t.throwsWith(() => sampler.wait(position), (error) => { t.equal({ position, name: error.name, message: error.message }, { position, name: 'TypeError', message: "position must be an object" }) })
	}
	t.throwsWith(() => sampler.at({ time: 0, file: 'x' }), (error) => { t.equal({ name: error.name, message: error.message }, { name: 'TypeError', message: "file must be a number" }) })
	t.throwsWith(() => sampler.at({ time: 0, segment: 0.5 }), (error) => { t.ok((/segment/u).test(error.message), { message: error.message }) })
	sampler.close()

	const reader = M.createVideoFeedReader(feed, GRAY)
	video.attachFeed(feed)
	t.throwsWith(() => video.attachFeed(feed), (error) => { t.equal(error.code, 'ERR_TRACK_BUSY') })
	t.throwsWith(() => video.createReader(), (error) => { t.equal(error.code, 'ERR_TRACK_BUSY') })
	const other = await M.open(fixture('vp9.webm'))
	t.throwsWith(() => other.tracks[0].attachFeed(feed), (error) => { t.equal(error.code, 'ERR_ALREADY_ATTACHED') })
	feed.detach()
	other.tracks[0].attachFeed(feed)
	t.equal((await readNext(reader)).length, 20)
	reader.close()
	other.close()
	file.close()
})

T.test("video feed reader read and wait can be aborted", async (t) => {
	t.timeout(10e3)
	const reason = new Error("stop")
	const bytes = Fs.readFileSync(fixture('short-audio.webm'))
	const half = bytes.length >> 1
	const source = M.createByteSource({ size: bytes.length })
	source.push(0, bytes.subarray(0, half))
	const file = await M.open(source)
	const feed = M.createVideoFeed()
	const reader = M.createVideoFeedReader(feed, GRAY)
	const sampler = M.createVideoFeedSampler(M.createVideoFeed(), GRAY)
	await t.throwsWithAsync(() => reader.read({ signal: AbortSignal.abort(reason) }), (error) => { t.equal(error, reason) })
	await t.throwsWithAsync(() => reader.wait({ signal: AbortSignal.abort(reason) }), (error) => { t.equal(error, reason) })
	await t.throwsWithAsync(() => sampler.wait({ time: 0 }, { signal: AbortSignal.abort(reason) }), (error) => { t.equal(error, reason) })
	t.throwsWith(() => reader.read({ signal: {} }), (error) => { t.ok(error instanceof TypeError) })
	file.tracks.find((x) => x.type === 'video').attachFeed(feed)
	const held = []
	for (let frame = reader.tryRead(); frame; frame = reader.tryRead()) { held.push(frame) }
	const controller = new AbortController()
	const reading = reader.read({ signal: controller.signal })
	await sleep(50)
	controller.abort(reason)
	await t.throwsWithAsync(() => reading, (error) => { t.equal(error, reason) })
	for (const frame of held) { reader.release(frame) }
	source.push(half, bytes.subarray(half))
	source.end()
	t.ok((await readNext(reader)).length > 0)
	reader.close()
	sampler.close()
	file.close()
})

T.test("attach takes a thread option for video", async (t) => {
	t.timeout(10e3)
	for (const maxThreads of [ 1, 2, 4 ]) {
		const file = await M.open(fixture('vp9.webm'))
		const feed = M.createVideoFeed()
		const reader = M.createVideoFeedReader(feed, GRAY)
		file.tracks[0].attachFeed(feed, { maxThreads })
		t.equal((await readNext(reader)).map((x) => x.number), Array.from({ length: 20 }, (_, i) => i), { maxThreads })
		reader.close()
		file.close()
	}
})

T.test("attach rejects an invalid thread option as createReader does", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('short-audio.webm'))
	const video = file.tracks.find((x) => x.type === 'video')
	const audio = file.tracks.find((x) => x.type === 'audio')
	const feed = M.createVideoFeed()
	for (const [ maxThreads, type ] of [ [ 0, RangeError ], [ -1, RangeError ], [ 0.5, TypeError ], [ '2', TypeError ], [ null, TypeError ] ]) {
		const expected = { maxThreads, name: type.name, message: "maxThreads must be a positive integer" }
		t.throwsWith(() => video.attachFeed(feed, { maxThreads }), (error) => { t.equal({ maxThreads, name: error.name, message: error.message }, expected) })
		t.throwsWith(() => video.createReader({ maxThreads }), (error) => { t.equal({ maxThreads, name: error.name, message: error.message }, expected) })
	}
	t.throwsWith(() => video.attachFeed(feed, null), (error) => { t.equal(error.message, "options must be an object") })
	audio.attachFeed(M.createAudioFeed())
	const reader = M.createVideoFeedReader(feed, GRAY)
	video.attachFeed(feed, { maxThreads: 1 })
	t.equal((await readNext(reader, 1)).length, 1)
	reader.close()
	file.close()
})

const attachedThreads = async (options) => {
	const file = await M.open(fixture('vp9.webm'))
	const feed = M.createVideoFeed()
	const reader = M.createVideoFeedReader(feed, GRAY)
	const before = threadCount()
	let peak = 0
	file.tracks[0].attachFeed(feed, options)
	for (;;) {
		const frame = await reader.read()
		if (!frame) { break }
		peak = Math.max(peak, threadCount() - before)
		reader.release(frame)
	}
	reader.close()
	file.close()
	return peak
}

T.test("attach with maxThreads uses at most that many threads", async (t) => {
	t.timeout(20e3)
	if (process.platform !== 'linux') { return }
	for (const maxThreads of [ 1, 2, 3, 4, 8 ]) {
		const peak = await attachedThreads({ maxThreads })
		t.ok(peak <= maxThreads, { maxThreads, peak })
	}
	if (Os.availableParallelism() > 2) {
		const parallel = await attachedThreads()
		t.ok(parallel > 2, { parallel })
	}
})

T.test("attaching audio after a video frame was read does not repeat that frame", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('late-video.webm'))
	const silent = M.createAudioFeed()
	const silentReader = M.createAudioFeedReader(silent, { sampleRate: 48000 })
	file.attachSilentFeed(silent)
	const feed = M.createVideoFeed()
	const reader = M.createVideoFeedReader(feed, GRAY)
	file.tracks.find((x) => x.type === 'video').attachFeed(feed)
	const first = await reader.read()
	const seen = [ { timestamp: first.timestamp, segment: first.segment } ]
	reader.release(first)
	file.tracks.find((x) => x.type === 'audio').attachFeed(M.createAudioFeed())
	const frames = await readNext(reader, 5)
	for (const frame of frames) {
		const last = seen.at(-1)
		if (frame.segment === last.segment) { t.ok(frame.timestamp > last.timestamp, { frame, last }) }
		seen.push(frame)
	}
	silentReader.close()
	reader.close()
	file.close()
})
