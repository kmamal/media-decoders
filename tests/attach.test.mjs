import T from '@kmamal/testing'
import Fs from 'node:fs'
import Os from 'node:os'
import Path from 'node:path'
import { spawnSync } from 'node:child_process'
import M from '../src/javascript/index.js'
import { root, fixture, sleep, near, brokenOpus } from './helpers/common.mjs'
import { readFeed, maxDifference, peak, attachAudio, openTwoTracks } from './helpers/audio-feed.mjs'

T.test("a detached feed can be attached to another track", async (t) => {
	t.timeout(10e3)
	const expected = (await M.decodeAudio(Fs.readFileSync(fixture('sine.wav')))).channels[0]
	const { file, tracks } = await openTwoTracks()
	const feed = M.createAudioFeed()
	tracks[0].attachFeed(feed)
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	const before = await readFeed(reader, { limit: 22050 })
	t.ok(maxDifference(before, expected) < 1e-3)
	feed.detach()
	tracks[1].attachFeed(feed)
	const after = await readFeed(reader)
	t.equal(after.length, 22050)
	t.ok(maxDifference(after, expected.map((x) => -x), 22050) < 1e-3)
	await sleep(20)
	const position = M.getAudioPosition(feed)
	t.ok(position.ended)
	t.equal(position.segment, 1)
	t.ok(near(position.time, 1, 1e-3))
	reader.close()
	file.close()
})

T.test("detaching a feed wakes its reader and frees the track", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	await readFeed(reader, { limit: 4410 })
	await sleep(50)
	const pending = reader.wait(44100 * 10)
	feed.detach()
	await pending
	t.ok(!reader.ended)
	t.equal(reader.readInto([ new Float32Array(128) ]), 0)
	const track = file.tracks.find((x) => x.type === 'audio')
	const audio = track.createReader()
	const block = await audio.readChannels(4410)
	t.ok(near(block.timestamp, 0.1, 1e-3), block)
	audio.close()
	reader.close()
	file.close()
})

T.test("attach and detach validation", async (t) => {
	t.timeout(10e3)
	const { file, tracks } = await openTwoTracks()
	const feed = M.createAudioFeed()
	tracks[0].attachFeed(feed)
	t.throws(() => tracks[1].attachFeed(feed))
	t.throws(() => file.attachSilentFeed(feed))
	const silent = M.createAudioFeed()
	file.attachSilentFeed(silent)
	t.throws(() => file.attachSilentFeed(M.createAudioFeed()))
	for (const value of [ M.createAudioFeed().buffer, new SharedArrayBuffer(16), {}, null ]) {
		t.throwsWith(() => tracks[1].attachFeed(value), (error) => {
			t.equal({ name: error.name, message: error.message }, { name: 'TypeError', message: "not a feed" })
		})
	}
	M.createAudioFeed().detach()
	silent.detach()
	file.attachSilentFeed(silent)
	file.close()
	feed.detach()
	t.throws(() => tracks[1].attachFeed(M.createAudioFeed()))
})

T.test("a feed reports the file and track it is attached to", async (t) => {
	t.timeout(10e3)
	const { file, tracks } = await openTwoTracks()
	const feed = M.createAudioFeed()
	const silent = M.createAudioFeed()
	const video = M.createVideoFeed()
	t.equal({ type: feed.type, file: feed.file, track: feed.track }, { type: 'audio', file: null, track: null })
	t.equal(video.type, 'video')
	t.ok(feed.buffer instanceof SharedArrayBuffer)
	tracks[0].attachFeed(feed)
	file.attachSilentFeed(silent)
	t.ok(feed.file === file && feed.track === tracks[0])
	t.ok(silent.file === file && silent.track === null)
	t.throws(() => tracks[1].attachFeed(feed))
	t.ok(feed.track === tracks[0])
	feed.detach()
	t.ok(feed.file === null && feed.track === null)
	tracks[1].attachFeed(feed)
	t.ok(feed.track === tracks[1])
	file.close()
	t.ok(feed.file === null && feed.track === null && silent.file === null)
	feed.destroy()
	silent.destroy()
	video.destroy()
})

const isBusy = (t) => (error) => {
	t.equal({ code: error.code, message: error.message }, { code: 'ERR_TRACK_BUSY', message: "track already has a reader" })
}

