import T from '@kmamal/testing'
import Fs from 'node:fs'
import M from '../src/javascript/index.js'
import { fixture, sleep, readAll } from './helpers/common.mjs'

const CHUNK = 4096

const sequentialSource = (bytes) => {
	const requests = []
	const source = M.createByteSource()
	source.on('request', ({ offset }) => { requests.push(offset) })
	;(async () => {
		for (let offset = 0; offset < bytes.length; offset += CHUNK) {
			await sleep(0)
			source.push(offset, bytes.subarray(offset, offset + CHUNK))
		}
		source.end()
	})()
	return { source, requests }
}

const rangedSource = (bytes, options = {}) => {
	const requests = []
	let generation = 0
	let source = null
	const load = async (offset) => {
		const current = ++generation
		source.restart(offset)
		for (let position = offset; position < bytes.length; position += CHUNK) {
			await sleep(0)
			if (current !== generation || source.closed) { return }
			if (!source.push(position, bytes.subarray(position, position + CHUNK))) {
				try { await source.drain() }
				catch { return }
			}
		}
		if (current === generation && !source.closed) { source.end() }
	}
	source = M.createByteSource({
		size: bytes.length,
		window: {},
		...options,
	})
	source.on('request', ({ offset }) => {
		requests.push(offset)
		load(offset)
	})
	load(0)
	return { source, requests }
}

for (const name of [ 'vp9.webm', 'vp9.mp4', 'big-tail.mp4' ]) {
	T.test(`sequential ${name}`, async (t) => {
		t.timeout(20e3)
		const bytes = Fs.readFileSync(fixture(name))
		const { source } = sequentialSource(bytes)
		const file = await M.open(source)
		const frames = await readAll(file.tracks[0].createReader({ format: 'gray' }))
		t.equal(frames.length, name === 'big-tail.mp4' ? 30 : 20)
		file.close()
	})

	T.test(`ranged ${name}`, async (t) => {
		t.timeout(20e3)
		const bytes = Fs.readFileSync(fixture(name))
		const { source, requests } = rangedSource(bytes)
		const file = await M.open(source)
		const frames = await readAll(file.tracks[0].createReader({ format: 'gray' }))
		t.equal(frames.length, name === 'big-tail.mp4' ? 30 : 20)
		if (name === 'big-tail.mp4') {
			t.ok(requests.length >= 2, { requests })
			t.ok(requests[0] > bytes.length - 2000, { requests })
		}
		file.close()
	})
}

T.test("ranged source with a small window", async (t) => {
	t.timeout(20e3)
	const bytes = Fs.readFileSync(fixture('big-tail.mp4'))
	const { source } = rangedSource(bytes, { window: { ahead: 32 * 1024, behind: 16 * 1024 } })
	const file = await M.open(source)
	const reader = file.tracks[0].createReader({ format: 'gray' })
	const frames = await readAll(reader)
	t.equal(frames.length, 30)
	const buffered = source.bufferedRanges.reduce((sum, [ start, end ]) => sum + end - start, 0)
	t.ok(buffered < bytes.length / 2, { buffered })
	file.close()
})

T.test("ranged source that skips past its full window", async (t) => {
	t.timeout(20e3)
	const wav = Fs.readFileSync(fixture('sine.wav'))
	const dataOffset = wav.indexOf('data', 12)
	const junk = Buffer.alloc(8 + 200000)
	junk.write('junk', 0)
	junk.writeUInt32LE(200000, 4)
	const bytes = Buffer.concat([ wav.subarray(0, dataOffset), junk, wav.subarray(dataOffset) ])
	bytes.writeUInt32LE(bytes.length - 8, 4)

	const source = M.createByteSource({
		size: bytes.length,
		window: { ahead: 64 * 1024, behind: 16 * 1024 },
	})
	source.on('request', () => {})
	let offset = 0
	while (source.push(offset, bytes.subarray(offset, offset + CHUNK))) { offset += CHUNK }
	offset += CHUNK
	;(async () => {
		await source.drain()
		for (; offset < bytes.length; offset += CHUNK) {
			if (!source.push(offset, bytes.subarray(offset, offset + CHUNK))) {
				await source.drain()
			}
		}
		source.end()
	})()

	const file = await M.open(source)
	const reader = file.tracks[0].createReader()
	let frames = 0
	for (;;) {
		const chunk = await reader.readChannels(4410)
		if (!chunk) { break }
		frames += chunk.frames
	}
	t.equal(frames, 44100)
	file.close()
})

T.test("a source that fails during open rejects with its own message", async (t) => {
	t.timeout(20e3)
	for (const [ name, length, size ] of [
		[ 'sine.ogg', 600, true ],
		[ 'sine.m4a', 600, true ],
		[ 'sine.flac', 600, true ],
		[ 'sine.mp3', 600, true ],
		[ 'vp9.webm', 200, false ],
	]) {
		const bytes = Fs.readFileSync(fixture(name))
		const source = M.createByteSource(size ? { size: bytes.length } : {})
		source.push(0, bytes.subarray(0, length))
		setTimeout(() => { source.fail("network down") }, 50)
		await t.throwsWithAsync(() => M.open(source), (error) => {
			t.equal({ name, code: error.code, errno: error.errno, message: error.message }, { name, code: 'ERR_OPEN', errno: -5, message: "network down" })
		})
	}
})

