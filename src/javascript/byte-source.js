const { bindings, codedError, checkOptions, checkInteger } = require('./common')
const { Emitter } = require('./events')

const closedError = () => codedError('ERR_SOURCE_CLOSED', "the byte source is closed")

const checkOffset = (value, name) => {
	checkInteger(value, `${name} must be a non-negative integer`, (x) => x >= 0 && Number.isSafeInteger(x))
}

const checkLimit = (value, name) => {
	checkInteger(value, `${name} must be a positive integer`, (x) => x > 0 && Number.isSafeInteger(x))
}


class ByteSource extends Emitter {
	constructor (options = {}) {
		checkOptions(options)
		const { size, window } = options
		if (size !== undefined) { checkOffset(size, 'size') }
		let limits = null
		if (window !== undefined) {
			if (window === null || typeof window !== 'object') { throw new TypeError("window must be an object") }
			const { ahead = 16 * 1024 * 1024, behind = 4 * 1024 * 1024 } = window
			checkLimit(ahead, 'window.ahead')
			checkLimit(behind, 'window.behind')
			limits = Object.freeze({ ahead, behind })
		}
		super([ 'request', 'drain', 'close' ])

		this._drainWaiters = []
		const ref = new WeakRef(this)
		this._native = new bindings.ByteSource({ size, window: limits }, () => { ref.deref()?._onNotify() })
		this.window = limits
		this._closed = false
		this._closeCalled = false
	}

	get closed () { return this._closed }

	_onNotify () {
		if (this.closed) { return }
		const { request, space } = this._native.takeEvents()
		if (space || request !== null) { this._resolveDrain() }
		if (space) { this._tryEmit('drain', { type: 'drain' }) }
		if (request !== null) { this._tryEmit('request', { type: 'request', offset: request }) }
	}

	_resolveDrain () {
		const waiters = this._drainWaiters
		this._drainWaiters = []
		for (const { resolve } of waiters) { resolve() }
	}

	push (offset, bytes) {
		checkOffset(offset, 'offset')
		let view
		if (ArrayBuffer.isView(bytes)) { view = new Uint8Array(bytes.buffer, bytes.byteOffset, bytes.byteLength) }
		else if (bytes instanceof ArrayBuffer || bytes instanceof SharedArrayBuffer) { view = new Uint8Array(bytes) }
		else { throw new TypeError("bytes must be an ArrayBuffer or an ArrayBufferView") }
		if (this.closed) { throw closedError() }
		return this._native.push(offset, view)
	}

	drain () {
		if (this.closed) { return Promise.reject(closedError()) }
		return new Promise((resolve, reject) => { this._drainWaiters.push({ resolve, reject }) })
	}

	restart (offset) {
		checkOffset(offset, 'offset')
		if (this.closed) { throw closedError() }
		this._native.restart(offset)
		this._resolveDrain()
	}

	end () {
		if (this.closed) { throw closedError() }
		this._native.end()
	}

	fail (message) {
		if (message !== undefined && typeof message !== 'string') { throw new TypeError("message must be a string") }
		if (this.closed) { throw closedError() }
		this._native.fail(message || 'error')
	}

	setSize (size) {
		checkOffset(size, 'size')
		if (this.closed) { throw closedError() }
		this._native.setSize(size)
	}

	get size () {
		if (this.closed) { return null }
		const size = this._native.size()
		return size < 0 ? null : size
	}

	get bufferedRanges () {
		if (this.closed) { return [] }
		return this._native.bufferedRanges()
	}

	close () {
		if (this._closeCalled) { throw closedError() }
		this._closeCalled = true
		this._close()
	}

	_close () {
		if (this.closed) { return }
		this._closed = true
		this._native.close()
		const waiters = this._drainWaiters
		this._drainWaiters = []
		for (const { reject } of waiters) { reject(closedError()) }
		this._retire(closedError)
		this._tryEmit('close', { type: 'close' })
	}
}

const createByteSource = (options) => new ByteSource(options)


const parseSource = (source) => {
	if (typeof source === 'string') { return { input: source, byteSource: null } }
	if (source instanceof ByteSource) {
		if (source.closed) { throw closedError() }
		return { input: source._native, byteSource: source }
	}
	if (source instanceof ArrayBuffer || source instanceof SharedArrayBuffer) {
		return { input: new Uint8Array(source), byteSource: null }
	}
	if (ArrayBuffer.isView(source)) {
		return { input: new Uint8Array(source.buffer, source.byteOffset, source.byteLength), byteSource: null }
	}
	throw new TypeError("source must be a path, a buffer or a byte source")
}

module.exports = {
	ByteSource,
	createByteSource,
	parseSource,
}
