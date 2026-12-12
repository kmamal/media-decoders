const { bindings, codedError } = require('./common')
const { checkNumber } = require('./options')


const { feedSize } = bindings

let linkFeed

class Feed {
	#link = null

	constructor (buffer) {
		Object.defineProperty(this, 'buffer', { value: buffer, enumerable: true })
	}

	static {
		linkFeed = (feed, link) => { feed.#link = link }
	}

	get file () { return this.#link?.file ?? null }
	get track () { return this.#link?.track ?? null }

	detach () {
		this.#link?.session.detachFeed(this)
	}

	destroy () {
		if (!bindings.destroyFeed(feedView(this))) { throw codedError('ERR_FEED_DESTROYED', "the feed is destroyed") }
	}
}

class AudioFeed extends Feed {
	get type () { return 'audio' }
}

class VideoFeed extends Feed {
	get type () { return 'video' }
}

const feedView = (feed) => {
	const buffer = feed instanceof SharedArrayBuffer ? feed : feed?.buffer
	if (!(buffer instanceof SharedArrayBuffer) || buffer.byteLength !== feedSize) {
		throw new TypeError("not a feed")
	}
	return new Uint8Array(buffer)
}

const checkOwnFeed = (feed) => {
	feedView(feed)
	if (feed instanceof Feed) { return }
	if (feed instanceof SharedArrayBuffer) { throw new TypeError("not a feed") }
	throw codedError('ERR_FOREIGN_FEED', "the feed was created by a different copy of @kmamal/media-decoders, so the package is installed more than once; make every package that uses it share one copy")
}

// The buffer only holds an id, and the rest of the feed lives in native memory.
const createAudioFeed = () => {
	const buffer = new SharedArrayBuffer(feedSize)
	bindings.initAudioFeed(new Uint8Array(buffer))
	return new AudioFeed(buffer)
}

const createVideoFeed = () => {
	const buffer = new SharedArrayBuffer(feedSize)
	bindings.initVideoFeed(new Uint8Array(buffer))
	return new VideoFeed(buffer)
}

const getAudioPosition = (feed, lagFrames = 0) => {
	checkNumber(lagFrames, "lagFrames must be a finite number", Number.isFinite)
	return bindings.audioPosition(feedView(feed), lagFrames)
}

const compareAudioPositions = (a, b) => Math.sign(a.generation - b.generation)
	|| Math.sign(a.segment - b.segment)
	|| Math.sign(a.time - b.time)

module.exports = {
	Feed,
	AudioFeed,
	VideoFeed,
	feedView,
	checkOwnFeed,
	linkFeed,
	createAudioFeed,
	createVideoFeed,
	getAudioPosition,
	compareAudioPositions,
}
