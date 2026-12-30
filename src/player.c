/*
 * Playback.
 *
 * Two threads.  The decode thread reads the file and queues blocks of
 * samples, about a second and a half ahead; when a track ends it opens the
 * next one straight away, so the blocks of two tracks sit back to back in
 * the queue and play without a gap.  The output thread takes blocks off
 * the queue, runs the DSP chain as late as possible (so that the volume
 * and the equalizer answer quickly) and writes to the device, reopening
 * it when the sample rate of the music changes.
 */
#include "audio.h"

#include <math.h>
#include <pthread.h>
#include <time.h>

#include <SDL3/SDL.h>

enum { CH_FIRST = 1, CH_LAST = 2, CH_END = 4, CH_AUTO = 8 };

typedef struct {
	Track *t;
	char *path;
	int cue_start, cue_end;
	float rg_track, rg_album, rg_track_peak, rg_album_peak;
	char codec[24];
} PlayItem;

typedef struct Chunk {
	struct Chunk *next;
	unsigned serial;
	Track *track;
	PcmFormat fmt;
	int frames;
	int64_t pos;
	int flags;
	float rg_track, rg_album, rg_track_peak, rg_album_peak;
	char codec[24];
	double data[];
} Chunk;

#define QUEUE_MS 1500

static struct {
	pthread_mutex_t mu;
	pthread_cond_t dec_cv, out_cv;
	pthread_t dec_thread, out_thread;
	bool quit;
	unsigned serial;

	bool cmd_play, cmd_seek, cmd_stop;
	PlayItem play_item;
	int play_start_ms, seek_ms;
	bool have_next;
	bool next_unknown;	/* the app has not said yet what comes next */
	PlayItem next_item;

	Chunk *head, *tail;
	int queued_ms;

	int state;
	bool paused, stop_out, reopen;
	Track *track;
	volatile int pos_ms;

	DspSettings ds;
	unsigned ds_gen;
	double volume;
	int rg_mode, rg_limit;
	double rg_preamp;
	int out_rate, out_bits;
	char backend[16], device[128];
	char override[512];

	SignalPath path;
} P = {
	.mu = PTHREAD_MUTEX_INITIALIZER,
	.dec_cv = PTHREAD_COND_INITIALIZER,
	.out_cv = PTHREAD_COND_INITIALIZER,
};

uint32_t player_event_type;

static void post(int code, void *d1, void *d2)
{
	SDL_Event e;

	SDL_zero(e);
	e.type = player_event_type;
	e.user.code = code;
	e.user.data1 = d1;
	e.user.data2 = d2;
	SDL_PushEvent(&e);
}

static void post_error(const char *fmt, const char *a, const char *b)
{
	post(PEV_ERROR, xasprintf(fmt, a, b), NULL);
}

static void item_from_track(PlayItem *it, Track *t)
{
	it->t = t;
	it->path = xstrdup(t->path);
	it->cue_start = t->is_cue ? t->cue_start : 0;
	it->cue_end = t->is_cue ? t->cue_end : 0;
	it->rg_track = t->rg_track;
	it->rg_album = t->rg_album;
	it->rg_track_peak = t->rg_track_peak;
	it->rg_album_peak = t->rg_album_peak;
	snprintf(it->codec, sizeof(it->codec), "%s", t->codec ? t->codec : "");
}

static void item_clear(PlayItem *it)
{
	free(it->path);
	memset(it, 0, sizeof(*it));
}

/* with the lock held */
static void queue_clear(void)
{
	while (P.head) {
		Chunk *c = P.head;

		P.head = c->next;
		free(c);
	}
	P.tail = NULL;
	P.queued_ms = 0;
}

static void queue_push(Chunk *c)
{
	c->next = NULL;
	if (P.tail)
		P.tail->next = c;
	else
		P.head = c;
	P.tail = c;
	if (c->frames)
		P.queued_ms += (int)((int64_t)c->frames * 1000 / c->fmt.rate);
	pthread_cond_signal(&P.out_cv);
}

