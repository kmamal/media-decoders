const { Emitter } = require('./events')
const { codedError } = require('./common')


class TrackReader extends Emitter {
	constructor (file, track) {
		super([ 'close' ])
		this._file = file
		this._track = track
		this._closed = false
		this._closeCalled = false
	}

	get closed () { return this._closed || this._file.closed }

	get ended () { return this.closed || this._feedReader.ended }

	_throwIfFailed () {
		this._file._poll()
		const error = this._feedReader.error
		if (!error) { return }
		const errors = this._file._fatalErrors
		throw errors.get(this._track.index) ?? errors.get(-1) ?? error
	}

	close () {
		if (this._closeCalled) { throw codedError('ERR_READER_CLOSED', "the reader is closed") }
		this._closeCalled = true
		if (this._closed) { return }
		this._closed = true
		this._track._reader = null
		if (!this._file.closed) { this._file._native.disableTrack(this._track.index) }
		this._feedReader._close()
		this._emitClose()
	}

	_emitClose () {
		if (this._closeEmitted) { return }
		this._closeEmitted = true
		this._retire(() => codedError('ERR_READER_CLOSED', "the reader is closed"))
		this._tryEmit('close', { type: 'close' })
	}
}

module.exports = { TrackReader }