T.test("a track is busy until its feed is detached, and a second detach does nothing", async (t) => {
	t.timeout(10e3)
	const { file, tracks } = await openTwoTracks()
	const feed = M.createAudioFeed()
	const other = M.createAudioFeed()
	tracks[0].attachFeed(feed)
	t.throwsWith(() => tracks[0].attachFeed(feed), isBusy(t))
	t.throwsWith(() => tracks[0].attachFeed(other), isBusy(t))
	t.throwsWith(() => tracks[0].createReader(), isBusy(t))
	t.throwsWith(() => tracks[1].attachFeed(feed), (error) => { t.equal(error.code, 'ERR_ALREADY_ATTACHED') })
	const reader = tracks[1].createReader()
	t.throwsWith(() => tracks[1].attachFeed(other), isBusy(t))
	t.throwsWith(() => tracks[1].createReader(), isBusy(t))
	feed.detach()
	feed.detach()
	tracks[0].attachFeed(other)
	other.detach()
	tracks[0].createReader().close()
	reader.close()
	tracks[1].attachFeed(feed)
	file.close()
})

T.test("a track stays busy after its feed is destroyed or its reader closes", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const track = file.tracks[0]
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	reader.close()
	t.throwsWith(() => track.attachFeed(M.createAudioFeed()), isBusy(t))
	feed.destroy()
	t.throwsWith(() => track.attachFeed(M.createAudioFeed()), isBusy(t))
	t.throwsWith(() => track.createReader(), isBusy(t))
	feed.detach()
	const audio = track.createReader()
	t.ok((await audio.readChannels(4410)).channels[0].length > 0)
	audio.close()
	file.close()
})

T.test("a track whose decoder failed to open stays busy until its feed is detached", async (t) => {
	t.timeout(10e3)
	const file = await M.open(brokenOpus())
	const track = file.tracks.find((x) => x.type === 'audio')
	const feed = M.createAudioFeed()
	track.attachFeed(feed)
	const reader = M.createAudioFeedReader(feed, { sampleRate: 48000 })
	await reader.wait(128)
	t.ok(reader.error instanceof Error)
	const other = M.createAudioFeed()
	t.throwsWith(() => track.attachFeed(other), isBusy(t))
	t.throwsWith(() => track.createReader(), isBusy(t))
	feed.detach()
	track.attachFeed(other)
	const sine = await M.open(fixture('sine.wav'))
	sine.tracks[0].attachFeed(feed)
	t.equal((await readFeed(reader)).length, 48000)
	reader.close()
	sine.close()
	file.close()
})

T.test("closing a file frees its feeds and its tracks report the closed file", async (t) => {
	t.timeout(10e3)
	const { file, tracks } = await openTwoTracks()
	const feed = M.createAudioFeed()
	tracks[0].attachFeed(feed)
	const reader = tracks[1].createReader()
	file.close()
	const closed = (error) => { t.equal(error.code, 'ERR_FILE_CLOSED') }
	t.throwsWith(() => tracks[0].attachFeed(M.createAudioFeed()), closed)
	t.throwsWith(() => tracks[0].attachFeed(feed), closed)
	t.throwsWith(() => tracks[0].createReader(), closed)
	t.throwsWith(() => tracks[1].createReader(), closed)
	feed.detach()
	const other = await M.open(fixture('sine.wav'))
	other.tracks[0].attachFeed(feed)
	const feedReader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	t.equal((await readFeed(feedReader)).length, 44100)
	feedReader.close()
	reader.close()
	other.close()
})

T.test("a destroyed feed can't be used again", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('sine.wav'))
	const feed = M.createAudioFeed()
	feed.destroy()
	t.throwsWith(() => feed.destroy(), (error) => { t.equal(error.code, 'ERR_FEED_DESTROYED') })
	t.throwsWith(() => M.getAudioPosition(feed), (error) => { t.ok((/destroyed/u).test(error.message), { message: error.message }) })
	t.throwsWith(() => M.createAudioFeedReader(feed, { sampleRate: 48000 }), (error) => { t.ok((/destroyed/u).test(error.message), { message: error.message }) })
	t.throwsWith(() => file.tracks[0].attachFeed(feed), (error) => { t.ok((/destroyed/u).test(error.message), { message: error.message }) })
	feed.detach()
	const video = M.createVideoFeed()
	video.destroy()
	t.throwsWith(() => M.createVideoFeedReader(video, { format: 'gray', width: 4, height: 4 }), (error) => { t.ok((/destroyed/u).test(error.message), { message: error.message }) })
	t.throwsWith(() => M.getAudioPosition(new SharedArrayBuffer(16)), (error) => { t.ok((/not a feed/u).test(error.message), { message: error.message }) })
	file.close()
})