static Chunk *marker(const PlayItem *it, unsigned serial, int flags)
{
	Chunk *c = xcalloc(1, sizeof(*c));

	c->serial = serial;
	c->track = it ? it->t : NULL;
	c->flags = flags;
	return c;
}

/* ---------- decode thread ---------- */

static void *decode_main(void *arg)
{
	Decoder *dec = NULL;
	PlayItem cur = { 0 };
	unsigned serial = 0;
	bool first = false, automatic = false;
	char err[256];

	(void)arg;
	pthread_mutex_lock(&P.mu);
	while (!P.quit) {
		const double *data;
		int n;

		if (P.cmd_stop) {
			P.cmd_stop = false;
			dec_close(dec);
			dec = NULL;
			item_clear(&cur);
			continue;
		}
		if (P.cmd_play) {
			int start = P.play_start_ms;

			item_clear(&cur);
			cur = P.play_item;
			memset(&P.play_item, 0, sizeof(P.play_item));
			P.cmd_play = false;
			P.cmd_seek = false;
			serial = P.serial;
			pthread_mutex_unlock(&P.mu);
			dec_close(dec);
			dec = dec_open(cur.path, cur.cue_start, cur.cue_end, err, sizeof(err));
			if (!dec)
				post_error("%s\n%s", cur.path, err);
			else if (start > 0)
				dec_seek(dec, start);
			first = true;
			automatic = false;
			pthread_mutex_lock(&P.mu);
			if (!dec && serial == P.serial)
				queue_push(marker(&cur, serial, CH_END));
			continue;
		}
		if (P.cmd_seek) {
			int ms = P.seek_ms;

			P.cmd_seek = false;
			serial = P.serial;
			if (dec) {
				pthread_mutex_unlock(&P.mu);
				dec_seek(dec, ms);
				pthread_mutex_lock(&P.mu);
			} else if (cur.path) {
				/* the file was already read to its end: open it again */
				item_clear(&P.play_item);
				P.play_item = cur;
				memset(&cur, 0, sizeof(cur));
				P.play_start_ms = ms;
				P.cmd_play = true;
			}
			continue;
		}
		if (!dec || P.queued_ms >= QUEUE_MS) {
			pthread_cond_wait(&P.dec_cv, &P.mu);
			continue;
		}
		pthread_mutex_unlock(&P.mu);

		n = dec_read(dec, &data);
		if (n > 0) {
			const PcmFormat *pf = dec_format(dec);
			Chunk *c = xmalloc(sizeof(*c) + (size_t)n * pf->channels * sizeof(double));

			memset(c, 0, sizeof(*c));
			memcpy(c->data, data, (size_t)n * pf->channels * sizeof(double));
			c->serial = serial;
			c->track = cur.t;
			c->fmt = *pf;
			c->frames = n;
			c->pos = dec_position(dec) - n;
			c->flags = (first ? CH_FIRST : 0) | (automatic ? CH_AUTO : 0);
			c->rg_track = cur.rg_track;
			c->rg_album = cur.rg_album;
			c->rg_track_peak = cur.rg_track_peak;
			c->rg_album_peak = cur.rg_album_peak;
			memcpy(c->codec, cur.codec, sizeof(c->codec));
			first = false;
			pthread_mutex_lock(&P.mu);
			if (serial == P.serial && !P.cmd_play && !P.cmd_seek && !P.cmd_stop)
				queue_push(c);
			else
				free(c);
			continue;
		}

		/* the end of this track: on to the next without a pause */
		dec_close(dec);
		dec = NULL;
		pthread_mutex_lock(&P.mu);
		if (serial != P.serial || P.cmd_play || P.cmd_stop)
			continue;
		if (P.cmd_seek) {
			/* a seek arrived just as the file ran out: start it again */
			P.cmd_seek = false;
			P.cmd_play = true;
			P.play_start_ms = P.seek_ms;
			P.play_item = cur;
			memset(&cur, 0, sizeof(cur));
			continue;
		}
		queue_push(marker(&cur, serial, CH_LAST));
		/* a very short track can end before the app has named its
		 * successor: give it time to answer */
		if (P.next_unknown) {
			struct timespec ts;

			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_sec += 5;
			while (P.next_unknown && !P.quit && serial == P.serial) {
				if (pthread_cond_timedwait(&P.dec_cv, &P.mu, &ts) != 0)
					break;
			}
			if (P.quit || serial != P.serial)
				continue;
		}
		while (P.have_next) {
			Track *taken;

			item_clear(&cur);
			cur = P.next_item;
			memset(&P.next_item, 0, sizeof(P.next_item));
			P.have_next = false;
			P.next_unknown = true;
			taken = cur.t;
			pthread_mutex_unlock(&P.mu);
			dec = dec_open(cur.path, cur.cue_start, cur.cue_end, err, sizeof(err));
			if (!dec)
				post_error("%s\n%s", cur.path, err);
			first = true;
			automatic = true;
			pthread_mutex_lock(&P.mu);
			if (dec) {
				/* the app may now name the track after this one */
				post(PEV_NEXT_TAKEN, taken, NULL);
				break;
			}
			if (serial != P.serial)
				break;
			/* unplayable: the app answers the error by naming
			 * another; give it a moment */
			break;
		}
		if (!dec && serial == P.serial && !P.cmd_play)
			queue_push(marker(&cur, serial, CH_END));
	}
	pthread_mutex_unlock(&P.mu);
	dec_close(dec);
	item_clear(&cur);
	return NULL;
}

