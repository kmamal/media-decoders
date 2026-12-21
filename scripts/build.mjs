import Fs from 'node:fs'
import Path from 'node:path'
import { execSync } from 'node:child_process'
import C from './util/common.js'

C.checkDeps([ 'node-addon-api' ])

const ffmpegDir = Path.join(C.dir.ffmpeg, 'full')
if (!Fs.existsSync(ffmpegDir)) {
	console.error("FFmpeg is missing, run `npm run download-ffmpeg` first")
	process.exit(1)
}

await Promise.all([
	C.dir.build,
	C.dir.dist,
	C.dir.publish,
].map(async (dir) => {
	await Fs.promises.rm(dir, { recursive: true }).catch(() => {})
}))

const FFMPEG_INC = Path.join(ffmpegDir, 'include')
const FFMPEG_LIB = Path.join(ffmpegDir, 'lib')

console.log("build in", C.dir.build)

const werror = C.isSet(process.env.MEDIA_DECODERS_WERROR ?? '0') ? 1 : 0

const sanitize = process.env.MEDIA_DECODERS_SANITIZE ?? ''
if (![ '', 'address', 'thread' ].includes(sanitize)) {
	throw new Error(`MEDIA_DECODERS_SANITIZE must be 'address' or 'thread', not '${sanitize}'`)
}

let archFlag = ''
if (process.env.CROSS_COMPILE_ARCH) {
	archFlag = `--arch ${process.env.CROSS_COMPILE_ARCH}`
}

execSync(`npx -y node-gyp rebuild --directory="${C.dir.native}" ${archFlag} -j max --verbose -- -Dwerror=${werror} -Dsanitize=${sanitize}`, {
	stdio: 'inherit',
	env: {
		...process.env,
		FFMPEG_INC,
		FFMPEG_LIB,
	},
})

console.log("install to", C.dir.dist)
const addonPath = Path.join(C.dir.dist, 'media_decoders.node')
await Fs.promises.mkdir(C.dir.dist, { recursive: true })
await Fs.promises.copyFile(Path.join(C.dir.build, 'Release/media_decoders.node'), addonPath)
await C.copyFfmpeg('full', C.dir.dist)

if (C.platform === 'linux' && !sanitize) {
	execSync(`strip -s "${addonPath}"`)
}

if (C.platform !== 'win32') {
	const deps = execSync(C.platform === 'darwin' ? `otool -L "${addonPath}"` : `readelf -d "${addonPath}"`, { encoding: 'utf8' })
	const libs = (await Fs.promises.readdir(C.dir.dist)).filter((name) => name.startsWith('lib'))
	for (const lib of libs) {
		if (!deps.includes(lib)) { throw new Error(`media_decoders.node does not link ${lib}`) }
	}
}
