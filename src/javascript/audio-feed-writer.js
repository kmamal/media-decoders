const { bindings, codedError } = require('./common')
const { checkChannelArrays, parseAudioFeedWriterOptions } = require('./options')
const { feedView } = require('./feeds')


const { limits } = bindings

class AudioFeedWriter {
	constructor (feed, { sampleRate, latency }) {
		this._native = new bindings.PcmFeedWriter(feedView(feed), sampleRate, latency)
		this.sampleRate = sampleRate
	}

	get ended () { return this._native.ended }

	write (channels) {
		checkChannelArrays(channels)
		if (channels.length > limits.maxAudioChannels) { throw new RangeError(`channels must have at most ${limits.maxAudioChannels} arrays`) }
		if (this.ended) { throw codedError('ERR_WRITER_ENDED', "the writer has ended") }
		this._native.write(channels)
	}

	end () {
		this._native.end()
	}
}

const createAudioFeedWriter = (feed, options) => new AudioFeedWriter(feed, parseAudioFeedWriterOptions(options))

module.exports = {
	AudioFeedWriter,
	createAudioFeedWriter,
}
