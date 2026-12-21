import { execSync } from 'node:child_process'

await import('./clean.mjs')

execSync('npm install', { stdio: 'inherit' })

process.env.MEDIA_DECODERS_WERROR = '1'
await import('./build-from-source.mjs')

await import('./upload-release.mjs')
