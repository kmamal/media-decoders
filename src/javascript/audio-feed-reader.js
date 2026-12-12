const { bindings, readerClosedError } = require('./common')
const { checkNumber, readSignal, readRate, readGain, readPreservesPitch, checkChannelArrays, parseAudioFeedReaderOptions } = require('./options')
const { feedView } = require('./feeds')
const { FeedReader } = require('./feed-reader')


const { limits } = bindings

class AudioFeedReader extends FeedReader {
	constructor (feed, { sampleRate, fixed, count, buffer, primary }, makeError) {
		if (Math.max(limits.minAudioFrames, Math.ceil(buffer * sampleRate)) * count > limits.maxAudioSamples) {
			throw new RangeError("buffer is too large")
		}
		super(makeError)
		const ref = new WeakRef(this)
		this._native = new bindings.AudioFeedReader(feedView(feed), sampleRate, count, fixed, buffer, () => { ref.deref()?._check() }, primary)
		this.sampleRate = sampleRate
	}

	get channels () { return this._native.channels }

	get primary () { return !this.closed && this._native.primary }

	readInto (channels, options) {
		checkChannelArrays(channels)
		const rate = readRate(options)
		const gain = readGain(options)
		const preservesPitch = readPreservesPitch(options)
		if (this.closed) { throw readerClosedError() }
		return this._native.read(channels, rate, gain, preservesPitch)
	}

	_readBlock (block, channels, entry) {
		return this._native.readBlock(block, channels, entry)
	}

	_waitSeeked (signal) {
		return this._waitUntil(() => !this._seeking, signal)
	}

	wait (count, options) {
		const frames = count === undefined ? 128 : count
		checkNumber(frames, "frames must be a non-negative number", (x) => x >= 0)
		const rate = readRate(options)
		const preservesPitch = readPreservesPitch(options)
		const signal = readSignal(options)
		return this._waitFrames(frames, rate, signal, preservesPitch)
	}

	_waitFrames (frames, rate, signal, preservesPitch = false) {
		return this._waitUntil(() => this._native.ready(frames, rate, preservesPitch), signal)
	}
}

const createAudioFeedReader = (feed, options) => new AudioFeedReader(feed, parseAudioFeedReaderOptions(options))

module.exports = {
	AudioFeedReader,
	createAudioFeedReader,
}
