const Fs = require('node:fs')
const Path = require('node:path')

const dir = {}
dir.root = Path.join(__dirname, '../..')
dir.ffmpeg = Path.join(dir.root, 'ffmpeg')
dir.native = Path.join(dir.root, 'src/native')
dir.build = Path.join(dir.native, 'build')
dir.dist = Path.join(dir.root, 'dist')
dir.publish = Path.join(dir.root, 'publish')

const pkgPath = Path.join(dir.root, 'package.json')
const pkg = JSON.parse(Fs.readFileSync(pkgPath).toString())
const version = pkg.version
const isPrerelease = version.includes('-')
const [ , owner, repo ] = pkg.repository.url.match(/([^/:]+)\/([^/]+)\.git$/u)

const checkDeps = (names) => {
	for (const name of names) {
		try {
			require.resolve(name, { paths: [ dir.native ] })
		}
		catch {
			console.error(`Please add ${name} to your dependencies`)
			process.exit(1)
		}
	}
}

const isSet = (value) => ![ undefined, '', '0', 'false' ].includes(value)
const fromSource = isSet(process.env.MEDIA_DECODERS_FROM_SOURCE)

const { platform, arch } = process
const targetArch = process.env.CROSS_COMPILE_ARCH || arch
const getAssetName = (p, a) => `media_decoders.node-v${version}-${p}-${a}.tar.gz`
const assetName = getAssetName(platform, targetArch)
const freeAssetName = `ffmpeg-free-v${version}-${platform}-${targetArch}.tar.gz`

const targets = [
	[ 'linux', 'x64' ],
	[ 'linux', 'arm64' ],
	[ 'darwin', 'x64' ],
	[ 'darwin', 'arm64' ],
	[ 'win32', 'x64' ],
	[ 'win32', 'arm64' ],
]

const ffmpeg = pkg.config.ffmpeg
ffmpeg.variants = [ 'full', 'free' ]
ffmpeg.assetName = (variant) => `FFmpeg-v${ffmpeg.version}-${variant}-${platform}-${targetArch}.tar.gz`

const ffmpegLibPattern = {
	linux: /^lib\w+\.so\.\d+$/u,
	darwin: /^lib\w+\.\d+\.dylib$/u,
	win32: /^\w+-\d+\.dll$/u,
}[platform]

const isFfmpegFile = (name) => name.endsWith('.md')
	|| name.startsWith('COPYING')
	|| ffmpegLibPattern.test(name)

const copyFfmpeg = async (variant, destDir) => {
	const variantDir = Path.join(dir.ffmpeg, variant)
	for (const srcDir of [ variantDir, Path.join(variantDir, 'lib') ]) {
		const names = await Fs.promises.readdir(srcDir)
		for (const name of names) {
			if (!isFfmpegFile(name)) { continue }
			await Fs.promises.copyFile(Path.join(srcDir, name), Path.join(destDir, name))
		}
	}
}

module.exports = {
	dir,
	checkDeps,
	isSet,
	fromSource,
	version,
	isPrerelease,
	owner,
	repo,
	platform,
	arch,
	targetArch,
	getAssetName,
	assetName,
	targets,
	pkg,
	freeAssetName,
	ffmpeg,
	isFfmpegFile,
	copyFfmpeg,
}
