# Building from source

`@kmamal/media-decoders` ships its prebuilt binaries in a separate package for each supported platform (`@kmamal/media-decoders-linux-x64`, `@kmamal/media-decoders-darwin-arm64`, `@kmamal/media-decoders-win32-x64`, ...).
Nothing runs at install time, so on a platform without prebuilt binaries, or if you want your own build, you have to build the package yourself.
There are two ways to do that, described below.

At runtime, the package looks for the binaries in this order:

1. The folder in `MEDIA_DECODERS_DIST`, if that variable is set.
2. The package's own `dist/` folder, where an in-place build puts them.
3. The prebuilt package for the current platform.

## Prerequisites

You need [node-gyp](https://github.com/nodejs/node-gyp#installation) with all its dependencies.

You don't need to install any FFmpeg libraries or headers.
The build downloads them from [@kmamal/build-ffmpeg](https://github.com/kmamal/build-ffmpeg).
If `@kmamal/build-ffmpeg` has no prebuilt libraries for your platform, the build tries to compile them on the spot, which takes a while and needs the tools listed in that project's README.

## Building in place

Add the packages that the build needs to your own project:

```bash
npm install node-addon-api modern-tar
```

Then run the build inside the installed package:

```bash
npm explore @kmamal/media-decoders -- npm run build-from-source
```

The binaries land in `node_modules/@kmamal/media-decoders/dist/`, and take precedence over the prebuilt package.
Reinstalling the package (for example with `npm ci`) deletes them, so you have to run the build again afterwards.

## Building in a clone

Clone the repository and build it there:

```bash
git clone https://github.com/kmamal/media-decoders.git
cd media-decoders
npm install
npm run build-from-source
```

Then point your project at the result by setting `MEDIA_DECODERS_DIST` to the clone's `dist/` folder when you run it:

```bash
MEDIA_DECODERS_DIST=/path/to/media-decoders/dist node app.js
```

This works however deep `@kmamal/media-decoders` is nested in your dependencies, and survives reinstalls.
You can also copy `dist/` anywhere you like (for example next to a packaged app) and point `MEDIA_DECODERS_DIST` at the copy.

## Contributing

If you want to contribute to this package, these npm scripts in `package.json` can help you:

- `npm run clean` deletes all folders that the build creates, as well as `node_modules`.
- `npm run download-ffmpeg` downloads the `full` and `free` FFmpeg builds from `@kmamal/build-ffmpeg` so you can compile against them.
- `npm run build` calls `node-gyp` to build the package and collects the binaries into `dist/`.
  Set `MEDIA_DECODERS_WERROR=1` to turn warnings into errors; the release build does this.
  Set `MEDIA_DECODERS_SANITIZE=address` or `MEDIA_DECODERS_SANITIZE=thread` to build with a sanitizer.
- `npm run build-from-source` runs `download-ffmpeg` (falling back to compiling FFmpeg if the download fails), and then `build`.
- `MEDIA_DECODERS_FROM_SOURCE=1 npm test` runs `build-from-source` before the tests.
- `npm run test-native` compiles and runs the native test harnesses under ThreadSanitizer.

The scripts download FFmpeg to `ffmpeg/`, build in `src/native/build/`, and collect the final binaries into `dist/`.

I normally run `npm run clean` to start fresh, run `npm i` and `npm run build-from-source` once to prepare everything, and then run `npm run build` to rebuild the package as I make changes.

Have fun!
