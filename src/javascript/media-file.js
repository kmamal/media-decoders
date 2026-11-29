const { bindings, pinned, codedError, ffmpegError, checkOptions, checkSignal, checkNumber } = require('./common')
const { Emitter } = require('./events')
const { parseSource } = require('./byte-source')
const { feedView, checkOwnFeed } = require('./feed')
const { VideoReader, readMaxThreads } = require('./video-reader')
const { AudioReader } = require('./audio-reader')


class Track {
	constructor (file, { seekPreroll, ...info }) {
		Object.assign(this, info)
		Object.defineProperty(this, '_file', { value: file })
		Object.defineProperty(this, '_seekPreroll', { value: seekPreroll ?? null })
		Object.defineProperty(this, '_reader', { value: null, writable: true })
	}

	_claim () {
		if (!this.decodable) { throw codedError('ERR_NO_DECODER', `no decoder for ${this.codec}`) }
	}
}

class VideoTrack extends Track {
	attachFeed (feed, options = {}) {
		checkOptions(options)
		const maxThreads = readMaxThreads(options.maxThreads)
		this._claim()
		return this._file._attachFeed(feed, this, maxThreads)
	}

	createReader (options) {
		this._claim()
		const reader = new VideoReader(this._file, this, options)
		this._file._fatalErrors.delete(this.index)
		this._reader = reader
		return reader
	}
}

class AudioTrack extends Track {
	attachFeed (feed) {
		this._claim()
		return this._file._attachFeed(feed, this)
	}

	createReader (options) {
		return this._createReader(options)
	}

	_createReader (options, buffer) {
		this._claim()
		if (this._file.closed) { throw codedError('ERR_FILE_CLOSED', "the file is closed") }
		const reader = new AudioReader(this._file, this, options, buffer)
		this._file._fatalErrors.delete(this.index)
		this._reader = reader
		return reader
	}
}

const TRACK_CLASSES = { video: VideoTrack, audio: AudioTrack }


class MediaFile extends Emitter {
	constructor (native, source) {
		super([ 'decodeError', 'stall', 'close' ])
		this._native = native
		this.id = native.id
		this._source = source
		this._loop = false
		this._closed = false
		this._closeCalled = false
		this._fatalErrors = new Map()
		this._openErrors = null
		this.duration = 0
		this.startTime = 0
		this.format = null
		this.tracks = []
		this._bestTracks = { video: -1, audio: -1 }
		this._lastSegment = 0
		this._feeds = new Set()
	}

	get closed () { return this._closed }

	get lastSegment () {
		if (this.closed) { return this._lastSegment }
		return this._native.lastSegment()
	}

	_init () {
		const info = this._native.info()
		this.duration = info.duration
		this.startTime = info.startTime
		this.format = info.format
		this.tracks = info.tracks.map((track) => new (TRACK_CLASSES[track.type] ?? Track)(this, track))
		this._bestTracks = { video: info.bestVideo, audio: info.bestAudio }
	}

	_pin () {
		if (!this.closed && this._native.attachedTracks().some((index) => !this.tracks[index]?._reader)) { pinned.add(this) }
		else { pinned.delete(this) }
	}

	_reportErrors (errors) {
		for (const event of errors) {
			const { fatal, track } = event
			const error = ffmpegError('ERR_DECODE', event, { fatal, track: this.tracks[track] ?? null })
			if (fatal && !this._fatalErrors.has(track)) { this._fatalErrors.set(track, error) }
			this._tryEmit('decodeError', { type: 'decodeError', error })
		}
	}

	_reportStalls (stalls) {
		for (const index of stalls) {
			this._tryEmit('stall', { type: 'stall', track: this.tracks[index] })
		}
	}

	_deferOpenErrors (errors) {
		if (errors.length === 0) { return }
		this._openErrors = errors
		setImmediate(() => { this._flushOpenErrors() })
	}

	_flushOpenErrors () {
		const errors = this._openErrors
		if (!errors) { return }
		this._openErrors = null
		this._reportErrors(errors)
	}

	_onEvents (events) {
		this._flushOpenErrors()
		this._reportErrors(events.errors)
		this._reportStalls(events.stalls)
	}

