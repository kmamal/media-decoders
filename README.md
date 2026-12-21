# @kmamal/media-decoders

Audio and video decoding for Node.js via [FFmpeg](https://ffmpeg.org/).

Supports these formats (but read also about [patented codecs](#patented-codecs)):

- **Containers**: mp4/mov/m4a, webm/mkv, ogg, wav, aiff, mp3, flac, aac (ADTS)
- **Video**: AV1 (dav1d), VP8, VP9, Theora, H.264, HEVC
- **Audio**: Opus, Vorbis, FLAC, MP3, AAC, PCM (8 to 64 bit, integer and float, A-law, µ-law)

This package officially supports Linux, Mac, and Windows.
Prebuilt binaries exist for x64 and arm architectures on all supported platforms.

## Installation

```sh
npm install @kmamal/media-decoders
```

You do __not__ need to install FFmpeg yourself.
The prebuilt addon and the FFmpeg libraries come in a separate package for each platform, like `@kmamal/media-decoders-linux-x64`, which npm installs automatically as an optional dependency.
No install scripts run, so there is nothing to approve.

Don't install with `--omit=optional`, since that leaves out the binaries.
On other platforms, or to use your own build, see [Building from source](docs/building-from-source.md).

## Examples

### Audio (using decodeAudio)

```js
const decoders = require('@kmamal/media-decoders')

const clip = await decoders.decodeAudio('song.ogg', { sampleRate: 48000, start: 10, end: 15 })
console.log(clip.sampleRate, clip.channels.length, clip.channels[0].length)
// Prints `48000 2 240000`
// Assumes that `song.ogg` is stereo and at least 15 seconds long.
```

### Video (using decodeFrame and decodeVideo)

```js
const decoders = require('@kmamal/media-decoders')

const poster = await decoders.decodeFrame('movie.webm', 0)
console.log(poster.width, poster.height, poster.timestamp, poster.data.length) // 1280 720 0 3686400

for await (const frame of decoders.decodeVideo('movie.webm', { start: 10, end: 15 })) {
	console.log(frame.width, frame.height, frame.timestamp, frame.data.length)
	// Prints `1280 720 10 3686400` for the first frame. 150 frames in total. The next has timestamp 10.0333…
	// Assumes that `movie.webm` is 1280×720, 30 frames per second, and at least 15 seconds long.
}
```

### Audio (using AudioReader)

```js
const decoders = require('@kmamal/media-decoders')

const file = await decoders.open('song.ogg')
const audio = file.tracks.find((track) => track.type === 'audio')
const reader = audio.createReader({ sampleRate: 48000 })

let block
while ((block = await reader.readChannels(4096))) {
	console.log(block.timestamp, block.frames, block.channels.length)
	// Prints `0 4096 2` for the first block. The last one may have fewer frames.
	// Assumes that `song.ogg` is stereo, starts at time 0, and is longer than 4096 samples at 48 kHz.
}
file.close()
```

### Video (using VideoReader)

```js
const decoders = require('@kmamal/media-decoders')

const file = await decoders.open('movie.webm')
const video = file.tracks.find((track) => track.type === 'video')
const reader = video.createReader({ format: 'rgba', frames: 4 })

let frame
while ((frame = await reader.read())) {
	console.log(frame.width, frame.height, frame.timestamp, frame.data.length)
	// Prints `1280 720 0 3686400` for the first frame. The next has timestamp 0.0333…
	// Assumes that `movie.webm` is 1280×720, 30 frames per second, and starts at time 0.
	reader.release(frame) // Otherwise the reader stalls once all 4 frames are held
}
file.close()
```

### Audio and video together (streamed over the network)

```js
const decoders = require('@kmamal/media-decoders')

const response = await fetch('https://example.com/movie.webm')
const source = decoders.createByteSource()
const opening = decoders.open(source)

const download = async () => {
	let offset = 0
	for await (const chunk of response.body) {
		if (source.closed) { break }
		if (!source.push(offset, chunk)) { await source.drain() }
		offset += chunk.byteLength
	}
	if (!source.closed) { source.end() }
}
const downloading = download() // Runs alongside the decoding

const file = await opening
const audio = file.tracks.find((track) => track.type === 'audio').createReader({ sampleRate: 48000 })
const video = file.tracks.find((track) => track.type === 'video').createReader({ format: 'rgba' })

const readAudio = async () => {
	let block
	while ((block = await audio.readChannels(4800))) {
		console.log('audio', block.timestamp, block.frames)
	}
}

const readVideo = async () => {
	let frame
	while ((frame = await video.read())) {
		console.log('video', frame.timestamp, frame.width, frame.height)
		video.release(frame)
	}
}

// Read both tracks together, so that neither holds up the other
await Promise.all([ downloading, readAudio(), readVideo() ])
file.close()
```

## Documentation

The full [API Reference](https://github.com/kmamal/media-decoders/tree/main/docs/api-reference.md) documents every function.

## Patented codecs

H.264, HEVC and AAC are covered by patents. They are included in the default installation for convenience.
If you are building something that you don't plan to share with others then you'll be fine.
But if you are planning to distribute an application that uses these patented codecs then you will have to license them.
This is entirely your responsibility and not covered here.

If you don't actually need these codecs, and you still want to distribute your software, then you have the option of only bundling the patent-free codecs in your application. This project uses FFMpeg binaries downloaded from the releases of the [build-ffmpeg](https://github.com/kmamal/build-ffmpeg) project. Each release includes two versions of each binary:

- The `full` version of the binary includes the patented codecs.
- The `free` version of the binary doesn't.

The `full` binaries come in the prebuilt package for your platform (`node_modules/@kmamal/media-decoders-<platform>-<arch>/`).
The `free` binaries are attached to each release of this package, as `ffmpeg-free-v<version>-<platform>-<arch>.tar.gz`.
To ship the `free` binaries, copy the prebuilt package's files to a folder of your own, extract the `free` archive over them, and point `MEDIA_DECODERS_DIST` at that folder when your application runs.
The best place to do this is as an extra step in your packaging process.

Regardless what version of the binaries you download, this package functions the same way. The only observable difference is that the value of `availableCodecs` will be different.
