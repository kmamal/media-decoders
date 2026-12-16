import { EventEmitter } from 'node:events'

export interface CloseEvent {
	readonly type: 'close'
}

export interface SignalOptions {
	signal?: AbortSignal
}

export type FrameFormat = 'rgba' | 'yuv420p' | 'gray'
export type ColorMatrix = 'bt601' | 'bt709' | 'bt2020'
export type Transfer = 'sdr' | 'pq' | 'hlg'

export interface VideoFrame {
	readonly width: number
	readonly height: number
	readonly displayWidth: number
	readonly displayHeight: number
	readonly format: FrameFormat
	readonly planes: Uint8Array[]
	readonly data?: Uint8Array
	readonly timestamp: number
	readonly duration: number
	readonly segment: number
	readonly file: number
	readonly colorMatrix?: ColorMatrix
	readonly fullRange?: boolean
	readonly transfer: Transfer
}

export interface VideoReaderOptions {
	format?: FrameFormat
	width?: number
	height?: number
	frames?: number
	maxThreads?: number
}

export interface VideoAttachOptions {
	maxThreads?: number
}

export interface VideoReader extends EventEmitter {
	on (event: 'close', listener: (event: CloseEvent) => void): this
	on (event: '*', listener: (type: 'close', event: CloseEvent) => void): this
	on (event: 'error', listener: (error: Error) => void): this

	readonly format: FrameFormat
	readonly width: number
	readonly height: number
	readonly ended: boolean
	readonly closed: boolean
	read (options?: SignalOptions): Promise<VideoFrame | null>
	tryRead (): VideoFrame | null
	wait (options?: SignalOptions): Promise<void>
	release (frame: VideoFrame): void
	close (): void
}

export interface AudioBlock {
	readonly frames: number
	readonly timestamp: number
	readonly segment: number
}

export interface AudioChannelsBlock extends AudioBlock {
	readonly channels: Float32Array[]
}

export interface AudioInterleavedBlock extends AudioBlock {
	readonly channels: number
	readonly data: Float32Array
}

export interface AudioReaderOptions {
	sampleRate?: number
	channels?: number
	maxChannels?: number
}

export interface AudioReader extends EventEmitter {
	on (event: 'close', listener: (event: CloseEvent) => void): this
	on (event: '*', listener: (type: 'close', event: CloseEvent) => void): this
	on (event: 'error', listener: (error: Error) => void): this

	readonly sampleRate: number
	readonly channels: number
	readonly ended: boolean
	readonly closed: boolean
	readChannels (frames: number, options?: SignalOptions): Promise<AudioChannelsBlock | null>
	readInterleaved (frames: number, options?: SignalOptions): Promise<AudioInterleavedBlock | null>
	readChannelsInto (channels: Float32Array[], options?: SignalOptions): Promise<AudioChannelsBlock | null>
	readInterleavedInto (data: Float32Array, options?: SignalOptions): Promise<AudioInterleavedBlock | null>
	close (): void
}

export interface Track {
	readonly index: number
	readonly id: number
	readonly type: 'video' | 'audio' | 'other'
	readonly codec: string
	readonly decodable: boolean
	readonly language: string | null
	readonly title: string | null
	readonly default: boolean
	readonly startTime: number
	readonly duration: number | null
}

export interface VideoTrack extends Track {
	readonly type: 'video'
	readonly width: number
	readonly height: number
	readonly displayWidth: number
	readonly displayHeight: number
	readonly rotation: 0 | 90 | 180 | 270
	readonly flip: boolean
	readonly frameRate: number | null
	readonly colorMatrix: ColorMatrix
	readonly fullRange: boolean
	readonly transfer: Transfer
	attachFeed (feed: VideoFeed, options?: VideoAttachOptions): number
	createReader (options?: VideoReaderOptions): VideoReader
}

export interface AudioTrack extends Track {
	readonly type: 'audio'
	readonly sampleRate: number
	readonly channels: number
	attachFeed (feed: AudioFeed): number
	createReader (options?: AudioReaderOptions): AudioReader
}

export interface OtherTrack extends Track {
	readonly type: 'other'
}

export type AnyTrack = VideoTrack | AudioTrack | OtherTrack

export type ErrorCode =
	| 'ERR_OPEN'
	| 'ERR_DECODE'
	| 'ERR_NO_TRACK'
	| 'ERR_NO_DATA'
	| 'ERR_NO_DECODER'
	| 'ERR_TOO_LONG'
	| 'ERR_TRACK_TYPE'
	| 'ERR_TRACK_BUSY'
	| 'ERR_FEED_BUSY'
	| 'ERR_ALREADY_ATTACHED'
	| 'ERR_FEED_DESTROYED'
	| 'ERR_FOREIGN_FEED'
	| 'ERR_FILE_CLOSED'
	| 'ERR_READER_CLOSED'
	| 'ERR_FRAME_RELEASED'
	| 'ERR_SOURCE_CLOSED'
	| 'ERR_WRITER_ENDED'