	_poll () {
		if (this.closed) { return }
		this._onEvents(this._native.takeEvents())
	}

	get loop () { return this._loop }
	setLoop (loop) {
		if (typeof loop !== 'boolean') { throw new TypeError("loop must be a boolean") }
		if (this.closed) { throw codedError('ERR_FILE_CLOSED', "the file is closed") }
		this._loop = loop
		this._native.setLoop(this._loop)
	}

	seek (time) {
		checkNumber(time, "time must be a finite number", Number.isFinite)
		if (this.closed) { throw codedError('ERR_FILE_CLOSED', "the file is closed") }
		return this._native.seek(time)
	}

	attachSilentFeed (feed) {
		return this._attachFeed(feed, null)
	}

	_attachFeed (feed, track, maxThreads) {
		checkOwnFeed(feed)
		if (this.closed) { throw codedError('ERR_FILE_CLOSED', "the file is closed") }
		const generation = this._native.attach(track ? track.index : -1, feedView(feed), maxThreads)
		feed._file = this
		feed._track = track
		this._feeds.add(feed)
		this._pin()
		return generation
	}

	_detachFeed (feed) {
		feed._file = null
		feed._track = null
		this._feeds.delete(feed)
		if (this.closed) { return }
		this._native.detach(feedView(feed))
		this._pin()
	}

	close () {
		if (this._closeCalled) { throw codedError('ERR_FILE_CLOSED', "the file is closed") }
		this._closeCalled = true
		this._close()
	}

	_close () {
		if (this.closed) { return }
		for (const track of this.tracks) { track._reader?._feedReader._close() }
		this._lastSegment = this._native.lastSegment()
		this._closed = true
		this._pin()
		this._native.close()
		for (const feed of this._feeds) {
			feed._file = null
			feed._track = null
		}
		this._feeds.clear()
		for (const track of this.tracks) { track._reader?._emitClose() }
		this._source?._close()
		this._retire(() => codedError('ERR_FILE_CLOSED', "the file is closed"))
		this._tryEmit('close', { type: 'close' })
	}
}


const DEFAULT_MAX_QUEUED_BYTES = 64 * 1024 * 1024

const open = (source, options = {}) => {
	checkOptions(options)
	const { maxQueuedBytes = DEFAULT_MAX_QUEUED_BYTES, loop = false, signal } = options
	checkNumber(maxQueuedBytes, "maxQueuedBytes must be a positive number or Infinity", (x) => x > 0)
	if (typeof loop !== 'boolean') { throw new TypeError("loop must be a boolean") }
	checkSignal(signal)
	const parsed = parseSource(source)
	return openParsed(parsed, { maxQueuedBytes, loop, signal })
}

const openParsed = (parsed, { maxQueuedBytes = DEFAULT_MAX_QUEUED_BYTES, loop = false, signal } = {}) => new Promise((resolve, reject) => {
	let { byteSource } = parsed
	if (signal?.aborted) {
		byteSource?._close()
		reject(signal.reason)
		return
	}

	let opening = null
	let file = null
	const onAbort = () => {
		const { native: aborted } = opening
		opening = null
		aborted.close()
		byteSource?._close()
		byteSource = null
		reject(signal.reason)
	}
	const native = new bindings.File(parsed.input, () => {
		if (!opening) {
			file?.deref()?._poll()
			return
		}
		const events = opening.native.takeEvents()
		if (!events.opened) { return }
		const { native: opened } = opening
		opening = null
		signal?.removeEventListener('abort', onAbort)
		opened.unref()
		if (events.open !== null) {
			opened.close()
			byteSource?._close()
			byteSource = null
			reject(ffmpegError('ERR_OPEN', events.open))
			return
		}
		const result = new MediaFile(opened, byteSource)
		byteSource = null
		file = new WeakRef(result)
		result._init()
		if (loop) { result.setLoop(true) }
		resolve(result)
		result._deferOpenErrors(events.errors)
	}, maxQueuedBytes)
	opening = { native }
	native.ref()
	signal?.addEventListener('abort', onAbort, { once: true })
})

module.exports = {
	open,
	openParsed,
}
