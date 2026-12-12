const { readerClosedError } = require('./common')
const { Closable } = require('./closable')


class TrackReader extends Closable {
	constructor (session, track) {
		super([], readerClosedError)
		this._session = session
		this._track = track
		this._makeError = (failure) => session.fatalError(failure)
	}

	get ended () { return this.closed || this._feedReader.ended }

	_throwIfFailed () {
		this._session.poll()
		const { error } = this._feedReader
		if (error) { throw error }
	}

	_onClose () {
		this._session.removeReader(this._track)
		this._feedReader._close()
	}
}

module.exports = { TrackReader }
