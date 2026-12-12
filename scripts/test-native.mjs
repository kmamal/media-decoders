import Fs from 'node:fs'
import Path from 'node:path'
import { execFileSync } from 'node:child_process'
import C from './util/common.js'

if (C.platform === 'win32') {
	throw new Error("the native tests need ThreadSanitizer, which is not available on Windows")
}

const nativeDir = Path.join(C.dir.root, 'src/native')
const feedSources = [
	'feed',
	'feed-link',
	'audio-feed',
	'audio-feed-writer',
	'audio-primary',
	'ring-writer',
	'audio-feed-reader-core',
	'time-stretcher',
	'video-feed',
	'video-feed-writer',
	'video-feed-reader-core',
]
const fileSources = [
	...feedSources,
	'byte-source-state',
	'file-core',
	'file-demuxer',
	'file-scheduler',
	'stall-monitor',
	'timeline-controller',
	'event-queue',
	'file-info',
	'log-capture',
	'codec',
	'threaded-decoder',
	'inline-decoder',
	'track-set',
	'track',
	'video-track',
	'video-track-frames',
	'audio-track',
	'silent-track',
	'audio-pipeline',
	'video-output',
	'media-input',
	'resampler',
	'audio-trim',
]
const ffmpegLib = Path.join(C.dir.ffmpeg, 'full/lib')
const targets = [
	{ name: 'feed-test', sources: feedSources, libs: [], args: [], tsan: [] },
	{
		name: 'file-test',
		sources: fileSources,
		libs: [
			`-L${ffmpegLib}`,
			`-Wl,-rpath,${ffmpegLib}`,
			'-lavformat',
			'-lavcodec',
			'-lswresample',
			'-lswscale',
			'-lavutil',
		],
		args: [ Path.join(C.dir.root, 'tests/fixtures') ],
		tsan: [ `suppressions=${Path.join(C.dir.root, 'tests/tsan-suppressions.txt')}` ],
	},
]

const outDir = Path.join(C.dir.build, 'native-tests')
await Fs.promises.mkdir(outDir, { recursive: true })

// So that it can be chained after a run with a preloaded sanitizer.
const env = { ...process.env }
delete env.LD_PRELOAD

const werror = C.isSet(process.env.MEDIA_DECODERS_WERROR ?? '1')
const flags = [
	'-std=c++17',
	'-O1',
	'-g',
	'-fsanitize=thread',
	'-fno-omit-frame-pointer',
	'-pthread',
	'-Wall',
	'-Wextra',
	...werror ? [ '-Werror' ] : [],
	...C.platform === 'linux' ? [ '-Wno-tsan' ] : [],
	`-I${nativeDir}`,
	`-I${Path.join(C.dir.ffmpeg, 'full/include')}`,
]

const compiler = process.env.CXX || 'c++'
for (const { name, sources, libs, args, tsan } of targets) {
	const binary = Path.join(outDir, name)
	const files = [
		...sources.map((source) => Path.join(nativeDir, `${source}.cpp`)),
		Path.join(C.dir.root, `tests/native/${name}.cpp`),
	]
	console.log("compile", binary)
	execFileSync(compiler, [ ...flags, ...files, ...libs, '-o', binary ], { stdio: 'inherit', env })

	console.log("run", binary)
	execFileSync(binary, [ ...args, ...process.argv.slice(2) ], {
		stdio: 'inherit',
		env: {
			...env,
			TSAN_OPTIONS: [ 'halt_on_error=1', ...tsan, env.TSAN_OPTIONS ?? '' ].join(' ').trim(),
		},
	})
}
