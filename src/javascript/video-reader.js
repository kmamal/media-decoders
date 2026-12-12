const { checkDimensions } = require('./options')
const { createVideoFeed } = require('./feeds')
const { VideoFeedReader } = require('./video-feed-reader')
const { TrackReader } = require('./track-reader')


class VideoReader extends TrackReader {
	constructor (session, track, options) {
		super(session, track)
		const { format, frames, maxThreads } = options
		const swap = track.rotation % 180 !== 0
		const width = options.width ?? (swap ? track.height : track.width)
		const height = options.height ?? (swap ? track.width : track.height)
		checkDimensions(width, height)

		this.format = format
		this.width = width
		this.height = height
		const feed = createVideoFeed()
		try {
			this._feedReader = new VideoFeedReader(feed, { format, width, height, frames }, this._makeError)
			try {
				session.attach(track, feed, maxThreads)
			}
			catch (error) {
				this._feedReader._close()
				throw error
			}
		}
		finally {
			feed.destroy()
		}
	}

	tryRead () {
		return this._feedReader.tryRead()
	}

	release (frame) {
		this._feedReader.release(frame)
	}

	wait (options) {
		return this._feedReader.wait(options)
	}

	read (options) {
		return this._feedReader.read(options).then((frame) => {
			if (!frame) { this._throwIfFailed() }
			return frame
		})
	}
}

module.exports = {
	VideoReader,
}
