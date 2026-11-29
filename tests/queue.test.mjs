import T from '@kmamal/testing'
import M from '../src/javascript/index.js'
import { fixture, sleep, readAll } from './helpers/common.mjs'

const tracks = (file) => [
	file.tracks.find((x) => x.type === 'video').createReader({ format: 'gray' }),
	file.tracks.find((x) => x.type === 'audio').createReader({ sampleRate: 48000 }),
]

T.test("a full packet queue stalls the other tracks until it drains", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('late-video.webm'), { maxQueuedBytes: 1 })
	const [ video, audio ] = tracks(file)
	let frames = 0
	const reading = (async () => {
		let block
		while ((block = await audio.readChannels(4800))) { frames += block.frames }
	})()
	let done = false
	reading.then(() => { done = true })
	await sleep(300)
	t.ok(!done)
	t.ok(frames < 120000, { frames })
	const images = await readAll(video)
	await reading
	t.equal(images.length, 21)
	t.equal(frames, 120000)
	file.close()
})

T.test("a lasting stall is emitted once as a stall event, naming the full track", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('late-video.webm'), { maxQueuedBytes: 1 })
	const stalls = []
	const errors = []
	const all = []
	file.on('stall', (event) => { stalls.push(event) })
	file.on('*', (type, event) => { all.push([ type, event.type ]) })
	file.on('decodeError', ({ error }) => { errors.push(error) })
	const [ video, audio ] = tracks(file)
	const reading = (async () => {
		let frames = 0
		let block
		while ((block = await audio.readChannels(4800))) { frames += block.frames }
		return frames
	})()
	while (stalls.length === 0) { await sleep(50) }
	t.equal(Object.keys(stalls[0]).sort(), [ 'track', 'type' ])
	t.equal(stalls[0].type, 'stall')
	t.equal(stalls[0].track, file.tracks.find((x) => x.type === 'video'))
	await sleep(1500)
	t.equal(stalls.length, 1)
	const images = await readAll(video)
	t.equal(await reading, 120000)
	t.equal(images.length, 21)
	t.equal(stalls.length, 1)
	t.equal(all, [ [ 'stall', 'stall' ] ])
	t.equal(errors, [])
	file.close()
})

T.test("a stall names the audio track when the audio is not read", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('late-video.webm'), { maxQueuedBytes: 1 })
	const stalls = []
	const errors = []
	file.on('stall', (event) => { stalls.push(event) })
	file.on('decodeError', ({ error }) => { errors.push(error) })
	const [ video, audio ] = tracks(file)
	const showing = readAll(video)
	while (stalls.length === 0) { await sleep(50) }
	t.equal(stalls[0].track, file.tracks.find((x) => x.type === 'audio'))
	let frames = 0
	let block
	while ((block = await audio.readChannels(4800))) { frames += block.frames }
	t.equal(frames, 120000)
	t.equal((await showing).length, 21)
	t.equal(stalls.length, 1)
	t.equal(errors, [])
	file.close()
})

T.test("tracks read together report no stall", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('late-video.webm'), { maxQueuedBytes: 1 })
	const events = []
	file.on('*', (type) => { events.push(type) })
	const [ video, audio ] = tracks(file)
	const reading = (async () => {
		let frames = 0
		let block
		while ((block = await audio.readChannels(4800))) { frames += block.frames }
		return frames
	})()
	const images = await readAll(video)
	t.equal(await reading, 120000)
	t.equal(images.length, 21)
	t.equal(events, [])
	file.close()
})

T.test("unbounded packet queues let the tracks be read one after the other", async (t) => {
	t.timeout(10e3)
	const file = await M.open(fixture('late-video.webm'), { maxQueuedBytes: Infinity })
	const [ video, audio ] = tracks(file)
	let frames = 0
	while (frames < 120000) {
		const block = await audio.readChannels(4800)
		frames += block.frames
	}
	t.equal(frames, 120000)
	const images = await readAll(video)
	t.equal(images.length, 21)
	t.equal(await audio.readChannels(4800), null)
	file.close()
})

T.test("a slow video reader does not hold up the audio", async (t) => {
	t.timeout(20e3)
	const file = await M.open(fixture('late-video.webm'))
	const video = file.tracks.find((x) => x.type === 'video').createReader({ format: 'rgba', width: 4096, height: 4096, maxThreads: 1 })
	const audio = file.tracks.find((x) => x.type === 'audio').createReader({ sampleRate: 48000 })
	let images = 0
	const showing = (async () => {
		let frame
		while ((frame = await video.read())) {
			images += 1
			video.release(frame)
		}
	})()
	let frames = 0
	while (frames < 96000) {
		const block = await audio.readChannels(4800)
		frames += block.frames
	}
	t.ok(images < 10, { images })
	await showing
	t.equal(images, 21)
	file.close()
})
