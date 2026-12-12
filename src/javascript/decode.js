const { bindings, codedError } = require('./common')
const { checkOptions, checkSignal, checkNumber, checkInteger, parseAudioReaderOptions, parseVideoReaderOptions } = require('./options')
const { parseSource } = require('./byte-source')
const { openParsed, bestTrack, openReader, seekBefore } = require('./media-file')


const fileScope = async function * (parsed, signal, body) {
	const file = await openParsed(parsed, { signal })
	const onAbort = () => { file._close() }
	signal?.addEventListener('abort', onAbort, { once: true })
	try {
		signal?.throwIfAborted()
		for await (const value of body(file)) {
			signal?.throwIfAborted()
			yield value
		}
		signal?.throwIfAborted()
	}
	catch (error) {
		signal?.throwIfAborted()
		throw error
	}
	finally {
		signal?.removeEventListener('abort', onAbort)
		file._close()
	}
}

const firstValue = async (iterator) => {
	try {
		const { value } = await iterator.next()
		return value ?? null
	}
	finally {
		await iterator.return()
	}
}

const pickTrack = (file, type, selectTrack) => {
	if (selectTrack === undefined) {
		const best = bestTrack(file, type)
		if (best) { return best }
		const tracks = file.tracks.filter((track) => track.type === type)
		if (tracks.length === 0) { throw codedError('ERR_NO_TRACK', `no ${type} track`) }
		throw codedError('ERR_NO_DECODER', `no decoder for ${tracks[0].codec}`)
	}
	const tracks = file.tracks.filter((track) => track.type === type)
	if (tracks.length === 0) { throw codedError('ERR_NO_TRACK', `no ${type} track`) }
	const track = selectTrack(tracks)
	if (track === undefined || track === null) { throw codedError('ERR_NO_TRACK', `no ${type} track was chosen`) }
	if (!tracks.includes(track)) { throw new TypeError(`selectTrack must return one of the given ${type} tracks`) }
	if (!track.decodable) { throw codedError('ERR_NO_DECODER', `no decoder for ${track.codec}`) }
	return track
}

const ownInput = (parsed) => {
	if (parsed.input instanceof Uint8Array) { parsed.input = bindings.copyBytes(parsed.input) }
}

const checkRange = (start, end) => {
	checkNumber(start, "start must be a non-negative number", (x) => Number.isFinite(x) && x >= 0)
	if (end !== undefined) { checkNumber(end, "end must be a number greater than start", (x) => Number.isFinite(x) && x > start) }
}

const checkSelectTrack = (selectTrack) => {
	if (selectTrack !== undefined && typeof selectTrack !== 'function') { throw new TypeError("selectTrack must be a function") }
}

// The file's thread decodes up to this many frames ahead (about 22 seconds at 48 kHz) while the JS thread copies them into the result.
// If the JS thread stays blocked once that much is waiting, the decode stalls until it is free again.
const DECODE_BUFFER_FRAMES = 1 << 20
const DECODE_CHUNK_FRAMES = 65536

class DecodedAudioBuilder {
	constructor (channels, interleaved, capacity) {
		this._channels = channels
		this._interleaved = interleaved
		this._width = interleaved ? channels : 1
		this._buffers = Array.from({ length: interleaved ? 1 : channels }, () => new ArrayBuffer(capacity * this._width * 4))
		this.capacity = capacity
		this.frames = 0
	}

	reserve (count) {
		if (this.frames + count <= this.capacity) { return }
		this.capacity = Math.max(this.frames + count, this.capacity * 2)
		this._buffers = this._buffers.map((buffer) => buffer.transfer(this.capacity * this._width * 4))
	}

	views (count) {
		const length = Math.min(count, this.capacity - this.frames)
		return this._buffers.map((buffer) => new Float32Array(buffer, this.frames * this._width * 4, length * this._width))
	}

	result () {
		const buffers = this._buffers.map((buffer) => this.frames === this.capacity ? buffer : buffer.transfer(this.frames * this._width * 4))
		const arrays = buffers.map((buffer) => new Float32Array(buffer))
		return this._interleaved
			? { data: arrays[0], channels: this._channels }
			: { channels: arrays }
	}
}

