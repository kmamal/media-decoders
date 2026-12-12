#include "feed.h"
#include <map>
#include <mutex>
#include <algorithm>
#include <random>

namespace {

uint64_t
makeTag ()
{
	std::random_device device;
	uint64_t tag = 0;
	while (tag == 0) { tag = (static_cast<uint64_t>(device()) << 32) | device(); }
	return tag;
}

const uint64_t feed_tag = makeTag();
std::atomic<uint64_t> next_feed_id { 1 };
std::atomic<uint64_t> next_epoch { 1 };
std::atomic<uint64_t> next_source_id { 1 };
std::mutex hub_mutex;
std::map<uint64_t, FeedRef> hub;

}

uint64_t
FeedHub::tag ()
{
	return feed_tag;
}

uint64_t
FeedHub::add (const FeedRef &feed)
{
	const uint64_t id = next_feed_id.fetch_add(1);
	feed->control.id = id;
	std::unique_lock<std::mutex> lock(hub_mutex);
	hub[id] = feed;
	return id;
}

uint64_t
FeedHub::nextSource ()
{
	return next_source_id.fetch_add(1);
}

FeedRef
FeedHub::find (uint64_t id)
{
	std::unique_lock<std::mutex> lock(hub_mutex);
	auto it = hub.find(id);
	return it == hub.end() ? nullptr : it->second;
}

bool
FeedHub::destroy (uint64_t id)
{
	std::unique_lock<std::mutex> lock(hub_mutex);
	return hub.erase(id) > 0;
}

bool
FeedState::setWriter (const void *owner, std::function<void ()> wake)
{
	std::unique_lock<std::mutex> lock(_targets_mutex);
	if (_writer && _writer != owner) { return false; }
	_writer = owner;
	_wake_writer = std::move(wake);
	return true;
}

bool
FeedState::clearWriter (const void *owner)
{
	std::unique_lock<std::mutex> lock(_targets_mutex);
	if (_writer != owner) { return false; }
	_writer = nullptr;
	_wake_writer = nullptr;
	return true;
}

uint64_t
FeedState::setReader (int slot, const void *owner, std::function<void ()> wake, FeedDataRef block)
{
	const uint64_t epoch = next_epoch.fetch_add(1);
	std::unique_lock<std::mutex> lock(_targets_mutex);
	Reader &reader = _readers[slot];
	reader.owner = owner;
	reader.wake = std::move(wake);
	reader.block = std::move(block);
	reader.epoch = epoch;
	return epoch;
}

void
FeedState::clearReader (int slot, const void *owner)
{
	std::unique_lock<std::mutex> lock(_targets_mutex);
	Reader &reader = _readers[slot];
	if (reader.owner != owner) { return; }
	reader.owner = nullptr;
	reader.wake = nullptr;
	reader.block = nullptr;
}

FeedDataRef
FeedState::block (int slot, uint64_t *epoch)
{
	std::unique_lock<std::mutex> lock(_targets_mutex);
	const Reader &reader = _readers[slot];
	if (!reader.block) { return nullptr; }
	*epoch = reader.epoch;
	return reader.block;
}

void
FeedState::wakeWriter ()
{
	std::unique_lock<std::mutex> lock(_targets_mutex);
	if (_wake_writer) { _wake_writer(); }
}

void
FeedState::wakeReaders (uint32_t slots)
{
	if (slots == 0) { return; }
	std::unique_lock<std::mutex> lock(_targets_mutex);
	for (int i = 0; i < FEED_MAX_READERS; i++) {
		if ((slots & (1u << i)) && _readers[i].wake) { _readers[i].wake(); }
	}
}

void
FeedControl::writeError (int code, int track, const std::string &message)
{
	size_t length = std::min(message.size(), static_cast<size_t>(FEED_MESSAGE_SIZE - 1));
	while (length > 0 && length < message.size() && (static_cast<unsigned char>(message[length]) & 0xc0) == 0x80) { length -= 1; }
	seqWrite(writer_seq, [&] () {
		error_code.store(code, std::memory_order_relaxed);
		error_track.store(track, std::memory_order_relaxed);
		for (size_t i = 0; i < length; i++) { error_message[i].store(message[i], std::memory_order_relaxed); }
		error_message[length].store(0, std::memory_order_relaxed);
	});
}

int
FeedControl::readError (std::string *message, int *track) const
{
	int32_t code = 0;
	int32_t origin = -1;
	char buffer[FEED_MESSAGE_SIZE];
	seqRead(writer_seq, [&] () {
		code = error_code.load(std::memory_order_relaxed);
		origin = error_track.load(std::memory_order_relaxed);
		for (int i = 0; i < FEED_MESSAGE_SIZE; i++) { buffer[i] = error_message[i].load(std::memory_order_relaxed); }
	});
	buffer[FEED_MESSAGE_SIZE - 1] = 0;
	*message = buffer;
	*track = origin;
	return code;
}
