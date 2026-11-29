import T from '@kmamal/testing'
import { Worker } from 'node:worker_threads'
import { root, sleep } from './helpers/common.mjs'

const LONG_DECODE = `
	const { parentPort } = require('node:worker_threads')
	const M = require(${JSON.stringify(`${root}/src/javascript/index.js`)})
	const frames = 600 * 44100
	const bytes = Buffer.alloc(44 + frames * 2)
	bytes.write('RIFF', 0)
	bytes.writeUInt32LE(36 + frames * 2, 4)
	bytes.write('WAVEfmt ', 8)
	bytes.writeUInt32LE(16, 16)
	bytes.writeUInt16LE(1, 20)
	bytes.writeUInt16LE(1, 22)
	bytes.writeUInt32LE(44100, 24)
	bytes.writeUInt32LE(88200, 28)
	bytes.writeUInt16LE(2, 32)
	bytes.writeUInt16LE(16, 34)
	bytes.write('data', 36)
	bytes.writeUInt32LE(frames * 2, 40)
	const source = M.createByteSource({ size: bytes.length })
	source.push(0, bytes)
	source.end()
`

const runWorker = (script) => {
	const worker = new Worker(script, { eval: true })
	const started = new Promise((resolve) => { worker.once('message', resolve) })
	const exited = new Promise((resolve) => {
		worker.once('exit', () => { resolve(performance.now()) })
	})
	return { worker, started, exited }
}

T.test("an aborted decode stops decoding", async (t) => {
	t.timeout(20e3)
	const time = async (abort) => {
		const { started, exited } = runWorker(`${LONG_DECODE}
			const controller = new AbortController()
			M.decodeAudio(bytes, { sampleRate: 48000, signal: controller.signal }).catch(() => {})
			M.decodeAudio(source, { sampleRate: 48000, signal: controller.signal }).catch(() => {})
			parentPort.postMessage(0)
			if (${abort}) { setTimeout(() => { controller.abort() }, 20) }
		`)
		await started
		const from = performance.now()
		return await exited - from
	}
	const full = await time(false)
	const aborted = await time(true)
	t.ok(aborted < full / 4, { full, aborted })
})

T.test("terminating a worker stops its decodes", async (t) => {
	t.timeout(20e3)
	const { worker, started } = runWorker(`${LONG_DECODE}
		M.decodeAudio(bytes, { sampleRate: 48000 })
		M.decodeAudio(source, { sampleRate: 48000 })
		parentPort.postMessage(0)
	`)
	await started
	await sleep(20)
	const from = performance.now()
	await worker.terminate()
	t.ok(performance.now() - from < 100, performance.now() - from)
	await sleep(1500)
})
