const { pinned, ffmpegError, readerClosedError } = require('./common')
const { Closable } = require('./closable')


const feedError = (failure) => ffmpegError('ERR_DECODE', failure, { fatal: true, track: null })

class FeedReader extends Closable {
	constructor (makeError = feedError) {
		super([], readerClosedError)
		this._waiters = []
		this._makeError = makeError
		this._failure = null
		this._error = null
	}

	get ended () { return this._native.ended }

	get _seeking () { return this._native.seeking }

	get error () {
		const failure = this._native.error
		if (!failure) { return null }
		const last = this._failure
		if (last?.code !== failure.code || last.message !== failure.message || last.track !== failure.track) {
			this._failure = failure
			this._error = this._makeError(failure)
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

	_onClose () {
		this._native.wait(false)
		pinned.delete(this)
		this._native.close()
		const waiters = this._waiters
		this._waiters = []
		for (const waiter of waiters) { waiter.reject(readerClosedError()) }
	}
}

module.exports = { FeedReader }
