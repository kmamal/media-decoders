#ifndef _MEDIA_DECODERS_AUDIO_TRACK_H_
#define _MEDIA_DECODERS_AUDIO_TRACK_H_

#include "track.h"
#include "codec.h"
#include "audio-pipeline.h"
#include "audio-feed-writer.h"
#include <vector>

class AudioTrack : public StreamTrack, public AudioPlayback {
public:
	AudioTrack (TrackHost &host, int index, AVStream *stream);
	~AudioTrack () override;

	AudioFeedWriter *writer () { return &_writer; }
	void setPadded (bool padded) { _padded = padded; }
	FeedLink *link () override { return &_writer; }
	void disable () override;
	void clear (bool keep_ready) override;
	void restart (double time, bool keep_ready) override;
	bool complete () override;
	bool hasRoom () override;
	StepResult step (std::unique_lock<std::mutex> &lock) override;
	bool canSeekForward (double time, int64_t segment) override;
	void seekForward (double time, int64_t segment) override;

	double position () override { return _writer.position(_host.segmentStart()); }
	bool takeReaderChange (double *time) override;

	Track &track () override { return *this; }
	bool canKeepPlaying () override;
	double keepPlaying () override;
	double preroll () const override { return AudioPipeline::preroll(stream); }
	void resumeLoop () override { _writer.resumeLoop(); }
	LoopCut cutAtLoop (int64_t *segment) override;
	double stallDelay () const override { return _writer.stallDelay(); }

private:
	struct Decode {
		AVPacket *packet = nullptr;
		bool drain = false;
		Received received = Received::Error;
		int receive_error = 0;
		bool sent = false;
		int send_error = 0;
		bool drained = false;
	};

	int _openCodec (std::unique_lock<std::mutex> &lock) override;
	void _configure (AVCodecContext *ctx);
	void _clearDecoder (bool keep_ready);
	Decode _take ();
	void _decode (Decode &work);
	StepResult _commit (const Decode &work);
	void _handleFrame ();
	int64_t _writePending (int slot);

	static constexpr int SLOTS = AudioFeedWriter::SLOTS;

	Codec _codec;
	AVFrame *_stash = nullptr;
	bool _has_stash = false;
	AudioFeedWriter _writer;
	AudioPipeline _pipelines[SLOTS];
	bool _taken[SLOTS] = {};
	std::vector<const float *> _sources;
	double _audio_end = -1;
	bool _padded = false;
};

#endif // _MEDIA_DECODERS_AUDIO_TRACK_H_
