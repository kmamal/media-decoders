const { bindings, pinned, codedError, ffmpegError, checkOptions, checkSignal, checkNumber, checkInteger, checkOneOf } = require('./common')
const { Emitter } = require('./events')


const { feedSize, limits } = bindings

class Feed {
	constructor (buffer) {
		Object.defineProperty(this, 'buffer', { value: buffer, enumerable: true })
		Object.defineProperty(this, '_file', { value: null, writable: true })
		Object.defineProperty(this, '_track', { value: null, writable: true })
	}

	get file () { return this._file }
	get track () { return this._track }

	detach () {
		this._file?._detachFeed(this)
	}

	destroy () {
		if (!bindings.destroyFeed(feedView(this))) { throw codedError('ERR_FEED_DESTROYED', "the feed is destroyed") }
	}
}

class AudioFeed extends Feed {
	get type () { return 'audio' }
}

class VideoFeed extends Feed {
	get type () { return 'video' }
}

const feedView = (feed) => {
	const buffer = feed instanceof SharedArrayBuffer ? feed : feed?.buffer
	if (!(buffer instanceof SharedArrayBuffer) || buffer.byteLength !== feedSize) {
		throw new TypeError("not a feed")
	}
	return new Uint8Array(buffer)
}

const checkOwnFeed = (feed) => {
	feedView(feed)
	if (feed instanceof Feed) { return }
	if (feed instanceof SharedArrayBuffer) { throw new TypeError("not a feed") }
	throw codedError('ERR_FOREIGN_FEED', "the feed was created by a different copy of @kmamal/media-decoders, so the package is installed more than once; make every package that uses it share one copy")
}

// The buffer only holds an id, and the rest of the feed lives in native memory.
const createAudioFeed = () => {
	const buffer = new SharedArrayBuffer(feedSize)
	bindings.initAudioFeed(new Uint8Array(buffer))
	return new AudioFeed(buffer)
}

const createVideoFeed = () => {
	const buffer = new SharedArrayBuffer(feedSize)
	bindings.initVideoFeed(new Uint8Array(buffer))
	return new VideoFeed(buffer)
}

const getAudioPosition = (feed, lagFrames = 0) => {
	checkNumber(lagFrames, "lagFrames must be a finite number", Number.isFinite)
	return bindings.audioPosition(feedView(feed), lagFrames)
}

const compareAudioPositions = (a, b) => Math.sign(a.generation - b.generation)
	|| Math.sign(a.segment - b.segment)
	|| Math.sign(a.time - b.time)

const readRate = (options) => {
	if (options === undefined) { return 1 }
	checkOptions(options)
	const { rate = 1 } = options
	checkNumber(rate, "rate must be a positive number", (x) => Number.isFinite(x) && x > 0)
	return rate
}

const readGain = (options) => {
	const { gain = 1 } = options ?? {}
	checkNumber(gain, "gain must be a finite number", Number.isFinite)
	return gain
}


const readSignal = (options) => {
	if (options === undefined) { return undefined }
	checkOptions(options)
	checkSignal(options.signal)
	return options.signal
}

const checkSampleRate = (sampleRate) => {
	checkInteger(sampleRate, "sampleRate must be an integer between 3000 and 768000", (x) => x >= 3000 && x <= 768000)
}

const readChannelCount = (value, name) => {
	checkInteger(value, `${name} must be an integer between 1 and ${limits.maxAudioChannels}`, (x) => x >= 1 && x <= limits.maxAudioChannels)
	return value
}

const readChannelOptions = (channels, maxChannels) => {
	if (channels !== undefined && maxChannels !== undefined) { throw new TypeError("channels and maxChannels can't both be set") }
	if (channels !== undefined) { return { fixed: true, count: readChannelCount(channels, 'channels') } }
	if (maxChannels !== undefined) { return { fixed: false, count: readChannelCount(maxChannels, 'maxChannels') } }
	return { fixed: false, count: limits.maxAudioChannels }
}

const checkChannelArrays = (channels) => {
	if (!Array.isArray(channels) || channels.length === 0 || !channels.every((x) => x instanceof Float32Array)) {
		throw new TypeError("channels must be an array of Float32Arrays")
	}
}

const readerClosedError = () => codedError('ERR_READER_CLOSED', "the reader is closed")

class FeedReader extends Emitter {
	constructor () {
		super([ 'close' ])
		this._waiters = []
		this._error = null
		this._closed = false
		this._closeCalled = false
	}

	get closed () { return this._closed }

	get ended () { return this._native.ended }

	get _seeking () { return this._native.seeking }

	get error () {
		const failure = this._native.error
		if (!failure) { return null }
		if (this._error?.errno !== failure.code || this._error.message !== failure.message) {
			this._error = ffmpegError('ERR_DECODE', failure, { fatal: true, track: null })
		}
		return this._error
	}

