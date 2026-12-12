#include "file-core.h"
#include "audio-feed-reader-core.h"
#include "video-feed-reader-core.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#define CHECK(condition) do { \
	if (!(condition)) { \
		std::fprintf(stderr, "%s:%d: check failed: %s (seed %u)\n", __FILE__, __LINE__, #condition, seed); \
		std::abort(); \
	} \
} while (0)

namespace {

unsigned seed = 0;
std::string fixtures;

using Clock = std::chrono::steady_clock;

struct Opened {
	std::shared_ptr<FileCore> core;
	FileEvents events;
	FileInfo info;
};

FileEvents
waitOpen (FileCore &core)
{
	const Clock::time_point deadline = Clock::now() + std::chrono::seconds(20);
	for (;;) {
		FileEvents events = core.takeEvents();
		if (events.opened || events.open_errno) { return events; }
		CHECK(Clock::now() < deadline);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
}

Opened
openPath (const std::string &name)
{
	Opened result;
	InputSource source;
	source.path = fixtures + name;
	result.core = FileCore::create(std::move(source), 1 << 20, [] () {});
	result.events = waitOpen(*result.core);
	if (result.events.opened) { result.info = result.core->info(); }
	return result;
}

std::vector<uint8_t>
readFixture (const std::string &name)
{
	std::ifstream stream(fixtures + name, std::ios::binary);
	CHECK(stream.good());
	return std::vector<uint8_t>(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

struct Feeder {
	Feeder (std::vector<uint8_t> bytes, int64_t fail_at, std::mt19937 &rng)
		: bytes(std::move(bytes))
		, fail_at(fail_at)
		, chunk(1 + rng() % 4096)
	{
		state->notify = [] () {};
		state->on_close = [] () {};
		thread = std::thread([this] () { run(); });
	}

	~Feeder ()
	{
		done.store(true);
		thread.join();
	}

	void run ()
	{
		size_t offset = 0;
		while (!done.load()) {
			std::unique_lock<std::mutex> lock(state->mutex);
			if (state->closed) { return; }
			if (fail_at >= 0 && static_cast<int64_t>(offset) >= fail_at) {
				state->error = "failed";
				state->cond.notify_all();
				return;
			}
			if (offset == bytes.size()) {
				state->size = static_cast<int64_t>(bytes.size());
				state->cond.notify_all();
				return;
			}
			const size_t length = std::min(chunk, bytes.size() - offset);
			state->chunks[static_cast<int64_t>(offset)].assign(bytes.begin() + offset, bytes.begin() + offset + length);
			state->max_chunk = std::max<int64_t>(state->max_chunk, static_cast<int64_t>(length));
			offset += length;
			state->stream_end = std::max<int64_t>(state->stream_end, static_cast<int64_t>(offset));
			state->cond.notify_all();
			lock.unlock();
			std::this_thread::sleep_for(std::chrono::microseconds(50));
		}
	}

	std::vector<uint8_t> bytes;
	int64_t fail_at;
	size_t chunk;
	std::shared_ptr<ByteSourceState> state = std::make_shared<ByteSourceState>();
	std::atomic<bool> done { false };
	std::thread thread;
};

struct AudioSink {
	explicit AudioSink (FileCore &core) : core(core) {}

	~AudioSink () { stop(); }

	void start (int index, std::mt19937 &rng)
	{
		feed = createAudioFeedState();
		int64_t generation = -1;
		const AttachError error = core.attachAudio(index, feed, rng() % 2 == 0, &generation);
		CHECK(!error.code);
		running.store(true);
		const unsigned thread_seed = static_cast<unsigned>(rng());
		thread = std::thread([this, thread_seed] () {
			std::mt19937 rng(thread_seed);
			AudioFeedReaderCore reader;
			CHECK(reader.claim(feed));
			reader.start(48000, 2, false, 1024 + static_cast<int64_t>(rng() % 8192), true, [] () {});
			std::vector<float> left(1024);
			std::vector<float> right(1024);
			float *out[2] = { left.data(), right.data() };
			while (running.load()) {
				const size_t frames = rng() % 1024 + 1;
				const size_t count = reader.read(out, 2, frames, 1, 1);
				for (size_t i = count; i < frames; i++) { CHECK(left[i] == 0 && right[i] == 0); }
				read.fetch_add(static_cast<int64_t>(count));
				if (count > 0) { continue; }
				if (reader.ended()) { ended.store(true); }
				std::this_thread::yield();
			}
			reader.close();
		});
	}

	void stop ()
	{
		if (!feed) { return; }
		core.detach(feed->control.id);
		running.store(false);
		thread.join();
		FeedHub::destroy(feed->control.id);
		feed.reset();
		ended.store(false);
	}

	FileCore &core;
	AudioFeedStateRef feed;
	std::thread thread;
	std::atomic<bool> running { false };
	std::atomic<bool> ended { false };
	std::atomic<int64_t> read { 0 };
};

struct VideoSink {
	static constexpr int SLOTS = 4;

	explicit VideoSink (FileCore &core) : core(core) {}

	~VideoSink () { stop(); }

	void start (int index, std::mt19937 &rng)
	{
		feed = createVideoFeedState();
		const ReadMode mode = rng() % 3 == 0 ? ReadMode::At : ReadMode::Read;
		const char *format = rng() % 2 ? "rgba" : "yuv420p";
		const int width = 16 + static_cast<int>(rng() % 64);
		const int height = 16 + static_cast<int>(rng() % 64);
		int64_t generation = -1;
		const AttachError error = core.attachVideo(index, feed, 1 + static_cast<int>(rng() % 3), &generation);
		CHECK(!error.code);
		running.store(true);
		const unsigned thread_seed = static_cast<unsigned>(rng());
		thread = std::thread([this, thread_seed, mode, format, width, height] () {
			std::mt19937 rng(thread_seed);
			FrameLayout layout;
			CHECK(FrameLayout::make(format, width, height, &layout));
			std::vector<std::vector<uint8_t>> buffers(SLOTS, std::vector<uint8_t>(static_cast<size_t>(layout.size)));
			std::vector<uint8_t *> data;
			for (std::vector<uint8_t> &buffer : buffers) { data.push_back(buffer.data()); }
			VideoFeedReaderCore reader;
			CHECK(reader.claim(feed));
			reader.start(layout, data, mode, [] () {});
			int64_t segment = -1;
			double timestamp = -1;
			double time = 0;
			while (running.load()) {
				if (mode == ReadMode::At) {
					time += 0.01 * static_cast<double>(rng() % 8);
					const VideoFeedAt found = reader.at(std::nullopt, std::nullopt, time);
					if (found.frame >= 0) {
						const OutFrame &frame = reader.frame(found.frame);
						CHECK(frame.file == core.id());
						CHECK(frame.segment <= core.lastSegment());
						CHECK(frame.timestamp <= time + 1e-6);
						frames.fetch_add(1);
					}
					if (found.ended) { ended.store(true); }
					std::this_thread::yield();
					continue;
				}
				const int slot = reader.tryRead();
				if (slot >= 0) {
					const OutFrame &frame = reader.frame(slot);
					CHECK(frame.file == core.id());
					CHECK(frame.segment <= core.lastSegment());
					CHECK(frame.segment >= segment);
					if (frame.segment == segment) { CHECK(frame.timestamp > timestamp); }
					segment = frame.segment;
					timestamp = frame.timestamp;
					frames.fetch_add(1);
					reader.release(slot);
					continue;
				}
				if (reader.ended()) { ended.store(true); }
				std::this_thread::yield();
			}
			reader.close();
		});
	}

	void stop ()
	{
		if (!feed) { return; }
		core.detach(feed->control.id);
		running.store(false);
		thread.join();
		FeedHub::destroy(feed->control.id);
		feed.reset();
		ended.store(false);
	}

	FileCore &core;
	VideoFeedStateRef feed;
	std::thread thread;
	std::atomic<bool> running { false };
	std::atomic<bool> ended { false };
	std::atomic<int64_t> frames { 0 };
};

template <typename Condition>
void
waitFor (Condition condition)
{
	const Clock::time_point deadline = Clock::now() + std::chrono::seconds(60);
	while (!condition()) {
		CHECK(Clock::now() < deadline);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
}

void
checkErrors (FileCore &core)
{
	const FileEvents events = core.takeEvents();
	for (const ErrorEvent &error : events.errors) {
		std::fprintf(stderr, "unexpected error: %s\n", error.message.c_str());
	}
	CHECK(events.errors.empty());
}

void
testPlayThrough (const std::string &name)
{
	std::mt19937 rng(seed + 1);
	Opened file = openPath(name);
	CHECK(file.events.opened);
	{
		AudioSink audio(*file.core);
		VideoSink video(*file.core);
		if (file.info.best_audio >= 0) { audio.start(file.info.best_audio, rng); }
		if (file.info.best_video >= 0) { video.start(file.info.best_video, rng); }
		waitFor([&] () {
			return (file.info.best_audio < 0 || audio.ended.load())
				&& (file.info.best_video < 0 || video.ended.load());
		});
		if (file.info.best_audio >= 0) { CHECK(audio.read.load() > 0); }
		if (file.info.best_video >= 0) { CHECK(video.frames.load() > 0); }
		checkErrors(*file.core);
		std::printf("play %s: ok, %lld audio frames, %lld video frames\n", name.c_str(), static_cast<long long>(audio.read.load()), static_cast<long long>(video.frames.load()));
	}
	file.core->close();
}

void
testSilent ()
{
	std::mt19937 rng(seed + 2);
	Opened file = openPath("long.webm");
	CHECK(file.events.opened);
	{
		AudioSink silent(*file.core);
		VideoSink video(*file.core);
		silent.start(-1, rng);
		video.start(file.info.best_video, rng);
		waitFor([&] () { return silent.ended.load() && video.ended.load(); });
		CHECK(silent.read.load() > 0);
		checkErrors(*file.core);
	}
	file.core->close();
	std::printf("silent track: ok\n");
}

void
testRandom (const std::string &name, int steps, unsigned salt)
{
	std::mt19937 rng(seed + salt);
	Opened file = openPath(name);
	CHECK(file.events.opened);
	const double duration = file.info.duration;
	const bool has_audio = file.info.best_audio >= 0;
	const bool has_video = file.info.best_video >= 0;
	AudioSink audio(*file.core);
	AudioSink silent(*file.core);
	VideoSink video(*file.core);
	int seeks = 0;
	bool closed = false;
	for (int step = 0; step < steps && !closed; step++) {
		switch (rng() % 10) {
			case 0: case 1: {
				const int64_t segment = file.core->seek(static_cast<double>(rng() % 1000) / 1000 * duration * 1.2);
				CHECK(segment == file.core->lastSegment());
				seeks += 1;
				break;
			}
			case 2: file.core->setLoop(rng() % 2 == 0); break;
			case 3: {
				if (!has_audio) { break; }
				if (audio.feed) { audio.stop(); }
				else { audio.start(file.info.best_audio, rng); }
				break;
			}
			case 4: {
				if (!has_video) { break; }
				if (video.feed) { video.stop(); }
				else { video.start(file.info.best_video, rng); }
				break;
			}
			case 5: {
				if (silent.feed) { silent.stop(); }
				else { silent.start(-1, rng); }
				break;
			}
			case 6: {
				if (rng() % 8 == 0) {
					const std::vector<int> attached = file.core->attachedTracks();
					CHECK(attached.size() <= 3);
				}
				break;
			}
			case 7: {
				if (rng() % 40 == 0) {
					file.core->close();
					closed = true;
				}
				break;
			}
			default: break;
		}
		std::this_thread::sleep_for(std::chrono::microseconds(rng() % 3000));
	}
	if (!closed && rng() % 2) {
		audio.stop();
		silent.stop();
		video.stop();
	}
	file.core->close();
	audio.stop();
	silent.stop();
	video.stop();
	const FileEvents events = file.core->takeEvents();
	CHECK(events.errors.empty());
	std::printf("random %s: ok, %d seeks, %lld audio frames, %lld video frames%s\n", name.c_str(), seeks, static_cast<long long>(audio.read.load()), static_cast<long long>(video.frames.load()), closed ? ", closed early" : "");
}

void
testByteSource (const std::string &name, bool fail)
{
	std::mt19937 rng(seed + (fail ? 4 : 3));
	std::vector<uint8_t> bytes = readFixture(name);
	const int64_t size = static_cast<int64_t>(bytes.size());
	const int64_t fail_at = fail ? static_cast<int64_t>(rng() % static_cast<unsigned>(size)) : -1;
	Feeder feeder(std::move(bytes), fail_at, rng);
	InputSource source;
	source.source = feeder.state;
	std::shared_ptr<FileCore> core = FileCore::create(std::move(source), 1 << 20, [] () {});
	const FileEvents events = waitOpen(*core);
	if (!fail) { CHECK(events.opened); }
	int64_t frames = 0;
	bool errored = false;
	if (events.opened) {
		const FileInfo info = core->info();
		AudioSink audio(*core);
		VideoSink video(*core);
		if (info.best_audio >= 0) { audio.start(info.best_audio, rng); }
		if (info.best_video >= 0) { video.start(info.best_video, rng); }
		if (rng() % 2) { core->seek(static_cast<double>(rng() % 1000) / 1000 * info.duration); }
		waitFor([&] () {
			if (!core->takeEvents().errors.empty()) { errored = true; }
			return errored
				|| ((info.best_audio < 0 || audio.ended.load()) && (info.best_video < 0 || video.ended.load()));
		});
		if (!fail) { CHECK(!errored); }
		frames = audio.read.load() + video.frames.load();
	}
	core->close();
	std::printf("byte source %s%s: ok, %s, %lld frames\n", name.c_str(), fail ? " (failing)" : "", events.opened ? (errored ? "errored" : "ended") : "open failed", static_cast<long long>(frames));
}

void
testCloseWhileOpening ()
{
	std::mt19937 rng(seed + 5);
	for (int i = 0; i < 20; i++) {
		Feeder feeder(readFixture("short-audio.webm"), -1, rng);
		InputSource source;
		source.source = feeder.state;
		std::shared_ptr<FileCore> core = FileCore::create(std::move(source), 1 << 20, [] () {});
		std::this_thread::sleep_for(std::chrono::microseconds(rng() % 2000));
		core->close();
	}
	std::printf("close while opening: ok\n");
}

}

int
main (int argc, char **argv)
{
	CHECK(argc > 1);
	fixtures = std::string(argv[1]) + "/";
	seed = argc > 2 ? static_cast<unsigned>(std::strtoul(argv[2], nullptr, 10)) : std::random_device()();
	std::printf("seed %u\n", seed);
	FileCore::captureLogs();

	for (const char *name : { "short-audio.webm", "late-video.webm", "late-audio.mkv", "chirp.webm", "long.webm", "h264.mp4" }) {
		testPlayThrough(name);
	}
	testSilent();
	unsigned salt = 10;
	for (const char *name : { "short-audio.webm", "late-video.webm", "long.webm", "chirp.webm" }) {
		testRandom(name, 400, salt++);
	}
	testByteSource("short-audio.webm", false);
	testByteSource("late-video.webm", true);
	testCloseWhileOpening();
	FileCore::waitForTeardowns();
	return 0;
}
