#include "audio-feed-writer.h"
#include "audio-feed-reader-core.h"
#include "video-feed-writer.h"
#include "video-feed-reader-core.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <random>
#include <set>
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

constexpr auto relaxed = std::memory_order_relaxed;

void
pause (std::mt19937 &rng, unsigned range)
{
	const unsigned count = rng() % range;
	for (unsigned i = 0; i < count; i++) { std::this_thread::yield(); }
}

void
testSeqlock ()
{
	std::atomic<uint32_t> seq { 0 };
	std::atomic<int64_t> a { 0 };
	std::atomic<int64_t> b { 0 };
	std::atomic<int64_t> c { 0 };
	std::atomic<bool> done { false };
	const int64_t rounds = 100000;

	std::thread writer([&] () {
		for (int64_t i = 1; i <= rounds; i++) {
			seqWrite(seq, [&] () {
				a.store(i, relaxed);
				b.store(-i, relaxed);
				c.store(3 * i, relaxed);
			});
		}
		done.store(true);
	});

	std::vector<std::thread> readers;
	for (int r = 0; r < 2; r++) {
		readers.emplace_back([&] () {
			int64_t last = 0;
			while (!done.load()) {
				int64_t x = 0;
				int64_t y = 0;
				int64_t z = 0;
				seqRead(seq, [&] () {
					x = a.load(relaxed);
					y = b.load(relaxed);
					z = c.load(relaxed);
				});
				CHECK(y == -x && z == 3 * x);
				CHECK(x >= last);
				last = x;
			}
		});
	}

	writer.join();
	for (std::thread &reader : readers) { reader.join(); }
	std::printf("seqlock: ok\n");
}

void
testFeedError ()
{
	auto state = std::make_shared<FeedState>();
	FeedControl &control = state->control;
	std::atomic<bool> done { false };
	const int rounds = 20000;

	std::thread writer([&] () {
		for (int i = 1; i <= rounds; i++) {
			const size_t length = static_cast<size_t>(i % 200) + 1;
			control.writeError(i, std::string(length, static_cast<char>('a' + i % 26)));
		}
		done.store(true);
	});

	std::thread reader([&] () {
		int last = 0;
		while (!done.load()) {
			std::string message;
			const int code = control.readError(&message);
			CHECK(code >= last);
			last = code;
			if (code == 0) {
				CHECK(message.empty());
				continue;
			}
			const size_t length = std::min<size_t>(static_cast<size_t>(code % 200) + 1, FEED_MESSAGE_SIZE - 1);
			CHECK(message == std::string(length, static_cast<char>('a' + code % 26)));
		}
	});

	writer.join();
	reader.join();
	std::printf("feed error: ok\n");
}

struct AudioRig {
	static constexpr int RATE = 48000;

	explicit AudioRig (int64_t capacity)
	{
		CHECK(reader.claim(feed));
		reader.start(RATE, 2, false, capacity, [] () {});
		std::unique_lock<std::mutex> lock(mutex);
		writer.attach(feed, 1, false, 0, 0, 0);
		double time = 0;
		writer.takeReaderChange(0, &time);
		CHECK(writer.rate() == RATE);
		CHECK(writer.capacity() == capacity);
		writer.setChannels(2, 0);
	}

	~AudioRig ()
	{
		reader.close();
		std::unique_lock<std::mutex> lock(mutex);
		writer.detach(true);
		FeedHub::destroy(feed->control.id);
	}

	int64_t write (float base, int64_t count)
	{
		std::vector<float> left(static_cast<size_t>(count));
		std::vector<float> right(static_cast<size_t>(count));
		for (int64_t i = 0; i < count; i++) {
			left[static_cast<size_t>(i)] = base + static_cast<float>(i);
			right[static_cast<size_t>(i)] = -(base + static_cast<float>(i));
		}
		const float *planes[2] = { left.data(), right.data() };
		return writer.write(planes, count);
	}

