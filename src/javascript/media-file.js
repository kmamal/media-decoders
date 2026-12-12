const { bindings, codedError, ffmpegError, fileClosedError } = require('./common')
const { DEFAULT_MAX_QUEUED_BYTES, checkNumber, checkBoolean, parseOpenOptions, parseVideoAttachOptions, parseVideoReaderOptions, parseAudioReaderOptions } = require('./options')
const { Closable } = require('./closable')
const { parseSource } = require('./byte-source')
const { FileSession } = require('./file-session')
const { VideoReader } = require('./video-reader')
const { AudioReader } = require('./audio-reader')


let sessionOf
let bestTrack
let trackFile
let seekPrerollOf

class Track {
	#file
	#seekPreroll

	constructor (file, { seekPreroll, ...info }) {
		Object.assign(this, info)
		this.#file = file
		this.#seekPreroll = seekPreroll ?? null
	}

	static {
		trackFile = (track) => track.#file
		seekPrerollOf = (track) => track.#seekPreroll
	}

	_claim () {
		if (!this.decodable) { throw codedError('ERR_NO_DECODER', `no decoder for ${this.codec}`) }
	}
}

class VideoTrack extends Track {
	attachFeed (feed, options) {
		const { maxThreads } = parseVideoAttachOptions(options)
		this._claim()
		return sessionOf(trackFile(this)).attachFeed(feed, this, maxThreads)
	}

	createReader (options) {
		this._claim()
		if (trackFile(this).closed) { throw fileClosedError() }
		return openReader(this, parseVideoReaderOptions(options))
	}
}

class AudioTrack extends Track {
	attachFeed (feed) {
		this._claim()
		return sessionOf(trackFile(this)).attachFeed(feed, this, true)
	}

	createReader (options) {
		this._claim()
		if (trackFile(this).closed) { throw fileClosedError() }
		return openReader(this, parseAudioReaderOptions(options))
	}
}

const TRACK_CLASSES = { video: VideoTrack, audio: AudioTrack }
const READER_CLASSES = { video: VideoReader, audio: AudioReader }

const openReader = (track, options) => {
	const session = sessionOf(trackFile(track))
	return session.addReader(new READER_CLASSES[track.type](session, track, options))
}

class MediaFile extends Closable {
	#session
	#loop = false
	#bestTracks

	constructor (native, source) {
		super([ 'decodeError', 'stall' ], fileClosedError)
		this.#session = new FileSession(native, this, source)
		const info = this.#session.info()
		this.id = native.id
		this.duration = info.duration
		this.startTime = info.startTime
		this.format = info.format
		this.tracks = info.tracks.map((track) => new (TRACK_CLASSES[track.type] ?? Track)(this, track))
		this.#bestTracks = { video: info.bestVideo, audio: info.bestAudio }
	}

	static {
		sessionOf = (file) => file.#session
		bestTrack = (file, type) => file.tracks[file.#bestTracks[type]]
	}

	get lastSegment () { return this.#session.lastSegment() }

	get loop () { return this.#loop }
	setLoop (loop) {
		checkBoolean(loop, 'loop')
		this.#session.setLoop(loop)
		this.#loop = loop
	}

	seek (time) {
		checkNumber(time, "time must be a finite number", Number.isFinite)
		return this.#session.seek(time)
	}

	attachSilentFeed (feed) {
		return this.#session.attachFeed(feed, null)
	}

	_onClose () {
		this.#session.close()
	}
}

// The seek preroll is null in containers whose timestamps are coarser than one sample, such as Matroska and WebM (whole milliseconds).
// A seek there can't land on an exact sample, so all of the audio before start is decoded instead.
const seekBefore = (track, start, duration) => {
	const preroll = seekPrerollOf(track)
	if (preroll === null) { return 0 }
	const time = Math.floor(start - preroll)
	return time > 0 && time < duration ? trackFile(track).seek(time) : 0
}

const open = (source, options) => {
	const parsed = parseOpenOptions(options)
	return openParsed(parseSource(source), parsed)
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
			const target = file?.deref()
			if (target) { sessionOf(target).poll() }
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
		if (loop) { result.setLoop(true) }
		resolve(result)
		sessionOf(result).deferOpenErrors(events.errors)
	}, maxQueuedBytes)
	opening = { native }
	native.ref()
	signal?.addEventListener('abort', onAbort, { once: true })
})

module.exports = {
	open,
	openParsed,
	sessionOf,
	bestTrack,
	openReader,
	seekBefore,
}