/* ---------- output thread ---------- */

static double chunk_gain_db(const Chunk *c, int mode, double preamp, int limit)
{
	double g, peak;

	if (mode == RG_OFF)
		return 0;
	if (mode == RG_ALBUM && !isnan(c->rg_album)) {
		g = c->rg_album;
		peak = c->rg_album_peak;
	} else if (!isnan(c->rg_track)) {
		g = c->rg_track;
		peak = c->rg_track_peak;
	} else if (!isnan(c->rg_album)) {
		g = c->rg_album;
		peak = c->rg_album_peak;
	} else {
		return 0;
	}
	g += preamp;
	if (limit && !isnan(peak) && peak > 0) {
		double max_db = -20.0 * log10(peak);

		if (g > max_db)
			g = max_db;
	} else if (limit && g > 0 && isnan(peak)) {
		g = 0;
	}
	return g;
}

static const OutputDriver *pick_driver(const char *backend, const char **device, const char *override)
{
	if (override[0]) {
		*device = !strncmp(override, "file:", 5) ? override + 5 : "null";
		return &out_file;
	}
	if (!strcmp(backend, "alsa"))
		return &out_alsa;
	if (!strcmp(backend, "pipewire"))
		return &out_pipewire;
	return NULL;	/* auto */
}

static void *output_main(void *arg)
{
	const OutputDriver *drv = NULL;
	Output *out = NULL;
	OutFormat of = { 0 };
	Dsp *dsp = dsp_new();
	PcmFormat src = { 0 };
	unsigned out_serial = 0, ds_gen = 0;
	bool dev_paused = false, fresh = true;
	int open_rate_setting = -1, open_bits_setting = -1;
	void *bytes = NULL;
	double *mapped = NULL;
	size_t bytes_cap = 0, mapped_cap = 0;
	char err[256];

	(void)arg;
	pthread_mutex_lock(&P.mu);
	while (!P.quit) {
		Chunk *c;
		DspSettings ds;
		double volume, preamp, gain_db, gain;
		int rg_mode, rg_limit, want_rate, want_bits, done;
		bool aborted = false;

		if ((P.stop_out || P.reopen) && out) {
			pthread_mutex_unlock(&P.mu);
			drv->drop(out);
			drv->close(out);
			out = NULL;
			dev_paused = false;
			pthread_mutex_lock(&P.mu);
		}
		P.reopen = false;
		if (P.stop_out) {
			P.stop_out = false;
			P.path.active = false;
			continue;
		}
		if (P.paused) {
			if (out && !dev_paused) {
				pthread_mutex_unlock(&P.mu);
				drv->pause(out, 1);
				dev_paused = true;
				pthread_mutex_lock(&P.mu);
				continue;
			}
			pthread_cond_wait(&P.out_cv, &P.mu);
			continue;
		}
		c = P.head;
		if (!c) {
			pthread_cond_wait(&P.out_cv, &P.mu);
			continue;
		}
		P.head = c->next;
		if (!P.head)
			P.tail = NULL;
		if (c->frames)
			P.queued_ms -= (int)((int64_t)c->frames * 1000 / c->fmt.rate);
		pthread_cond_signal(&P.dec_cv);
		if (c->serial != P.serial) {
			free(c);
			continue;
		}
		ds = P.ds;
		volume = P.volume;
		rg_mode = P.rg_mode;
		rg_limit = P.rg_limit;
		preamp = P.rg_preamp;
		want_rate = P.out_rate;
		want_bits = P.out_bits;
		if (ds_gen != P.ds_gen) {
			ds_gen = P.ds_gen;
			dsp_set(dsp, &ds);
		}
		pthread_mutex_unlock(&P.mu);

		if (dev_paused && out) {
			drv->pause(out, 0);
			dev_paused = false;
		}
		if (c->serial != out_serial) {
			/* a seek or another track: what is buffered is stale */
			if (out)
				drv->drop(out);
			dsp_reset(dsp);
			out_serial = c->serial;
			out_interrupt = 0;
			fresh = true;
		}

		if (c->flags & CH_END) {
			if (out) {
				size_t n;
				const double *tail = dsp_drain(dsp, &n);

				if (tail && n) {
					if (n * of.channels * 4 > bytes_cap) {
						bytes_cap = n * of.channels * 4;
						bytes = xrealloc(bytes, bytes_cap);
					}
					if (of.channels == src.channels) {
						dsp_quantize(dsp, tail, n, of.channels, of.fmt, 1, bytes);
						drv->write(out, bytes, (int)n);
					}
				}
				drv->drain(out);
				drv->close(out);
				out = NULL;
			}
			free(c);
			pthread_mutex_lock(&P.mu);
			if (out_serial == P.serial && !P.cmd_play) {
				P.state = PLAYER_STOPPED;
				P.track = NULL;
				P.pos_ms = 0;
				P.path.active = false;
				post(PEV_STOPPED, NULL, NULL);
			}
			continue;
		}
		if (!c->frames) {
			if (c->flags & CH_LAST)
				post(PEV_TRACK_FINISHED, c->track, NULL);
			free(c);
			pthread_mutex_lock(&P.mu);
			continue;
		}

		/* the device has to change when the music's format does */
		if (!out || c->fmt.rate != src.rate || c->fmt.channels != src.channels ||
		    want_rate != open_rate_setting || want_bits != open_bits_setting) {
			char backend[16], device[128], override[512];
			const char *dev;
			int rate = want_rate ? want_rate : c->fmt.rate;
			bool same_device = out && of.rate == rate && of.channels == c->fmt.channels &&
				want_rate == open_rate_setting && want_bits == open_bits_setting;

			if (out && !same_device) {
				if (!fresh)
					drv->drain(out);
				drv->close(out);
				out = NULL;
			}
			if (!out) {
				pthread_mutex_lock(&P.mu);
				memcpy(backend, P.backend, sizeof(backend));
				memcpy(device, P.device, sizeof(device));
				memcpy(override, P.override, sizeof(override));
				pthread_mutex_unlock(&P.mu);
				dev = device;
				drv = pick_driver(backend, &dev, override);
				err[0] = 0;
				if (drv) {
					out = drv->open(dev, rate, c->fmt.channels, want_bits, &of, err, sizeof(err));
				} else {
					/* auto: PipeWire when it is there, else ALSA */
					drv = &out_pipewire;
					out = drv->open("", rate, c->fmt.channels, want_bits, &of, err, sizeof(err));
					if (!out) {
						drv = &out_alsa;
						out = drv->open("", rate, c->fmt.channels, want_bits, &of, err, sizeof(err));
					}
				}
				if (!out) {
					post_error("%s%s", err, "");
					free(c);
					pthread_mutex_lock(&P.mu);
					P.serial++;
					out_interrupt = 1;
					queue_clear();
					P.cmd_stop = true;
					P.cmd_play = false;
					P.state = PLAYER_STOPPED;
					P.track = NULL;
					P.path.active = false;
					pthread_cond_signal(&P.dec_cv);
					post(PEV_STOPPED, NULL, (void *)1);
					continue;
				}
				open_rate_setting = want_rate;
				open_bits_setting = want_bits;
			}
			src = c->fmt;
			if (dsp_configure(dsp, src.rate, of.rate, src.channels, &ds) < 0) {
				post_error("%s%s", "Cannot convert the sample rate of this track", "");
			}
		}
		fresh = false;
		/* the rate can be the same and the word length not: a FLAC after
		 * an MP3 */
		src.bits = c->fmt.bits;

		gain_db = chunk_gain_db(c, rg_mode, preamp, rg_limit);
		gain = volume * pow(10.0, gain_db / 20.0);

		if (c->flags & CH_FIRST) {
			pthread_mutex_lock(&P.mu);
			P.track = c->track;
			pthread_mutex_unlock(&P.mu);
			post(PEV_TRACK_STARTED, c->track, (c->flags & CH_AUTO) ? (void *)1 : NULL);
		}

		for (done = 0; done < c->frames && !aborted;) {
			int slice = c->frames - done;
			int max = c->fmt.rate / 20;
			size_t n;
			int stages, altered, dithered;
			const double *p;
			bool exact;

			if (slice > max)
				slice = max;
			/* a pause or a flush in the middle of a block */
			pthread_mutex_lock(&P.mu);
			while (P.paused && P.serial == out_serial && !P.quit && !P.stop_out) {
				if (!dev_paused) {
					pthread_mutex_unlock(&P.mu);
					drv->pause(out, 1);
					dev_paused = true;
					pthread_mutex_lock(&P.mu);
					continue;
				}
				pthread_cond_wait(&P.out_cv, &P.mu);
			}
			if (P.serial != out_serial || P.quit || P.stop_out)
				aborted = true;
			volume = P.volume;
			if (ds_gen != P.ds_gen) {
				ds_gen = P.ds_gen;
				ds = P.ds;
				dsp_set(dsp, &ds);
				rg_mode = P.rg_mode;
				rg_limit = P.rg_limit;
				preamp = P.rg_preamp;
				gain_db = chunk_gain_db(c, rg_mode, preamp, rg_limit);
			}
			pthread_mutex_unlock(&P.mu);
			if (aborted)
				break;
			if (dev_paused) {
				drv->pause(out, 0);
				dev_paused = false;
			}
			gain = volume * pow(10.0, gain_db / 20.0);

			p = dsp_process(dsp, c->data + (size_t)done * src.channels, slice, gain, &n, &stages);
			done += slice;
			if (!n)
				continue;
			if (of.channels != src.channels) {
				/* mono to both speakers; otherwise the channels
				 * the device has */
				if (n * of.channels > mapped_cap) {
					mapped_cap = n * of.channels;
					mapped = xrealloc(mapped, mapped_cap * sizeof(double));
				}
				for (size_t i = 0; i < n; i++) {
					for (int ch = 0; ch < of.channels; ch++) {
						mapped[i * of.channels + ch] = src.channels == 1 ? p[i] :
							ch < src.channels ? p[i * src.channels + ch] : 0;
					}
				}
				p = mapped;
			}
			if (n * of.channels * 4 > bytes_cap) {
				bytes_cap = n * of.channels * 4;
				bytes = xrealloc(bytes, bytes_cap);
			}
			/* are these still the source's own integers? */
			exact = !stages && src.bits && src.bits <= of.valid_bits;
			altered = !exact;
			dithered = dsp_quantize(dsp, p, n, of.channels, of.fmt, altered, bytes);
			if (drv->write(out, bytes, (int)n) < 0) {
				post_error("%s%s", "The sound device stopped taking audio", "");
				aborted = true;
				pthread_mutex_lock(&P.mu);
				P.stop_out = true;
				P.serial++;
				queue_clear();
				P.cmd_stop = true;
				P.state = PLAYER_STOPPED;
				P.track = NULL;
				pthread_cond_signal(&P.dec_cv);
				pthread_mutex_unlock(&P.mu);
				post(PEV_STOPPED, NULL, (void *)1);
				break;
			}

			pthread_mutex_lock(&P.mu);
			if (P.serial == out_serial) {
				int ms = (int)((c->pos + done) * 1000 / src.rate) - drv->delay_ms(out);

				P.pos_ms = ms < 0 ? 0 : ms;
				P.path.active = true;
				snprintf(P.path.codec, sizeof(P.path.codec), "%s", c->codec);
				P.path.src = src;
				P.path.out = of;
				snprintf(P.path.backend, sizeof(P.path.backend), "%s", drv->name);
				P.path.stages = stages | (dithered ? DSP_DITHER : 0);
				P.path.gain_db = gain_db;
				P.path.volume = volume;
				P.path.device_rate = drv->device_rate ? drv->device_rate(out) : 0;
				if (P.path.device_rate == of.rate)
					P.path.device_rate = 0;
				P.path.bit_perfect = exact && of.channels >= src.channels;
				P.path.clips += dsp_take_clips(dsp);
			}
			pthread_mutex_unlock(&P.mu);
		}
		free(c);
		pthread_mutex_lock(&P.mu);
	}
	pthread_mutex_unlock(&P.mu);
	if (out)
		drv->close(out);
	dsp_free(dsp);
	free(bytes);
	free(mapped);
	return NULL;
}

