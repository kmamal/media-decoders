const Os = require('node:os')
const { bindings } = require('./common')

const { limits } = bindings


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

const checkBoolean = (value, name) => {
	if (typeof value !== 'boolean') { throw new TypeError(`${name} must be a boolean`) }
}


const readSignal = (options) => {
	if (options === undefined) { return undefined }
	checkOptions(options)
	checkSignal(options.signal)
	return options.signal
}

const readRate = (options) => {
	if (options === undefined) { return 1 }
	checkOptions(options)
	const { rate = 1 } = options
	checkNumber(rate, "rate must be a positive number", (x) => Number.isFinite(x) && x > 0)
	return rate
}

const readPreservesPitch = (options) => {
	const { preservesPitch = false } = options ?? {}
	if (typeof preservesPitch !== 'boolean') { throw new TypeError("preservesPitch must be a boolean") }
	return preservesPitch
}

const readGain = (options) => {
	const { gain = 1 } = options ?? {}
	checkNumber(gain, "gain must be a finite number", Number.isFinite)
	return gain
}

const readPosition = (position) => {
	if (position === null || typeof position !== 'object') { throw new TypeError("position must be an object") }
	const { file, segment, time } = position
	checkNumber(time, "time must be a finite number", Number.isFinite)
	if (file !== undefined && typeof file !== 'number') { throw new TypeError("file must be a number") }
	if (segment !== undefined && !Number.isInteger(segment)) { throw new TypeError("segment must be an integer") }
	return { file, segment, time }
}


const checkSampleRate = (sampleRate) => {
	checkInteger(sampleRate, "sampleRate must be an integer between 3000 and 768000", (x) => x >= 3000 && x <= 768000)
}

const readChannelCount = (value, name) => {
	checkInteger(value, `${name} must be an integer between 1 and ${limits.maxAudioChannels}`, (x) => x >= 1 && x <= limits.maxAudioChannels)
	return value
}

const readChannelOptions = (channels, maxChannels, defaultCount = limits.maxAudioChannels) => {
	if (channels !== undefined && maxChannels !== undefined) { throw new TypeError("channels and maxChannels can't both be set") }
	if (channels !== undefined) { return { fixed: true, count: readChannelCount(channels, 'channels') } }
	if (maxChannels !== undefined) { return { fixed: false, count: readChannelCount(maxChannels, 'maxChannels') } }
	return { fixed: false, count: defaultCount }
}

const checkChannelArrays = (channels) => {
	if (!Array.isArray(channels) || channels.length === 0 || !channels.every((x) => x instanceof Float32Array)) {
		throw new TypeError("channels must be an array of Float32Arrays")
	}
}

const parseAudioFeedReaderOptions = (options = {}) => {
	checkOptions(options)
	const { sampleRate, channels, maxChannels, buffer = 1, primary = false } = options
	checkSampleRate(sampleRate)
	const { fixed, count } = readChannelOptions(channels, maxChannels, 8)
	checkNumber(buffer, "buffer must be a positive number", (x) => Number.isFinite(x) && x > 0)
	checkBoolean(primary, 'primary')
	return { sampleRate, fixed, count, buffer, primary }
}

const parseAudioFeedWriterOptions = (options = {}) => {
	checkOptions(options)
	const { sampleRate, latency = 0.04 } = options
	checkSampleRate(sampleRate)
	checkNumber(latency, "latency must be a positive number", (x) => Number.isFinite(x) && x > 0)
	return { sampleRate, latency }
}

const parseAudioReaderOptions = (options = {}) => {
	checkOptions(options)
	const { sampleRate, channels, maxChannels } = options
	if (sampleRate !== undefined) { checkSampleRate(sampleRate) }
	const { fixed, count } = readChannelOptions(channels, maxChannels)
	return { sampleRate, fixed, count }
}


const FORMATS = [ 'rgba', 'yuv420p', 'gray' ]

const checkFormat = (format) => {
	checkOneOf(format, FORMATS, `invalid format: ${format}`)
}

const checkDimension = (value, name) => {
	checkInteger(value, `${name} must be a positive integer`, (x) => x > 0)
}

const checkFrameSize = (width, height) => {
	if ((width + 128) * (height + 128) >= 2 ** 28) { throw new RangeError("width and height are too large") }
}

const checkDimensions = (width, height) => {
	checkDimension(width, 'width')
	checkDimension(height, 'height')
	checkFrameSize(width, height)
}

const checkPoolFrames = (frames) => {
	checkInteger(frames, `frames must be an integer between 2 and ${limits.maxVideoFrames}`, (x) => x >= 2 && x <= limits.maxVideoFrames)
}

const readMaxThreads = (maxThreads) => {
	if (maxThreads === undefined) { return Os.availableParallelism() }
	checkInteger(maxThreads, "maxThreads must be a positive integer", (x) => x > 0)
	return maxThreads
}

const parseVideoFeedReaderOptions = (options) => {
	checkOptions(options)
	const { format, width, height, frames = 4 } = options
	checkFormat(format)
	checkDimensions(width, height)
	checkPoolFrames(frames)
	return { format, width, height, frames }
}

const parseVideoReaderOptions = (options = {}) => {
	checkOptions(options)
	const { format = 'rgba', width, height, frames = 4, maxThreads } = options
	checkFormat(format)
	if (width !== undefined) { checkDimension(width, 'width') }
	if (height !== undefined) { checkDimension(height, 'height') }
	checkFrameSize(width ?? 1, height ?? 1)
	checkPoolFrames(frames)
	return { format, width, height, frames, maxThreads: readMaxThreads(maxThreads) }
}

const parseVideoAttachOptions = (options = {}) => {
	checkOptions(options)
	return { maxThreads: readMaxThreads(options.maxThreads) }
}


const DEFAULT_MAX_QUEUED_BYTES = 64 * 1024 * 1024

const parseOpenOptions = (options = {}) => {
	checkOptions(options)
	const { maxQueuedBytes = DEFAULT_MAX_QUEUED_BYTES, loop = false, signal } = options
	checkNumber(maxQueuedBytes, "maxQueuedBytes must be a positive number or Infinity", (x) => x > 0)
	checkBoolean(loop, 'loop')
	checkSignal(signal)
	return { maxQueuedBytes, loop, signal }
}

module.exports = {
	DEFAULT_MAX_QUEUED_BYTES,
	checkOptions,
	checkSignal,
	checkNumber,
	checkInteger,
	checkBoolean,
	readSignal,
	readRate,
	readGain,
	readPreservesPitch,
	readPosition,
	checkSampleRate,
	checkChannelArrays,
	parseAudioFeedReaderOptions,
	parseAudioFeedWriterOptions,
	parseAudioReaderOptions,
	checkDimensions,
	parseVideoFeedReaderOptions,
	parseVideoReaderOptions,
	parseVideoAttachOptions,
	parseOpenOptions,
}
