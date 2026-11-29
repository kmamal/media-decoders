import Fs from 'node:fs'
import Path from 'node:path'
import { execFileSync } from 'node:child_process'
import C from './util/common.js'

if (C.platform === 'win32') {
	throw new Error("the native tests need ThreadSanitizer, which is not available on Windows")
}

const nativeDir = Path.join(C.dir.root, 'src/native')
const sources = [
	'feed',
	'feed-link',
	'audio-feed',
	'audio-feed-writer',
	'audio-feed-reader-core',
	'video-feed',
	'video-feed-writer',
	'video-feed-reader-core',
].map((name) => Path.join(nativeDir, `${name}.cpp`))
const harness = Path.join(C.dir.root, 'tests/native/feed-test.cpp')

const outDir = Path.join(C.dir.build, 'native-tests')
await Fs.promises.mkdir(outDir, { recursive: true })
const binary = Path.join(outDir, 'feed-test')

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
console.log("compile", binary)
execFileSync(compiler, [ ...flags, ...sources, harness, '-o', binary ], { stdio: 'inherit', env })

console.log("run", binary)
execFileSync(binary, process.argv.slice(2), {
	stdio: 'inherit',
	env: {
		...env,
		TSAN_OPTIONS: `halt_on_error=1 ${env.TSAN_OPTIONS ?? ''}`.trim(),
	},
})