	// Stands in for the file's mutex, which the writer side always holds.
	std::mutex mutex;
	AudioFeedStateRef feed = createAudioFeedState();
	AudioFeedWriter writer;
	AudioFeedReaderCore reader;
};

void
testAudioRing (bool blocks)
{
	AudioRig rig(4096);
	const int64_t total = int64_t(1) << 20;

	std::thread writer([&] () {
		std::mt19937 rng(seed + 1);
		int64_t written = 0;
		int64_t segment = 0;
		while (written < total) {
			std::unique_lock<std::mutex> lock(rig.mutex);
			if (rng() % 64 == 0) {
				segment += 1;
				rig.writer.reset(static_cast<double>(written) / AudioRig::RATE, segment, true, 0);
			}
			const int64_t count = std::min<int64_t>(static_cast<int64_t>(rng() % 700) + 1, total - written);
			const int64_t done = rig.write(static_cast<float>(written), count);
			written += done;
			lock.unlock();
			if (done == 0) { std::this_thread::yield(); }
		}
		std::unique_lock<std::mutex> lock(rig.mutex);
		rig.writer.finish();
	});

	std::mt19937 rng(seed + 2);
	std::vector<float> left(512);
	std::vector<float> right(512);
	float *out[2] = { left.data(), right.data() };
	double last = -1;
	int64_t received = 0;
	for (;;) {
		const size_t frames = rng() % 512 + 1;
		size_t count = 0;
		if (blocks) {
			AudioFeedReadInfo info;
			count = rig.reader.readBlock(out, 2, 1, frames, -1, &info);
			if (count > 0) {
				CHECK(std::fabs(info.timestamp * AudioRig::RATE - left[0]) < 1e-3);
				for (size_t i = 1; i < count; i++) { CHECK(left[i] == left[0] + static_cast<float>(i)); }
			}
		}
		else {
			count = rig.reader.read(out, 2, frames, 1, 1);
			for (size_t i = count; i < frames; i++) { CHECK(left[i] == 0 && right[i] == 0); }
		}
		for (size_t i = 0; i < count; i++) {
			CHECK(left[i] > last);
			CHECK(right[i] == -left[i]);
			last = left[i];
		}
		received += static_cast<int64_t>(count);
		if (count > 0) { continue; }
		if (rig.reader.ended()) { break; }
		std::this_thread::yield();
	}

	writer.join();
	CHECK(last == static_cast<double>(total - 1));
	std::printf("audio ring (%s): ok, %lld of %lld frames read\n", blocks ? "readBlock" : "read", static_cast<long long>(received), static_cast<long long>(total));
}

