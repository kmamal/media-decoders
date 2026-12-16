# API Reference

## Overview

The API is organized in three "layers".
Each one is built on the one below it, and gives up some control for simplicity.

- **The decode functions**: decode a file, or a range of it, in a single call.
  This is the simplest API.
  It works well when all you need is to load a file from disk or from the network, and turn it into samples or frames to work with.
  It consists of the following functions:

    - [decodeAudio](#decodersdecodeaudiosource-options)
    - [decodeAudioInterleaved](#decodersdecodeaudiointerleavedsource-options)
    - [decodeFrame](#decodersdecodeframesource-time-options)
    - [decodeVideo](#decodersdecodevideosource-options)

- **The readers**: decode a file incrementally, one block of audio or one frame of video at a time.
  You open the file once, look at its tracks, and pull from as many of them as you need, while you seek, loop, and decide how much to read and when.
  It consists of the following:

    - [decoders.open()](#decodersopensource-options), which resolves to a [MediaFile](#class-mediafile) with its [tracks](#class-track)
    - [audioTrack.createReader()](#audiotrackcreatereaderoptions), which returns an [AudioReader](#class-audioreader)
    - [videoTrack.createReader()](#videotrackcreatereaderoptions), which returns a [VideoReader](#class-videoreader)

- **[The feeds](#feeds)**: decode a file into shared memory that a reader on any thread consumes.
  You still open the file as for the readers, but you attach its tracks to feeds instead of creating readers.
  This is the API for real-time playback, where a busy thread must never starve the output, and where audio and video must stay in sync.
  [`@kmamal/media-elements`](https://github.com/kmamal/media-elements) builds its players on it.
  It consists of the following:

    - [createAudioFeed()](#decoderscreateaudiofeed) and [createAudioFeedReader()](#decoderscreateaudiofeedreaderfeed-options), for sound
    - [createAudioFeedWriter()](#decoderscreateaudiofeedwriterfeed-options), which feeds sound that the program makes itself, such as a microphone's, to the same readers
    - [createVideoFeed()](#decoderscreatevideofeed), [createVideoFeedReader()](#decoderscreatevideofeedreaderfeed-options) and [createVideoFeedSampler()](#decoderscreatevideofeedsamplerfeed-options), for video
    - [audioTrack.attachFeed()](#audiotrackattachfeedfeed), [videoTrack.attachFeed()](#videotrackattachfeedfeed-options), [file.attachSilentFeed()](#fileattachsilentfeedfeed) and [feed.detach()](#feeddetach), which connect a file's tracks to the feeds
    - [getAudioPosition()](#decodersgetaudiopositionfeed-lagframes), which tells what is being heard, to sync the video to it

Because each layer is built on the one below it, a file decodes the same way whichever API you use.

## Contents

- [Sources](#sources)
- [Choosing a track](#choosing-a-track)
- [Media time and segments](#media-time-and-segments)
- [Event emitters](#event-emitters)
- [Errors](#errors)
- [decoders](#decoders)
  - [decoders.versions](#decodersversions)
  - [decoders.availableCodecs](#decodersavailablecodecs)
  - [decoders.decodeAudio(source[, options])](#decodersdecodeaudiosource-options)
  - [decoders.decodeAudioInterleaved(source[, options])](#decodersdecodeaudiointerleavedsource-options)
  - [decoders.decodeFrame(source, time[, options])](#decodersdecodeframesource-time-options)
  - [decoders.decodeVideo(source[, options])](#decodersdecodevideosource-options)
  - [decoders.open(source[, options])](#decodersopensource-options)
  - [class MediaFile](#class-mediafile)
    - [Event: 'decodeError'](#event-decodeerror)
    - [Event: 'stall'](#event-stall)
    - [Event: 'close'](#file-event-close)
    - [file.id](#fileid)
    - [file.duration](#fileduration)
    - [file.startTime](#filestarttime)
    - [file.format](#fileformat)
    - [file.tracks](#filetracks)
    - [file.loop](#fileloop)
    - [file.setLoop(loop)](#filesetlooploop)
    - [file.lastSegment](#filelastsegment)
    - [file.seek(time)](#fileseektime)
    - [file.attachSilentFeed(feed)](#fileattachsilentfeedfeed)
    - [file.closed](#fileclosed)
    - [file.close()](#fileclose)
  - [class Track](#class-track)
  - [class VideoTrack extends Track](#class-videotrack-extends-track)
    - [videoTrack.createReader([options])](#videotrackcreatereaderoptions)
    - [videoTrack.attachFeed(feed[, options])](#videotrackattachfeedfeed-options)
  - [class VideoReader](#class-videoreader)
    - [Event: 'close'](#video-reader-event-close)
    - [videoReader.format](#videoreaderformat)
    - [videoReader.width](#videoreaderwidth)
    - [videoReader.height](#videoreaderheight)
    - [videoReader.read([options])](#videoreaderreadoptions)
    - [videoReader.tryRead()](#videoreadertryread)
    - [videoReader.wait([options])](#videoreaderwaitoptions)
    - [videoReader.release(frame)](#videoreaderreleaseframe)
    - [videoReader.ended](#videoreaderended)
    - [videoReader.closed](#videoreaderclosed)
    - [videoReader.close()](#videoreaderclose)
  - [class VideoFrame](#class-videoframe)
  - [class AudioTrack extends Track](#class-audiotrack-extends-track)
    - [audioTrack.createReader([options])](#audiotrackcreatereaderoptions)
    - [audioTrack.attachFeed(feed)](#audiotrackattachfeedfeed)
  - [class AudioReader](#class-audioreader)
    - [Event: 'close'](#audio-reader-event-close)
    - [audioReader.sampleRate](#audioreadersamplerate)
    - [audioReader.channels](#audioreaderchannels)
    - [audioReader.readChannels(frames[, options])](#audioreaderreadchannelsframes-options)
    - [audioReader.readInterleaved(frames[, options])](#audioreaderreadinterleavedframes-options)
    - [audioReader.readChannelsInto(channels[, options])](#audioreaderreadchannelsintochannels-options)
    - [audioReader.readInterleavedInto(data[, options])](#audioreaderreadinterleavedintodata-options)
    - [audioReader.ended](#audioreaderended)
    - [audioReader.closed](#audioreaderclosed)
    - [audioReader.close()](#audioreaderclose)
  - [class AudioBlock](#class-audioblock)
  - [class AudioChannelsBlock extends AudioBlock](#class-audiochannelsblock-extends-audioblock)
  - [class AudioInterleavedBlock extends AudioBlock](#class-audiointerleavedblock-extends-audioblock)
- [Feeds](#feeds)
  - [Threads](#threads)
  - [Generations](#generations)
  - [Syncing video to audio](#syncing-video-to-audio)
  - [decoders.createAudioFeed()](#decoderscreateaudiofeed)
  - [decoders.createVideoFeed()](#decoderscreatevideofeed)
  - [class Feed](#class-feed)
    - [feed.type](#feedtype)
    - [feed.buffer](#feedbuffer)
    - [feed.file](#feedfile)
    - [feed.track](#feedtrack)
    - [feed.detach()](#feeddetach)
    - [feed.destroy()](#feeddestroy)
  - [class AudioFeed extends Feed](#class-audiofeed-extends-feed)
  - [class VideoFeed extends Feed](#class-videofeed-extends-feed)
  - [decoders.getAudioPosition(feed[, lagFrames])](#decodersgetaudiopositionfeed-lagframes)
  - [decoders.compareAudioPositions(a, b)](#decoderscompareaudiopositionsa-b)
  - [decoders.createAudioFeedReader(feed, options)](#decoderscreateaudiofeedreaderfeed-options)
  - [class AudioFeedReader](#class-audiofeedreader)
    - [Event: 'close'](#audio-feed-reader-event-close)
    - [audioFeedReader.readInto(channels[, options])](#audiofeedreaderreadintochannels-options)
    - [audioFeedReader.wait([frames[, options]])](#audiofeedreaderwaitframes-options)
    - [audioFeedReader.sampleRate](#audiofeedreadersamplerate)
    - [audioFeedReader.channels](#audiofeedreaderchannels)
    - [audioFeedReader.ended](#audiofeedreaderended)
    - [audioFeedReader.error](#audiofeedreadererror)
    - [audioFeedReader.closed](#audiofeedreaderclosed)
    - [audioFeedReader.primary](#audiofeedreaderprimary)
    - [audioFeedReader.close()](#audiofeedreaderclose)
  - [decoders.createAudioFeedWriter(feed, options)](#decoderscreateaudiofeedwriterfeed-options)
  - [class AudioFeedWriter](#class-audiofeedwriter)
    - [audioFeedWriter.write(channels)](#audiofeedwriterwritechannels)
    - [audioFeedWriter.end()](#audiofeedwriterend)
    - [audioFeedWriter.sampleRate](#audiofeedwritersamplerate)
    - [audioFeedWriter.ended](#audiofeedwriterended)
  - [class VideoFeedConsumer](#class-videofeedconsumer)
    - [Event: 'close'](#video-feed-consumer-event-close)
    - [videoFeedConsumer.release(frame)](#videofeedconsumerreleaseframe)
    - [videoFeedConsumer.format](#videofeedconsumerformat)
    - [videoFeedConsumer.width](#videofeedconsumerwidth)
    - [videoFeedConsumer.height](#videofeedconsumerheight)
    - [videoFeedConsumer.error](#videofeedconsumererror)
    - [videoFeedConsumer.closed](#videofeedconsumerclosed)
    - [videoFeedConsumer.close()](#videofeedconsumerclose)
  - [decoders.createVideoFeedReader(feed, options)](#decoderscreatevideofeedreaderfeed-options)
  - [class VideoFeedReader extends VideoFeedConsumer](#class-videofeedreader-extends-videofeedconsumer)
    - [videoFeedReader.read([options])](#videofeedreaderreadoptions)
    - [videoFeedReader.tryRead()](#videofeedreadertryread)
    - [videoFeedReader.wait([options])](#videofeedreaderwaitoptions)
    - [videoFeedReader.ended](#videofeedreaderended)
  - [decoders.createVideoFeedSampler(feed, options)](#decoderscreatevideofeedsamplerfeed-options)
  - [class VideoFeedSampler extends VideoFeedConsumer](#class-videofeedsampler-extends-videofeedconsumer)
    - [videoFeedSampler.at(position)](#videofeedsampleratposition)
    - [videoFeedSampler.wait(position[, options])](#videofeedsamplerwaitposition-options)
    - [videoFeedSampler.ended](#videofeedsamplerended)
- [Byte sources](#byte-sources)
  - [decoders.createByteSource([options])](#decoderscreatebytesourceoptions)
  - [class ByteSource](#class-bytesource)
    - [Event: 'request'](#event-request)
    - [Event: 'drain'](#event-drain)
    - [Event: 'close'](#byte-source-event-close)
    - [byteSource.push(offset, bytes)](#bytesourcepushoffset-bytes)
    - [byteSource.drain()](#bytesourcedrain)
    - [byteSource.restart(offset)](#bytesourcerestartoffset)
    - [byteSource.size](#bytesourcesize)
    - [byteSource.setSize(size)](#bytesourcesetsizesize)
    - [byteSource.end()](#bytesourceend)
    - [byteSource.fail([message])](#bytesourcefailmessage)
    - [byteSource.bufferedRanges](#bytesourcebufferedranges)
    - [byteSource.window](#bytesourcewindow)
    - [byteSource.closed](#bytesourceclosed)
    - [byteSource.close()](#bytesourceclose)

## Sources

Every function that decodes a file takes the same kinds of sources:

- A path to a file on disk, as a `<string>`.
- A buffer that holds the file's whole contents, already read, as an `<ArrayBuffer>`, a `<SharedArrayBuffer>` or an `<ArrayBufferView>`.
  Its bytes are copied.
- A [`ByteSource`](#class-bytesource) that you fill yourself with bytes as they arrive, for example from the network.

## Choosing a track

The decode functions ([`decoders.decodeAudio()`](#decodersdecodeaudiosource-options), [`decoders.decodeAudioInterleaved()`](#decodersdecodeaudiointerleavedsource-options), [`decoders.decodeFrame()`](#decodersdecodeframesource-time-options) and [`decoders.decodeVideo()`](#decodersdecodevideosource-options)) decode one track of a file, which the `selectTrack` option picks.

Without `selectTrack`, they decode the default track that FFmpeg picks.

`selectTrack` is a function that is called once the file is open with an array of the file's tracks of the right type, audio or video, in the order of [`file.tracks`](#filetracks), and returns the track to decode.
It allows choosing by the tracks' properties:

```js
const clip = await decoders.decodeAudio('movie.mkv', {
	selectTrack: (tracks) => tracks.find((track) => track.language === 'deu'),
})
```

## Media time and segments

All times are in seconds.
Media time starts at the file's [`startTime`](#filestarttime), the earliest start of its tracks, so the first frame of a typical file is at `0` and [`duration`](#fileduration) is measured from there.
A track that starts later is filled in up to its first timestamp: with silence for audio, and with a black frame for video.

Playback is divided into segments, inside each of which timestamps only go forward.
Every [`seek()`](#fileseektime), and every time a [looping](#fileloop) file wraps around to its start, begins a new segment.
Segments are numbered in order, and [video frames](#class-videoframe), [audio blocks](#class-audioblock) and [feed positions](#decodersgetaudiopositionfeed-lagframes) carry the number of the segment they belong to.
Compare segment numbers before timestamps, so that a frame from before a seek is never mistaken for one after it.

## Event emitters

Objects that emit events ([`MediaFile`](#class-mediafile), [`VideoReader`](#class-videoreader), [`AudioReader`](#class-audioreader), [`AudioFeedReader`](#class-audiofeedreader), [`VideoFeedReader`](#class-videofeedreader-extends-videofeedconsumer), [`VideoFeedSampler`](#class-videofeedsampler-extends-videofeedconsumer) and [`ByteSource`](#class-bytesource)) are Node.js [`EventEmitters`](https://nodejs.org/api/events.html), so the usual `on()`, `once()`, `off()`, `removeAllListeners()`, etc. all work.

Each object accepts only the event names listed in this document.
Attaching a listener for any other event name throws.
Every event is an object with a `type` property that holds the event's name.

Every emitter also supports the special `'*'` event.
Listeners registered for `'*'` receive every event the object emits, with the event's name as an extra first argument:

```js
file.on('*', (type, event) => { console.log(type, event) })
```

When you close an object, it emits `'close'`, and then removes all of its listeners at the end of the current tick, and attaching new listeners to it throws.

If one of your listeners throws, the library catches the exception and re-emits it as an `'error'` event on the same object.
As with any `EventEmitter`, if there is no `'error'` listener the exception is rethrown, which usually becomes an uncaught exception.

## Errors

Damaged or truncated data doesn't stop a file.
A packet that the decoder rejects is skipped and decoding goes on, as the `ffmpeg` command does, so the picture or sound resumes where the decoder can pick up again, usually at the next keyframe.
Damage that the demuxer notices, such as a broken container element or a checksum mismatch, is skipped too, although the demuxer may skip everything up to the next point it can resynchronize at, which can be the end of the file.

Each of these is emitted as a [`'decodeError'`](#event-decodeerror) event, with `fatal` set to `false`.

A fatal error ends a track: its decoder can't be opened, it has no data at all, or reading the file fails, for example after [`byteSource.fail()`](#bytesourcefailmessage).
The track's reader still returns what was decoded before the error, and then rejects with the error.
A failed read ends every track of the file, and seeking or looping doesn't restart them.

Each of these is emitted as a [`'decodeError'`](#event-decodeerror) event, with `fatal` set to `true`.

Damage that FFmpeg doesn't notice, such as changed bytes inside an MP3 frame, decodes into wrong pictures or sound without an error.

Errors are `<Error>` objects with these extra properties:
- `code: 'ERR_DECODE'`
- `errno: <number>|<null>` FFmpeg's negative error code, such as `-5` for a failed read, or `null` for an error that FFmpeg only logged.
- `fatal: <boolean>` Whether the error ended the track, or every track if `track` is `null`.
- `track: <Track>|<null>` The [track](#class-track) that the error happened in, or `null` for an error of the whole file, such as a failed read or a demuxer error.

Every other error that the library throws or rejects with, except for invalid arguments, has a `code` too:
- `'ERR_OPEN'` The file can't be opened. It also has `errno`, such as `-2` (`ENOENT`) for a missing file.
- `'ERR_NO_TRACK'` The file has no track of the type that a decode function needs, or the [`selectTrack` function](#choosing-a-track) chose none.
- `'ERR_NO_DATA'` [`decoders.decodeAudio()`](#decodersdecodeaudiosource-options) found no audio in the track.
- `'ERR_NO_DECODER'` No decoder is available for the track's codec.
- `'ERR_TOO_LONG'` The result of [`decoders.decodeAudio()`](#decodersdecodeaudiosource-options) would be longer than `maxFrames`.
- `'ERR_TRACK_TYPE'` The track is of the wrong type for the call, such as a video feed [attached](#audiotrackattachfeedfeed) to an audio track.
- `'ERR_TRACK_BUSY'` The track already has a reader or a feed.
- `'ERR_FEED_BUSY'` The feed already has the most readers it can take, which is `8`.
- `'ERR_ALREADY_ATTACHED'` The feed is already attached to a file or an [audio feed writer](#class-audiofeedwriter), or the file already has a [silent feed](#fileattachsilentfeedfeed).
- `'ERR_WRITER_ENDED'` The [audio feed writer](#class-audiofeedwriter) has [ended](#audiofeedwriterend).
- `'ERR_FEED_DESTROYED'` The feed was [destroyed](#feeddestroy).
- `'ERR_FOREIGN_FEED'` The feed was created by a different copy of this package, because the project has it installed more than once. Feeds only work within the copy that created them.
- `'ERR_FILE_CLOSED'`, `'ERR_READER_CLOSED'`, `'ERR_SOURCE_CLOSED'` The file, reader or [byte source](#class-bytesource) is closed.
  A pending read or wait of a reader rejects with `'ERR_READER_CLOSED'` when the reader or its file closes.

Invalid arguments throw an error without a `code`: a `TypeError` for a value of the wrong type, including a non-integer where an integer is needed, and a `RangeError` for a value of the right type outside the allowed range or set.


## decoders

### decoders.versions

- `<object>`
  - `ffmpeg: <string>` The FFmpeg release that the libraries were built from.
  - `avcodec, avformat, avutil, swscale, swresample: <number>` The versions of the individual libraries, packed by FFmpeg as `major << 16 | minor << 8 | micro`.

The versions of the FFmpeg libraries that were loaded at runtime.

### decoders.availableCodecs

- `<string>[]`

The names of the codecs that the loaded FFmpeg libraries can decode, in alphabetical order, such as `'av1'`, `'h264'` and `'opus'`.
The names are the ones that [`track.codec`](#class-track) uses.
The list depends on which [variant](../README.md#patented-codecs) of the libraries is installed.

### decoders.decodeAudio(source[, options])

- `source: `[`<Source>`](#sources) The file to decode.
- `options: <object>`
  - `selectTrack: <Function>` Chooses the audio track to decode. See [Choosing a track](#choosing-a-track). Default: the audio track that FFmpeg picks
  - `start: <number>` Where the result starts, in seconds. Must be non-negative. Default: `0`
  - `end: <number>` Where the result ends, in seconds. Must be greater than `start`. Default: the end of the audio
  - `sampleRate: <number>` The sample rate of the result. Must be an integer from `3000` to `768000`. Default: the sample rate of the track
  - `channels: <number>` The number of channels to mix the track to. Must be an integer between `1` and `512`. Default: the track's channels
  - `maxChannels: <number>` The most channels of the result. A track with more channels is mixed down to this many. Must be an integer between `1` and `512`. Default: no limit
  - `maxFrames: <number>` The most frames that the result may have. Must be a positive integer. Default: no limit
  - `signal: <AbortSignal>` Aborts the decode. Default: none
- Returns: `<Promise>` Resolves to an `<object>`:
  - `sampleRate: <number>` The sample rate of the channels.
  - `channels: <Float32Array>[]` One array of samples per channel.

Decodes an audio track of a file into float32 samples.
The result is in [media time](#media-time-and-segments), so a track that starts late begins with silence, and gaps in its timestamps are filled with silence too.

The `channels` and `maxChannels` options are mutually exclusive.

### decoders.decodeAudioInterleaved(source[, options])

- `source`, `options`: As for [`decoders.decodeAudio()`](#decodersdecodeaudiosource-options).
- Returns: `<Promise>` Resolves to an `<object>`:
  - `sampleRate: <number>` The sample rate of the samples.
  - `channels: <number>` The number of channels.
  - `data: <Float32Array>` The samples, with the channels interleaved.

Works like [`decoders.decodeAudio()`](#decodersdecodeaudiosource-options), but puts all the channels in one array. For example a stereo track will result in an array that alternates between left and right samples like `L R L R …`.

### decoders.decodeFrame(source, time[, options])

- `source: `[`<Source>`](#sources) The file to decode.
- `time: <number>` The [media time](#media-time-and-segments) of the frame, in seconds. Must be non-negative.
- `options: <object>`
  - `selectTrack: <Function>` Chooses the video track to decode. See [Choosing a track](#choosing-a-track). Default: the video track that FFmpeg picks
  - `format: <string>` The pixel format of the frames: `'rgba'`, `'yuv420p'` or `'gray'`. Default: `'rgba'`
  - `width: <number>` The width of the frames in pixels. Must be a positive integer. Default: the track's width, after rotation is applied.
  - `height: <number>` The height of the frames in pixels. Must be a positive integer. Default: the track's height, after rotation is applied.
  - `maxThreads: <number>` How many threads the decoder and the scaler may use between them. Must be a positive integer. Default: the number of cores
  - `signal: <AbortSignal>` Aborts the decode. Default: none
- Returns: `<Promise>` Resolves to the [`<VideoFrame>`](#class-videoframe) that is shown at `time`, or to `null` if the track has no frames.

Decodes one frame of a video track.

### decoders.decodeVideo(source[, options])

- `source: `[`<Source>`](#sources) The file to decode.
- `options: <object>`
  - `selectTrack: <Function>` As for [`decoders.decodeFrame()`](#decodersdecodeframesource-time-options).
  - `start: <number>` The [media time](#media-time-and-segments) to start at, in seconds. Must be non-negative. Default: `0`
  - `end: <number>` The media time to stop at, in seconds. Must be greater than `start`. Default: the end of the track
  - `format: <string>` The pixel format of the frames: `'rgba'`, `'yuv420p'` or `'gray'`. Default: `'rgba'`
  - `width: <number>` The width of the frames in pixels. Must be a positive integer. Default: the track's width, after rotation is applied.
  - `height: <number>` The height of the frames in pixels. Must be a positive integer. Default: the track's height, after rotation is applied.
  - `frames: <number>` How many frames the reader's pool holds. Must be an integer from `2` to `1024`. Default: `4`
  - `maxThreads: <number>` How many threads the decoder and the scaler may use between them. Must be a positive integer. Default: the number of cores
  - `signal: <AbortSignal>` Aborts the decode. Default: none
- Returns: `<AsyncGenerator>` Yields [`<VideoFrame>`s](#class-videoframe) in order.

Decodes a video track from `start` to `end` and serves the frames via the returned generator.

A yielded frame is valid until you ask for the next one, after which its memory is reused, so copy anything that you keep.

### decoders.open(source[, options])

- `source: `[`<Source>`](#sources) The file to open.
- `options: <object>`
  - `maxQueuedBytes: <number>` The most bytes of undecoded data that one track may hold. Must be a positive number or `Infinity`. Default: `67108864` (64 MiB)
  - `loop: <boolean>` Whether the file should [loop](#filesetlooploop). Default: `false`
  - `signal: <AbortSignal>` Aborts the opening. Default: none
- Returns: `<Promise>` Resolves to a [`<MediaFile>`](#class-mediafile).

Opens a file and probes its tracks.
The returned file gives you access to the reader and feed APIs.

An important note on `maxQueuedBytes`:
A file reads all of its tracks together, so if you open a reader or attach a feed for a track, and then forget to read from it, it will stall.
A reader or feed that is not being read holds on to its data while the others go ahead.
When one track fill up to `maxQueuedBytes`, the file stops reading until that track is read.
If the file stays stalled like this for one second, it emits [`'stall'`](#event-stall) with the track that is full.
You must read the tracks together, or stop the ones you don't need: close their [video](#videoreaderclose) or [audio](#audioreaderclose) readers, or [detach](#feeddetach) their feeds.
To read the tracks one after the other instead, for example all of the audio and then all of the video, open the file with `maxQueuedBytes: Infinity`, which keeps all of the unread data in memory.

## class MediaFile

The API does not expose the `MediaFile` class, so you can't (and shouldn't) use it with the `new` operator.
Instead, [`decoders.open()`](#decodersopensource-options) resolves to objects of type `MediaFile`.

### Event: 'decodeError'

- `error: <Error>` The [error](#errors).

Emitted each time an error happens while decoding.

### Event: 'stall'

- `track: <Track>` The [track](#class-track) that holds [`maxQueuedBytes`](#decodersopensource-options) of data that is not being read.

Emitted when the file has been blocked for one second because one track holds `maxQueuedBytes` of data.
It is emitted once per stall.
It will be re-emitted only after the file has read more data and stalled again.

<a id="file-event-close"></a>

### Event: 'close'

Emitted when the file is [closed](#fileclose).

### file.id

- `<number>`

A unique identifier for this opened file.
[`decoders.getAudioPosition()`](#decodersgetaudiopositionfeed-lagframes) reports it as `file`, to tell which file a feed's sound came from.

### file.duration

- `<number>`

The length of the file in seconds, measured from [`startTime`](#filestarttime).

### file.startTime

- `<number>`

The earliest start time of the file's tracks, in seconds, in the file's own timeline.
All other times in the API are relative to it.

For example, a clip cut out of a TV broadcast keeps the broadcast's timestamps, so its first frame might be stamped at `3612.4` seconds.
Its `startTime` is `3612.4`, and the API subtracts that from every time, so the clip still starts at `0` like any other file.

### file.format

- `<string>`

The name of the FFmpeg demuxer that opened the file, such as `'matroska,webm'` or `'mov,mp4,m4a,3gp,3g2,mj2'`.

### file.tracks

- [`<Track>`](#class-track)`[]`

The file's tracks, in the order they are stored in the file.

### file.loop

- `<boolean>`

Is `true` if the file should start over when it reaches its end.

### file.setLoop(loop)

- `loop: <boolean>` Whether the file should loop.

Setting this to `true`, makes the file start over when it reaches its end.
Turning looping on for a file that has already ended starts it over.
Each time it wraps around starts a new [segment](#media-time-and-segments).

### file.lastSegment

- `<number>`

The number of the most recent [segment](#media-time-and-segments).

### file.seek(time)

- `time: <number>` The time to seek to, in seconds. Negative times are treated as `0`.
- Returns: `<number>` The number of the new [segment](#media-time-and-segments).

Starts a new segment at `time` for all tracks.

### file.attachSilentFeed(feed)

- `feed:` [`<AudioFeed>`](#class-audiofeed-extends-feed) An audio feed from [`decoders.createAudioFeed()`](#decoderscreateaudiofeed).
- Returns: `<number>` The feed's new [generation](#generations).

Starts writing one channel of silence for the file's duration into the feed.

It gives a video without sound a clock to [sync](#syncing-video-to-audio) its picture to.

A file can have only one silent feed attached at a time.

### file.closed

- `<boolean>`

Is `true` once the file has been closed.

### file.close()

Closes the file and frees its resources.

## class Track

The API does not expose the `Track` class, so you can't (and shouldn't) use it with the `new` operator.
It serves as the base class for [`VideoTrack`](#class-videotrack-extends-track) and [`AudioTrack`](#class-audiotrack-extends-track), and the entries of [`file.tracks`](#filetracks) whose `type` is `'other'` are plain `Track` objects.

All tracks have these properties:

- `index: <number>` The position of the track in `file.tracks`.
- `id: <number>` The identifier the container gives the track, such as the `track_ID` in MP4 and MOV or the PID in MPEG-TS, or `0` where FFmpeg doesn't read one, as in Matroska, WebM and Ogg.
- `type: <string>` One of `'video'`, `'audio'` or `'other'`.
- `codec: <string>` The name of the codec, as in [`decoders.availableCodecs`](#decodersavailablecodecs).
- `decodable: <boolean>` Is `true` if the loaded libraries have a decoder for the codec.
- `language: <string>|<null>` The language of the track as the file tags it, usually a three-letter ISO 639-2 code such as `'eng'`, or `null` if the file doesn't say or says `'und'` (undetermined).
- `title: <string>|<null>` The title of the track as the file tags it, such as `'Commentary'`, or `null` if it has none.
- `default: <boolean>` Is `true` if the file marks the track as one to play by default.
- `startTime: <number>` The time of the track's first frame, relative to the file's [`startTime`](#filestarttime).
- `duration: <number>|<null>` The length of the track in seconds, or `null` if the file doesn't say.

## class VideoTrack extends Track

The API does not expose the `VideoTrack` class, so you can't (and shouldn't) use it with the `new` operator.
Instead, the entries of [`file.tracks`](#filetracks) whose `type` is `'video'` are objects of type `VideoTrack`.
They have these properties in addition to anything inherited from [`Track`](#class-track):

- `width, height: <number>` The coded size of the picture in pixels.
- `displayWidth, displayHeight: <number>` The size that the picture is meant to be shown at, after correcting for non-square pixels and the rotation.
- `rotation: <number>` How far the picture is rotated clockwise when it is shown: `0`, `90`, `180` or `270`.
- `flip: <boolean>` Is `true` if the picture is mirrored horizontally before it is rotated.
- `frameRate: <number>|<null>` The frame rate that FFmpeg guesses for the track, or `null` if it can't guess one.
- `colorMatrix: <string>` The colour matrix: `'bt601'`, `'bt709'` or `'bt2020'`. When the file doesn't say, pictures smaller than 720 rows are taken to be `'bt601'` and larger ones `'bt709'`.
- `fullRange: <boolean>` Is `true` if the samples use the full range instead of the limited (studio) range.
- `transfer: <string>` The transfer function: `'sdr'`, `'pq'` or `'hlg'`.

`rotation` and `flip` come from the stream's display matrix, such as the one in a phone recording.
Frames come out upright, as the `ffmpeg` command's autorotation makes them.
Matrices that rotate by other angles than multiples of 90° are ignored.

### videoTrack.createReader([options])

- `options: <object>`
  - `format: <string>` The pixel format of the frames: `'rgba'`, `'yuv420p'` or `'gray'`. Default: `'rgba'`
  - `width: <number>` The width of the frames in pixels. Must be a positive integer. Default: the track's width, after rotation is applied.
  - `height: <number>` The height of the frames in pixels. Must be a positive integer. Default: the track's height, after rotation is applied.
  - `frames: <number>` How many frames the reader's pool holds. Must be an integer from `2` to `1024`. Default: `4`
  - `maxThreads: <number>` How many threads the decoder and the scaler may use between them. Must be a positive integer. Default: the number of cores
- Returns: [`<VideoReader>`](#class-videoreader)

Starts decoding the track, and returns a reader for it.

The frames are converted to `format` and scaled to `width` × `height`.
`(width + 128) × (height + 128)` must be less than `2 ** 28`.

A track can have one reader or one attached feed, but not both.
Closing the reader frees the track for a new one, or for a feed.
A new reader starts where the file's other readers and feeds are (the earliest of them), or where the last one stopped, or at the last seek.

### videoTrack.attachFeed(feed[, options])

- `feed:` [`<VideoFeed>`](#class-videofeed-extends-feed) A video feed from [`decoders.createVideoFeed()`](#decoderscreatevideofeed).
- `options: <object>`
  - `maxThreads: <number>` How many threads the decoder and the scaler may use between them. Must be a positive integer. Default: the number of cores
- Returns: `<number>` The feed's new [generation](#generations).

Starts decoding the track into the feed, which you then read through a [`VideoFeedReader`](#class-videofeedreader-extends-videofeedconsumer) or a [`VideoFeedSampler`](#class-videofeedsampler-extends-videofeedconsumer).

A track can have one reader or one attached feed, but not both.
Detaching the feed frees the track for a new one, or for a reader.
A new feed starts where the file's other readers and feeds are (the earliest of them), or where the last one stopped, or at the last seek.

## class VideoReader

The API does not expose the `VideoReader` class, so you can't (and shouldn't) use it with the `new` operator.
Instead, [`videoTrack.createReader()`](#videotrackcreatereaderoptions) returns objects of type `VideoReader`.

<a id="video-reader-event-close"></a>

### Event: 'close'

Emitted when the reader or its file is closed.

### videoReader.format

- `<string>`

The pixel format of the frames, as the reader was created with.

### videoReader.width

- `<number>`

The width of the frames in pixels, as the reader was created with.

### videoReader.height

- `<number>`

The height of the frames in pixels, as the reader was created with.

### videoReader.read([options])

- `options: <object>`
  - `signal: <AbortSignal>` Aborts the read. Default: none
- Returns: `<Promise>` Resolves to the next [`<VideoFrame>`](#class-videoframe), or to `null` once the track has [ended](#videoreaderended).

### videoReader.tryRead()

- Returns: [`<VideoFrame>`](#class-videoframe)`|<null>` The next frame, or `null` if none is ready yet.

### videoReader.wait([options])

- `options: <object>`
  - `signal: <AbortSignal>` Aborts the wait. Default: none
- Returns: `<Promise>` Resolves when a frame is ready or the track has ended.

### videoReader.release(frame)

- `frame:` [`<VideoFrame>`](#class-videoframe) A frame that this reader returned.

Gives the frame's memory back to the pool, so the reader can decode into it again.

### videoReader.ended

- `<boolean>`

Is `true` if the track has reached its end and all its frames have been read, or if the reader or the file is closed.
A [seek](#fileseektime) or a [loop](#fileloop) makes it `false` again.

### videoReader.closed

- `<boolean>`

Is `true` once the reader or the file has been closed.

### videoReader.close()

Stops decoding the track and frees the reader's pool.

The track can then be given a new reader, or be [attached](#videotrackattachfeedfeed-options) to a feed.

## class VideoFrame

The API does not expose the `VideoFrame` class, so you can't (and shouldn't) use it with the `new` operator.
Instead, [`VideoReader`](#class-videoreader), [`VideoFeedReader`](#class-videofeedreader-extends-videofeedconsumer), [`VideoFeedSampler`](#class-videofeedsampler-extends-videofeedconsumer), [`decoders.decodeFrame()`](#decodersdecodeframesource-time-options) and [`decoders.decodeVideo()`](#decodersdecodevideosource-options) return objects of type `VideoFrame`.

They are plain objects with these properties:

- `width, height: <number>` The size of the frame in pixels, as set by the reader.
- `displayWidth, displayHeight: <number>` The track's [`displayWidth` and `displayHeight`](#class-videotrack-extends-track).
- `format: <string>` The reader's pixel format.
- `planes: <Uint8Array>[]` The pixels, without padding between rows:
  - `'rgba'`: one plane of 4 bytes per pixel.
  - `'gray'`: one plane of 1 byte per pixel.
  - `'yuv420p'`: three planes, Y at full size and U and V at half the size in each direction, rounded up.
- `data: <Uint8Array>` The only plane, for `'rgba'` and `'gray'` frames.
- `timestamp: <number>` The [media time](#media-time-and-segments) of the frame.
- `duration: <number>` How long the frame is shown for.
- `segment: <number>` The [segment](#media-time-and-segments) that the frame belongs to.
- `file: <number>` The [`id`](#fileid) of the file that the frame came from.
- `colorMatrix: <string>` The colour matrix of this frame, for `'yuv420p'` and `'gray'` frames, with the same values as the track's [`colorMatrix`](#class-videotrack-extends-track).
- `fullRange: <boolean>` The range of this frame, for `'yuv420p'` and `'gray'` frames, with the same meaning as the track's [`fullRange`](#class-videotrack-extends-track).
- `transfer: <string>` The transfer function of this frame, with the same values as the track's [`transfer`](#class-videotrack-extends-track).

The colour fields come from the decoded picture, so they can differ from the track's, which come from the file's headers, and can change partway through a stream.

`'rgba'` frames have been converted with their own colour matrix and range, so they don't have `colorMatrix` and `fullRange`.
`'yuv420p'` and `'gray'` frames keep the stream's samples as they are.
HDR transfer functions are not applied to any format.

The planes are views into the reader's internal buffers.
They stay valid until you [release](#videoreaderreleaseframe) the frame, after which the reader writes new pixels into them.
The buffers are `SharedArrayBuffer`s, so a frame can be posted to a worker without a copy.

## class AudioTrack extends Track

The API does not expose the `AudioTrack` class, so you can't (and shouldn't) use it with the `new` operator.
Instead, the entries of [`file.tracks`](#filetracks) whose `type` is `'audio'` are objects of type `AudioTrack`.

They have these properties in addition to anything inherited from [`Track`](#class-track):

- `sampleRate: <number>` The sample rate of the track.
- `channels: <number>` The number of channels.

### audioTrack.createReader([options])

- `options: <object>`
  - `sampleRate: <number>` The sample rate of the blocks. Must be an integer between `3000` and `768000`. Default: the track's `sampleRate`
  - `channels: <number>` The number of channels to mix the track to. Must be an integer between `1` and `512`. Default: the track's `channels`
  - `maxChannels: <number>` The most channels of the blocks. A track with more channels is mixed down to this many. Must be an integer between `1` and `512`. Default: no limit
- Returns: [`<AudioReader>`](#class-audioreader)

Starts decoding the track, and returns a reader that pulls it.

The sound is resampled to `sampleRate`, and mixed up or down to `channels`, or down to `maxChannels`.
The `channels` and `maxChannels` options are mutually exclusive.

A track can have one reader or one attached feed, but not both.
Closing the reader frees the track for a new one, or for a feed.
A new reader starts where the file's other readers and feeds are (the earliest of them), or where the last one stopped, or at the last seek.

### audioTrack.attachFeed(feed)

- `feed:` [`<AudioFeed>`](#class-audiofeed-extends-feed) An audio feed from [`decoders.createAudioFeed()`](#decoderscreateaudiofeed).
- Returns: `<number>` The feed's new [generation](#generations).

Starts decoding the track into the feed, which you then read through an [`AudioFeedReader`](#class-audiofeedreader).

A track can have one reader or one attached feed, but not both.
Closing the reader frees the track for a new one, or for a feed.
A new reader starts where the file's other readers and feeds are (the earliest of them), or where the last one stopped, or at the last seek.

## class AudioReader

The API does not expose the `AudioReader` class, so you can't (and shouldn't) use it with the `new` operator.
Instead, [`audioTrack.createReader()`](#audiotrackcreatereaderoptions) returns objects of type `AudioReader`.

Every read resolves to an [`<AudioChannelsBlock>`](#class-audiochannelsblock-extends-audioblock) or an [`<AudioInterleavedBlock>`](#class-audiointerleavedblock-extends-audioblock), depending on the method, and you can mix the methods freely on the same reader.
Each read waits until it can fill the whole block.
A block is shorter than asked for only where it reaches a [segment](#media-time-and-segments) boundary, when the track ends, or (if you haven't specified the `channels` option) when the track's channel count changes.

<a id="audio-reader-event-close"></a>

### Event: 'close'

Emitted when the reader or its file is closed.

### audioReader.sampleRate

- `<number>`

The sample rate of the blocks, as the reader was created with.

### audioReader.channels

- `<number>`

The number of channels in each block.

This is the `channels` option if you passed it, and otherwise the track's `channels`, capped at `maxChannels`.

### audioReader.readChannels(frames[, options])

- `frames: <number>` How many frames of sound to read. Must be a positive integer.
- `options: <object>`
  - `signal: <AbortSignal>` Aborts the read. Default: none
- Returns: `<Promise>` Resolves to the next [`<AudioChannelsBlock>`](#class-audiochannelsblock-extends-audioblock), or to `null` once the track has [ended](#audioreaderended).

Reads `frames` frames into new arrays, one per channel.
The returned arrays belong to the caller, and are as long as the block.

### audioReader.readInterleaved(frames[, options])

- `frames: <number>` How many frames of sound to read. Must be a positive integer.
- `options: <object>`
  - `signal: <AbortSignal>` Aborts the read. Default: none
- Returns: `<Promise>` Resolves to the next [`<AudioInterleavedBlock>`](#class-audiointerleavedblock-extends-audioblock), or to `null` once the track has [ended](#audioreaderended).

Reads `frames` frames into a new array with the channels interleaved.
The returned array belongs to the caller, and is as long as the block.

### audioReader.readChannelsInto(channels[, options])

- `channels: <Float32Array>[]` One array per channel to fill. Must hold at least one array, and the arrays must not be empty.
- `options: <object>`
  - `signal: <AbortSignal>` Aborts the read. Default: none
- Returns: `<Promise>` Resolves to the next [`<AudioChannelsBlock>`](#class-audiochannelsblock-extends-audioblock), or to `null` once the track has [ended](#audioreaderended).

Fills the arrays with as many frames as the shortest of them holds, and resolves to a block whose `channels` are the same arrays.
Arrays past the reader's `channels` are filled with silence, and channels past the number of arrays are dropped.
In a shorter block, the samples past `frames` are silence.

### audioReader.readInterleavedInto(data[, options])

- `data: <Float32Array>` The array to fill, with room for a whole number of frames of the reader's `channels`.
- `options: <object>`
  - `signal: <AbortSignal>` Aborts the read. Default: none
- Returns: `<Promise>` Resolves to the next [`<AudioInterleavedBlock>`](#class-audiointerleavedblock-extends-audioblock), or to `null` once the track has [ended](#audioreaderended).

Fills the array with interleaved samples, and resolves to a block whose `data` is the same array.
In a shorter block, the samples past `frames * channels` are silence.

### audioReader.ended

- `<boolean>`

Is `true` if the track has reached its end and all its sound has been read, or if the reader or the file is closed.
A [seek](#fileseektime) or a [loop](#fileloop) makes it `false` again.

### audioReader.closed

- `<boolean>`

Is `true` once the reader or the file has been closed.

### audioReader.close()

Stops decoding the track and detaches the file from the reader's feed.

The track can then be given a new reader, or be [attached](#audiotrackattachfeedfeed) to a feed.

## class AudioBlock

The API does not expose the `AudioBlock` class, so you can't (and shouldn't) use it with the `new` operator.
It only serves as the base class for [`AudioChannelsBlock`](#class-audiochannelsblock-extends-audioblock) and [`AudioInterleavedBlock`](#class-audiointerleavedblock-extends-audioblock).

All blocks are plain objects with these properties:

- `frames: <number>` How many frames the block holds.
- `timestamp: <number>` The [media time](#media-time-and-segments) of the first frame.
- `segment: <number>` The [segment](#media-time-and-segments) that the block belongs to. A block never spans two segments.

## class AudioChannelsBlock extends AudioBlock

The API does not expose the `AudioChannelsBlock` class, so you can't (and shouldn't) use it with the `new` operator.
Instead, [`audioReader.readChannels()`](#audioreaderreadchannelsframes-options) and [`audioReader.readChannelsInto()`](#audioreaderreadchannelsintochannels-options) resolve to objects of type `AudioChannelsBlock`.

They have these properties in addition to anything inherited from [`AudioBlock`](#class-audioblock):

- `channels: <Float32Array>[]` An array of samples per channel.

## class AudioInterleavedBlock extends AudioBlock

The API does not expose the `AudioInterleavedBlock` class, so you can't (and shouldn't) use it with the `new` operator.
Instead, [`audioReader.readInterleaved()`](#audioreaderreadinterleavedframes-options) and [`audioReader.readInterleavedInto()`](#audioreaderreadinterleavedintodata-options) resolve to objects of type `AudioInterleavedBlock`.

They have these properties in addition to anything inherited from [`AudioBlock`](#class-audioblock):

- `channels: <number>` The number of channels.
- `data: <Float32Array>` The samples, with the channels interleaved (e.g. `L R L R …` for stereo).

## Feeds

A feed is shared memory that one track of a file decodes into, and that readers consume, on the same thread or on any other.
A feed can have up to `8` readers at once.

An audio track is attached to an [`AudioFeed`](#class-audiofeed-extends-feed) and read through an [`AudioFeedReader`](#class-audiofeedreader), and a video track is attached to a [`VideoFeed`](#class-videofeed-extends-feed) and read through a [`VideoFeedReader`](#class-videofeedreader-extends-videofeedconsumer) or a [`VideoFeedSampler`](#class-videofeedsampler-extends-videofeedconsumer).

```js
const audioFeed = decoders.createAudioFeed()
const videoFeed = decoders.createVideoFeed()
audioTrack.attachFeed(audioFeed)
videoTrack.attachFeed(videoFeed)

const reader = decoders.createAudioFeedReader(audioFeed, { sampleRate: 48000 })
const sampler = decoders.createVideoFeedSampler(videoFeed, { format: 'rgba', width: 1280, height: 720 })

reader.readInto(channels)
const { frame } = sampler.at(decoders.getAudioPosition(audioFeed, lagFrames))
```

A video feed is read by one of two kinds of reader, each of which allocates a pool of frames in the size and format that it asks for, and scales every frame to that size:

- A [`VideoFeedReader`](#class-videofeedreader-extends-videofeedconsumer) hands out every frame in order, through [`read()`](#videofeedreaderreadoptions) and [`tryRead()`](#videofeedreadertryread), for readers that must not skip any, such as encoders.
- A [`VideoFeedSampler`](#class-videofeedsampler-extends-videofeedconsumer) hands out the frame for a position, through [`at(position)`](#videofeedsampleratposition), for display, and lets the track's thread skip the frames that are already behind it.

Several readers and samplers can read one video feed at once, in any mix of sizes and formats.
The track decodes each frame once and scales it for each of them.
Its thread decodes only as far ahead as the reader or sampler that is furthest behind has room for, so one that is open but not being read stalls the others.
A reader or sampler that opens next to others makes the track decode again from the earliest position that any of them shows, so the others don't miss a frame.

### Generations

Every attach of a feed, with [`audioTrack.attachFeed()`](#audiotrackattachfeedfeed), [`videoTrack.attachFeed()`](#videotrackattachfeedfeed-options) or [`file.attachSilentFeed()`](#fileattachsilentfeedfeed), starts a new generation of the feed.
Generations are numbered from `1`, and the attach returns the new one.

The [positions](#decodersgetaudiopositionfeed-lagframes) of an audio feed carry the generation that wrote their sound.
For a moment after a new file is attached, the feed still reports positions from the earlier one, and a generation below the one that the attach returned is how you tell them apart.
[Segment](#media-time-and-segments) numbers belong to the file, so they carry on when the same file is attached again, and start over when another file is attached, which is why positions are ordered by generation first.

Each feed counts its own attaches, so the generations of two feeds don't match, even when they are attached to the same file.
To match up positions or frames of different feeds, compare their `file` instead.

### Syncing video to audio

Media players use the audio as the clock that keeps the picture in sync with the sound.
Audio is picked as the clock because it can't skip or block without being heard as a glitch, whereas the picture can drop or repeat a frame without anyone noticing.

A player passes the latency of its audio output to [`decoders.getAudioPosition()`](#decodersgetaudiopositionfeed-lagframes), to get the position that is being heard, and passes that position to [`videoFeedSampler.at()`](#videofeedsampleratposition), to get the frame to show.

A file without an audio track doesn't have a clock.
A [silent feed](#fileattachsilentfeedfeed) gives such a file a sound of the right length, so the player can treat it exactly like a file with sound.

### decoders.createAudioFeed()

- Returns: [`<AudioFeed>`](#class-audiofeed-extends-feed) A new audio feed.

The feed lives in native memory until it is [destroyed](#feeddestroy).

### decoders.createVideoFeed()

- Returns: [`<VideoFeed>`](#class-videofeed-extends-feed) A new video feed.

The feed lives in native memory until it is [destroyed](#feeddestroy).

## class Feed

The API does not expose the `Feed` class, so you can't (and shouldn't) use it with the `new` operator.
It serves as the base class for [`AudioFeed`](#class-audiofeed-extends-feed) and [`VideoFeed`](#class-videofeed-extends-feed).

### feed.type

- `<string>` `'audio'` or `'video'`.

### feed.buffer

- `<SharedArrayBuffer>`

The buffer that corresponds to the feed.

### feed.file

- [`<MediaFile>`](#class-mediafile)`|<null>`

The file that the feed is attached to, or `null` if it is not attached.

### feed.track

- [`<Track>`](#class-track)`|<null>`

The track that the feed is attached to, or `null` if it is not attached or is a [silent feed](#fileattachsilentfeedfeed).

### feed.detach()

Stops writing to the feed.
The feed's readers stay open and read nothing until the feed is attached again.

### feed.destroy()

Signals that the feed's native memory can be freed. The call only takes effect after the feed has [detached](#feeddetach) and all its readers are closed.

This function must be explicitly called when you are done using the feed.
Because feeds can be copied to other threads, and each thread has its own garbage collector, the cleanup can not be done automatically.

## class AudioFeed extends Feed

The API does not expose the `AudioFeed` class, so you can't (and shouldn't) use it with the `new` operator.
Instead, [`decoders.createAudioFeed()`](#decoderscreateaudiofeed) returns objects of type `AudioFeed`.

- Their [`type`](#feedtype) is `'audio'`.
- They are attached with [`audioTrack.attachFeed()`](#audiotrackattachfeedfeed), or with [`file.attachSilentFeed()`](#fileattachsilentfeedfeed), in which case their [`track`](#feedtrack) is `null`.
- Instead of a file, they can be written to with [`decoders.createAudioFeedWriter()`](#decoderscreateaudiofeedwriterfeed-options), in which case their [`file`](#feedfile) and [`track`](#feedtrack) are `null`.
- They are read with [`decoders.createAudioFeedReader()`](#decoderscreateaudiofeedreaderfeed-options).
- [`decoders.getAudioPosition()`](#decodersgetaudiopositionfeed-lagframes) tells what is being heard from them.

## class VideoFeed extends Feed

The API does not expose the `VideoFeed` class, so you can't (and shouldn't) use it with the `new` operator.
Instead, [`decoders.createVideoFeed()`](#decoderscreatevideofeed) returns objects of type `VideoFeed`.

- Their [`type`](#feedtype) is `'video'`.
- They are attached with [`videoTrack.attachFeed()`](#videotrackattachfeedfeed-options).
- They are read with [`decoders.createVideoFeedReader()`](#decoderscreatevideofeedreaderfeed-options) or [`decoders.createVideoFeedSampler()`](#decoderscreatevideofeedsamplerfeed-options).

### decoders.getAudioPosition(feed[, lagFrames])

- `feed:` [`<AudioFeed>`](#class-audiofeed-extends-feed)`|<SharedArrayBuffer>` An audio feed from [`decoders.createAudioFeed()`](#decoderscreateaudiofeed), or its [`buffer`](#feedbuffer).
- `lagFrames: <number>` How many of the feed's frames the position lies behind what the [primary](#audiofeedreaderprimary) reader has consumed, or ahead of it if negative. Must be a finite number. Default: `0`
- Returns: `<object>`
  - `file: <number>` The [`id`](#fileid) of the file that the sound came from, or `-1` if the feed has no sound yet.
  - `generation: <number>` The [generation](#generations) that wrote the sound, or `-1` if the feed has no sound yet.
  - `segment: <number>` The [segment](#media-time-and-segments) of the sound, or `-1` if the feed has no sound yet.
  - `time: <number>` The [media time](#media-time-and-segments) of the sound.
  - `ended: <boolean>` Is `true` once the position is the end of the file.

Tells where in the file the feed's sound is.
A player passes the latency of its output as `lagFrames`, to get the position that is being heard, and can hand that to [`videoFeedSampler.at()`](#videofeedsampleratposition) to show the matching picture.

The position follows the feed's [primary](#audiofeedreaderprimary) reader.

`lagFrames` counts the feed's frames, at the primary reader's sample rate, before any [`rate`](#audiofeedreaderreadintochannels-options) is applied.
So at a `rate` of `2`, every frame that is heard covers two of them, and a player passes twice its latency.

With a positive `lagFrames`, the position counts back from what the reader has consumed.
It can land in a segment or a generation before the one that is being read, and counting back past the oldest sound that the feed remembers gives the oldest position it has.
Since the position moves back as `lagFrames` grows, a caller whose lag varies between calls can get a position earlier than its last one, and has to keep its own position from going backwards.

With a negative `lagFrames`, the position counts ahead, for a consumer whose own latency is larger than the audio's, such as video shown behind a compositor.
It counts from where the reader will continue, which after a seek is the start of the new segment rather than what the reader consumed last.
It stops at the end of the sound that has been written so far.
It is a prediction: a seek drops the sound it was taken from, and turning off [`loop`](#filesetlooploop) cuts sound of the next pass that has already been written.

`ended` is `false` from the moment [`seek()`](#fileseektime) or [`setLoop()`](#filesetlooploop) returns until the file's thread has caught up, as for [`audioFeedReader.ended`](#audiofeedreaderended).

To order two positions of the same feed, use [`decoders.compareAudioPositions()`](#decoderscompareaudiopositionsa-b).
To match positions of different feeds, compare `file` instead, because each feed counts its own [generations](#generations).

### decoders.compareAudioPositions(a, b)

- `a, b: <object>` Two positions of the same feed, from [`decoders.getAudioPosition()`](#decodersgetaudiopositionfeed-lagframes).
- Returns: `<number>` `-1` if `a` comes before `b`, `1` if it comes after, and `0` if they are the same.

Orders the positions by generation, then by segment, then by time.
A position from before anything was heard comes before every other position.
Positions of different feeds can't be ordered this way, because each feed counts its own [generations](#generations).

### decoders.createAudioFeedReader(feed, options)

- `feed:` [`<AudioFeed>`](#class-audiofeed-extends-feed)`|<SharedArrayBuffer>` An audio feed from [`decoders.createAudioFeed()`](#decoderscreateaudiofeed), or its [`buffer`](#feedbuffer).
- `options: <object>`
  - `sampleRate: <number>` The sample rate to read at. Must be an integer between `3000` and `768000`.
  - `channels: <number>` A fixed number of channels to mix every track to. Must be an integer between `1` and `512`. Default: none
  - `maxChannels: <number>` The most channels to read when `channels` is not set. Tracks with more channels are mixed down to this many. Must be an integer between `1` and `512`. Default: `8`
  - `buffer: <number>` How many seconds of sound the file's thread decodes ahead of the reader. Must be a positive number. Default: `1`
  - `primary: <boolean>` Whether the reader asks to be the feed's [primary](#audiofeedreaderprimary) reader. Default: `false`
- Returns: [`<AudioFeedReader>`](#class-audiofeedreader)

Creates the reading side of a feed.

Without `channels`, the sound keeps the channels of its track, up to `maxChannels`, so a [read](#audiofeedreaderreadintochannels-options) stops short where that count changes, such as at a switch of track or in a file whose channels change midway.
With `channels`, the file's thread mixes every track up or down to that count, so reads never stop short for it, and a file without a track plays that many channels of silence instead of one.
The `channels` and `maxChannels` options are mutually exclusive.

The reader allocates its own buffer, of `buffer` × `sampleRate` frames of `channels` or `maxChannels` channels, and at least 256 frames.
A larger buffer rides out longer stalls of the file's thread, such as a slow network, while a smaller one uses less memory.

Each reader has its own buffer, sample rate and channels, and the file's thread decodes the sound once and converts it for each of them.
The file's thread decodes only as far ahead as the reader that is furthest behind has room for.
A reader that stops reading while others go on counts as stalled once the others have played half of its buffer: it stops being primary, and when its buffer is full, its oldest sound is dropped to make room, so it doesn't hold up the others.
It picks up where the dropped sound ends, and can become primary again once it reads.
A reader that is the only one open on its feed is never overrun, and the file waits for it instead.

The first reader of a feed is handled like a seek to where the feed's last reader stopped, or to the current position.
A reader that opens next to others doesn't move them: it starts at the primary reader's position, and is silent until the sound that the others have already buffered has played, after which it hears the same sound as them.
Closing a reader doesn't disturb the others either.

## class AudioFeedReader

The API does not expose the `AudioFeedReader` class, so you can't (and shouldn't) use it with the `new` operator.
Instead, [`decoders.createAudioFeedReader()`](#decoderscreateaudiofeedreaderfeed-options) returns objects of type `AudioFeedReader`.

<a id="audio-feed-reader-event-close"></a>

### Event: 'close'

Emitted when the reader is [closed](#audiofeedreaderclose).

### audioFeedReader.readInto(channels[, options])

- `channels: <Float32Array>[]` One array per channel to fill. Must hold at least one array.
- `options: <object>`
  - `rate: <number>` How many frames of the feed each frame of the block takes up, which plays the sound faster or slower. Must be a positive number. Default: `1`
  - `gain: <number>` A factor that every sample is multiplied by, such as a player's volume. Must be a finite number. Default: `1`
  - `preservesPitch: <boolean>` Whether a `rate` other than `1` keeps the pitch of the sound. Default: `false`
- Returns: `<number>` How many frames came from the file.

Fills as many frames as the shortest of the arrays holds.
Samples past the returned count are silence, and arrays past the sound's [`channels`](#audiofeedreaderchannels) are silence along their whole length.
The call never blocks: when the feed doesn't have enough sound yet, the rest of the block is silence.

A block runs on across a loop, so a looping file plays without gaps.
After a seek, the next block starts at the seek's target, and a block that was being read as the seek happened can end with sound from before the seek.
A block has one channel count, so where the sound changes its number of channels, the block stops short and the rest of it is silence.
The next block starts with the new channel count.
Without `preservesPitch`, a `rate` other than `1` changes the pitch along with the speed.
It is applied by linear interpolation between the feed's samples, without an anti-aliasing filter, so above `1` the frequencies above half the reader's sample rate divided by `rate` fold back down as aliasing.
With a `rate` other than `1`, a loop restarts on its first sample, so it drifts by less than one sample at each loop.
With `preservesPitch`, a `rate` other than `1` time-stretches the sound with WSOLA instead: it plays overlapping 40ms pieces of the feed, each one shifted by up to 7.5ms to line up with the one before it, and spaces them out by `rate` in the feed.
The reader holds about 50ms of the feed for this, so the [position](#decodersgetaudiopositionfeed-lagframes) and [`ended`](#audiofeedreaderended) follow the sound that has been returned rather than what was taken from the feed.
When the feed starves, or a block stops short at the sound's end or a change in its number of channels, the sound that the reader holds plays out at its own speed before the block stops.
When a read turns `preservesPitch` off or sets `rate` back to `1`, the reader first plays out what it holds at its own speed, so a seek or a change of speed can take about 50ms to be heard.
When `gain` differs from the previous read's, it ramps linearly across the block from the old value to the new one, so that a change of volume doesn't click.

### audioFeedReader.wait([frames[, options]])

- `frames: <number>` The number of frames that the next read needs. Default: `128`
- `options: <object>`
  - `rate: <number>` The `rate` that the next read will use. Must be a positive number. Default: `1`
  - `preservesPitch: <boolean>` The `preservesPitch` that the next read will use. Default: `false`
  - `signal: <AbortSignal>` Aborts the wait. Default: none
- Returns: `<Promise>` Resolves when the next `readInto()` with those options can fill `frames` frames from the file.

A reader that isn't tied to real time, such as an offline render, awaits `wait()` before each `readInto()`, so that it never mistakes a starved feed for silence.
The promise also resolves when the sound reaches its end or a change in its number of channels, except for an end that a pending [seek](#fileseektime) or [loop](#fileloop) is about to replace, and when the feed has no file attached.
The promise resolves once the feed holds half of the reader's `buffer`, even for larger `frames`.

### audioFeedReader.sampleRate

- `<number>`

The sample rate that the reader was opened at.

### audioFeedReader.channels

- `<number>`

The number of channels in the sound that the last `readInto()` read, or `0` before the reader has read any sound.

### audioFeedReader.ended

- `<boolean>`

Is `true` once the reader has consumed the sound up to the end of the file.
A [seek](#fileseektime), or turning on [`loop`](#filesetlooploop) after the end, makes it `false` as soon as `seek()` or `setLoop()` returns, even before the file's thread has caught up.

### audioFeedReader.error

- `<Error>|<null>`

The [fatal error](#errors) that ended the feed's track or file, or `null` if there was none.
It is set as soon as the file's thread fails, and the sound decoded before the error still plays up to the [end](#audiofeedreaderended).
It is cleared when the feed is attached again.

The feed carries the error itself, so a reader on another thread, which has no access to the [`MediaFile`](#class-mediafile), sees it too.
It is a new `<Error>` with the same message as the one that the file emitted in its [`'decodeError'`](#event-decodeerror) event, and with:
- `code: 'ERR_DECODE'`
- `errno: <number>|<null>` FFmpeg's negative error code, such as `-5` for a failed read, or `null` for an error that FFmpeg only logged.
- `fatal: <boolean>` Always `true`.
- `track: <null>` Always `null`, because the feed doesn't know the track.
Messages longer than 127 bytes are cut short.

### audioFeedReader.closed

- `<boolean>`

Is `true` once the reader has been closed.

### audioFeedReader.primary

- `<boolean>`

Is `true` while the reader is the feed's primary reader.

The primary reader is the one that [`decoders.getAudioPosition()`](#decodersgetaudiopositionfeed-lagframes) follows, so it is the clock that a player syncs its picture to.
It is the earliest reader opened with the `primary` option that has received sound, and otherwise the earliest open reader, skipping readers that have [stalled](#decoderscreateaudiofeedreaderfeed-options) while others play.
When it closes, the role passes on to the next one.

### audioFeedReader.close()

Closes the reader.

### decoders.createAudioFeedWriter(feed, options)

- `feed:` [`<AudioFeed>`](#class-audiofeed-extends-feed)`|<SharedArrayBuffer>` An audio feed from [`decoders.createAudioFeed()`](#decoderscreateaudiofeed), or its [`buffer`](#feedbuffer).
- `options: <object>`
  - `sampleRate: <number>` The sample rate of the sound that will be written. Must be an integer between `3000` and `768000`.
  - `latency: <number>` How many seconds of sound to keep buffered for each reader, on top of two of the largest blocks written so far. Must be a positive number. Default: `0.04`
- Returns: [`<AudioFeedWriter>`](#class-audiofeedwriter)

Attaches a writer to the feed, so that sound that the program makes in real time, such as a microphone's or a synthesizer's, reaches the feed's readers in the same way that a file's sound does.
The feed can't be attached to a file at the same time, so both this function and [`audioTrack.attachFeed()`](#audiotrackattachfeedfeed) throw `'ERR_ALREADY_ATTACHED'` while the other one holds it.

The writer and the readers run on independent clocks, such as a microphone's and a sound card's, so their rates never match exactly.
The writer converts the sound to each reader's sample rate and channels, and keeps each reader's buffer at about `latency` seconds plus two of the largest blocks written so far, by playing the sound up to 0.2% faster or slower.
When a reader stops reading, its oldest sound is dropped to bring it back to that level, and when it runs dry, the writer pads it with silence and buffers half as much more from then on.
A reader that opens later starts with the sound written after it opened.

[`decoders.getAudioPosition()`](#decodersgetaudiopositionfeed-lagframes) counts the seconds that the primary reader has played since the writer attached, in segment `0`.

## class AudioFeedWriter

The API does not expose the `AudioFeedWriter` class, so you can't (and shouldn't) use it with the `new` operator.
Instead, [`decoders.createAudioFeedWriter()`](#decoderscreateaudiofeedwriterfeed-options) returns objects of type `AudioFeedWriter`.

### audioFeedWriter.write(channels)

- `channels: <Float32Array>[]` One array per channel of the sound. Must hold between `1` and `512` arrays.

Writes as many frames as the shortest of the arrays holds, to every reader of the feed.
The number of channels may change from one call to the next.
The call never blocks.

### audioFeedWriter.end()

Ends the sound and detaches the writer, so that the feed can be attached again.
The readers become [`ended`](#audiofeedreaderended) once they have played what was written.
Calling it again does nothing.

### audioFeedWriter.sampleRate

- `<number>`

The sample rate that the writer was created with.

### audioFeedWriter.ended

- `<boolean>`

Is `true` once [`end()`](#audiofeedwriterend) has been called.

## class VideoFeedConsumer

The API does not expose the `VideoFeedConsumer` class, so you can't (and shouldn't) use it with the `new` operator.
It only serves as the base class for [`VideoFeedReader`](#class-videofeedreader-extends-videofeedconsumer) and [`VideoFeedSampler`](#class-videofeedsampler-extends-videofeedconsumer).

The [frames](#class-videoframe) that both return take `displayWidth` and `displayHeight` from their track, so that a consumer without the file has them too.
Frames of a [segment](#media-time-and-segments) that a seek has replaced can still come out, so check their `segment`, as with a [`VideoReader`](#class-videoreader).

<a id="video-feed-consumer-event-close"></a>

### Event: 'close'

Emitted when the reader or sampler is [closed](#videofeedconsumerclose).

### videoFeedConsumer.release(frame)

- `frame:` [`<VideoFrame>`](#class-videoframe) A frame from this reader or sampler.

Gives the frame's buffer back to the pool.

### videoFeedConsumer.format

- `<string>`

The pixel format that the reader or sampler was opened with.

### videoFeedConsumer.width

- `<number>`

The width of the frames, as the reader or sampler was opened with.

### videoFeedConsumer.height

- `<number>`

The height of the frames, as the reader or sampler was opened with.

### videoFeedConsumer.error

- `<Error>|<null>`

The [fatal error](#errors) that ended the feed's track or file, or `null` if there was none, as for [`audioFeedReader.error`](#audiofeedreadererror).

### videoFeedConsumer.closed

- `<boolean>`

Is `true` once the reader or sampler has been closed.

### videoFeedConsumer.close()

Closes the reader or sampler.

Closing it doesn't disturb the feed's other readers and samplers.

Frames that you still hold keep their pixels, because their buffers belong to them.

### decoders.createVideoFeedReader(feed, options)

- `feed:` [`<VideoFeed>`](#class-videofeed-extends-feed)`|<SharedArrayBuffer>` A video feed from [`decoders.createVideoFeed()`](#decoderscreatevideofeed), or its [`buffer`](#feedbuffer).
- `options: <object>`
  - `format: <string>` The pixel format, one of `'rgba'`, `'yuv420p'` and `'gray'`, as for [`videoTrack.createReader()`](#videotrackcreatereaderoptions).
  - `width, height: <number>` The size of the frames in pixels. Must be positive integers, with `(width + 128) × (height + 128)` less than `2 ** 28`.
  - `frames: <number>` How many frames the pool holds. Must be an integer from `2` to `1024`. Default: `4`
- Returns: [`<VideoFeedReader>`](#class-videofeedreader-extends-videofeedconsumer)

Creates a reader that reads the feed's frames in order.

The pool is `frames` `SharedArrayBuffer`s of one frame each.
The frames that the reader holds count against it, so with nothing held, the track's thread decodes up to `frames` frames ahead.
Opening a reader is handled like a seek to the current position, as for audio.

## class VideoFeedReader extends VideoFeedConsumer

The API does not expose the `VideoFeedReader` class, so you can't (and shouldn't) use it with the `new` operator.
Instead, [`decoders.createVideoFeedReader()`](#decoderscreatevideofeedreaderfeed-options) returns objects of type `VideoFeedReader`.

### videoFeedReader.read([options])

- `options: <object>`
  - `signal: <AbortSignal>` Aborts the read. Default: none
- Returns: `<Promise>` Resolves to the next [`<VideoFrame>`](#class-videoframe), or to `null` once the reader has [ended](#videofeedreaderended), and when the feed has no file attached.

Waits for the next frame and hands it out as [`tryRead()`](#videofeedreadertryread) does.

### videoFeedReader.tryRead()

- Returns: [`<VideoFrame>`](#class-videoframe)`|<null>` The next frame, or `null` if there is none yet, or none anymore.

Hands out the decoded frames in order, without skipping any.

A frame stays yours until you [release](#videofeedconsumerreleaseframe) it, and the track's thread can't decode more frames than the pool has room for.

### videoFeedReader.wait([options])

- `options: <object>`
  - `signal: <AbortSignal>` Aborts the wait. Default: none
- Returns: `<Promise>` Resolves when the next [`tryRead()`](#videofeedreadertryread) returns a frame.

### videoFeedReader.ended

- `<boolean>`

Is `true` once [`tryRead()`](#videofeedreadertryread) has handed out the last frame of the file.

### decoders.createVideoFeedSampler(feed, options)

- `feed:` [`<VideoFeed>`](#class-videofeed-extends-feed)`|<SharedArrayBuffer>` A video feed from [`decoders.createVideoFeed()`](#decoderscreatevideofeed), or its [`buffer`](#feedbuffer).
- `options: <object>` The same options as for [`decoders.createVideoFeedReader()`](#decoderscreatevideofeedreaderfeed-options).
- Returns: [`<VideoFeedSampler>`](#class-videofeedsampler-extends-videofeedconsumer)

Creates a sampler that reads the feed's frame for a position.

## class VideoFeedSampler extends VideoFeedConsumer

The API does not expose the `VideoFeedSampler` class, so you can't (and shouldn't) use it with the `new` operator.
Instead, [`decoders.createVideoFeedSampler()`](#decoderscreatevideofeedsamplerfeed-options) returns objects of type `VideoFeedSampler`.

### videoFeedSampler.at(position)

- `position: <object>`
  - `file: <number>` The [`id`](#fileid) of the file to show. Default: the file that the feed is attached to.
  - `segment: <number>` The [segment](#media-time-and-segments) to show. Default: the file's latest segment.
  - `time: <number>` The [media time](#media-time-and-segments) to show.
- Returns: `<object>`
  - `frame:` [`<VideoFrame>`](#class-videoframe)`|<null>` The frame to show, or `null` if there has been none yet.
  - `ended: <boolean>` Is `true` once the position is past the end of the last frame of the file.

Returns the frame that is showing at `position`, which is the latest decoded frame of the segment that starts no later than `time`.
The call never blocks: when that frame isn't decoded yet, it returns the frame it returned before.
It returns the same object for as long as the frame stays the same, and the previous frame is released when it returns a new one, so a sampler holds at most one frame.

The [position](#decodersgetaudiopositionfeed-lagframes) of an audio feed of the same file can be passed as it is, to show the video that goes with the sound being heard: `at()` ignores its `generation` and `ended`.
For a `file` other than the one that the feed is attached to, `at()` keeps returning the frame it returned before, which covers the moment between attaching a new file to both feeds and hearing it.
Without a `segment`, a consumer that follows a clock of its own gets the frames of the latest seek.

Frames that end before the last position are skipped, so a display that falls behind catches up.

### videoFeedSampler.wait(position[, options])

- `position: <object>` A position as for [`at()`](#videofeedsampleratposition).
- `options: <object>`
  - `signal: <AbortSignal>` Aborts the wait. Default: none
- Returns: `<Promise>` Resolves when [`at(position)`](#videofeedsampleratposition) returns its final frame.

It is for samplers that aren't tied to real time, such as an offline render, and it waits until the frame for that position, or a later one, has been decoded.

### videoFeedSampler.ended

- `<boolean>`

Is `true` once the track has decoded its last frame.

## Byte sources

### decoders.createByteSource([options])

- `options: <object>`
  - `size: <number>` The size of the file in bytes, if it is known, as a non-negative integer. Default: unknown
  - `window: <object>` Keep only a window of bytes around the read position, instead of everything that was pushed. Default: no window
    - `ahead: <number>` How many bytes past the read position to keep, as a positive integer. Default: 16 MiB
    - `behind: <number>` How many bytes before the read position to keep, as a positive integer. Default: 4 MiB
- Returns: [`<ByteSource>`](#class-bytesource)

Creates a source that you fill with bytes, for example from `fetch`, so that a file can come from the network without FFmpeg's network code. Stop pushing once the source is [closed](#bytesourceclosed).

```js
const source = decoders.createByteSource({ size })
const opening = decoders.open(source)
let offset = 0
for await (const chunk of response.body) {
  if (source.closed) { break }
  source.push(offset, chunk)
  offset += chunk.byteLength
}
if (!source.closed) { source.end() }
const file = await opening
```

Without a `window`, the source keeps every byte that was pushed, and never asks you to slow down.
With a `window`, it keeps only the part of the file around the read position, and [`push()`](#bytesourcepushoffset-bytes) returns `false` once `window.ahead` bytes past the read position are buffered.
Either way, the source asks for the parts that it doesn't have with [`'request'`](#event-request) events, for example when the file seeks.
A server that supports range requests can answer them, so that a long file plays without being downloaded whole:

```js
const { headers } = await fetch(url, { method: 'HEAD' })
const source = decoders.createByteSource({
  size: Number(headers.get('content-length')),
  window: {},
})

let controller = null
const load = async (offset) => {
  controller?.abort()
  const current = controller = new AbortController()
  source.restart(offset)
  try {
    const response = await fetch(url, {
      headers: { range: `bytes=${offset}-` },
      signal: current.signal,
    })
    for await (const chunk of response.body) {
      if (!source.push(offset, chunk)) { await source.drain() }
      offset += chunk.byteLength
    }
    source.end()
  }
  catch (error) {
    if (current.signal.aborted || source.closed) { return }
    source.fail(error.message)
  }
}

source.on('request', ({ offset }) => { load(offset) })
source.on('close', () => { controller?.abort() })
load(0)
const file = await decoders.open(source)
```

## class ByteSource

The API does not expose the `ByteSource` class, so you can't (and shouldn't) use it with the `new` operator.
Instead, [`decoders.createByteSource()`](#decoderscreatebytesourceoptions) returns objects of type `ByteSource`.

### Event: 'request'

- `offset: <number>` The position in the file that the demuxer needs bytes from.

Emitted when the demuxer needs bytes from somewhere else than the current stream, usually after a seek.
Respond by calling [`restart(offset)`](#bytesourcerestartoffset) and then pushing bytes from that offset, for example from a ranged request.

### Event: 'drain'

Emitted when a source with a [`window`](#decoderscreatebytesourceoptions) that [`push()`](#bytesourcepushoffset-bytes) turned away has room for more bytes again.
A source without a window never emits it.

<a id="byte-source-event-close"></a>

### Event: 'close'

Emitted when the source is [closed](#bytesourceclose).

### byteSource.push(offset, bytes)

- `offset: <number>` The position of the bytes in the file, as a non-negative integer.
- `bytes: <ArrayBuffer>|<SharedArrayBuffer>|<ArrayBufferView>` The bytes. They are copied.
- Returns: `<boolean>` `false` if the source wants no more bytes for now.

Adds bytes to the source.
A source with a [`window`](#decoderscreatebytesourceoptions) returns `false` once `window.ahead` bytes past the read position are buffered.
A source without a window always returns `true`, unless it is closed.
After `false`, wait for the [`'drain'`](#event-drain) event or for [`drain()`](#bytesourcedrain) before pushing more.

### byteSource.drain()

- Returns: `<Promise>` Resolves when the source has room for more bytes or when it asks for other bytes.

### byteSource.restart(offset)

- `offset: <number>` The position that the next pushed bytes start at, as a non-negative integer.

Tells the source that a new stream of bytes begins at `offset`.
It also clears an error set by [`fail()`](#bytesourcefailmessage) and resolves pending [`drain()`](#bytesourcedrain) calls.

### byteSource.size

- `<number>|<null>`

The size of the file in bytes, or `null` if it isn't known yet or the source is closed.

### byteSource.setSize(size)

- `size: <number>` The size of the file in bytes, as a non-negative integer.

Sets the size of the file, once it becomes known.
Without a size, the demuxer can't seek relative to the end of the file.

### byteSource.end()

Tells the source that the current stream has reached the end of the file.
If the size wasn't known, it becomes the end of what was pushed.

### byteSource.fail([message])

- `message: <string>` A description of the failure. Default: `'error'`

Makes the demuxer's reads fail, for example after a network error.
The failure reaches the file as a [`'decodeError'`](#event-decodeerror), or rejects [`decoders.open()`](#decodersopensource-options) if the file isn't open yet.

### byteSource.bufferedRanges

- `<number[][]>` A list of `[ start, end ]` pairs of byte offsets, with `end` exclusive.

The ranges of the file that the source holds at the moment.

### byteSource.window

- `<object>|<null>`
  - `ahead: <number>`
  - `behind: <number>`

The window that the source was created with.

### byteSource.closed

- `<boolean>`

Is `true` once the source has been closed.

### byteSource.close()

Closes the source and frees its resources.
