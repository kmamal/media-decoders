import T from '@kmamal/testing'
import Fs from 'node:fs'
import M from '../src/javascript/index.js'
import { fixture, frameNumber, readAll, readSegment, near, sleep } from './helpers/common.mjs'

const VFR_NUMBERS = [ 0, 2, 4, 6, 7, 8, 11, 12, 14, 15, 16, 18, 19 ]

const vfrExpected = () => VFR_NUMBERS.map((number, index) => {
	const next = VFR_NUMBERS[index + 1] ?? 20
	return { number, timestamp: number / 10, duration: (next - number) / 10 }
})

const checkFrames = (t, frames, details) => {
	const expected = vfrExpected()
	t.equal(frames.map((x) => x.number), expected.map((x) => x.number), details)
	frames.forEach((frame, index) => {
		t.ok(near(frame.timestamp, expected[index].timestamp, 1e-3), { ...details, index, timestamp: frame.timestamp })
		t.ok(near(frame.duration, expected[index].duration, 1e-3), { ...details, index, duration: frame.duration })
	})
}

for (const name of [ 'vfr.webm', 'vfr.mp4' ]) {
	T.test(`${name} frames last until the next timestamp`, async (t) => {
		t.timeout(10e3)
		if (name === 'vfr.mp4' && !M.availableCodecs.includes('h264')) { return }
		for (const maxThreads of [ 1, 2, 4 ]) {
			const file = await M.open(fixture(name))
			const reader = file.tracks[0].createReader({ format: 'gray', maxThreads })
			checkFrames(t, await readAll(reader), { maxThreads })
			t.equal(reader.ended, true)
			file.close()
		}
	})

	T.test(`${name} steps one frame at a time`, async (t) => {
		t.timeout(10e3)
		if (name === 'vfr.mp4' && !M.availableCodecs.includes('h264')) { return }
		const file = await M.open(fixture(name))
		const reader = file.tracks[0].createReader({ format: 'gray' })
		let frame = await reader.read()
		const frames = [ { number: frameNumber(frame), timestamp: frame.timestamp, duration: frame.duration } ]
		for (let i = 1; i < VFR_NUMBERS.length; i++) {
			const segment = file.seek(frame.timestamp + frame.duration)
			reader.release(frame)
			frame = await readSegment(reader, segment)
			frames.push({ number: frameNumber(frame), timestamp: frame.timestamp, duration: frame.duration })
		}
		checkFrames(t, frames, {})
		reader.release(frame)
		t.equal(await reader.read(), null)
		t.equal(reader.ended, true)
		file.close()
	})

	T.test(`${name} decodeFrame`, async (t) => {
		t.timeout(10e3)
		if (name === 'vfr.mp4' && !M.availableCodecs.includes('h264')) { return }
		for (const [ time, number ] of [ [ 0, 0 ], [ 0.15, 0 ], [ 0.25, 2 ], [ 1.05, 8 ], [ 1.95, 19 ], [ 2.5, 19 ] ]) {
			const frame = await M.decodeFrame(fixture(name), time, { format: 'gray' })
			t.equal(frameNumber(frame), number, { time })
			const expected = vfrExpected().find((x) => x.number === number)
			t.ok(near(frame.timestamp, expected.timestamp, 1e-3), { time, timestamp: frame.timestamp })
			t.ok(near(frame.duration, expected.duration, 1e-3), { time, duration: frame.duration })
		}
	})
}

T.test("decodeFrame of the last frame", async (t) => {
	t.timeout(10e3)
	for (const maxThreads of [ 1, 2 ]) {
		for (const time of [ 1.95, 100 ]) {
			const frame = await M.decodeFrame(fixture('vp9.webm'), time, { format: 'gray', maxThreads })
			t.equal(frameNumber(frame), 19, { maxThreads, time })
			t.ok(near(frame.timestamp, 1.9, 1e-3), { maxThreads, time })
			t.ok(near(frame.duration, 0.1, 1e-3), { maxThreads, time })
		}
	}
})

const stalledFrontier = async (bytes, cut, maxThreads) => {
	const source = M.createByteSource()
	source.push(0, bytes.subarray(0, cut))
	const file = await M.open(source)
	const reader = file.tracks[0].createReader({ format: 'gray', maxThreads, frames: 200 })
	let last = null
	for (;;) {
		const frame = await Promise.race([ reader.read(), sleep(1000).then(() => null) ])
		if (!frame) { break }
		last = frame.timestamp
		reader.release(frame)
	}
	file.close()
	return last
}

T.test("a frame is published without waiting for the next frame to decode", async (t) => {
	t.timeout(30e3)
	const bytes = Fs.readFileSync(fixture('long.webm'))
	for (const fraction of [ 0.6, 0.75 ]) {
		const cut = Math.floor(bytes.length * fraction)
		const single = await stalledFrontier(bytes, cut, 1)
		const framed = await stalledFrontier(bytes, cut, 2)
		t.ok(single > 5, { cut, single })
		t.equal(framed, single, { cut })
	}
})
