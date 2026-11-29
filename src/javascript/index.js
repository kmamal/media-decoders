const { bindings } = require('./common')
const { createByteSource } = require('./byte-source')
const { createAudioFeed, createVideoFeed, getAudioPosition, compareAudioPositions, createAudioFeedReader, createVideoFeedReader, createVideoFeedSampler } = require('./feed')
const { open } = require('./media-file')
const { decodeAudio, decodeAudioInterleaved, decodeVideo, decodeFrame } = require('./decode')

module.exports = {
	versions: bindings.versions(),
	availableCodecs: bindings.availableCodecs(),
	open,
	decodeAudio,
	decodeAudioInterleaved,
	decodeFrame,
	decodeVideo,
	createAudioFeed,
	getAudioPosition,
	compareAudioPositions,
	createAudioFeedReader,
	createVideoFeed,
	createVideoFeedReader,
	createVideoFeedSampler,
	createByteSource,
}