/* ---------- control, from the main thread ---------- */

static void copy_settings(void)
{
	P.ds.resample_quality = cfg.resample_quality;
	P.ds.resample_phase = cfg.resample_phase;
	P.ds.resample_steep = cfg.resample_steep;
	P.ds.dither = cfg.dither;
	P.ds.clipping = cfg.clipping;
	P.ds.crossfeed = cfg.crossfeed;
	P.ds.eq_enabled = cfg.eq_enabled;
	P.ds.eq_preamp = cfg.eq_preamp;
	memcpy(P.ds.eq_gain, cfg.eq_gain, sizeof(P.ds.eq_gain));
	P.ds_gen++;
	/* a cubic taper is close to how loudness is heard */
	P.volume = cfg.volume >= 1.0 ? 1.0 : cfg.volume * cfg.volume * cfg.volume;
	P.rg_mode = cfg.rg_mode;
	P.rg_limit = cfg.rg_limit;
	P.rg_preamp = cfg.rg_preamp;
	P.out_rate = cfg.out_rate;
	P.out_bits = cfg.out_bits;
	snprintf(P.backend, sizeof(P.backend), "%s", cfg.backend);
	snprintf(P.device, sizeof(P.device), "%s", cfg.device);
}

void player_init(void)
{
	player_event_type = SDL_RegisterEvents(1);
	copy_settings();
	pthread_create(&P.dec_thread, NULL, decode_main, NULL);
	pthread_create(&P.out_thread, NULL, output_main, NULL);
}

