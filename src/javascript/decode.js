const { bindings, codedError, checkOptions, checkSignal, checkNumber, checkInteger } = require('./common')
const { parseSource } = require('./byte-source')
const { openParsed } = require('./media-file')
const { checkVideoOptions } = require('./video-reader')
const { checkSampleRate, readChannelOptions } = require('./feed')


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
	const { selectTrack, sampleRate, maxFrames, start, end } = options
	const track = pickTrack(file, 'audio', selectTrack)
	const rate = sampleRate ?? track.sampleRate
	const first = Math.round(start * rate)
	const last = end === undefined ? Infinity : Math.max(first, Math.round(end * rate))
	const tooLong = (frames) => maxFrames !== undefined && Math.min(frames, end === undefined ? Infinity : end * rate) - start * rate > maxFrames

	const duration = track.duration ?? (file.duration > 0 ? file.duration : 0)
	if (tooLong(duration * rate)) { throw codedError('ERR_TOO_LONG', "the decoded audio is too long") }

	const expected = duration > 0 ? Math.max(0, Math.ceil(Math.min(duration * rate, last) - first)) : 0
	const reader = track._createReader({ sampleRate: rate, channels: options.channels, maxChannels: options.maxChannels }, Math.min(DECODE_BUFFER_FRAMES, Math.max(DECODE_CHUNK_FRAMES, expected)))
	const { channels } = reader
	const output = new DecodedAudioBuilder(channels, interleaved, expected || DECODE_CHUNK_FRAMES)
	let segment = 0
	// _seekPreroll is null in containers whose timestamps are coarser than one sample, such as Matroska and WebM (whole milliseconds).
	// A seek there can't land on an exact sample, so all of the audio before start is decoded instead.
	if (track._seekPreroll !== null) {
		const time = Math.floor(start - track._seekPreroll)
		if (time > 0 && time < duration) { segment = file.seek(time) }
	}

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
	if (sampleRate !== undefined) { checkSampleRate(sampleRate) }
	readChannelOptions(channels, maxChannels)
	if (maxFrames !== undefined) { checkInteger(maxFrames, "maxFrames must be a positive integer", (x) => x > 0 && Number.isSafeInteger(x)) }
	checkRange(start, end)
	checkSignal(signal)
	const parsed = parseSource(source)
	const { byteSource } = parsed
	if (signal?.aborted) {
		byteSource?._close()
		return Promise.reject(signal.reason)
	}

	const opening = openParsed(parsed)

	let file = null
	let aborted = false
	let onAbort = null
	const cancelled = new Promise((resolve) => {
		onAbort = () => {
			aborted = true
			byteSource?._close()
			file?._close()
			resolve(signal.reason)
		}
		signal?.addEventListener('abort', onAbort, { once: true })
	})

	const run = async () => {
		try {
			file = await opening
			if (aborted) { file._close() }
			return await readAudio(file, { selectTrack, sampleRate, channels, maxChannels, maxFrames, start, end }, interleaved)
		}
		finally {
			file?._close()
			byteSource?._close()
		}
	}

	const result = run()
	if (!signal) { return result }
	return Promise.race([ result, cancelled.then((reason) => { throw reason }) ])
		.finally(() => { signal.removeEventListener('abort', onAbort) })
}

const decodeAudio = (source, options = {}) => runDecodeAudio(source, options, false)

const decodeAudioInterleaved = (source, options = {}) => runDecodeAudio(source, options, true)


const pickTrack = (file, type, selectTrack) => {
	if (selectTrack === undefined) {
		const best = file.tracks[file._bestTracks[type]]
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

const readVideo = async function * (parsed, selectTrack, start, end, options, signal) {
	const file = await openParsed(parsed, { signal })
	const onAbort = () => { file._close() }
	signal?.addEventListener('abort', onAbort, { once: true })
	try {
		signal?.throwIfAborted()
		const reader = pickTrack(file, 'video', selectTrack).createReader(options)
		const segment = start > 0 ? file.seek(start) : 0
		for (;;) {
			const frame = await reader.read()
			if (!frame) {
				signal?.throwIfAborted()
				return
			}
			if (frame.segment < segment) {
				reader.release(frame)
				continue
			}
			if (end !== undefined && frame.timestamp >= end) { return }
			yield frame
			reader.release(frame)
		}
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

const decodeVideo = (source, options = {}) => {
	checkOptions(options)
	const { selectTrack, start = 0, end, signal, ...readerOptions } = options
	checkSelectTrack(selectTrack)
	checkSignal(signal)
	checkRange(start, end)
	checkVideoOptions(readerOptions)
	const parsed = parseSource(source)
	ownInput(parsed)
	return readVideo(parsed, selectTrack, start, end, readerOptions, signal)
}

const decodeFrame = (source, time, options = {}) => {
	checkNumber(time, "time must be a non-negative number", (x) => Number.isFinite(x) && x >= 0)
	checkOptions(options)
	const { selectTrack, signal, frames, ...rest } = options
	const readerOptions = { ...rest, frames: 2 }
	checkSelectTrack(selectTrack)
	checkSignal(signal)
	checkVideoOptions(readerOptions)
	return firstFrame(parseSource(source), selectTrack, time, readerOptions, signal)
}

const firstFrame = async (parsed, selectTrack, time, readerOptions, signal) => {
	const iterator = readVideo(parsed, selectTrack, time, undefined, readerOptions, signal)
	try {
		const { value } = await iterator.next()
		return value ?? null
	}
	finally {
		await iterator.return()
	}
}

module.exports = {
	decodeAudio,
	decodeAudioInterleaved,
	decodeVideo,
	decodeFrame,
}
