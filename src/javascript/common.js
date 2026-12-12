const bindings = require('../../dist/media_decoders.node')

const pinned = new Set()

const codedError = (code, message, properties) => Object.assign(new Error(message), { code, ...properties })

const ffmpegError = (code, { message, code: errno }, properties) => codedError(code, message, { errno: errno || null, ...properties })

const fileClosedError = () => codedError('ERR_FILE_CLOSED', "the file is closed")

const readerClosedError = () => codedError('ERR_READER_CLOSED', "the reader is closed")

module.exports = {
	bindings,
	pinned,
	codedError,
	ffmpegError,
	fileClosedError,
	readerClosedError,
}
