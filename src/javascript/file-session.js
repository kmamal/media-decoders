const { pinned, ffmpegError, fileClosedError } = require('./common')
const { feedView, checkOwnFeed, linkFeed } = require('./feeds')


class FileSession {
	constructor (native, file, source) {
		this._native = native
		this._file = file
		this._source = source
		this._closed = false
		this._fatalErrors = new Map()
		this._openErrors = null
		this._lastSegment = 0
		this._feeds = new Set()
		this._readers = new Map()
	}

	get closed () { return this._closed }

	info () { return this._native.info() }

	lastSegment () {
		if (this._closed) { return this._lastSegment }
		return this._native.lastSegment()
	}

	_track (index) { return this._file.tracks[index] ?? null }

	_pin () {
		if (!this._closed && this._native.attachedTracks().some((index) => !this._readers.has(index))) { pinned.add(this) }
		else { pinned.delete(this) }
	}

	_reportErrors (errors) {
		for (const event of errors) {
			const { fatal, track } = event
			const error = ffmpegError('ERR_DECODE', event, { fatal, track: this._track(track) })
			if (fatal) { this._fatalErrors.set(track, error) }
			this._file._tryEmit('decodeError', { type: 'decodeError', error })
		}
	}

	fatalError (failure) {
		this.poll()
		return this._fatalErrors.get(failure.track)
			?? ffmpegError('ERR_DECODE', failure, { fatal: true, track: this._track(failure.track) })
	}

	_reportStalls (stalls) {
		for (const index of stalls) {
			this._file._tryEmit('stall', { type: 'stall', track: this._track(index) })
		}
	}

	deferOpenErrors (errors) {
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

	poll () {
		if (this._closed) { return }
		const events = this._native.takeEvents()
		this._flushOpenErrors()
		this._reportErrors(events.errors)
		this._reportStalls(events.stalls)
	}

	setLoop (loop) {
		if (this._closed) { throw fileClosedError() }
		this._native.setLoop(loop)
	}

	seek (time) {
		if (this._closed) { throw fileClosedError() }
		return this._native.seek(time)
	}

	attach (track, feed, option) {
		if (this._closed) { throw fileClosedError() }
		return this._native.attach(track ? track.index : -1, feedView(feed), option)
	}

	attachFeed (feed, track, option) {
		checkOwnFeed(feed)
		const generation = this.attach(track, feed, option)
		linkFeed(feed, { session: this, file: this._file, track })
		this._feeds.add(feed)
		this._pin()
		return generation
	}

	detachFeed (feed) {
		linkFeed(feed, null)
		this._feeds.delete(feed)
		if (this._closed) { return }
		this._native.detach(feedView(feed))
		this._pin()
	}

	addReader (reader) {
		this._readers.set(reader._track.index, reader)
		this._pin()
		return reader
	}

	removeReader (track) {
		this._readers.delete(track.index)
		if (this._closed) { return }
		this._native.disableTrack(track.index)
		this._pin()
	}

	close () {
		if (this._closed) { return }
		this._lastSegment = this._native.lastSegment()
		this._closed = true
		pinned.delete(this)
		const readers = [ ...this._readers.values() ]
		for (const reader of readers) { reader._feedReader._close() }
		this._native.close()
		for (const feed of this._feeds) {
			linkFeed(feed, null)
		}
		this._feeds.clear()
		for (const reader of readers) { reader._close() }
		this._source?._close()
	}
}

module.exports = { FileSession }