const readAudio = async (file, options, interleaved) => {
	const { selectTrack, readerOptions, maxFrames, start, end } = options
	const { sampleRate } = readerOptions
	const track = pickTrack(file, 'audio', selectTrack)
	const rate = sampleRate ?? track.sampleRate
	const first = Math.round(start * rate)
	const last = end === undefined ? Infinity : Math.max(first, Math.round(end * rate))
	const tooLong = (frames) => maxFrames !== undefined && Math.min(frames, end === undefined ? Infinity : end * rate) - start * rate > maxFrames

	const duration = track.duration ?? (file.duration > 0 ? file.duration : 0)
	if (tooLong(duration * rate)) { throw codedError('ERR_TOO_LONG', "the decoded audio is too long") }

	const expected = duration > 0 ? Math.max(0, Math.ceil(Math.min(duration * rate, last) - first)) : 0
	const reader = openReader(track, { ...readerOptions, sampleRate: rate, buffer: Math.min(DECODE_BUFFER_FRAMES, Math.max(DECODE_CHUNK_FRAMES, expected)) })
	const { channels } = reader
	const output = new DecodedAudioBuilder(channels, interleaved, expected || DECODE_CHUNK_FRAMES)
	let segment = seekBefore(track, start, duration)

	const read = (into) => {
		if (!into) {
			return interleaved
				? reader.readInterleaved(DECODE_CHUNK_FRAMES)
				: reader.readChannels(DECODE_CHUNK_FRAMES)
		}
		return interleaved
			? reader.readInterleavedInto(into[0])
			: reader.readChannelsInto(into)
	}

	let position = null
	while (position === null || position < last) {
		const direct = position !== null && position >= first && output.frames < output.capacity
		let block
		try {
			block = await read(direct ? output.views(Math.min(DECODE_CHUNK_FRAMES, last - position)) : null)
		}
		catch (error) {
			if (position === null) { throw error }
			break
		}
		if (!block) {
			if (position !== null || segment === 0) { break }
			segment = file.seek(0)
			continue
		}
		if (direct) {
			output.frames += block.frames
		}
		else {
			if (block.segment < segment) { continue }
			position ??= Math.round(block.timestamp * rate)
			const from = Math.max(0, first - position)
			const to = Math.min(block.frames, last - position)
			if (to > from) {
				output.reserve(to - from)
				const views = output.views(to - from)
				if (interleaved) { views[0].set(block.data.subarray(from * channels, to * channels)) }
				else { views.forEach((view, i) => { view.set(block.channels[i].subarray(from, to)) }) }
				output.frames += to - from
			}
		}
		position += block.frames
		if (tooLong(position)) { throw codedError('ERR_TOO_LONG', "the decoded audio is too long") }
	}
	if (position === null) { throw codedError('ERR_NO_DATA', "no audio data") }
	return { sampleRate: rate, ...output.result() }
}

const runDecodeAudio = (source, options, interleaved) => {
	checkOptions(options)
	const { selectTrack, sampleRate, channels, maxChannels, maxFrames, start = 0, end, signal } = options
	checkSelectTrack(selectTrack)
	const readerOptions = parseAudioReaderOptions({ sampleRate, channels, maxChannels })
	if (maxFrames !== undefined) { checkInteger(maxFrames, "maxFrames must be a positive integer", (x) => x > 0 && Number.isSafeInteger(x)) }
	checkRange(start, end)
	checkSignal(signal)
	return firstValue(fileScope(parseSource(source), signal, async function * decodeAudioBody (file) {
		yield await readAudio(file, { selectTrack, readerOptions, maxFrames, start, end }, interleaved)
	}))
}

const decodeAudio = (source, options = {}) => runDecodeAudio(source, options, false)

const decodeAudioInterleaved = (source, options = {}) => runDecodeAudio(source, options, true)


const readVideo = (parsed, selectTrack, start, end, readerOptions, signal) => fileScope(parsed, signal, async function * readVideoBody (file) {
	const reader = openReader(pickTrack(file, 'video', selectTrack), readerOptions)
	const segment = start > 0 ? file.seek(start) : 0
	for (;;) {
		const frame = await reader.read()
		if (!frame) { return }
		if (frame.segment < segment) {
			reader.release(frame)
			continue
		}
		if (end !== undefined && frame.timestamp >= end) { return }
		yield frame
		reader.release(frame)
	}
})

const decodeVideo = (source, options = {}) => {
	checkOptions(options)
	const { selectTrack, start = 0, end, signal, ...readerOptions } = options
	checkSelectTrack(selectTrack)
	checkSignal(signal)
	checkRange(start, end)
	const parsedOptions = parseVideoReaderOptions(readerOptions)
	const parsed = parseSource(source)
	ownInput(parsed)
	return readVideo(parsed, selectTrack, start, end, parsedOptions, signal)
}

const decodeFrame = (source, time, options = {}) => {
	checkNumber(time, "time must be a non-negative number", (x) => Number.isFinite(x) && x >= 0)
	checkOptions(options)
	const { selectTrack, signal, frames, ...rest } = options
	checkSelectTrack(selectTrack)
	checkSignal(signal)
	const readerOptions = parseVideoReaderOptions({ ...rest, frames: 2 })
	return firstValue(readVideo(parseSource(source), selectTrack, time, undefined, readerOptions, signal))
}

module.exports = {
	decodeAudio,
	decodeAudioInterleaved,
	decodeVideo,
	decodeFrame,
}
