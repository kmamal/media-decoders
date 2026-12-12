const { Emitter } = require('./events')


class Closable extends Emitter {
	constructor (events, closedError) {
		super([ ...events, 'close' ])
		this._closedError = closedError
		this._closed = false
		this._closeCalled = false
	}

	get closed () { return this._closed }

	close () {
		if (this._closeCalled) { throw this._closedError() }
		this._closeCalled = true
		this._close()
	}

	_close () {
		if (this._closed) { return }
		this._closed = true
		this._onClose()
		this._retire(this._closedError)
		this._tryEmit('close', { type: 'close' })
	}

	_onClose () {}
}

module.exports = { Closable }