T.test("closing a file closes its byte source", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('sine.wav'))
	const source = M.createByteSource({ size: bytes.length, window: {} })
	source.push(0, bytes)
	source.end()
	const file = await M.open(source)
	file.close()
	t.ok(source.closed)
	const calls = {
		push: () => source.push(0, bytes),
		restart: () => source.restart(0),
		end: () => source.end(),
		fail: () => source.fail("network down"),
		setSize: () => source.setSize(bytes.length),
	}
	for (const [ name, call ] of Object.entries(calls)) {
		t.throwsWith(call, (error) => { t.equal({ name, code: error.code }, { name, code: 'ERR_SOURCE_CLOSED' }) })
	}
	source.close()
	await t.throwsWithAsync(() => source.drain(), (error) => { t.equal(error.code, 'ERR_SOURCE_CLOSED') })
})

T.test("a failed open closes its byte source", async (t) => {
	t.timeout(10e3)
	const source = M.createByteSource()
	source.push(0, new Uint8Array(1024))
	source.end()
	await t.throwsAsync(() => M.open(source))
	t.ok(source.closed)
	await t.throwsWithAsync(() => source.drain(), (error) => { t.equal(error.code, 'ERR_SOURCE_CLOSED') })
})

T.test("byte source arguments are validated", (t) => {
	const options = [
		[ null, TypeError ],
		[ { size: -1 }, RangeError ],
		[ { size: 1.5 }, TypeError ],
		[ { size: null }, TypeError ],
		[ { size: 2 ** 53 }, RangeError ],
		[ { window: null }, TypeError ],
		[ { window: true }, TypeError ],
		[ { window: { ahead: 0 } }, RangeError ],
		[ { window: { ahead: '1' } }, TypeError ],
		[ { window: { behind: -1 } }, RangeError ],
		[ { window: { behind: Infinity } }, TypeError ],
	]
	for (const [ value, type ] of options) {
		t.throwsWith(() => M.createByteSource(value), (error) => { t.equal({ value, name: error.name }, { value, name: type.name }) })
	}
	t.equal(M.createByteSource({ size: 0, window: { ahead: 1, behind: 1 } }).size, 0)
	t.equal(M.createByteSource().window, null)
	t.equal(M.createByteSource({ window: {} }).window, { ahead: 16 * 1024 * 1024, behind: 4 * 1024 * 1024 })
	t.equal(M.createByteSource({ window: { ahead: 5 } }).window, { ahead: 5, behind: 4 * 1024 * 1024 })

	const source = M.createByteSource()
	const calls = [
		[ 'push offset', () => source.push(-1, new Uint8Array(1)), RangeError ],
		[ 'push offset type', () => source.push('0', new Uint8Array(1)), TypeError ],
		[ 'push bytes', () => source.push(0, 16), TypeError ],
		[ 'push bytes array', () => source.push(0, [ 1, 2 ]), TypeError ],
		[ 'restart', () => source.restart(-1), RangeError ],
		[ 'restart type', () => source.restart(0.5), TypeError ],
		[ 'setSize', () => source.setSize(-1), RangeError ],
		[ 'setSize type', () => source.setSize(undefined), TypeError ],
		[ 'fail', () => source.fail(new Error("x")), TypeError ],
	]
	for (const [ name, call, type ] of calls) {
		t.throwsWith(call, (error) => { t.equal({ name, error: error.name }, { name, error: type.name }) })
	}
	t.equal(source.bufferedRanges, [])
	source.push(0, new SharedArrayBuffer(4))
	source.push(4, new DataView(new ArrayBuffer(4)))
	t.equal(source.bufferedRanges, [ [ 0, 8 ] ])
	source.fail()
	source.close()
})

T.test("byte source size and buffered ranges", (t) => {
	const source = M.createByteSource()
	t.equal(source.size, null)
	t.equal(source.bufferedRanges, [])
	source.push(0, new Uint8Array(100))
	source.push(200, new Uint8Array(50))
	t.equal(source.bufferedRanges, [ [ 0, 100 ], [ 200, 250 ] ])
	source.end()
	t.equal(source.size, 250)
	source.setSize(1000)
	t.equal(source.size, 1000)
	t.equal(M.createByteSource({ size: 42 }).size, 42)
	let closes = 0
	source.on('close', () => { closes += 1 })
	source.close()
	t.throwsWith(() => source.close(), (error) => { t.equal(error.code, 'ERR_SOURCE_CLOSED') })
	t.equal(closes, 1)
	t.equal(source.size, null)
	t.equal(source.bufferedRanges, [])
	t.throwsWith(() => source.on('drain', () => {}), (error) => { t.ok((/closed/u).test(error.message), { message: error.message }) })
})

T.test("byte source emits drain once it has room again", async (t) => {
	t.timeout(10e3)
	const bytes = Fs.readFileSync(fixture('sine.wav'))
	const source = M.createByteSource({ size: bytes.length, window: { ahead: 16 * 1024, behind: 4 * 1024 } })
	const events = []
	let offset = 0
	const pushMore = () => {
		while (offset < bytes.length) {
			const more = source.push(offset, bytes.subarray(offset, offset + 4096))
			offset += 4096
			if (!more) { return }
		}
		source.end()
	}
	source.on('drain', (event) => {
		events.push(event)
		pushMore()
	})
	source.on('request', () => {})
	pushMore()
	const file = await M.open(source)
	const reader = file.tracks[0].createReader()
	while (await reader.readChannels(44100)) { continue }
	t.ok(events.length > 0)
	t.equal(events[0], { type: 'drain' })
	file.close()
})
