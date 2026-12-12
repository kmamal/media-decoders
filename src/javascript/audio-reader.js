const { readerClosedError } = require('./common')
const { readSignal, checkInteger, checkSampleRate, checkChannelArrays } = require('./options')
const { createAudioFeed } = require('./feeds')
const { AudioFeedReader } = require('./audio-feed-reader')
const { TrackReader } = require('./track-reader')

const CHUNK_FRAMES = 16384
const BUFFER_FRAMES = 4 * CHUNK_FRAMES


class AudioReader extends TrackReader {
	constructor (session, track, { sampleRate = track.sampleRate, fixed, count, buffer = BUFFER_FRAMES }) {
		super(session, track)
		checkSampleRate(sampleRate)
		this.sampleRate = sampleRate
		this.channels = fixed ? count : Math.min(Math.max(1, track.channels), count)
		const feed = createAudioFeed()
		try {
			session.attach(track, feed)
			this._feedReader = new AudioFeedReader(feed, { sampleRate, fixed, count: this.channels, buffer: buffer / sampleRate, primary: false }, this._makeError)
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
		const feedReader = this._feedReader
		for (;;) {
			signal?.throwIfAborted()
			if (this.closed) { throw readerClosedError() }
			if (feedReader._seeking) {
				await feedReader._waitSeeked(signal)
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
				await feedReader._waitFrames(wanted, 1, signal)
				if (this.closed) { throw readerClosedError() }
				const raw = feedReader._readBlock(this._view(block, filled, interleaved), this.channels, entry)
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
