import Fs from 'node:fs'
import Path from 'node:path'
import { fileURLToPath } from 'node:url'

export const root = Path.resolve(Path.dirname(fileURLToPath(import.meta.url)), '../..')

export const fixture = (name) => Path.join(root, 'tests/fixtures', name)

export const sleep = (ms) => new Promise((resolve) => { setTimeout(resolve, ms) })

export const frameNumber = (frame) => Math.round((frame.planes[0][0] - 16) / 10)

export const readAll = async (reader, limit = Infinity) => {
	const frames = []
	while (frames.length < limit) {
		const frame = await reader.read()
		if (!frame) { break }
		frames.push({
			timestamp: frame.timestamp,
			duration: frame.duration,
			segment: frame.segment,
			number: frameNumber(frame),
			luma: frame.planes[0][0],
		})
		reader.release(frame)
	}
	return frames
}

export const readSegment = async (reader, segment) => {
	for (;;) {
		const frame = await reader.read()
		if (!frame || frame.segment === segment) { return frame }
		reader.release(frame)
	}
}

export const near = (a, b, tolerance = 1e-6) => Math.abs(a - b) <= tolerance

export const wav = (rate, frames, sample, channels = 1) => {
	const size = frames * channels * 2
	const bytes = Buffer.alloc(44 + size)
	bytes.write('RIFF', 0)
	bytes.writeUInt32LE(36 + size, 4)
	bytes.write('WAVE', 8)
	bytes.write('fmt ', 12)
	bytes.writeUInt32LE(16, 16)
	bytes.writeUInt16LE(1, 20)
	bytes.writeUInt16LE(channels, 22)
	bytes.writeUInt32LE(rate, 24)
	bytes.writeUInt32LE(rate * channels * 2, 28)
	bytes.writeUInt16LE(channels * 2, 32)
	bytes.writeUInt16LE(16, 34)
	bytes.write('data', 36)
	bytes.writeUInt32LE(size, 40)
	if (sample) {
		for (let i = 0; i < frames; i++) {
			for (let c = 0; c < channels; c++) {
				bytes.writeInt16LE(Math.round(sample(i, c)), 44 + (i * channels + c) * 2)
			}
		}
	}
	return bytes
}

export const multichannelWav = (rate, seconds, channels) => wav(rate, rate * seconds, (i, c) => 1000 * (c + 1) * Math.sin(i / 10), channels)

export const corrupt = (name, at) => {
	const bytes = new Uint8Array(Fs.readFileSync(fixture(name)))
	const offset = Math.floor(bytes.length * at)
	for (let i = 0; i < 24; i++) { bytes[offset + i] ^= 0xff }
	return bytes
}

export const truncate = (name, at) => {
	const bytes = Fs.readFileSync(fixture(name))
	return bytes.subarray(0, Math.floor(bytes.length * at))
}

export const brokenOpus = () => {
	const bytes = Fs.readFileSync(fixture('short-audio.webm'))
	bytes[bytes.indexOf('OpusHead') + 18] = 255
	return bytes
}

export const settle = () => new Promise((resolve) => { setImmediate(resolve) })

export const threadCount = () => Number(Fs.readFileSync('/proc/self/status', 'utf8').match(/^Threads:\s+(?<count>\d+)/mu).groups.count)