void
testCutAtLoop ()
{
	const int rounds = 1000;
	const float second = 1000000;
	int cuts = 0;
	int pending = 0;
	std::mt19937 rng(seed + 3);

	for (int round = 0; round < rounds; round++) {
		AudioRig rig(4096);
		const int64_t first = 1000 + static_cast<int64_t>(rng() % 500);
		const int64_t next = 1000;
		{
			std::unique_lock<std::mutex> lock(rig.mutex);
			CHECK(rig.write(0, first) == first);
			rig.writer.reset(static_cast<double>(first) / AudioRig::RATE, 1, false, 0);
			CHECK(rig.write(second, next) == next);
		}

		std::atomic<int64_t> progress { 0 };
		int64_t from_first = 0;
		int64_t from_next = 0;
		const unsigned reader_seed = static_cast<unsigned>(rng());
		std::thread reader([&] () {
			std::mt19937 local(reader_seed);
			std::vector<float> left(256);
			std::vector<float> right(256);
			float *out[2] = { left.data(), right.data() };
			for (;;) {
				const size_t count = rig.reader.read(out, 2, local() % 256 + 1, 1, 1);
				for (size_t i = 0; i < count; i++) {
					if (left[i] >= second) {
						CHECK(left[i] == second + static_cast<float>(from_next));
						from_next += 1;
					}
					else {
						CHECK(from_next == 0);
						CHECK(left[i] == static_cast<float>(from_first));
						from_first += 1;
					}
				}
				progress.store(from_first + from_next);
				if (count > 0) { continue; }
				if (rig.reader.ended()) { break; }
				std::this_thread::yield();
			}
		});

		const int64_t target = first - static_cast<int64_t>(rng() % 400);
		while (progress.load() < target) { std::this_thread::yield(); }
		pause(rng, 8);

		// cutAtLoop runs only inside a pending request, as from setLoop and _reconcile.
		{
			std::unique_lock<std::mutex> lock(rig.mutex);
			rig.writer.request(1, 0);
		}
		pause(rng, 4);

		LoopCut result = LoopCut::None;
		int64_t segment = -1;
		{
			std::unique_lock<std::mutex> lock(rig.mutex);
			result = rig.writer.cutAtLoop(&segment);
			if (result != LoopCut::Cut) { rig.writer.finish(); }
			rig.writer.applied(1);
		}
		reader.join();

		CHECK(result != LoopCut::None);
		CHECK(from_first == first);
		if (result == LoopCut::Cut) {
			CHECK(segment == 0);
			CHECK(from_next == 0);
			cuts += 1;
		}
		else {
			CHECK(from_next == next);
			pending += 1;
		}
	}

	std::printf("cutAtLoop: ok, %d cut, %d pending\n", cuts, pending);
}

void
testPositionDuringCut ()
{
	AudioRig rig(4096);
	AudioFeedState *header = rig.feed.get();
	const int64_t first = 1000;
	const int64_t next = 1000;
	{
		std::unique_lock<std::mutex> lock(rig.mutex);
		CHECK(rig.write(0, first) == first);
		rig.writer.reset(static_cast<double>(first) / AudioRig::RATE, 1, false, 0);
		CHECK(rig.write(1000000, next) == next);
	}

	std::vector<float> left(first - 10);
	std::vector<float> right(first - 10);
	float *out[2] = { left.data(), right.data() };
	CHECK(rig.reader.read(out, 2, left.size(), 1, 1) == left.size());

	header->reading.store(1);
	{
		std::unique_lock<std::mutex> lock(rig.mutex);
		rig.writer.request(1, 0);
	}
	LoopCut result = LoopCut::None;
	std::thread cutter([&] () {
		std::unique_lock<std::mutex> lock(rig.mutex);
		int64_t segment = -1;
		result = rig.writer.cutAtLoop(&segment);
		if (result != LoopCut::Cut) { rig.writer.finish(); }
		rig.writer.applied(1);
	});

	for (;;) {
		int64_t write = 0;
		seqRead(header->control.writer_seq, [&] () {
			write = header->write_index.load(relaxed);
		});
		if (write == first) { break; }
		std::this_thread::yield();
	}
	seqWrite(header->control.reader_seq, [&] () {
		header->consumed.store(static_cast<double>(first + 10), relaxed);
	});
	const AudioFeedPosition during = audioFeedPosition(header, 0);
	CHECK(during.has && !during.ended && during.segment == 0);
	CHECK(std::fabs(during.time * AudioRig::RATE - static_cast<double>(first)) < 1e-6);

	header->reading.store(0);
	cutter.join();
	CHECK(result == LoopCut::Pending);
	const AudioFeedPosition after = audioFeedPosition(header, 0);
	CHECK(after.has && !after.ended && after.segment == 1);
	std::printf("position during a cut: ok\n");
}

struct VideoRig {
	static constexpr int SLOTS = 4;
	static constexpr size_t SIZE = 256;

	explicit VideoRig (ReadMode mode)
		: buffers(SLOTS, std::vector<uint8_t>(SIZE))
	{
		std::vector<uint8_t *> data;
		for (std::vector<uint8_t> &buffer : buffers) { data.push_back(buffer.data()); }
		CHECK(reader.claim(feed));
		reader.start(FrameLayout(), data, mode, [] () {});
		std::unique_lock<std::mutex> lock(mutex);
		writer.attach(feed, 1, 0, 16, 16);
		writer.takeReaderChange();
		CHECK(writer.block() != nullptr);
	}

