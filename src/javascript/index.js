const { bindings } = require('./common')
const { createByteSource } = require('./byte-source')
const { createAudioFeed, createVideoFeed, getAudioPosition, compareAudioPositions } = require('./feeds')
const { createAudioFeedReader } = require('./audio-feed-reader')
const { createAudioFeedWriter } = require('./audio-feed-writer')
const { createVideoFeedReader, createVideoFeedSampler } = require('./video-feed-reader')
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
	createAudioFeedWriter,
	createVideoFeed,
	createVideoFeedReader,
	createVideoFeedSampler,
	createByteSource,
}
