const { feedView, createAudioFeed, readerClosedError, readSignal, checkSampleRate, readChannelOptions, checkChannelArrays, AudioFeedReader } = require('./feed')
const { TrackReader } = require('./track-reader')
const { checkOptions, checkInteger } = require('./common')

const CHUNK_FRAMES = 16384
const BUFFER_FRAMES = 4 * CHUNK_FRAMES


class AudioReader extends TrackReader {
	constructor (file, track, options = {}, buffer = BUFFER_FRAMES) {
		checkOptions(options)
		super(file, track)
		const { channels, maxChannels, sampleRate = track.sampleRate } = options
		checkSampleRate(sampleRate)
		const mix = readChannelOptions(channels, maxChannels)
		this.sampleRate = sampleRate
		this.channels = mix.fixed ? channels : Math.min(Math.max(1, track.channels), mix.count)
		const feedOptions = mix.fixed
			? { sampleRate, channels, buffer: buffer / sampleRate }
			: { sampleRate, maxChannels: this.channels, buffer: buffer / sampleRate }
		const feed = createAudioFeed()
		try {
			file._native.attach(track.index, feedView(feed))
			this._feedReader = new AudioFeedReader(feed, feedOptions)
		}
		finally {
			feed.destroy()
		}
	}

	readChannels (frames, options) {
		return this._readFrames(frames, false, options)
	}

	readInterleaved (frames, options) {
		return this._readFrames(frames, true, options)
	}

	readChannelsInto (channels, options) {
		checkChannelArrays(channels)
		return this._readInto(Math.min(...channels.map((x) => x.length)), channels, false, options)
	}

	readInterleavedInto (data, options) {
		if (!(data instanceof Float32Array)) { throw new TypeError("data must be a Float32Array") }
		return this._readInto(Math.floor(data.length / this.channels), data, true, options)
	}

	_readFrames (frames, interleaved, options) {
		checkInteger(frames, "frames must be a positive integer", (x) => x > 0)
		const signal = readSignal(options)
		return this._read(frames, null, interleaved, signal)
	}

	_readInto (frames, out, interleaved, options) {
		if (frames <= 0) { throw new RangeError("the block must hold at least one frame") }
		const signal = readSignal(options)
		return this._read(frames, out, interleaved, signal)
	}

	_view (block, offset, interleaved) {
		if (offset === 0) { return block }
		return interleaved
			? block.subarray(offset * this.channels)
			: block.map((channel) => channel.subarray(offset))
	}

	async _read (frames, out, interleaved, signal) {
		for (;;) {
			signal?.throwIfAborted()
			if (this.closed) { throw readerClosedError() }
			if (this._feedReader._seeking) {
				await this._feedReader._waitUntil(() => !this._feedReader._seeking, signal)
				continue
			}
			if (this.ended) {
				this._throwIfFailed()
				return null
			}
			const block = out ?? (interleaved
				? new Float32Array(frames * this.channels)
				: Array.from({ length: this.channels }, () => new Float32Array(frames)))
			let filled = 0
			let entry = -1
			let timestamp = 0
			let segment = -1
			while (filled < frames) {
				const wanted = Math.min(frames - filled, CHUNK_FRAMES)
				await this._feedReader.wait(wanted, { signal })
				if (this.closed) { throw readerClosedError() }
				const raw = this._feedReader._readBlock(this._view(block, filled, interleaved), this.channels, entry)
				if (filled === 0) {
					entry = raw.entry
					timestamp = raw.timestamp
					segment = raw.segment
				}
				filled += raw.frames
				if (raw.frames < wanted) { break }
			}
			if (filled > 0) {
				let samples = block
				if (!out && filled < frames) {
					samples = interleaved
						? block.subarray(0, filled * this.channels)
						: block.map((channel) => channel.subarray(0, filled))
				}
				const result = interleaved
					? { data: samples, channels: this.channels }
					: { channels: samples }
				result.frames = filled
				result.timestamp = timestamp
				result.segment = segment
				return result
			}
		}
	}
}

module.exports = {
	AudioReader,
}