	~VideoRig ()
	{
		reader.close();
		std::unique_lock<std::mutex> lock(mutex);
		writer.detach(true);
		FeedHub::destroy(feed->control.id);
	}

	static uint8_t pattern (int64_t number) { return static_cast<uint8_t>(number % 251); }

	bool produce (int64_t number, double timestamp, int64_t segment, std::deque<OutFrame> *ready)
	{
		std::unique_lock<std::mutex> lock(mutex);
		const int slot = writer.acquire();
		if (slot < 0) { return false; }
		const VideoFeedBlockRef block = writer.block();
		lock.unlock();
		{
			std::unique_lock<std::mutex> pixels(block->mutex);
			if (block->alive) { std::memset(block->slots[slot].data, pattern(number), SIZE); }
		}
		lock.lock();
		OutFrame frame;
		frame.timestamp = timestamp;
		frame.duration = 0.01;
		frame.segment = segment;
		writer.publish(slot, frame);
		CHECK(frame.number == number);
		ready->push_back(frame);
		if (ready->size() > SLOTS) { ready->pop_front(); }
		return true;
	}

	void checkLeased (int slot)
	{
		const OutFrame &frame = reader.frame(slot);
		const int64_t number = frame.number;
		const uint8_t *data = buffers[static_cast<size_t>(slot)].data();
		for (int pass = 0; pass < 3; pass++) {
			for (size_t i = 0; i < SIZE; i++) { CHECK(data[i] == pattern(number)); }
			CHECK(reader.frame(slot).number == number);
			std::this_thread::yield();
		}
	}

	// Stands in for the file's mutex, which the writer side always holds.
	std::mutex mutex;
	VideoFeedStateRef feed = createVideoFeedState();
	VideoFeedWriter writer;
	VideoFeedReaderCore reader;
	std::vector<std::vector<uint8_t>> buffers;
};

void
testVideoRead ()
{
	VideoRig rig(ReadMode::Read);
	const int64_t total = 20000;
	std::atomic<bool> done { false };

	std::thread writer([&] () {
		std::mt19937 rng(seed + 4);
		std::deque<OutFrame> ready;
		int64_t number = 0;
		while (number < total) {
			if (!rig.produce(number, static_cast<double>(number) * 0.01, 0, &ready)) {
				std::this_thread::yield();
				continue;
			}
			number += 1;
			std::unique_lock<std::mutex> lock(rig.mutex);
			const unsigned roll = rng() % 8;
			if (roll < 2) { rig.writer.takeBack(ready[rng() % ready.size()]); }
			else if (roll == 2) { rig.writer.relabel(ready[rng() % ready.size()], 0); }
		}
		std::unique_lock<std::mutex> lock(rig.mutex);
		if (rng() % 2) { rig.writer.finish(); }
		else { rig.writer.detach(true); }
		done.store(true);
	});

	std::set<int64_t> seen;
	for (;;) {
		const int slot = rig.reader.tryRead();
		if (slot >= 0) {
			rig.checkLeased(slot);
			CHECK(seen.insert(rig.reader.frame(slot).number).second);
			rig.reader.release(slot);
			continue;
		}
		if (done.load() && (rig.reader.ended() || !rig.reader.attached())) { break; }
		std::this_thread::yield();
	}

	writer.join();
	std::printf("video slots (read): ok, %zu of %lld frames leased\n", seen.size(), static_cast<long long>(total));
}

