/* Decoding through FFmpeg into interleaved doubles. */
#include "audio.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>

struct Decoder {
	AVFormatContext *fmt;
	AVCodecContext *ctx;
	AVPacket *pkt;
	AVFrame *frame;
	int stream;
	PcmFormat pf;
	bool eof_sent, done;

	int64_t start, end;	/* section in frames; end < 0: to the end */
	int64_t pos;		/* frames delivered since the section start */
	int64_t skip_to;	/* after a seek: drop frames before this file position, -1: none */
	int64_t file_pos;	/* file position of the next frame the codec returns, when known */

	double *buf;
	size_t cap;
};

static void set_err(char *err, size_t n, const char *what, int code)
{
	char msg[128] = "";

	if (!err)
		return;
	if (code)
		av_strerror(code, msg, sizeof(msg));
	snprintf(err, n, "%s%s%s", what, code ? ": " : "", msg);
}

static bool lossless(enum AVCodecID id)
{
	switch (id) {
	case AV_CODEC_ID_FLAC:
	case AV_CODEC_ID_ALAC:
	case AV_CODEC_ID_WAVPACK:
	case AV_CODEC_ID_APE:
	case AV_CODEC_ID_TTA:
	case AV_CODEC_ID_TAK:
	case AV_CODEC_ID_WMALOSSLESS:
		return true;
	default:
		return id >= AV_CODEC_ID_PCM_S16LE && id < AV_CODEC_ID_ADPCM_IMA_QT;
	}
}

static int64_t to_frames(const Decoder *d, int64_t ts)
{
	AVRational tb = d->fmt->streams[d->stream]->time_base;

	return av_rescale_q(ts, tb, (AVRational){ 1, d->pf.rate });
}

static int seek_file(Decoder *d, int64_t frame)
{
	AVStream *st = d->fmt->streams[d->stream];
	int64_t ts = av_rescale_q(frame, (AVRational){ 1, d->pf.rate }, st->time_base);
	int r;

	if (st->start_time != AV_NOPTS_VALUE)
		ts += st->start_time;
	r = av_seek_frame(d->fmt, d->stream, ts, AVSEEK_FLAG_BACKWARD);
	if (r < 0)
		return r;
	avcodec_flush_buffers(d->ctx);
	d->eof_sent = false;
	d->done = false;
	d->skip_to = frame;
	d->file_pos = -1;
	return 0;
}