export interface MediaError extends Error {
	readonly code: ErrorCode
}

export interface OpenError extends MediaError {
	readonly code: 'ERR_OPEN'
	readonly errno: number | null
}

export interface DecodeError extends MediaError {
	readonly code: 'ERR_DECODE'
	readonly errno: number | null
	readonly fatal: boolean
	readonly track: AnyTrack | null
}

export interface DecodeErrorEvent {
	readonly type: 'decodeError'
	readonly error: DecodeError
}

export interface StallEvent {
	readonly type: 'stall'
	readonly track: VideoTrack | AudioTrack
}

export type MediaFileEvent = DecodeErrorEvent | StallEvent | CloseEvent

export interface MediaFile extends EventEmitter {
	on (event: 'decodeError', listener: (event: DecodeErrorEvent) => void): this
	on (event: 'stall', listener: (event: StallEvent) => void): this
	on (event: 'close', listener: (event: CloseEvent) => void): this
	on (event: '*', listener: (type: MediaFileEvent['type'], event: MediaFileEvent) => void): this
	on (event: 'error', listener: (error: Error) => void): this

	readonly id: number
	readonly duration: number
	readonly startTime: number
	readonly format: string
	readonly tracks: AnyTrack[]
	readonly closed: boolean
	readonly loop: boolean
	setLoop (loop: boolean): void
	readonly lastSegment: number
	seek (time: number): number
	attachSilentFeed (feed: AudioFeed): number
	close (): void
}

export interface ByteSourceOptions {
	size?: number
	window?: {
		ahead?: number
		behind?: number
	}
}

export interface ByteSourceRequestEvent {
	readonly type: 'request'
	readonly offset: number
}

export interface ByteSourceDrainEvent {
	readonly type: 'drain'
}

export type ByteSourceEvent = ByteSourceRequestEvent | ByteSourceDrainEvent | CloseEvent

export interface ByteSource extends EventEmitter {
	on (event: 'request', listener: (event: ByteSourceRequestEvent) => void): this
	on (event: 'drain', listener: (event: ByteSourceDrainEvent) => void): this
	on (event: 'close', listener: (event: CloseEvent) => void): this
	on (event: '*', listener: (type: ByteSourceEvent['type'], event: ByteSourceEvent) => void): this
	on (event: 'error', listener: (error: Error) => void): this
	readonly window: { readonly ahead: number, readonly behind: number } | null
	readonly size: number | null
	readonly bufferedRanges: Array<[ number, number ]>
	readonly closed: boolean
	push (offset: number, bytes: ArrayBufferView | ArrayBuffer | SharedArrayBuffer): boolean
	drain (): Promise<void>
	restart (offset: number): void
	end (): void
	fail (message?: string): void
	setSize (size: number): void
	close (): void
}

export type Source = string | ArrayBuffer | SharedArrayBuffer | ArrayBufferView | ByteSource

export interface OpenOptions {
	maxQueuedBytes?: number
	loop?: boolean
	signal?: AbortSignal
}

export interface AudioFeed {
	readonly type: 'audio'
	readonly buffer: SharedArrayBuffer
	readonly file: MediaFile | null
	readonly track: AudioTrack | null
	detach (): void
	destroy (): void
}

export interface VideoFeed {
	readonly type: 'video'
	readonly buffer: SharedArrayBuffer
	readonly file: MediaFile | null
	readonly track: VideoTrack | null
	detach (): void
	destroy (): void
}

export interface AudioFeedPosition {
	readonly file: number
	readonly generation: number
	readonly segment: number
	readonly time: number
	readonly ended: boolean
}

export interface AudioFeedReaderOptions {
	sampleRate: number
	channels?: number
	maxChannels?: number
	buffer?: number
	primary?: boolean
}

export interface AudioFeedReadOptions {
	rate?: number
	preservesPitch?: boolean
}

export interface AudioFeedReadIntoOptions extends AudioFeedReadOptions {
	gain?: number
}

export interface AudioFeedWaitOptions extends AudioFeedReadOptions, SignalOptions {}

export interface FeedError extends MediaError {
	readonly code: 'ERR_DECODE'
	readonly errno: number | null
	readonly fatal: true
	readonly track: null
}