void
testVideoReadSeek ()
{
	VideoRig rig(ReadMode::Read);
	std::deque<OutFrame> ready;
	for (int64_t number = 0; number < VideoRig::SLOTS; number++) {
		CHECK(rig.produce(number, static_cast<double>(number) * 0.01, 0, &ready));
	}
	const int first = rig.reader.tryRead();
	CHECK(first >= 0 && rig.reader.frame(first).number == 0);
	rig.reader.release(first);
	ready.pop_front();

	const double target = 0.01;
	{
		std::unique_lock<std::mutex> lock(rig.mutex);
		rig.writer.request(1, 1);
	}
	for (;;) {
		const int slot = rig.reader.tryRead();
		if (slot < 0) { break; }
		rig.reader.release(slot);
	}
	{
		std::unique_lock<std::mutex> lock(rig.mutex);
		for (const OutFrame &frame : ready) {
			if (frame.timestamp + frame.duration <= target + 1e-6) { rig.writer.takeBack(frame); }
			else { rig.writer.relabel(frame, 1); }
		}
		rig.writer.reset(target, 1, true, 0);
		rig.writer.applied(1);
	}

	std::vector<int64_t> numbers;
	for (;;) {
		const int slot = rig.reader.tryRead();
		if (slot < 0) { break; }
		CHECK(rig.reader.frame(slot).segment == 1);
		numbers.push_back(rig.reader.frame(slot).number);
		rig.reader.release(slot);
	}
	CHECK((numbers == std::vector<int64_t> { 1, 2, 3 }));
	std::printf("video slots (read across a seek): ok\n");
}

void
testVideoAt ()
{
	VideoRig rig(ReadMode::At);
	const int64_t total = 20000;
	const double step = 0.01;

	std::thread writer([&] () {
		std::mt19937 rng(seed + 5);
		std::deque<OutFrame> ready;
		int64_t number = 0;
		int64_t serial = 0;
		int64_t segment = 0;
		int64_t index = 0;
		while (index < total) {
			const double timestamp = static_cast<double>(index) * step;
			bool behind = false;
			{
				std::unique_lock<std::mutex> lock(rig.mutex);
				behind = rig.writer.behindReader(segment, timestamp + step);
				if (behind) { rig.writer.noteEnd(segment, timestamp + step); }
			}
			if (behind) {
				index += 1;
				continue;
			}
			if (!rig.produce(number, timestamp, segment, &ready)) {
				std::this_thread::yield();
				continue;
			}
			number += 1;
			index += 1;
			if (rng() % 64 != 0) { continue; }
			std::unique_lock<std::mutex> lock(rig.mutex);
			serial += 1;
			rig.writer.request(serial, serial);
			pause(rng, 4);
			for (OutFrame &frame : ready) {
				if (rig.writer.relabel(frame, segment + 1)) { frame.segment = segment + 1; }
			}
			segment += 1;
			rig.writer.reset(timestamp, segment, true, 0);
			rig.writer.applied(serial);
		}
		std::unique_lock<std::mutex> lock(rig.mutex);
		rig.writer.finish();
	});

	int64_t leased = 0;
	int64_t last = -1;
	double time = 0;
	for (;;) {
		const VideoFeedAt found = rig.reader.at(std::nullopt, std::nullopt, time);
		if (found.frame >= 0) {
			rig.checkLeased(found.frame);
			const int64_t number = rig.reader.frame(found.frame).number;
			if (number != last) { leased += 1; }
			last = number;
		}
		if (found.ended) { break; }
		time += step / 4;
		std::this_thread::yield();
	}

	writer.join();
	std::printf("video slots (at): ok, %lld frames shown\n", static_cast<long long>(leased));
}

}

int
main (int argc, char **argv)
{
	seed = argc > 1 ? static_cast<unsigned>(std::strtoul(argv[1], nullptr, 10)) : std::random_device()();
	std::printf("seed %u\n", seed);
	testSeqlock();
	testFeedError();
	testAudioRing(true);
	testAudioRing(false);
	testCutAtLoop();
	testPositionDuringCut();
	testVideoRead();
	testVideoReadSeek();
	testVideoAt();
	return 0;
}
