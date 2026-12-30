/* Reading tags and stream parameters (FFmpeg), and cue sheets. */
#include "minstrel.h"

#include <ctype.h>
#include <math.h>
#include <strings.h>

#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>

/* Shift-JIS that a tagger stored as if it were Latin-1: every character is
 * below U+0100 and some are control codes no real title has */
static char *repair(char *s)
{
	Str raw = { 0 };
	bool suspicious = false;
	char *fixed;

	for (const char *p = s; *p;) {
		int cp = utf8_next(&p);
		char c = (char)cp;

		if (cp > 0xFF) {
			free(raw.s);
			return s;
		}
		suspicious |= cp >= 0x80 && cp < 0xA0;
		str_addn(&raw, &c, 1);
	}
	if (!suspicious) {
		free(raw.s);
		return s;
	}
	fixed = to_utf8(raw.s);
	free(raw.s);
	free(s);
	return fixed;
}

/* a tag value as a clean single-line UTF-8 string */
static char *clean(const char *s)
{
	char *r, *p;

	if (!s)
		return xstrdup("");
	r = repair(to_utf8(s));
	for (p = r; *p; p++) {
		if ((unsigned char)*p < 0x20)
			*p = ' ';
	}
	/* trim */
	p = r + strlen(r);
	while (p > r && p[-1] == ' ')
		*--p = 0;
	p = r;
	while (*p == ' ')
		p++;
	if (p != r)
		memmove(r, p, strlen(p) + 1);
	return r;
}

/* ---------- cue sheets ---------- */

/* the next word or "quoted string" of a cue line */
static char *cue_token(char **p)
{
	char *s = *p, *start;

	while (*s == ' ' || *s == '\t')
		s++;
	if (!*s) {
		*p = s;
		return NULL;
	}
	if (*s == '"') {
		start = ++s;
		while (*s && *s != '"')
			s++;
	} else {
		start = s;
		while (*s && *s != ' ' && *s != '\t')
			s++;
	}
	if (*s)
		*s++ = 0;
	*p = s;
	return start;
}

static void set_str(char **dst, const char *s)
{
	free(*dst);
	*dst = clean(s);
}