Decoder *dec_open(const char *path, int cue_start, int cue_end, char *err, size_t errlen)
{
	Decoder *d = xcalloc(1, sizeof(*d));
	const AVCodec *codec;
	AVCodecParameters *par;
	int r;

	if ((r = avformat_open_input(&d->fmt, path, NULL, NULL)) < 0) {
		set_err(err, errlen, "Cannot open the file", r);
		goto fail;
	}
	if ((r = avformat_find_stream_info(d->fmt, NULL)) < 0) {
		set_err(err, errlen, "Cannot read the file", r);
		goto fail;
	}
	d->stream = av_find_best_stream(d->fmt, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
	if (d->stream < 0 || !codec) {
		set_err(err, errlen, "No playable audio in the file", 0);
		goto fail;
	}
	for (unsigned i = 0; i < d->fmt->nb_streams; i++) {
		if ((int)i != d->stream)
			d->fmt->streams[i]->discard = AVDISCARD_ALL;
	}
	par = d->fmt->streams[d->stream]->codecpar;
	d->ctx = avcodec_alloc_context3(codec);
	avcodec_parameters_to_context(d->ctx, par);
	d->ctx->pkt_timebase = d->fmt->streams[d->stream]->time_base;
	/* integers out of the lossy decoders would throw precision away */
	av_opt_set_int(d->ctx, "request_sample_fmt", AV_SAMPLE_FMT_FLT, 0);
	if ((r = avcodec_open2(d->ctx, codec, NULL)) < 0) {
		set_err(err, errlen, "Cannot start the decoder", r);
		goto fail;
	}
	d->pf.rate = d->ctx->sample_rate;
	d->pf.channels = d->ctx->ch_layout.nb_channels;
	if (d->pf.rate <= 0 || d->pf.channels < 1 || d->pf.channels > DSP_MAX_CH) {
		set_err(err, errlen, "Unsupported channel layout or sample rate", 0);
		goto fail;
	}
	if (lossless(par->codec_id)) {
		d->pf.bits = par->bits_per_raw_sample ? par->bits_per_raw_sample : par->bits_per_coded_sample;
		if (d->pf.bits <= 0 || d->pf.bits > 32)
			d->pf.bits = av_get_bytes_per_sample(d->ctx->sample_fmt) * 8;
		if (d->ctx->sample_fmt == AV_SAMPLE_FMT_FLT || d->ctx->sample_fmt == AV_SAMPLE_FMT_FLTP ||
		    d->ctx->sample_fmt == AV_SAMPLE_FMT_DBL || d->ctx->sample_fmt == AV_SAMPLE_FMT_DBLP)
			d->pf.bits = 0;
	}
	d->pkt = av_packet_alloc();
	d->frame = av_frame_alloc();
	d->start = (int64_t)cue_start * d->pf.rate / 75;
	d->end = cue_end > 0 ? (int64_t)cue_end * d->pf.rate / 75 : -1;
	d->skip_to = -1;
	d->file_pos = 0;
	if (d->start > 0 && (r = seek_file(d, d->start)) < 0) {
		set_err(err, errlen, "Cannot seek in the file", r);
		goto fail;
	}
	return d;
fail:
	dec_close(d);
	return NULL;
}

void dec_close(Decoder *d)
{
	if (!d)
		return;
	av_frame_free(&d->frame);
	av_packet_free(&d->pkt);
	avcodec_free_context(&d->ctx);
	if (d->fmt)
		avformat_close_input(&d->fmt);
	free(d->buf);
	free(d);
}

const PcmFormat *dec_format(const Decoder *d)
{
	return &d->pf;
}

int64_t dec_position(const Decoder *d)
{
	return d->pos;
}

int dec_seek(Decoder *d, int ms)
{
	int64_t frame = (int64_t)ms * d->pf.rate / 1000;

	if (frame < 0)
		frame = 0;
	if (seek_file(d, d->start + frame) < 0)
		return -1;
	d->pos = frame;
	return 0;
}

/* frame samples [from, from + n) to interleaved doubles */
static void convert(Decoder *d, const AVFrame *f, int from, int n)
{
	const int ch = d->pf.channels;
	const enum AVSampleFormat sf = f->format;
	const bool planar = av_sample_fmt_is_planar(sf);
	double *o = d->buf;

	for (int c = 0; c < ch; c++) {
		const uint8_t *src = planar ? f->extended_data[c] : f->extended_data[0];
		const int step = planar ? 1 : ch;
		const int off = planar ? from : from * ch + c;

		switch (av_get_packed_sample_fmt(sf)) {
		case AV_SAMPLE_FMT_U8:
			for (int i = 0; i < n; i++)
				o[i * ch + c] = (((const uint8_t *)src)[off + i * step] - 128) / 128.0;
			break;
		case AV_SAMPLE_FMT_S16:
			for (int i = 0; i < n; i++)
				o[i * ch + c] = ((const int16_t *)src)[off + i * step] / 32768.0;
			break;
		case AV_SAMPLE_FMT_S32:
			for (int i = 0; i < n; i++)
				o[i * ch + c] = ((const int32_t *)src)[off + i * step] / 2147483648.0;
			break;
		case AV_SAMPLE_FMT_S64:
			for (int i = 0; i < n; i++)
				o[i * ch + c] = ((const int64_t *)src)[off + i * step] / 9223372036854775808.0;
			break;
		case AV_SAMPLE_FMT_FLT:
			for (int i = 0; i < n; i++)
				o[i * ch + c] = ((const float *)src)[off + i * step];
			break;
		case AV_SAMPLE_FMT_DBL:
			for (int i = 0; i < n; i++)
				o[i * ch + c] = ((const double *)src)[off + i * step];
			break;
		default:
			for (int i = 0; i < n; i++)
				o[i * ch + c] = 0;
			break;
		}
	}
}

int dec_read(Decoder *d, const double **out)
{
	for (;;) {
		int r, from = 0, n;

		if (d->done)
			return 0;
		r = avcodec_receive_frame(d->ctx, d->frame);
		if (r == AVERROR(EAGAIN)) {
			if (d->eof_sent) {
				d->done = true;
				return 0;
			}
			r = av_read_frame(d->fmt, d->pkt);
			if (r < 0) {
				avcodec_send_packet(d->ctx, NULL);
				d->eof_sent = true;
				continue;
			}
			if (d->pkt->stream_index == d->stream) {
				r = avcodec_send_packet(d->ctx, d->pkt);
				/* a damaged packet: carry on with the next */
				(void)r;
			}
			av_packet_unref(d->pkt);
			continue;
		}
		if (r == AVERROR_EOF) {
			d->done = true;
			return 0;
		}
		if (r < 0)
			continue;
		n = d->frame->nb_samples;
		if (d->frame->ch_layout.nb_channels != d->pf.channels || n <= 0) {
			av_frame_unref(d->frame);
			continue;
		}
		/* where in the file this frame is */
		if (d->frame->pts != AV_NOPTS_VALUE) {
			AVStream *st = d->fmt->streams[d->stream];
			int64_t pts = d->frame->pts;

			if (st->start_time != AV_NOPTS_VALUE)
				pts -= st->start_time;
			d->file_pos = to_frames(d, pts);
		}
		/* after a seek the codec starts at a block boundary before
		 * the target: drop what comes before it */
		if (d->skip_to >= 0) {
			if (d->file_pos >= 0 && d->file_pos < d->skip_to) {
				int64_t drop = d->skip_to - d->file_pos;

				if (drop >= n) {
					d->file_pos += n;
					av_frame_unref(d->frame);
					continue;
				}
				from = (int)drop;
				n -= from;
			}
			d->skip_to = -1;
		}
		if (d->file_pos >= 0)
			d->file_pos += d->frame->nb_samples;
		/* the end of a cue section */
		if (d->end >= 0) {
			int64_t left = d->end - d->start - d->pos;

			if (left <= 0) {
				av_frame_unref(d->frame);
				d->done = true;
				return 0;
			}
			if (n > left)
				n = (int)left;
		}
		if ((size_t)n * d->pf.channels > d->cap) {
			d->cap = (size_t)n * d->pf.channels;
			d->buf = xrealloc(d->buf, d->cap * sizeof(double));
		}
		convert(d, d->frame, from, n);
		av_frame_unref(d->frame);
		d->pos += n;
		*out = d->buf;
		return n;
	}
}
