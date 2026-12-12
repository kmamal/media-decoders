#ifndef _MEDIA_DECODERS_RING_WRITER_H_
#define _MEDIA_DECODERS_RING_WRITER_H_

#include "audio-feed.h"
#include "feed-link.h"
#include <algorithm>

class RingWriter {
public:
	class Owner {
	public:
		virtual int64_t entryGeneration () const = 0;
		virtual uint64_t entryFile () const = 0;
		virtual void ringWritten (int slot) = 0;
		virtual void ringEntered () = 0;

	protected:
		~Owner () = default;
	};

	struct Cut {
		int64_t boundary = 0;
		int64_t count = 0;
		int64_t cut = 0;
		int64_t write = 0;
		int64_t end = 0;
	};

	struct Progress {
		double played = 0;
		bool progressed = false;
		bool waiting = false;
	};

	void bind (Owner *owner, FeedControl *control, AudioFeedRing *shared, int slot);
	void unbind ();
	void clear ();
	void adopt (AudioFeedBlockRef block, uint64_t epoch, bool silent, double silence_until);
	void drop () { _live = false; }
	void join (double time, int64_t segment);
	void reset (double time, int64_t segment, bool drop, double silence_until);
	void reopen ();
	void finish ();
	void ensureChannels () { if (_channels <= 0) { _channels = _silentChannels(); } }

	bool live () const { return _live; }
	bool hasBlock () const { return static_cast<bool>(_block); }
	bool hasEntry () const { return _has_entry; }
	bool preferred () const { return _preferred; }
	bool stalled () const { return _stalled; }
	uint64_t epoch () const { return _epoch; }
	int rate () const { return _rate; }
	int64_t capacity () const { return _block ? _block->capacity : 0; }
	int outputChannels (int source) const;

	double writtenTime () const;
	double consumedTime (double fallback) const;
	int64_t consumedSegment () const;

	Progress sampleProgress ();
	bool updateStall (bool progressed, double idle);
	double stallRemaining () const;
	bool overrun (int64_t frames);
	bool trim (int64_t keep);

	LoopCut planCut (Cut *cut, int64_t *segment) const;
	void storeCut (const Cut &cut, bool restore);
	bool passedCut (const Cut &cut) const;

	void silenceUntil (double time) { if (_block) { _silence_until = time; } }
	void padUntil (double time) { _pad_until = time; }
	int64_t silenceRemaining () const { return _remaining(std::max(_silence_until, _pad_until)); }
	int64_t padRemaining () const { return _remaining(_pad_until); }
	int64_t freeFrames () const;
	void setChannels (int count, int64_t segment);
	int64_t write (const float *const *source, int64_t count) { return _write(source, count); }
	int64_t writeSilence ();
	int64_t writePad ();

private:
	void _startEntry (double time, int64_t segment);
	double _consumed () const;
	int64_t _remaining (double until) const;
	double _stallTime () const;
	int _silentChannels () const { return _block && _block->fixed ? _block->channels : 1; }
	void _storeEntry (int64_t write);
	void _entryStored (int64_t write);
	bool _logFull () const;
	int64_t _write (const float *const *source, int64_t count);

	Owner *_owner = nullptr;
	FeedControl *_control = nullptr;
	AudioFeedRing *_shared = nullptr;
	int _slot = -1;

	AudioFeedBlockRef _block;
	bool _live = false;
	uint64_t _epoch = 0;
	bool _preferred = false;
	int _rate = 0;
	int _channels = 0;
	int64_t _loop_boundary = -1;

	bool _has_entry = false;
	bool _entry_pending = false;
	double _entry_pending_time = 0;
	int64_t _entry_segment = 0;
	int64_t _entry_index = 0;
	double _entry_time = 0;
	double _silence_until = -1;
	double _pad_until = -1;

	double _seen = -1;
	double _starved = -1;
	double _idle = 0;
	bool _stalled = false;
};

#endif // _MEDIA_DECODERS_RING_WRITER_H_
