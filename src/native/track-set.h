#ifndef _MEDIA_DECODERS_TRACK_SET_H_
#define _MEDIA_DECODERS_TRACK_SET_H_

#include "track.h"
#include "audio-track.h"
#include "video-track.h"
#include "silent-track.h"
#include <memory>
#include <functional>
#include <variant>
#include <vector>

using TrackRef = std::variant<AudioTrack *, VideoTrack *, SilentTrack *>;
using StreamRef = std::variant<AudioTrack *, VideoTrack *>;
using AudioRef = std::variant<AudioTrack *, SilentTrack *>;

template <typename Ref, typename F>
decltype(auto)
visitTrack (const Ref &ref, F &&f)
{
	return std::visit([&f] (auto *track) -> decltype(auto) { return f(*track); }, ref);
}

template <typename Ref>
TrackRef
asTrack (const Ref &ref)
{
	return std::visit([] (auto *track) { return TrackRef(track); }, ref);
}

struct TrackRequest {
	bool reader = false;
	uint64_t revision = 0;
	uint64_t applied = 0;
	double resume_time = -1;
	int threads = 0;
};

struct TrackSlot {
	TrackRef track;
	int index;
	TrackRequest request;

	template <typename F>
	decltype(auto) visit (F &&f) const { return visitTrack(track, std::forward<F>(f)); }
	FeedLink *link () const { return visit([] (auto &track) { return track.link(); }); }
	FeedLink *attachedLink () const { return visit([] (auto &track) { return track.attachedLink(); }); }
	bool enabled () const { return visit([] (auto &track) { return track.enabled(); }); }
	double position () const { return visit([] (auto &track) { return track.position(); }); }
	bool isVideo () const { return std::holds_alternative<VideoTrack *>(track); }
};

class TrackSet {
public:
	struct Owned {
		std::vector<std::unique_ptr<AudioTrack>> audio;
		std::vector<std::unique_ptr<VideoTrack>> video;
	};

	explicit TrackSet (const TrackHost &host) : _silent(host) {}

	void open (const TrackHost &host, const std::function<void ()> &wake, AVFormatContext *format);
	Owned release ();

	bool has (int index) const { return index < static_cast<int>(_slot_of.size()); }
	TrackSlot *slot (int index);
	const StreamRef *stream (int index) const;

	std::vector<TrackSlot> &slots () { return _slots; }
	const std::vector<StreamRef> &streams () const { return _streams; }
	const std::vector<AudioRef> &audio () const { return _audio; }
	const std::vector<VideoTrack *> &video () const { return _video; }
	bool hasVideo () const { return _has_video; }

private:
	Owned _owned;
	std::vector<int> _slot_of;
	std::vector<TrackSlot> _slots;
	std::vector<StreamRef> _streams;
	std::vector<AudioRef> _audio;
	std::vector<VideoTrack *> _video;
	bool _has_video = false;
	SilentTrack _silent;
};

#endif // _MEDIA_DECODERS_TRACK_SET_H_