	_waitUntil (test, signal) {
		if (signal?.aborted) { return Promise.reject(signal.reason) }
		if (this.closed) { return Promise.reject(readerClosedError()) }
		if (test()) { return Promise.resolve() }
		return new Promise((resolve, reject) => {
			const waiter = { test, resolve, reject }
			if (signal) {
				const onAbort = () => {
					this._waiters = this._waiters.filter((x) => x !== waiter)
					if (this._waiters.length === 0 && !this.closed) {
						pinned.delete(this)
						this._native.wait(false)
					}
					reject(signal.reason)
				}
				signal.addEventListener('abort', onAbort, { once: true })
				waiter.resolve = () => {
					signal.removeEventListener('abort', onAbort)
					resolve()
				}
				waiter.reject = (error) => {
					signal.removeEventListener('abort', onAbort)
					reject(error)
				}
			}
			this._waiters.push(waiter)
			pinned.add(this)
			this._native.wait(true)
			this._check()
		})
	}

	_check () {
		if (this.closed || this._waiters.length === 0) { return }
		const waiters = this._waiters
		this._waiters = []
		for (const waiter of waiters) {
			if (waiter.test()) { waiter.resolve() }
			else { this._waiters.push(waiter) }
		}
		if (this._waiters.length === 0) {
			pinned.delete(this)
			this._native.wait(false)
			return
		}
		this._native.wait(true)
		if (this._waiters.some(({ test }) => test())) { this._check() }
	}

	close () {
		if (this._closeCalled) { throw readerClosedError() }
		this._closeCalled = true
		this._close()
	}

	_close () {
		if (this.closed) { return }
		this._native.wait(false)
		this._closed = true
		pinned.delete(this)
		this._native.close()
		this._onClose()
		const waiters = this._waiters
		this._waiters = []
		for (const waiter of waiters) { waiter.reject(readerClosedError()) }
		this._retire(readerClosedError)
		this._tryEmit('close', { type: 'close' })
	}

	_onClose () {}
}

class AudioFeedReader extends FeedReader {
	constructor (feed, options = {}) {
		checkOptions(options)
		const { sampleRate, channels, maxChannels, buffer = 1, primary = false } = options
		checkSampleRate(sampleRate)
		const { fixed, count } = readChannelOptions(channels, channels === undefined && maxChannels === undefined ? 8 : maxChannels)
		checkNumber(buffer, "buffer must be a positive number", (x) => Number.isFinite(x) && x > 0)
		if (typeof primary !== 'boolean') { throw new TypeError("primary must be a boolean") }
		if (Math.max(limits.minAudioFrames, Math.ceil(buffer * sampleRate)) * count > limits.maxAudioSamples) {
			throw new RangeError("buffer is too large")
		}
		super()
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
		if (this.closed) { throw readerClosedError() }
		return this._native.read(channels, rate, gain)
	}

	_readBlock (block, channels, entry) {
		return this._native.readBlock(block, channels, entry)
	}

	wait (count, options) {
		const frames = count === undefined ? 128 : count
		checkNumber(frames, "frames must be a non-negative number", (x) => x >= 0)
		const rate = readRate(options)
		const signal = readSignal(options)
		return this._waitUntil(() => this._native.ready(frames, rate), signal)
	}
}

const createAudioFeedReader = (feed, options) => new AudioFeedReader(feed, options)

class AudioFeedWriter {
	constructor (feed, options = {}) {
		checkOptions(options)
		const { sampleRate, latency = 0.04 } = options
		checkSampleRate(sampleRate)
		checkNumber(latency, "latency must be a positive number", (x) => Number.isFinite(x) && x > 0)
		this._native = new bindings.PcmFeedWriter(feedView(feed), sampleRate, latency)
		this.sampleRate = sampleRate
	}

	get ended () { return this._native.ended }

	write (channels) {
		checkChannelArrays(channels)
		if (channels.length > limits.maxAudioChannels) { throw new RangeError(`channels must have at most ${limits.maxAudioChannels} arrays`) }
		if (this.ended) { throw codedError('ERR_WRITER_ENDED', "the writer has ended") }
		this._native.write(channels)
	}

	end () {
		this._native.end()
	}
}

const createAudioFeedWriter = (feed, options) => new AudioFeedWriter(feed, options)


const FORMATS = [ 'rgba', 'yuv420p', 'gray' ]

const readPosition = (position) => {
	if (position === null || typeof position !== 'object') { throw new TypeError("position must be an object") }
	const { file, segment, time } = position
	checkNumber(time, "time must be a finite number", Number.isFinite)
	if (file !== undefined && typeof file !== 'number') { throw new TypeError("file must be a number") }
	if (segment !== undefined && !Number.isInteger(segment)) { throw new TypeError("segment must be an integer") }
	return { file, segment, time }
}

const readDimension = (value, name) => {
	checkInteger(value, `${name} must be a positive integer`, (x) => x > 0)
	return value
}

const checkFrameSize = (width, height) => {
	if ((width + 128) * (height + 128) >= 2 ** 28) { throw new RangeError("width and height are too large") }
}

const checkPoolFrames = (frames) => {
	checkInteger(frames, `frames must be an integer between 2 and ${limits.maxVideoFrames}`, (x) => x >= 2 && x <= limits.maxVideoFrames)
}