void player_shutdown(void)
{
	pthread_mutex_lock(&P.mu);
	P.quit = true;
	P.serial++;
	out_interrupt = 1;
	queue_clear();
	pthread_cond_broadcast(&P.dec_cv);
	pthread_cond_broadcast(&P.out_cv);
	pthread_mutex_unlock(&P.mu);
	pthread_join(P.dec_thread, NULL);
	pthread_join(P.out_thread, NULL);
}

void player_settings_changed(void)
{
	pthread_mutex_lock(&P.mu);
	copy_settings();
	pthread_mutex_unlock(&P.mu);
}

void player_reopen_output(void)
{
	pthread_mutex_lock(&P.mu);
	copy_settings();
	P.reopen = true;
	pthread_cond_broadcast(&P.out_cv);
	pthread_mutex_unlock(&P.mu);
}

void player_set_output_override(const char *spec)
{
	snprintf(P.override, sizeof(P.override), "%s", spec);
}

static void load(Track *t, int start_ms, bool paused)
{
	pthread_mutex_lock(&P.mu);
	P.serial++;
	out_interrupt = 1;
	queue_clear();
	item_clear(&P.play_item);
	item_from_track(&P.play_item, t);
	P.play_start_ms = start_ms;
	P.cmd_play = true;
	P.cmd_stop = false;
	P.cmd_seek = false;
	P.stop_out = false;
	if (P.have_next) {
		item_clear(&P.next_item);
		P.have_next = false;
	}
	P.next_unknown = true;
	P.paused = paused;
	P.state = paused ? PLAYER_PAUSED : PLAYER_PLAYING;
	P.track = t;
	P.pos_ms = start_ms;
	pthread_cond_broadcast(&P.dec_cv);
	pthread_cond_broadcast(&P.out_cv);
	pthread_mutex_unlock(&P.mu);
}

