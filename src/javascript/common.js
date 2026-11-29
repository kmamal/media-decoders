const bindings = require('../../dist/media_decoders.node')

const pinned = new Set()

const codedError = (code, message, properties) => Object.assign(new Error(message), { code, ...properties })

const ffmpegError = (code, { message, code: errno }, properties) => codedError(code, message, { errno: errno || null, ...properties })

const checkOptions = (options) => {
	if (options === null || typeof options !== 'object') { throw new TypeError("options must be an object") }
}

const checkSignal = (signal) => {
	if (signal !== undefined && !(signal instanceof AbortSignal)) {
		throw new TypeError("signal must be an AbortSignal")
	}
}

const checkNumber = (value, message, valid) => {
	if (typeof value !== 'number') { throw new TypeError(message) }
	if (!valid(value)) { throw new RangeError(message) }
}

const checkInteger = (value, message, valid) => {
	if (!Number.isInteger(value)) { throw new TypeError(message) }
	if (!valid(value)) { throw new RangeError(message) }
}

const checkOneOf = (value, values, message) => {
	if (typeof value !== 'string') { throw new TypeError(message) }
	if (!values.includes(value)) { throw new RangeError(message) }
}

module.exports = {
	bindings,
	pinned,
	codedError,
	ffmpegError,
	checkOptions,
	checkSignal,
	checkNumber,
	checkInteger,
	checkOneOf,
}
