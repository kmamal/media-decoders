import C from './util/common.js'

C.checkDeps([ 'node-addon-api', 'modern-tar' ])

try {
	await import('./download-ffmpeg.mjs')
}
catch (error) {
	console.log("failed to download ffmpeg:", error.cause?.message ?? error.message)
	await import('./build-ffmpeg.mjs')
}

await import('./build.mjs')