class VideoFeedReaderBase extends FeedReader {
	constructor (feed, options, mode) {
		checkOptions(options)
		const { format, frames = 4 } = options
		checkOneOf(format, FORMATS, `invalid format: ${format}`)
		const width = readDimension(options.width, 'width')
		const height = readDimension(options.height, 'height')
		checkFrameSize(width, height)
		checkPoolFrames(frames)
		super()
		const layout = bindings.frameLayout(format, width, height)
		this._slots = []
		for (let i = 0; i < frames; i++) {
			const buffer = new SharedArrayBuffer(layout.size)
			const planes = layout.planes.map(({ offset, stride, height: planeHeight }) => new Uint8Array(buffer, offset, stride * planeHeight))
			this._slots.push({ buffer, planes })
		}
		this._leased = new Map()
		this._released = new WeakSet()
		const ref = new WeakRef(this)
		this._native = new bindings.VideoFeedReader(feedView(feed), format, width, height, this._slots.map(({ buffer }) => new Uint8Array(buffer)), mode, () => { ref.deref()?._check() })
		this.format = format
		this.width = width
		this.height = height
	}

	_frame (raw) {
		const { planes } = this._slots[raw.slot]
		const frame = {
			width: this.width,
			height: this.height,
			displayWidth: raw.displayWidth,
			displayHeight: raw.displayHeight,
			format: this.format,
			planes,
			timestamp: raw.timestamp,
			duration: raw.duration,
			segment: raw.segment,
			file: raw.file,
			transfer: raw.transfer,
		}
		if (planes.length === 1) { frame.data = planes[0] }
		if (this.format !== 'rgba') {
			frame.colorMatrix = raw.colorMatrix
			frame.fullRange = raw.fullRange
		}
		Object.defineProperty(frame, '_slot', { value: raw.slot })
		this._leased.set(raw.slot, frame)
		return frame
	}

	release (frame) {
		if (this._released.has(frame)) { throw codedError('ERR_FRAME_RELEASED', "the frame was already released") }
		if (!frame || this._leased.get(frame._slot) !== frame) { return }
		this._released.add(frame)
		this._leased.delete(frame._slot)
		this._onRelease(frame)
		if (this.closed) { return }
		this._native.release(frame._slot)
	}

	_onRelease () {}

	_onClose () {
		this._leased.clear()
	}
}

class VideoFeedReader extends VideoFeedReaderBase {
	constructor (feed, options) {
		super(feed, options, 'read')
	}

	_ready () { return this._native.ready() }

	tryRead () {
		if (this.closed) { throw readerClosedError() }
		const raw = this._native.tryRead()
		return raw ? this._frame(raw) : null
	}

	read (options) {
		return this._read(readSignal(options))
	}

	async _read (signal) {
		for (;;) {
			signal?.throwIfAborted()
			const frame = this.tryRead()
			if (frame) { return frame }
			const { error } = this
			if (error) { throw error }
			if (!this._native.attached || this.ended) { return null }
			await this._waitUntil(() => this._ready(), signal)
		}
	}

	wait (options) {
		const signal = readSignal(options)
		return this._waitUntil(() => this._ready(), signal)
	}
}

class VideoFeedSampler extends VideoFeedReaderBase {
	constructor (feed, options) {
		super(feed, options, 'at')
		this._current = null
	}

	_at (position) {
		const { file, segment, time } = position
		const raw = this._native.at(file, segment, time)
		if (raw.frame?.slot !== this._current?._slot) {
			if (this._current) { this._leased.delete(this._current._slot) }
			this._current = raw.frame ? this._frame(raw.frame) : null
		}
		return raw
	}

	at (position) {
		const parsed = readPosition(position)
		if (this.closed) { throw readerClosedError() }
		const { ended } = this._at(parsed)
		return { frame: this._current, ended }
	}

	wait (position, options) {
		const parsed = readPosition(position)
		const signal = readSignal(options)
		return this._waitUntil(() => {
			const { ended, settled } = this._at(parsed)
			return ended || settled || !this._native.attached || this.error !== null
		}, signal)
	}

	_onRelease (frame) {
		if (this._current === frame) { this._current = null }
	}

	_onClose () {
		super._onClose()
		this._current = null
	}
}

const createVideoFeedReader = (feed, options) => new VideoFeedReader(feed, options)
const createVideoFeedSampler = (feed, options) => new VideoFeedSampler(feed, options)

module.exports = {
	FORMATS,
	readerClosedError,
	readSignal,
	checkSampleRate,
	readChannelOptions,
	checkChannelArrays,
	checkFrameSize,
	checkPoolFrames,
	feedView,
	checkOwnFeed,
	createAudioFeed,
	createVideoFeed,
	Feed,
	AudioFeed,
	VideoFeed,
	getAudioPosition,
	compareAudioPositions,
	AudioFeedReader,
	createAudioFeedReader,
	AudioFeedWriter,
	createAudioFeedWriter,
	VideoFeedReader,
	createVideoFeedReader,
	VideoFeedSampler,
	createVideoFeedSampler,
}
