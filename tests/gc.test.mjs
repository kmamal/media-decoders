import T from '@kmamal/testing'
import Fs from 'node:fs'
import { spawnSync } from 'node:child_process'
import M from '../src/javascript/index.js'
import { root, fixture, sleep, wav } from './helpers/common.mjs'
import V8 from 'node:v8'
import Vm from 'node:vm'

V8.setFlagsFromString('--expose-gc')

const gc = Vm.runInNewContext('gc')

const collect = async (done = () => false) => {
	for (let i = 0; i < 50 && !done(); i++) {
		gc()
		await sleep(5)
	}
}

const tracker = () => {
	const counts = {}
	const registry = new FinalizationRegistry((key) => { counts[key] = (counts[key] ?? 0) + 1 })
	const track = (value, key) => {
		registry.register(value, key)
		return value
	}
	return { counts, track }
}

T.test("unclosed files, feed readers and byte sources are collected", async (t) => {
	t.timeout(20e3)
	const { counts, track } = tracker()
	const create = async () => {
		for (let i = 0; i < 20; i++) {
			track(await M.open(fixture('sine.wav')), 'file')
			track(M.createAudioFeedReader(M.createAudioFeed(), { sampleRate: 44100 }), 'reader')
			track(M.createByteSource(), 'source')
		}
	}
	await create()
	await collect(() => counts.file === 20 && counts.reader === 20 && counts.source === 20)
	t.equal(counts, { file: 20, reader: 20, source: 20 })
})

T.test("a collected feed reader frees its feed", async (t) => {
	t.timeout(10e3)
	const feed = M.createAudioFeed()
	const { counts, track } = tracker()
	track(M.createAudioFeedReader(feed, { sampleRate: 44100 }), 'reader')
	await collect(() => counts.reader === 1)
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	t.ok(!reader.closed)
	reader.close()
})

const settled = (promise) => {
	const state = { done: false }
	promise.then(() => { state.done = true })
	return state
}

T.test("a file is kept while a video read waits on it", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('late-video.webm'))
	const split = Math.floor(bytes.length * 0.8)
	const source = M.createByteSource({ size: bytes.length })
	source.push(0, bytes.subarray(0, split))
	const start = async () => {
		const file = await M.open(source)
		const reader = file.tracks.find((x) => x.type === 'video').createReader({ format: 'gray' })
		for (;;) {
			const read = reader.read()
			const frame = await Promise.race([ read, sleep(200).then(() => null) ])
			if (!frame) { return { waiting: read } }
			reader.release(frame)
		}
	}
	const { waiting } = await start()
	const state = settled(waiting)
	await collect()
	t.equal(state.done, false)
	source.push(split, bytes.subarray(split))
	source.end()
	const frame = await waiting
	t.ok(frame !== null)
})

T.test("a feed reader is kept while it waits", async (t) => {
	t.timeout(10e3)
	const bytes = wav(44100, 441000, (i) => 16000 * Math.sin(i / 44100 * 2 * Math.PI * 440))
	const split = 44 + 6 * 44100 * 2
	const source = M.createByteSource({ size: bytes.length })
	source.push(0, bytes.subarray(0, split))
	const file = await M.open(source)
	const feed = M.createAudioFeed()
	file.tracks[0].attachFeed(feed)
	const start = async () => {
		const reader = M.createAudioFeedReader(feed, { sampleRate: 44100, buffer: 2 })
		const channels = [ new Float32Array(4410) ]
		let frames = 0
		while (frames < 44100 * 5.5) {
			await reader.wait(4410)
			frames += reader.readInto(channels)
		}
		return { waiting: reader.wait(32768).then(() => reader) }
	}
	const { waiting } = await start()
	const state = settled(waiting)
	await collect()
	t.equal(state.done, false)
	source.push(split, bytes.subarray(split))
	source.end()
	const reader = await waiting
	t.equal(reader.readInto([ new Float32Array(32768) ]), 32768)
	reader.close()
	file.close()
})

T.test("a file is kept while it is attached to a feed", async (t) => {
	t.timeout(10e3)
	const feed = M.createAudioFeed()
	const { counts, track } = tracker()
	const attach = async () => {
		const file = track(await M.open(fixture('sine.wav')), 'file')
		file.setLoop(true)
		file.tracks[0].attachFeed(feed)
	}
	await attach()
	await collect()
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	const channels = [ new Float32Array(4410) ]
	let frames = 0
	while (frames < 44100 * 2.5) {
		await reader.wait(4410)
		gc()
		const count = reader.readInto(channels)
		if (count === 0) { break }
		frames += count
	}
	t.ok(frames >= 44100 * 2.5, frames)
	t.equal(counts.file, undefined)
	feed.detach()
	await collect(() => counts.file === 1)
	t.equal(counts.file, 1)
	reader.close()
})

T.test("a file is collected once its last feed is detached, even with a reader", async (t) => {
	t.timeout(10e3)
	const { counts, track } = tracker()
	const attach = async () => {
		const file = track(await M.open(fixture('two-audio.mov')), 'file')
		const tracks = file.tracks.filter((x) => x.type === 'audio')
		const feeds = [ M.createAudioFeed(), M.createAudioFeed() ]
		tracks[0].attachFeed(feeds[0])
		file.attachSilentFeed(feeds[1])
		track(tracks[1].createReader(), 'reader')
		return feeds
	}
	const feeds = await attach()
	await collect()
	t.equal(counts.file, undefined)
	feeds[0].detach()
	await collect()
	t.equal(counts.file, undefined)
	feeds[1].detach()
	await collect(() => counts.file === 1)
	t.equal(counts.file, 1)
})

T.test("decodeAudio keeps its byte source while it decodes", async (t) => {
	t.timeout(10e3)
	const bytes = wav(44100, 441000, (i) => 16000 * Math.sin(i / 44100 * 2 * Math.PI * 440))
	const decode = () => {
		const source = M.createByteSource({ size: bytes.length })
		source.push(0, bytes)
		source.end()
		return M.decodeAudio(source)
	}
	const decoding = decode()
	const timer = setInterval(gc, 1)
	const result = await decoding
	clearInterval(timer)
	t.equal(result.channels[0].length, 441000)
})

T.test("an unclosed byte source does not hold the process at exit", (t) => {
	t.timeout(20e3)
	const script = "require('./src/javascript/index.js').createByteSource()"
	const { status, signal } = spawnSync(process.execPath, [ '-e', script ], { cwd: root, timeout: 10e3 })
	t.equal({ status, signal }, { status: 0, signal: null })
})
