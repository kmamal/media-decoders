#ifndef _MEDIA_DECODERS_AUDIO_TRACK_H_
#define _MEDIA_DECODERS_AUDIO_TRACK_H_

#include "file-lock.h"
#include "track.h"
#include "audio-pipeline.h"
#include "audio-feed-writer.h"
#include <vector>

class AudioTrack : public StreamTrack {
public:
	AudioTrack (const TrackHost &host, int index, AVStream *stream);

	AudioFeedWriter *writer () { return &_writer; }
	FeedLink *link () { return &_writer; }
	FeedLink *attachedLink () { return attachedOnly(_writer); }
	void setPadded (bool padded) { _padded = padded; }
	bool enable (double segment_start, int threads, FileLock &lock);
	void disable ();
	void clear (bool keep_ready);
	void restart (double time, bool keep_ready);
	void reopen ();
	void queue (PacketPtr packet) { _queue(*this, std::move(packet)); }
	bool complete ();
	bool hasRoom ();
	StepResult step (FileLock &lock);
	bool canSeekForward (double time, int64_t segment);
	void seekForward (double time, int64_t segment);

	double position () { return _writer.position(_timeline.segment_start); }
	bool takeReaderChange (double *time);

	bool canKeepPlaying ();
	double keepPlaying ();
	double preroll () const { return AudioPipeline::preroll(stream); }
	void resumeLoop () { _writer.resumeLoop(); }
	LoopCut cutAtLoop (int64_t *segment);
	double stallDelay () const { return _writer.stallDelay(); }

	AVDiscard skipPacket (const AVPacket &) { return AVDISCARD_DEFAULT; }
	void packetSent (int64_t, bool) {}
	Handled handleOutput (const Decoder::Output &output, FileLock &lock);

private:
	void _clearDecoder ();
	bool _handleFrame (const AVFrame *frame);
	int64_t _writePending (int slot);

	static constexpr int SLOTS = AudioFeedWriter::SLOTS;

	AudioFeedWriter _writer;
	AudioPipeline _pipelines[SLOTS];
	bool _taken[SLOTS] = {};
	std::vector<const float *> _sources;
	double _audio_end = -1;
	bool _padded = false;
};

#endif // _MEDIA_DECODERS_AUDIO_TRACK_H_
