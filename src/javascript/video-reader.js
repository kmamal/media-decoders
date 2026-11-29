const Os = require('node:os')
const { FORMATS, feedView, createVideoFeed, readerClosedError, readSignal, checkFrameSize, checkPoolFrames, VideoFeedReader } = require('./feed')
const { TrackReader } = require('./track-reader')
const { codedError, checkOptions, checkInteger, checkOneOf } = require('./common')


const readMaxThreads = (maxThreads) => {
	if (maxThreads === undefined) { return Os.availableParallelism() }
	checkInteger(maxThreads, "maxThreads must be a positive integer", (x) => x > 0)
	return maxThreads
}

const checkVideoOptions = (options) => {
	const { format = 'rgba', width, height, frames = 4, maxThreads } = options
	checkOneOf(format, FORMATS, `invalid format: ${format}`)
	if (width !== undefined) { checkInteger(width, "width must be a positive integer", (x) => x > 0) }
	if (height !== undefined) { checkInteger(height, "height must be a positive integer", (x) => x > 0) }
	checkFrameSize(width ?? 1, height ?? 1)
	checkPoolFrames(frames)
	readMaxThreads(maxThreads)
}


class VideoReader extends TrackReader {
	constructor (file, track, options = {}) {
		checkOptions(options)
		super(file, track)
		checkVideoOptions(options)
		const format = options.format ?? 'rgba'
		const swap = track.rotation % 180 !== 0
		const width = options.width ?? (swap ? track.height : track.width)
		const height = options.height ?? (swap ? track.width : track.height)
		const frames = options.frames ?? 4
		const maxThreads = readMaxThreads(options.maxThreads)
		if (file.closed) { throw codedError('ERR_FILE_CLOSED', "the file is closed") }

		this.format = format
		this.width = width
		this.height = height
		const feed = createVideoFeed()
		try {
			this._feedReader = new VideoFeedReader(feed, { format, width, height, frames })
			try {
				file._native.attach(track.index, feedView(feed), maxThreads)
			}
			catch (error) {
				this._feedReader._close()
				throw error
			}
		}
		finally {
			feed.destroy()
		}
	}

	tryRead () {
		if (this.closed) { throw readerClosedError() }
		return this._feedReader.tryRead()
	}

	release (frame) {
		this._feedReader.release(frame)
	}

	wait (options) {
		const signal = readSignal(options)
		if (this.closed) { return Promise.reject(readerClosedError()) }
		return this._feedReader._waitUntil(() => this._feedReader._ready(), signal)
	}

	read (options) {
		return this._read(readSignal(options))
	}

	async _read (signal) {
		for (;;) {
			signal?.throwIfAborted()
			const frame = this.tryRead()
			if (frame) { return frame }
			if (this.ended) {
				this._throwIfFailed()
				return null
			}
			await this._feedReader._waitUntil(() => this._feedReader._ready(), signal)
		}
	}
}

module.exports = {
	VideoReader,
	checkVideoOptions,
	readMaxThreads,
}
