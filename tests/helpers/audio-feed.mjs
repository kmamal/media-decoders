import M from '../../src/javascript/index.js'
import { fixture, sleep } from './common.mjs'

export const readFeed = async (reader, options = {}) => {
	const { limit = Infinity, block = 128, rate = 1, preservesPitch = false, onBlock } = options
	const channels = [ new Float32Array(block), new Float32Array(block) ]
	const chunks = []
	let length = 0
	while (length < limit) {
		const size = Math.min(block, limit - length)
		await reader.wait(size, { rate, preservesPitch })
		const count = reader.readInto(channels.map((channel) => channel.subarray(0, size)), { rate, preservesPitch })
		if (count > 0) {
			chunks.push(channels[0].slice(0, count))
			length += count
		}
		onBlock?.(count)
		if (reader.ended) { break }
		if (count === 0) { await sleep(1) }
	}
	const result = new Float32Array(length)
	let offset = 0
	for (const chunk of chunks) {
		result.set(chunk, offset)
		offset += chunk.length
	}
	return result
}

export const maxDifference = (a, b, offset = 0) => {
	let max = 0
	const length = Math.min(a.length, b.length - offset)
	for (let i = 0; i < length; i++) { max = Math.max(max, Math.abs(a[i] - b[i + offset])) }
	return max
}

export const peak = (samples, from = 0, to = samples.length) => {
	let max = 0
	for (let i = from; i < to; i++) { max = Math.max(max, Math.abs(samples[i])) }
	return max
}

export const attachAudio = async (name, options) => {
	const file = await M.open(fixture(name), options)
	const feed = M.createAudioFeed()
	file.tracks.find((track) => track.type === 'audio').attachFeed(feed)
	return { file, feed }
}

export const openTwoTracks = async () => {
	const file = await M.open(fixture('two-audio.mov'))
	const tracks = file.tracks.filter((track) => track.type === 'audio')
	return { file, tracks }
}
