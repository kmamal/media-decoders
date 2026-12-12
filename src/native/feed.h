#ifndef _MEDIA_DECODERS_FEED_H_
#define _MEDIA_DECODERS_FEED_H_

// Kept free of napi.h, along with everything that includes it, so that tests/native/feed-test.cpp can link the feed code without Node.
#include "feed-limits.h"
#include <atomic>
#include <string>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

static constexpr int FEED_MESSAGE_SIZE = 128;

template <typename F>
inline void
seqWrite (std::atomic<uint32_t> &seq, F &&write)
{
	const uint32_t value = seq.load(std::memory_order_relaxed);
	seq.store(value + 1, std::memory_order_relaxed);
	std::atomic_thread_fence(std::memory_order_release);
	write();
	seq.store(value + 2, std::memory_order_release);
}

template <typename F>
inline void
seqRead (const std::atomic<uint32_t> &seq, F &&read)
{
	for (;;) {
		const uint32_t before = seq.load(std::memory_order_acquire);
		if (before & 1) {
			std::this_thread::yield();
			continue;
		}
		read();
		std::atomic_thread_fence(std::memory_order_acquire);
		if (seq.load(std::memory_order_relaxed) == before) { return; }
	}
}

// Written only by the reader that holds the slot.
struct FeedReaderControl {
	std::atomic<uint32_t> seq;
	std::atomic<uint64_t> epoch;
	std::atomic<int32_t> preferred;
	std::atomic<int32_t> open;
	std::atomic<int32_t> waiting;
};

// Lives in the addon: the feed's SharedArrayBuffer only holds its id and the addon's random tag, so there is no protocol for anyone else to implement.
// Each of the two writers (the file's thread and the reader) has its own sequence counter,
// so readers on other threads retry instead of taking a lock.
struct FeedControl {
	uint64_t id;

	// Written only with the writing file's mutex held.
	std::atomic<uint32_t> writer_seq;
	std::atomic<int32_t> attached;
	std::atomic<int64_t> generation;
	std::atomic<int32_t> error_code;
	std::atomic<int32_t> error_track;
	std::atomic<char> error_message[FEED_MESSAGE_SIZE];

	std::atomic<int64_t> requested;
	std::atomic<int64_t> seek_requested;
	std::atomic<int64_t> applied;

	// The slot of the reader that the feed's position and consumption follow, or -1, along with that reader's epoch.
	std::atomic<int32_t> primary;
	std::atomic<uint64_t> primary_epoch;

	FeedReaderControl readers[FEED_MAX_READERS];

	// The waiting side sets its flag, and the other side wakes it only when it exchanges the flag from 1 to 0.
	std::atomic<int32_t> writer_waiting;

	bool pending () const
	{
		const int64_t value = requested.load(std::memory_order_acquire);
		return applied.load(std::memory_order_acquire) < value;
	}

	bool seeking () const
	{
		const int64_t value = seek_requested.load(std::memory_order_acquire);
		return applied.load(std::memory_order_acquire) < value;
	}

	uint64_t readerEpoch (int slot) const
	{
		const FeedReaderControl &reader = readers[slot];
		uint64_t value = 0;
		seqRead(reader.seq, [&] () {
			value = reader.epoch.load(std::memory_order_relaxed);
		});
		return value;
	}

	void writeError (int code, int track, const std::string &message);
	int readError (std::string *message, int *track) const;
};

enum class FeedKind {
	Audio,
	Video,
};

template <typename T, typename Base>
inline std::shared_ptr<T>
feedAs (const std::shared_ptr<Base> &value)
{
	if (!value || value->kind != T::KIND) { return nullptr; }
	return std::static_pointer_cast<T>(value);
}

struct FeedData {
	explicit FeedData (FeedKind kind) : kind(kind) {}
	virtual ~FeedData () = default;

	const FeedKind kind;
};

using FeedDataRef = std::shared_ptr<FeedData>;

// The writer and the reader each hold this through a FeedRef, so wakes keep working after destroyFeed has removed the feed from FeedHub.
struct FeedState {
	FeedKind kind;
	FeedControl control;

	bool setWriter (const void *owner, std::function<void ()> wake);
	bool clearWriter (const void *owner);
	uint64_t setReader (int slot, const void *owner, std::function<void ()> wake, FeedDataRef block);
	void clearReader (int slot, const void *owner);
	FeedDataRef block (int slot, uint64_t *epoch);
	// Call the wake with _targets_mutex held, so the wakes may take only leaf locks, and once clearWriter or clearReader returns no wake to that side is running or can start.
	void wakeWriter ();
	void wakeReaders (uint32_t slots);

private:
	struct Reader {
		const void *owner = nullptr;
		std::function<void ()> wake;
		FeedDataRef block;
		uint64_t epoch = 0;
	};

	std::mutex _targets_mutex;
	const void *_writer = nullptr;
	std::function<void ()> _wake_writer;
	Reader _readers[FEED_MAX_READERS];
};

using FeedRef = std::shared_ptr<FeedState>;

static_assert(std::atomic<double>::is_always_lock_free, "atomic doubles must be lock free");
static_assert(std::atomic<int64_t>::is_always_lock_free, "atomic int64 must be lock free");

static constexpr size_t FEED_ID_SIZE = 2 * sizeof(uint64_t);

namespace FeedHub {
	uint64_t tag ();
	uint64_t add (const FeedRef &feed);
	FeedRef find (uint64_t id);
	uint64_t nextSource ();
	bool destroy (uint64_t id);
}

#endif // _MEDIA_DECODERS_FEED_H_
