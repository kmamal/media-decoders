import T from '@kmamal/testing'
import M from '../src/javascript/index.js'
import { fixture, sleep } from './helpers/common.mjs'

const seed = Number(process.env.MEDIA_DECODERS_STRESS_SEED ?? Math.floor(Math.random() * 2 ** 32))
const steps = Number(process.env.MEDIA_DECODERS_STRESS_STEPS ?? 400)

const FIXTURES = [ 'vp9.webm', 'h264.mp4', 'late-video.webm', 'sine.ogg', 'short-audio.webm' ]
const GRAY = { format: 'gray', width: 32, height: 24 }

const random = (initial) => {
	let state = initial
	return () => {
		state = (state + 0x6D2B79F5) | 0
		let x = Math.imul(state ^ (state >>> 15), 1 | state)
		x ^= x + Math.imul(x ^ (x >>> 7), 61 | x)
		return ((x ^ (x >>> 14)) >>> 0) / 2 ** 32
	}
}

T.test(`random operations on files, feeds and readers (seed ${seed})`, async (t) => {
	t.timeout(60e3)
	const rand = random(seed)
	const int = (n) => Math.floor(rand() * n)
	const pick = (list) => list[int(list.length)]

	const files = []
	const feeds = [
		...Array.from({ length: 2 }, () => ({ kind: 'audio', handle: M.createAudioFeed(), file: null, track: null, reader: null })),
		...Array.from({ length: 2 }, () => ({ kind: 'video', handle: M.createVideoFeed(), file: null, track: null, reader: null })),
	]
	const pending = []
	const failures = []
	const log = []
	const watch = (promise) => {
		pending.push(promise.catch((error) => {
			if (error.code === 'ERR_READER_CLOSED' || error.code === 'ERR_FILE_CLOSED') { return }
			failures.push({ step: log.length, error })
		}))
	}

	const busy = (entry, track) => entry.readers.has(track) || feeds.some((feed) => feed.file === entry && feed.track === track)
	const busyTracks = (entry) => entry.file.tracks.filter((track) => busy(entry, track))
	const freeTracks = (entry, kind) => entry.file.tracks.filter((track) => track.type === kind && track.decodable && !busy(entry, track))
	const unbind = (feed) => {
		feed.file = null
		feed.track = null
	}

	const closeFile = (entry) => {
		entry.file.close()
		for (const feed of feeds) {
			if (feed.file === entry) { unbind(feed) }
		}
		entry.readers.clear()
		files.splice(files.indexOf(entry), 1)
	}

	const closeTrackReader = (entry, track) => {
		entry.readers.get(track).close()
		entry.readers.delete(track)
	}

	const readTrack = (reader, { type }) => {
		watch(type === 'video'
			? reader.read().then((frame) => { if (frame) { reader.release(frame) } })
			: reader.readChannels(2400))
	}

	const readFeed = (feed) => {
		const { reader } = feed
		if (feed.kind === 'audio') {
			reader.readInto([ new Float32Array(256), new Float32Array(256) ], { rate: 0.5 + rand() })
			if (rand() < 0.3) { watch(reader.wait(128)) }
			return
		}
		if (!feed.sampled) {
			const frame = reader.tryRead()
			if (frame) { reader.release(frame) }
			if (rand() < 0.3) { watch(reader.wait()) }
			return
		}
		const audio = feeds.find((x) => x.kind === 'audio' && x.file && x.file === feed.file)
		const position = audio ? M.getAudioPosition(audio.handle, int(4800)) : { time: rand() * 3 }
		reader.at(position)
	}

	const actions = [
		{
			name: 'open',
			weight: 1,
			allowed: () => files.length < 3,
			run: async () => {
				const name = pick(FIXTURES)
				const file = await M.open(fixture(name))
				file.on('decodeError', ({ error }) => {
					if (error.fatal) { failures.push({ step: log.length, error }) }
				})
				files.push({ file, readers: new Map() })
				return name
			},
		},
		{
			name: 'close file',
			weight: 1,
			allowed: () => files.length > 0,
			run: () => { closeFile(pick(files)) },
		},
		{
			name: 'seek',
			weight: 3,
			allowed: () => files.length > 0,
			run: () => {
				const time = rand() * 3 - 0.2
				pick(files).file.seek(time)
				return time
			},
		},
		{
			name: 'loop',
			weight: 2,
			allowed: () => files.length > 0,
			run: () => {
				const loop = rand() < 0.5
				pick(files).file.setLoop(loop)
				return loop
			},
		},
		{
			name: 'attach',
			weight: 3,
			allowed: () => files.length > 0 && feeds.some((feed) => !feed.file),
			run: () => {
				const feed = pick(feeds.filter((x) => !x.file))
				const entry = pick(files)
				const tracks = freeTracks(entry, feed.kind)
				const silent = feed.kind === 'audio' && !feeds.some((x) => x.file === entry && x.track === null)
				const choices = silent ? [ ...tracks, null ] : tracks
				if (choices.length === 0) { return 'skipped' }
				const track = pick(choices)
				if (track) { track.attachFeed(feed.handle) }
				else { entry.file.attachSilentFeed(feed.handle) }
				feed.file = entry
				feed.track = track
				return `${feed.kind} ${track?.index ?? 'silent'}`
			},
		},
		{
			name: 'claim busy track',
			weight: 1,
			allowed: () => files.some((entry) => busyTracks(entry).length > 0),
			run: () => {
				const entry = pick(files.filter((x) => busyTracks(x).length > 0))
				const track = pick(busyTracks(entry))
				const feed = track.type === 'audio' ? M.createAudioFeed() : M.createVideoFeed()
				const viaReader = rand() < 0.5
				try {
					if (viaReader) { track.createReader(track.type === 'audio' ? { sampleRate: 48000 } : GRAY) }
					else { track.attachFeed(feed) }
					throw new Error(`track ${track.index} is not busy`)
				}
				catch (error) {
					if (error.code !== 'ERR_TRACK_BUSY') { throw error }
				}
				finally {
					feed.destroy()
				}
				return `${viaReader ? 'reader' : 'attach'} ${track.index}`
			},
		},
		{
			name: 'detach',
			weight: 2,
			allowed: () => feeds.some((feed) => feed.file),
			run: () => {
				const feed = pick(feeds.filter((x) => x.file))
				feed.handle.detach()
				unbind(feed)
			},
		},
		{
			name: 'open feed reader',
			weight: 2,
			allowed: () => feeds.some((feed) => !feed.reader),
			run: () => {
				const feed = pick(feeds.filter((x) => !x.reader))
				feed.sampled = feed.kind === 'video' && rand() < 0.5
				feed.reader = feed.kind === 'audio'
					? M.createAudioFeedReader(pick([ feed.handle, feed.handle.buffer ]), { sampleRate: pick([ 22050, 44100, 48000 ]), buffer: 0.1 + rand() * 0.5 })
					: (feed.sampled ? M.createVideoFeedSampler : M.createVideoFeedReader)(pick([ feed.handle, feed.handle.buffer ]), { ...GRAY, frames: 2 + int(3) })
				return feed.kind === 'video' ? feed.sampled ? 'sampler' : 'reader' : undefined
			},
		},
		{
			name: 'close feed reader',
			weight: 1,
			allowed: () => feeds.some((feed) => feed.reader),
			run: () => {
				const feed = pick(feeds.filter((x) => x.reader))
				feed.reader.close()
				feed.reader = null
			},
		},
		{
			name: 'read feed',
			weight: 6,
			allowed: () => feeds.some((feed) => feed.reader),
			run: () => {
				readFeed(pick(feeds.filter((x) => x.reader)))
			},
		},
		{
			name: 'open track reader',
			weight: 2,
			allowed: () => files.length > 0,
			run: () => {
				const entry = pick(files)
				const kind = pick([ 'audio', 'video' ])
				const tracks = freeTracks(entry, kind)
				if (tracks.length === 0) { return 'skipped' }
				const track = pick(tracks)
				const reader = kind === 'audio'
					? track.createReader({ sampleRate: 48000 })
					: track.createReader({ ...GRAY, frames: 2 + int(3) })
				entry.readers.set(track, reader)
				return `${kind} ${track.index}`
			},
		},
		{
			name: 'close track reader',
			weight: 1,
			allowed: () => files.some((entry) => entry.readers.size > 0),
			run: () => {
				const entry = pick(files.filter((x) => x.readers.size > 0))
				closeTrackReader(entry, pick([ ...entry.readers.keys() ]))
			},
		},
		{
			name: 'read track',
			weight: 4,
			allowed: () => files.some((entry) => entry.readers.size > 0),
			run: () => {
				const entry = pick(files.filter((x) => x.readers.size > 0))
				const track = pick([ ...entry.readers.keys() ])
				readTrack(entry.readers.get(track), track)
			},
		},
		{
			name: 'sleep',
			weight: 3,
			allowed: () => true,
			run: async () => {
				const ms = int(30)
				await sleep(ms)
				return ms
			},
		},
	]

	try {
		for (let step = 0; step < steps; step++) {
			const choices = actions.filter((action) => action.allowed())
			const total = choices.reduce((sum, { weight }) => sum + weight, 0)
			let roll = rand() * total
			const action = choices.find(({ weight }) => (roll -= weight) < 0)
			const detail = await action.run()
			log.push(detail === undefined ? action.name : `${action.name} ${detail}`)
			for (const feed of feeds) {
				if (feed.handle.file !== (feed.file?.file ?? null) || feed.handle.track !== (feed.file ? feed.track : null)) {
					throw new Error(`a ${feed.kind} feed reports the wrong file or track`)
				}
			}
		}

		for (const entry of [ ...files ]) { closeFile(entry) }
		for (const feed of feeds) {
			feed.reader?.close()
			feed.handle.destroy()
		}
		await Promise.race([
			Promise.allSettled(pending),
			sleep(10e3).then(() => { throw new Error("pending reads and waits did not settle") }),
		])
	}
	catch (error) {
		failures.push({ step: log.length, error })
	}
	for (const { step, error } of failures) {
		error.message += `\nseed ${seed}, steps before the failure:\n  ${log.slice(Math.max(0, step - 20), step).join('\n  ')}`
	}
	if (failures.length > 0) { throw failures[0].error }
	t.ok(true)
})
