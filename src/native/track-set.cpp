#include "track-set.h"


void
TrackSet::open (const TrackHost &host, const std::function<void ()> &wake, AVFormatContext *format)
{
	_slot_of.assign(format->nb_streams, -1);
	for (unsigned int i = 0; i < format->nb_streams; i++) {
		AVStream *stream = format->streams[i];
		const int index = static_cast<int>(i);
		switch (stream->codecpar->codec_type) {
			case AVMEDIA_TYPE_VIDEO: {
				VideoTrack *video = _owned.video.emplace_back(std::make_unique<VideoTrack>(host, wake, index, stream, format)).get();
				if ((stream->disposition & AV_DISPOSITION_ATTACHED_PIC) == 0) { _has_video = true; }
				_streams.push_back(video);
				_video.push_back(video);
				break;
			}
			case AVMEDIA_TYPE_AUDIO: {
				AudioTrack *audio = _owned.audio.emplace_back(std::make_unique<AudioTrack>(host, index, stream)).get();
				_streams.push_back(audio);
				_audio.push_back(audio);
				break;
			}
			default:
				stream->discard = AVDISCARD_ALL;
				continue;
		}
		_slot_of[i] = static_cast<int>(_slots.size());
		_slots.push_back({ asTrack(_streams.back()), index, {} });
	}
	_slots.push_back({ &_silent, -1, {} });
	_audio.push_back(&_silent);
}

TrackSlot *
TrackSet::slot (int index)
{
	if (index < 0) { return &_slots.back(); }
	const int position = _slot_of[static_cast<size_t>(index)];
	return position < 0 ? nullptr : &_slots[static_cast<size_t>(position)];
}

const StreamRef *
TrackSet::stream (int index) const
{
	const int position = _slot_of[static_cast<size_t>(index)];
	return position < 0 ? nullptr : &_streams[static_cast<size_t>(position)];
}

TrackSet::Owned
TrackSet::release ()
{
	Owned owned;
	std::swap(owned, _owned);
	_slot_of.clear();
	_slots.clear();
	_streams.clear();
	_audio.clear();
	_video.clear();
	return owned;
}