void player_play(Track *t, int start_ms)
{
	load(t, start_ms, false);
}

void player_load(Track *t, int start_ms)
{
	load(t, start_ms, true);
}

void player_set_next(Track *t)
{
	pthread_mutex_lock(&P.mu);
	if (P.have_next)
		item_clear(&P.next_item);
	P.have_next = t != NULL;
	P.next_unknown = false;
	pthread_cond_signal(&P.dec_cv);
	if (t)
		item_from_track(&P.next_item, t);
	pthread_mutex_unlock(&P.mu);
}

void player_pause(bool on)
{
	pthread_mutex_lock(&P.mu);
	if (P.state != PLAYER_STOPPED) {
		P.paused = on;
		P.state = on ? PLAYER_PAUSED : PLAYER_PLAYING;
		pthread_cond_broadcast(&P.out_cv);
	}
	pthread_mutex_unlock(&P.mu);
}

void player_stop(void)
{
	pthread_mutex_lock(&P.mu);
	P.serial++;
	out_interrupt = 1;
	queue_clear();
	P.cmd_stop = true;
	P.cmd_play = false;
	P.cmd_seek = false;
	P.stop_out = true;
	P.paused = false;
	P.state = PLAYER_STOPPED;
	P.track = NULL;
	P.pos_ms = 0;
	if (P.have_next) {
		item_clear(&P.next_item);
		P.have_next = false;
	}
	pthread_cond_broadcast(&P.dec_cv);
	pthread_cond_broadcast(&P.out_cv);
	pthread_mutex_unlock(&P.mu);
}

void player_seek(int ms)
{
	pthread_mutex_lock(&P.mu);
	if (P.state != PLAYER_STOPPED) {
		if (ms < 0)
			ms = 0;
		P.serial++;
		out_interrupt = 1;
		queue_clear();
		if (P.cmd_play) {
			P.play_start_ms = ms;
		} else {
			P.cmd_seek = true;
			P.seek_ms = ms;
		}
		P.pos_ms = ms;
		pthread_cond_broadcast(&P.dec_cv);
		pthread_cond_broadcast(&P.out_cv);
	}
	pthread_mutex_unlock(&P.mu);
}

int player_state(void)
{
	return P.state;
}

Track *player_track(void)
{
	return P.track;
}

int player_position_ms(void)
{
	return P.pos_ms;
}

void player_get_path(SignalPath *p)
{
	pthread_mutex_lock(&P.mu);
	*p = P.path;
	pthread_mutex_unlock(&P.mu);
}