export interface AudioFeedReader extends EventEmitter {
	on (event: 'close', listener: (event: CloseEvent) => void): this
	on (event: '*', listener: (type: 'close', event: CloseEvent) => void): this
	on (event: 'error', listener: (error: Error) => void): this
	readonly sampleRate: number
	readonly channels: number
	readonly ended: boolean
	readonly error: FeedError | null
	readonly closed: boolean
	readonly primary: boolean
	readInto (channels: Float32Array[], options?: AudioFeedReadIntoOptions): number
	wait (frames?: number, options?: AudioFeedWaitOptions): Promise<void>
	close (): void
}

export interface AudioFeedWriterOptions {
	sampleRate: number
	latency?: number
}

export interface AudioFeedWriter {
	readonly sampleRate: number
	readonly ended: boolean
	write (channels: Float32Array[]): void
	end (): void
}

export interface VideoFeedReaderOptions {
	format: FrameFormat
	width: number
	height: number
	frames?: number
}

export interface VideoFeedPosition {
	file?: number
	segment?: number
	time: number
}

export interface VideoFeedAt {
	readonly frame: VideoFrame | null
	readonly ended: boolean
}

export interface VideoFeedReader extends EventEmitter {
	on (event: 'close', listener: (event: CloseEvent) => void): this
	on (event: '*', listener: (type: 'close', event: CloseEvent) => void): this
	on (event: 'error', listener: (error: Error) => void): this
	readonly format: FrameFormat
	readonly width: number
	readonly height: number
	readonly ended: boolean
	readonly error: FeedError | null
	readonly closed: boolean
	read (options?: SignalOptions): Promise<VideoFrame | null>
	tryRead (): VideoFrame | null
	release (frame: VideoFrame): void
	wait (options?: SignalOptions): Promise<void>
	close (): void
}

export interface VideoFeedSampler extends EventEmitter {
	on (event: 'close', listener: (event: CloseEvent) => void): this
	on (event: '*', listener: (type: 'close', event: CloseEvent) => void): this
	on (event: 'error', listener: (error: Error) => void): this
	readonly format: FrameFormat
	readonly width: number
	readonly height: number
	readonly ended: boolean
	readonly error: FeedError | null
	readonly closed: boolean
	at (position: VideoFeedPosition): VideoFeedAt
	release (frame: VideoFrame): void
	wait (position: VideoFeedPosition, options?: SignalOptions): Promise<void>
	close (): void
}

export function open (source: Source, options?: OpenOptions): Promise<MediaFile>
export function createAudioFeed (): AudioFeed
export function createVideoFeed (): VideoFeed
export function getAudioPosition (feed: AudioFeed | SharedArrayBuffer, lagFrames?: number): AudioFeedPosition
export function compareAudioPositions (a: AudioFeedPosition, b: AudioFeedPosition): -1 | 0 | 1
export function createAudioFeedReader (feed: AudioFeed | SharedArrayBuffer, options: AudioFeedReaderOptions): AudioFeedReader
export function createAudioFeedWriter (feed: AudioFeed | SharedArrayBuffer, options: AudioFeedWriterOptions): AudioFeedWriter
export function createVideoFeedReader (feed: VideoFeed | SharedArrayBuffer, options: VideoFeedReaderOptions): VideoFeedReader
export function createVideoFeedSampler (feed: VideoFeed | SharedArrayBuffer, options: VideoFeedReaderOptions): VideoFeedSampler
export function createByteSource (options?: ByteSourceOptions): ByteSource
export type SelectTrack<T extends AnyTrack> = (tracks: T[]) => T | null | undefined

export interface DecodeAudioOptions {
	selectTrack?: SelectTrack<AudioTrack>
	sampleRate?: number
	channels?: number
	maxChannels?: number
	maxFrames?: number
	start?: number
	end?: number
	signal?: AbortSignal
}

export interface DecodedAudio {
	sampleRate: number
	channels: Float32Array[]
}

export interface DecodedInterleavedAudio {
	sampleRate: number
	channels: number
	data: Float32Array
}

export function decodeAudio (source: Source, options?: DecodeAudioOptions): Promise<DecodedAudio>
export function decodeAudioInterleaved (source: Source, options?: DecodeAudioOptions): Promise<DecodedInterleavedAudio>

export interface DecodeFrameOptions extends Omit<VideoReaderOptions, 'frames'> {
	selectTrack?: SelectTrack<VideoTrack>
	signal?: AbortSignal
}

export interface DecodeVideoOptions extends DecodeFrameOptions {
	frames?: number
	start?: number
	end?: number
}

export function decodeFrame (source: Source, time: number, options?: DecodeFrameOptions): Promise<VideoFrame | null>
export function decodeVideo (source: Source, options?: DecodeVideoOptions): AsyncGenerator<VideoFrame, void, undefined>

export const availableCodecs: readonly string[]
export const versions: {
	readonly ffmpeg: string
	readonly avcodec: number
	readonly avformat: number
	readonly avutil: number
	readonly swscale: number
	readonly swresample: number
}
