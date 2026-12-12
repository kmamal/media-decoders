const { bindings, codedError, readerClosedError } = require('./common')
const { readSignal, readPosition, parseVideoFeedReaderOptions } = require('./options')
const { feedView } = require('./feeds')
const { FeedReader } = require('./feed-reader')


class VideoFeedReaderBase extends FeedReader {
	constructor (feed, { format, width, height, frames }, mode, makeError) {
		super(makeError)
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
		super._onClose()
		this._leased.clear()
	}
}

class VideoFeedReader extends VideoFeedReaderBase {
	constructor (feed, options, makeError) {
		super(feed, options, 'read', makeError)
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

const createVideoFeedReader = (feed, options) => new VideoFeedReader(feed, parseVideoFeedReaderOptions(options))
const createVideoFeedSampler = (feed, options) => new VideoFeedSampler(feed, parseVideoFeedReaderOptions(options))

module.exports = {
	VideoFeedReader,
	createVideoFeedReader,
	VideoFeedSampler,
	createVideoFeedSampler,
}