CueSheet *cue_parse(const char *raw)
{
	CueSheet *c = xcalloc(1, sizeof(*c));
	char *text = to_utf8(raw);
	char *line, *save = NULL;
	CueFile *file = NULL;
	CueTrack *track = NULL;
	char *start = text;

	if (!strncmp(start, "\xEF\xBB\xBF", 3))
		start += 3;
	for (line = strtok_r(start, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
		char *p = line;
		char *cmd = cue_token(&p);

		if (!cmd)
			continue;
		if (!strcasecmp(cmd, "REM")) {
			char *what = cue_token(&p);
			char *val = cue_token(&p);

			if (!what || !val)
				continue;
			if (!strcasecmp(what, "GENRE"))
				set_str(&c->genre, val);
			else if (!strcasecmp(what, "DATE"))
				set_str(&c->date, val);
		} else if (!strcasecmp(cmd, "TITLE")) {
			char *val = cue_token(&p);

			if (track)
				set_str(&track->title, val);
			else
				set_str(&c->title, val);
		} else if (!strcasecmp(cmd, "PERFORMER")) {
			char *val = cue_token(&p);

			if (track)
				set_str(&track->performer, val);
			else
				set_str(&c->performer, val);
		} else if (!strcasecmp(cmd, "FILE")) {
			char *val = cue_token(&p);

			c->files = xrealloc(c->files, (c->n + 1) * sizeof(CueFile));
			file = &c->files[c->n++];
			memset(file, 0, sizeof(*file));
			file->file = xstrdup(val ? val : "");
			/* a TRACK line may come before the FILE of its INDEX 01 */
		} else if (!strcasecmp(cmd, "TRACK")) {
			char *val = cue_token(&p);

			if (!file)
				continue;
			file->tracks = xrealloc(file->tracks, (file->n + 1) * sizeof(CueTrack));
			track = &file->tracks[file->n++];
			memset(track, 0, sizeof(*track));
			track->number = val ? atoi(val) : file->n;
			track->start = -1;
		} else if (!strcasecmp(cmd, "INDEX")) {
			char *nr = cue_token(&p);
			char *pos = cue_token(&p);
			int m, s, f;

			if (!track || !nr || !pos || atoi(nr) != 1)
				continue;
			if (sscanf(pos, "%d:%d:%d", &m, &s, &f) != 3)
				continue;
			/* "TRACK n / INDEX 00 / FILE next / INDEX 01": the
			 * track belongs to the file its INDEX 01 is in */
			if (file && file->n && track == &file->tracks[file->n - 1]) {
				track->start = (m * 60 + s) * 75 + f;
			} else if (file) {
				file->tracks = xrealloc(file->tracks, (file->n + 1) * sizeof(CueTrack));
				file->tracks[file->n] = *track;
				memset(track, 0, sizeof(*track));
				track->start = -2;	/* moved away */
				track = &file->tracks[file->n++];
				track->start = (m * 60 + s) * 75 + f;
			}
		}
	}
	free(text);
	/* drop the tracks that were moved to a later file or have no INDEX 01 */
	for (int i = 0; i < c->n; i++) {
		CueFile *f = &c->files[i];
		int o = 0;

		for (int j = 0; j < f->n; j++) {
			if (f->tracks[j].start >= 0) {
				f->tracks[o++] = f->tracks[j];
			} else {
				free(f->tracks[j].title);
				free(f->tracks[j].performer);
			}
		}
		f->n = o;
	}
	return c;
}

void cue_free(CueSheet *c)
{
	if (!c)
		return;
	for (int i = 0; i < c->n; i++) {
		for (int j = 0; j < c->files[i].n; j++) {
			free(c->files[i].tracks[j].title);
			free(c->files[i].tracks[j].performer);
		}
		free(c->files[i].tracks);
		free(c->files[i].file);
	}
	free(c->files);
	free(c->title);
	free(c->performer);
	free(c->genre);
	free(c->date);
	free(c);
}

/* ---------- tags ---------- */

static const char *tag(AVFormatContext *fmt, AVStream *st, const char *name)
{
	AVDictionaryEntry *e = av_dict_get(fmt->metadata, name, NULL, 0);

	if ((!e || !e->value[0]) && st)
		e = av_dict_get(st->metadata, name, NULL, 0);
	return e && e->value[0] ? e->value : NULL;
}

static float gain_tag(const char *s)
{
	char *end;
	double v;

	if (!s)
		return NAN;
	v = strtod(s, &end);
	if (end == s)
		return NAN;
	return (float)v;
}

static const char *codec_label(enum AVCodecID id, const char *path)
{
	switch (id) {
	case AV_CODEC_ID_FLAC: return "FLAC";
	case AV_CODEC_ID_MP3: return "MP3";
	case AV_CODEC_ID_MP2: return "MP2";
	case AV_CODEC_ID_AAC: return "AAC";
	case AV_CODEC_ID_ALAC: return "ALAC";
	case AV_CODEC_ID_VORBIS: return "Vorbis";
	case AV_CODEC_ID_OPUS: return "Opus";
	case AV_CODEC_ID_WAVPACK: return "WavPack";
	case AV_CODEC_ID_APE: return "APE";
	case AV_CODEC_ID_TTA: return "TTA";
	case AV_CODEC_ID_TAK: return "TAK";
	case AV_CODEC_ID_MUSEPACK7:
	case AV_CODEC_ID_MUSEPACK8: return "Musepack";
	case AV_CODEC_ID_WMAV1:
	case AV_CODEC_ID_WMAV2:
	case AV_CODEC_ID_WMAPRO: return "WMA";
	case AV_CODEC_ID_WMALOSSLESS: return "WMA Lossless";
	case AV_CODEC_ID_AC3: return "AC3";
	case AV_CODEC_ID_DTS: return "DTS";
	default:
		break;
	}
	if (id >= AV_CODEC_ID_PCM_S16LE && id < AV_CODEC_ID_ADPCM_IMA_QT) {
		const char *ext = path_ext(path);

		if (!strcasecmp(ext, "aiff") || !strcasecmp(ext, "aif"))
			return "AIFF";
		return "WAV";
	}
	if (id >= AV_CODEC_ID_DSD_LSBF && id <= AV_CODEC_ID_DSD_MSBF_PLANAR)
		return "DSD";
	return avcodec_get_name(id);
}

static bool codec_lossless(enum AVCodecID id)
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

void track_free_strings(Track *t)
{
	free(t->key);
	free(t->path);
	free(t->title);
	free(t->artist);
	free(t->album);
	free(t->album_artist);
	free(t->genre);
	free(t->codec);
	free(t->s_title);
	free(t->s_artist);
	free(t->s_album);
	free(t->s_genre);
	free(t->s_all);
	t->key = t->path = t->title = t->artist = t->album = t->album_artist = NULL;
	t->genre = t->codec = t->s_title = t->s_artist = t->s_album = t->s_genre = t->s_all = NULL;
}

Track *probe_file(const char *path, char **embedded_cue)
{
	AVFormatContext *fmt = NULL;
	AVStream *st = NULL;
	AVCodecParameters *par;
	Track *t;
	const char *s;
	int idx = -1;

	if (embedded_cue)
		*embedded_cue = NULL;
	if (avformat_open_input(&fmt, path, NULL, NULL) < 0)
		return NULL;
	for (unsigned i = 0; i < fmt->nb_streams; i++) {
		if (fmt->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
			idx = i;
			break;
		}
	}
	/* the headers of most formats say everything; only look further
	 * when they do not */
	if (idx < 0 || fmt->streams[idx]->codecpar->sample_rate <= 0 ||
	    (fmt->duration == AV_NOPTS_VALUE && fmt->streams[idx]->duration == AV_NOPTS_VALUE) ||
	    fmt->streams[idx]->codecpar->codec_id == AV_CODEC_ID_MP3) {
		if (avformat_find_stream_info(fmt, NULL) < 0) {
			avformat_close_input(&fmt);
			return NULL;
		}
		idx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
	}
	if (idx < 0) {
		avformat_close_input(&fmt);
		return NULL;
	}
	st = fmt->streams[idx];
	par = st->codecpar;

	t = xcalloc(1, sizeof(*t));
	t->path = xstrdup(path);
	t->key = xstrdup(path);
	t->title = clean(tag(fmt, st, "title"));
	t->artist = clean(tag(fmt, st, "artist"));
	t->album = clean(tag(fmt, st, "album"));
	t->album_artist = clean(tag(fmt, st, "album_artist"));
	t->genre = clean(tag(fmt, st, "genre"));
	if (!t->title[0]) {
		/* no tag: the file name without its extension */
		const char *base = path_base(path);
		const char *dot = strrchr(base, '.');
		char *name = xstrndup(base, dot && dot != base ? (size_t)(dot - base) : strlen(base));

		free(t->title);
		t->title = clean(name);
		free(name);
	}
	if ((s = tag(fmt, st, "date")) || (s = tag(fmt, st, "year")) || (s = tag(fmt, st, "originaldate"))) {
		/* the first four-digit run */
		for (; *s; s++) {
			if (isdigit((unsigned char)s[0]) && isdigit((unsigned char)s[1]) &&
			    isdigit((unsigned char)s[2]) && isdigit((unsigned char)s[3])) {
				t->year = (s[0] - '0') * 1000 + (s[1] - '0') * 100 + (s[2] - '0') * 10 + (s[3] - '0');
				break;
			}
		}
	}
	if ((s = tag(fmt, st, "track")))
		t->track_no = atoi(s);
	if ((s = tag(fmt, st, "disc")))
		t->disc_no = atoi(s);
	t->rg_track = gain_tag(tag(fmt, st, "replaygain_track_gain"));
	t->rg_album = gain_tag(tag(fmt, st, "replaygain_album_gain"));
	t->rg_track_peak = gain_tag(tag(fmt, st, "replaygain_track_peak"));
	t->rg_album_peak = gain_tag(tag(fmt, st, "replaygain_album_peak"));
	if (isnan(t->rg_track) && (s = tag(fmt, st, "R128_TRACK_GAIN")))
		t->rg_track = atoi(s) / 256.0f + 5.0f;	/* -23 LUFS to the 89 dB reference */
	if (isnan(t->rg_album) && (s = tag(fmt, st, "R128_ALBUM_GAIN")))
		t->rg_album = atoi(s) / 256.0f + 5.0f;

	t->codec = xstrdup(codec_label(par->codec_id, path));
	t->sample_rate = par->sample_rate;
	t->channels = par->ch_layout.nb_channels;
	if (codec_lossless(par->codec_id)) {
		t->bits = par->bits_per_raw_sample ? par->bits_per_raw_sample : par->bits_per_coded_sample;
		if (t->bits <= 0)
			t->bits = 16;
	}
	if (par->codec_id >= AV_CODEC_ID_DSD_LSBF && par->codec_id <= AV_CODEC_ID_DSD_MSBF_PLANAR)
		t->bits = 1;
	if (par->bit_rate > 0)
		t->kbps = (int)((par->bit_rate + 500) / 1000);
	else if (fmt->bit_rate > 0)
		t->kbps = (int)((fmt->bit_rate + 500) / 1000);
	if (fmt->duration != AV_NOPTS_VALUE)
		t->duration_ms = (int)(fmt->duration / (AV_TIME_BASE / 1000));
	else if (st->duration != AV_NOPTS_VALUE)
		t->duration_ms = (int)(st->duration * 1000 * st->time_base.num / st->time_base.den);

	if (t->duration_ms <= 0) {
		/* some encoders leave the length out of the header: walk the
		 * packets to the end */
		AVPacket *pkt = av_packet_alloc();
		int64_t first = AV_NOPTS_VALUE, last = 0;

		while (av_read_frame(fmt, pkt) >= 0) {
			if (pkt->stream_index == idx && pkt->pts != AV_NOPTS_VALUE) {
				if (first == AV_NOPTS_VALUE)
					first = pkt->pts;
				last = pkt->pts + pkt->duration;
			}
			av_packet_unref(pkt);
		}
		av_packet_free(&pkt);
		if (first != AV_NOPTS_VALUE && last > first)
			t->duration_ms = (int)av_rescale_q(last - first, st->time_base, (AVRational){ 1, 1000 });
		if (t->duration_ms > 0 && t->size == 0 && par->bit_rate <= 0) {
			int64_t bytes = avio_size(fmt->pb);

			if (bytes > 0)
				t->kbps = (int)(bytes * 8 / t->duration_ms);
		}
	}

	if (embedded_cue && (s = tag(fmt, st, "cuesheet")))
		*embedded_cue = xstrdup(s);
	avformat_close_input(&fmt);
	return t;
}
