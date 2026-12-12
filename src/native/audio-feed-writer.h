#ifndef _MEDIA_DECODERS_AUDIO_FEED_WRITER_H_
#define _MEDIA_DECODERS_AUDIO_FEED_WRITER_H_

#include "audio-feed.h"
#include "feed-link.h"
#include <chrono>
#include <optional>
#include <string>

class AudioFeedWriter : public FeedLink {
public:
	static constexpr int SLOTS = AudioFeedState::MAX_READERS;

	void attach (AudioFeedStateRef feed, uint64_t file, bool silent, double time, int64_t segment, double duration);
	FeedRef feed () const override { return _feed; }
	uint32_t detach (bool owned) override;
	void reset (double time, int64_t segment, bool drop, double duration) override;
	LoopCut cutAtLoop (int64_t *segment);
	void resumeLoop ();
	void reopen () override;
	void finish () override;
	bool finishFailed (int code, const std::string &message) override;
	bool takeReaderChange (double fallback, double *time);
	uint32_t takeAdded ();
	double position (double fallback);

	bool active ();
	double consumedTime (double fallback);
	int64_t consumedSegment ();
	void silenceUntil (double time);

	bool live (int slot) const { return _rings[slot].live; }
	int rate (int slot) const { return _rings[slot].rate; }
	int64_t capacity (int slot) const { return _rings[slot].block ? _rings[slot].block->capacity : 0; }
	int outputChannels (int slot, int source) const;
	int64_t freeFrames (int slot);
	void trackProgress ();
	double stallDelay () const;
	bool overrun (int slot, int64_t frames);
	bool trim (int slot, int64_t keep);
	void setChannels (int slot, int count, int64_t segment);
	int64_t write (int slot, const float *const *source, int64_t count);
	int64_t silenceRemaining (int slot);
	bool silencePending () const;
	int64_t writeSilence (int slot);
	void padUntil (int slot, double time) { _rings[slot].pad_until = time; }
	int64_t padRemaining (int slot);
	int64_t writePad (int slot);

private:
	struct Ring {
		AudioFeedRing *shared = nullptr;
		AudioFeedBlockRef block;
		bool live = false;
		uint64_t epoch = 0;
		bool preferred = false;
		int rate = 0;
		int channels = 0;
		int64_t loop_boundary = -1;

		bool has_entry = false;
		bool entry_pending = false;
		double entry_pending_time = 0;
		int64_t entry_segment = 0;
		int64_t entry_index = 0;
		double entry_time = 0;
		double silence_until = -1;
		double pad_until = -1;

		double seen = -1;
		double starved = -1;
		double idle = 0;
		bool stalled = false;
	};

	struct Cut {
		int64_t boundary = 0;
		int64_t count = 0;
		int64_t cut = 0;
		int64_t write = 0;
		int64_t end = 0;
	};

	void _clearRing (Ring &ring);
	void _adopt (int slot, AudioFeedBlockRef block, uint64_t epoch);
	void _startEntry (Ring &ring, double time, int64_t segment);
	void _electPrimary ();
	Ring *_primaryRing ();
	bool _anyLive () const;
	double _writtenTime (const Ring &ring) const;
	double _consumed (const Ring &ring, int slot) const;
	double _consumedTime (const Ring &ring, int slot, double fallback) const;
	int64_t _consumedSegment (const Ring &ring, int slot) const;
	int64_t _remaining (const Ring &ring, double until) const;
	double _stallTime (const Ring &ring) const;
	int _silentChannels (const Ring &ring) const { return ring.block && ring.block->fixed ? ring.block->channels : 1; }
	LoopCut _planCut (Ring &ring, int slot, Cut *cut, int64_t *segment);
	void _finishRing (Ring &ring);
	void _storeEntry (Ring &ring, int64_t write);
	void _entryStored (Ring &ring, int64_t write);
	bool _logFull (const Ring &ring, int slot) const;
	int64_t _write (int slot, const float *const *source, int64_t count);

	AudioFeedStateRef _feed;
	Ring _rings[SLOTS];
	bool _silent = false;
	bool _loop_ended = false;
	int _primary = -1;
	uint64_t _primary_epoch = 0;
	uint32_t _added = 0;
	bool _hungry = false;
	std::optional<std::chrono::steady_clock::time_point> _progress_time;

	double _base_time = 0;
	int64_t _base_segment = 0;
	double _base_silence_until = -1;
};

#endif // _MEDIA_DECODERS_AUDIO_FEED_WRITER_H_