const isForeign = (t) => (error) => {
	t.equal(error.code, 'ERR_FOREIGN_FEED')
	t.ok((/different copy of @kmamal\/media-decoders/u).test(error.message), { message: error.message })
}

T.test("a feed with another copy's tag is rejected", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('sine.wav'))
	const feed = M.createAudioFeed()
	const video = M.createVideoFeed()
	for (const { buffer } of [ feed, video ]) { new Uint8Array(buffer)[8] ^= 1 }
	t.throwsWith(() => M.getAudioPosition(feed), isForeign(t))
	t.throwsWith(() => M.createAudioFeedReader(feed, { sampleRate: 48000 }), isForeign(t))
	t.throwsWith(() => file.tracks[0].attachFeed(feed), isForeign(t))
	t.throwsWith(() => feed.destroy(), isForeign(t))
	t.throwsWith(() => M.createVideoFeedReader(video, { format: 'gray', width: 4, height: 4 }), isForeign(t))
	t.throwsWith(() => video.destroy(), isForeign(t))
	for (const { buffer } of [ feed, video ]) { new Uint8Array(buffer)[8] ^= 1 }
	M.getAudioPosition(feed)
	feed.destroy()
	video.destroy()
	file.close()
})

T.test("a feed from a second install of the package is rejected", (t) => {
	t.timeout(30e3)
	const copy = Fs.mkdtempSync(Path.join(Os.tmpdir(), 'media-decoders-copy-'))
	try {
		Fs.cpSync(Path.join(root, 'dist'), Path.join(copy, 'dist'), { recursive: true, verbatimSymlinks: true })
		Fs.cpSync(Path.join(root, 'src/javascript'), Path.join(copy, 'src/javascript'), { recursive: true })
		const script = `
			const A = require('./src/javascript/index.js')
			const B = require(${JSON.stringify(Path.join(copy, 'src/javascript/index.js'))})
			const codes = []
			for (const feed of [ B.createAudioFeed(), B.createVideoFeed() ]) {
				try { A.createAudioFeedReader(feed, { sampleRate: 48000 }) } catch (error) { codes.push(error.code) }
				try { A.createAudioFeedReader(feed.buffer, { sampleRate: 48000 }) } catch (error) { codes.push(error.code) }
			}
			B.getAudioPosition(B.createAudioFeed())
			A.open(${JSON.stringify(fixture('sine.wav'))}).then((file) => {
				try { file.tracks[0].attachFeed(B.createAudioFeed()) } catch (error) { codes.push(error.code) }
				file.close()
				process.stdout.write(JSON.stringify(codes))
			})
		`
		const { status, stdout, stderr } = spawnSync(process.execPath, [ '-e', script ], { cwd: root, timeout: 20e3, encoding: 'utf8' })
		t.equal({ status, stderr }, { status: 0, stderr: '' })
		t.equal(JSON.parse(stdout), Array(5).fill('ERR_FOREIGN_FEED'))
	}
	finally {
		Fs.rmSync(copy, { recursive: true, force: true })
	}
})

T.test("a feed destroyed while in use keeps playing", async (t) => {
	t.timeout(10e3)
	const { file, feed } = await attachAudio('sine.wav')
	const reader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	feed.destroy()
	const samples = await readFeed(reader, { limit: 44100 * 2 })
	t.ok(reader.ended)
	t.equal(samples.length, 44100)
	t.ok(peak(samples) > 0.1)
	feed.detach()
	reader.close()
	file.close()
})

T.test("a track can be attached to a feed after its reader closes", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('sine.wav'))
	const track = file.tracks[0]
	const reader = track.createReader()
	await reader.readChannels(11025)
	t.throws(() => track.attachFeed(M.createAudioFeed()))
	reader.close()
	const feed = M.createAudioFeed()
	track.attachFeed(feed)
	const feedReader = M.createAudioFeedReader(feed, { sampleRate: 44100 })
	const channels = [ new Float32Array(1024) ]
	let frames = 0
	while (!feedReader.ended) {
		await feedReader.wait(1024)
		frames += feedReader.readInto(channels)
	}
	t.ok(frames > 0.7 * 44100 && frames <= 0.75 * 44100 + 1024, { frames })
	feedReader.close()
	file.close()
})
