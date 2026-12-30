/* Cover art: found and decoded on worker threads (the picture inside the
 * file first, then an image in its folder), kept as textures in a small
 * cache. */
#define _GNU_SOURCE
#include "app.h"

#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <strings.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>

enum { ART_LOADING, ART_READY, ART_NONE };

typedef struct Art {
	char *key;		/* size class + path of the track asked for */
	int state;
	SDL_Texture *tex;
	int64_t used;
	char cls;		/* 'T'humbnail, 'S'mall, 'L'arge, 'B'ig */
} Art;

typedef struct Req {
	char *key, *path;
	int size;
	bool big;		/* worth looking for the best picture there is */
	struct Req *next;
	/* result */
	uint8_t *rgba;
	int w, h;
	int nw, nh;		/* before scaling */
} Req;

#define MAX_SMALL 500
#define MAX_LARGE 6
#define MAX_BIG 4
#define MAX_THUMB 600

/* what the big cover is decoded at: the next one up from its size on screen */
static const int big_sizes[] = { 640, 960, 1280, 1600, 2048 };
#define NR_BIG ((int)(sizeof(big_sizes) / sizeof(big_sizes[0])))

static SDL_Renderer *ren;
static Art **arts;
static int narts;
static Map art_map;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static Req *todo, *done;
static bool quit;
static pthread_t threads[3];
uint32_t art_event_type;

/* decode one picture packet and scale it to fit @size */
static bool decode_picture(const AVCodecParameters *par, AVPacket *pkt, int size, Req *out)
{
	const AVCodec *codec = avcodec_find_decoder(par->codec_id);
	AVCodecContext *ctx;
	AVFrame *frame;
	struct SwsContext *sws;
	bool ok = false;

	if (!codec)
		return false;
	ctx = avcodec_alloc_context3(codec);
	avcodec_parameters_to_context(ctx, par);
	if (avcodec_open2(ctx, codec, NULL) < 0) {
		avcodec_free_context(&ctx);
		return false;
	}
	frame = av_frame_alloc();
	if (avcodec_send_packet(ctx, pkt) >= 0) {
		avcodec_send_packet(ctx, NULL);
		if (avcodec_receive_frame(ctx, frame) >= 0 && frame->width > 0 && frame->height > 0) {
			double k = (double)size / (frame->width > frame->height ? frame->width : frame->height);
			int w, h;

			if (k > 1)
				k = 1;
			w = (int)(frame->width * k + 0.5);
			h = (int)(frame->height * k + 0.5);
			if (w < 1)
				w = 1;
			if (h < 1)
				h = 1;
			sws = sws_getContext(frame->width, frame->height, frame->format, w, h,
					AV_PIX_FMT_RGBA, SWS_BICUBIC, NULL, NULL, NULL);
			if (sws) {
				uint8_t *dst[4] = { NULL };
				int stride[4] = { w * 4, 0, 0, 0 };

				out->rgba = xmalloc((size_t)w * h * 4);
				dst[0] = out->rgba;
				sws_scale(sws, (const uint8_t *const *)frame->data, frame->linesize, 0,
						frame->height, dst, stride);
				sws_freeContext(sws);
				out->w = w;
				out->h = h;
				out->nw = frame->width;
				out->nh = frame->height;
				ok = true;
			}
		}
	}
	av_frame_free(&frame);
	avcodec_free_context(&ctx);
	return ok;
}

static bool load_embedded(const char *path, int size, Req *out)
{
	AVFormatContext *fmt = NULL;
	bool ok = false;

	if (avformat_open_input(&fmt, path, NULL, NULL) < 0)
		return false;
	for (unsigned i = 0; i < fmt->nb_streams && !ok; i++) {
		AVStream *st = fmt->streams[i];

		if ((st->disposition & AV_DISPOSITION_ATTACHED_PIC) && st->attached_pic.size > 0)
			ok = decode_picture(st->codecpar, &st->attached_pic, size, out);
	}
	avformat_close_input(&fmt);
	return ok;
}

static bool load_image_file(const char *path, int size, Req *out)
{
	AVFormatContext *fmt = NULL;
	AVPacket *pkt;
	bool ok = false;

	if (avformat_open_input(&fmt, path, NULL, NULL) < 0)
		return false;
	if (fmt->nb_streams < 1 || avformat_find_stream_info(fmt, NULL) < 0) {
		avformat_close_input(&fmt);
		return false;
	}
	pkt = av_packet_alloc();
	if (av_read_frame(fmt, pkt) >= 0) {
		ok = decode_picture(fmt->streams[pkt->stream_index]->codecpar, pkt, size, out);
		av_packet_unref(pkt);
	}
	av_packet_free(&pkt);
	avformat_close_input(&fmt);
	return ok;
}

/* how likely a file name is the front cover; 0: not a picture */
static int cover_score(const char *name)
{
	const char *ext = path_ext(name);
	char *low;
	int score = 1;

	if (strcasecmp(ext, "jpg") && strcasecmp(ext, "jpeg") && strcasecmp(ext, "png") &&
	    strcasecmp(ext, "webp") && strcasecmp(ext, "bmp"))
		return 0;
	low = fold_text(name);
	if (!strncmp(low, "cover.", 6) || !strncmp(low, "folder.", 7) || !strncmp(low, "front.", 6))
		score = 10;
	else if (strstr(low, "cover") || strstr(low, "front") || strstr(low, "folder"))
		score = 6;
	else if (strstr(low, "album") || strstr(low, "jacket"))
		score = 4;
	if (strstr(low, "back") || strstr(low, "disc") || strstr(low, "cd.") || strstr(low, "inlay") ||
	    strstr(low, "booklet") || strstr(low, "tray") || strstr(low, "obi"))
		score = score > 2 ? score - 2 : 1;
	free(low);
	return score;
}

static char *find_cover_in(const char *dir, int *score)
{
	DIR *d = opendir(dir);
	struct dirent *de;
	char *best = NULL;
	int best_score = 0;

	if (!d)
		return NULL;
	while ((de = readdir(d))) {
		int s;

		if (de->d_name[0] == '.')
			continue;
		s = cover_score(de->d_name);
		if (s > best_score || (s && s == best_score && best && strcmp(de->d_name, best) < 0)) {
			free(best);
			best = xstrdup(de->d_name);
			best_score = s;
		}
	}
	closedir(d);
	if (best) {
		char *full = xasprintf("%s/%s", dir, best);

		*score = best_score;
		free(best);
		return full;
	}
	return NULL;
}

/* the image file that goes with a track; NULL: none */
static char *find_cover(const char *path, int *score)
{
	char *dir = path_dir(path);
	char *cover = find_cover_in(dir, score);

	if (!cover) {
		/* discs in their own folders with the scans one level up or
		 * in a folder of their own */
		static const char *subs[] = { "Scans", "scans", "Artwork", "artwork", "Covers", "covers", "..", NULL };

		for (int i = 0; subs[i] && !cover; i++) {
			char *sub = xasprintf("%s/%s", dir, subs[i]);

			if (strcmp(subs[i], "..") || strcasestr(path_base(dir), "cd") == path_base(dir) ||
			    strcasestr(path_base(dir), "disc") == path_base(dir))
				cover = find_cover_in(sub, score);
			free(sub);
		}
	}
	free(dir);
	return cover;
}

static int longer_side(const Req *r)
{
	return r->nw > r->nh ? r->nw : r->nh;
}

static void load(Req *r)
{
	bool have = load_embedded(r->path, r->size, r);
	int score = 0;
	char *cover;
	Req alt = { .size = r->size };

	if (have && (!r->big || longer_side(r) >= r->size))
		return;
	/* for the big view a small picture in the tags gives way to a larger
	 * one of the same shape beside the file, if it is clearly the front */
	cover = find_cover(r->path, &score);
	if (cover && (!have || score >= 6) && load_image_file(cover, r->size, &alt)) {
		if (!have || (longer_side(&alt) > longer_side(r) * 6 / 5 &&
			      fabs(log(((double)alt.nw / alt.nh) / ((double)r->nw / r->nh))) < 0.15)) {
			free(r->rgba);
			r->rgba = alt.rgba;
			r->w = alt.w;
			r->h = alt.h;
			r->nw = alt.nw;
			r->nh = alt.nh;
		} else {
			free(alt.rgba);
		}
	}
	free(cover);
}

static void *worker(void *arg)
{
	(void)arg;
	for (;;) {
		Req *r;
		SDL_Event e;

		pthread_mutex_lock(&mu);
		while (!todo && !quit)
			pthread_cond_wait(&cv, &mu);
		if (quit) {
			pthread_mutex_unlock(&mu);
			return NULL;
		}
		r = todo;
		todo = r->next;
		pthread_mutex_unlock(&mu);

		load(r);

		pthread_mutex_lock(&mu);
		r->next = done;
		done = r;
		pthread_mutex_unlock(&mu);
		SDL_zero(e);
		e.type = art_event_type;
		SDL_PushEvent(&e);
	}
}

void art_init(SDL_Renderer *r)
{
	ren = r;
	art_event_type = SDL_RegisterEvents(1);
	for (int i = 0; i < 3; i++)
		pthread_create(&threads[i], NULL, worker, NULL);
}

void art_shutdown(void)
{
	pthread_mutex_lock(&mu);
	quit = true;
	pthread_cond_broadcast(&cv);
	pthread_mutex_unlock(&mu);
	for (int i = 0; i < 3; i++)
		pthread_join(threads[i], NULL);
}

static void evict(char cls)
{
	int count = 0, oldest = -1;

	for (int i = 0; i < narts; i++) {
		if (arts[i]->cls != cls || arts[i]->state != ART_READY)
			continue;
		count++;
		if (oldest < 0 || arts[i]->used < arts[oldest]->used)
			oldest = i;
	}
	if (count > (cls == 'T' ? MAX_THUMB : cls == 'S' ? MAX_SMALL : cls == 'L' ? MAX_LARGE : MAX_BIG) && oldest >= 0) {
		Art *a = arts[oldest];

		SDL_DestroyTexture(a->tex);
		map_put(&art_map, a->key, NULL);
		free(a->key);
		free(a);
		arts[oldest] = arts[--narts];
	}
}

bool art_pump(void)
{
	Req *r;
	bool any = false;

	pthread_mutex_lock(&mu);
	r = done;
	done = NULL;
	pthread_mutex_unlock(&mu);
	while (r) {
		Req *next = r->next;
		Art *a = map_get(&art_map, r->key);

		if (a) {
			if (r->rgba) {
				a->tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, r->w, r->h);
				if (a->tex) {
					SDL_UpdateTexture(a->tex, NULL, r->rgba, r->w * 4);
					SDL_SetTextureScaleMode(a->tex, SDL_SCALEMODE_LINEAR);
					SDL_SetTextureBlendMode(a->tex, SDL_BLENDMODE_NONE);
				}
			}
			a->state = a->tex ? ART_READY : ART_NONE;
			if (a->tex)
				evict(a->cls);
		}
		free(r->rgba);
		free(r->key);
		free(r->path);
		free(r);
		r = next;
		any = true;
	}
	return any;
}

/* one picture per album: ask for its first track's */
static Track *cover_track(Track *t)
{
	return t->album_ref && t->album_ref->n ? t->album_ref->tracks[0] : t;
}

static char *art_key(const Track *t, char cls, int size)
{
	return cls == 'B' || cls == 'T' ? xasprintf("%c%d:%s", cls, size, t->path) : xasprintf("%c%s", cls, t->path);
}

/* the cache entry; the first call for it sends a worker off */
static Art *request(Track *t, char cls, int size)
{
	char *key = art_key(t, cls, size);
	Art *a = map_get(&art_map, key);
	Req *r;

	if (a) {
		free(key);
		a->used = ui.now;
		return a;
	}
	a = xcalloc(1, sizeof(*a));
	a->key = key;
	a->cls = cls;
	a->used = ui.now;
	arts = xrealloc(arts, (narts + 1) * sizeof(Art *));
	arts[narts++] = a;
	map_put(&art_map, key, a);

	r = xcalloc(1, sizeof(*r));
	r->key = xstrdup(key);
	r->path = xstrdup(t->path);
	r->size = size;
	r->big = cls == 'B';
	pthread_mutex_lock(&mu);
	/* newest first: what is on screen now matters most */
	r->next = todo;
	todo = r;
	/* scrolled past long ago: forget the oldest requests */
	{
		Req *p = todo, *cut;
		int n = 1;

		while (p->next && n < 80) {
			p = p->next;
			n++;
		}
		cut = p->next;
		p->next = NULL;
		while (cut) {
			Req *next = cut->next;
			Art *old = map_get(&art_map, cut->key);

			if (old) {
				map_put(&art_map, cut->key, NULL);
				for (int i = 0; i < narts; i++) {
					if (arts[i] == old) {
						arts[i] = arts[--narts];
						break;
					}
				}
				free(old->key);
				free(old);
			}
			free(cut->key);
			free(cut->path);
			free(cut);
			cut = next;
		}
	}
	pthread_cond_signal(&cv);
	pthread_mutex_unlock(&mu);
	return a;
}

SDL_Texture *art_get(Track *t, bool large)
{
	Art *a;

	if (!t || t->missing)
		return NULL;
	a = request(cover_track(t), large ? 'L' : 'S', (int)((large ? 520 : 200) * (ui.scale > 1 ? ui.scale : 1)));
	return a->state == ART_READY ? a->tex : NULL;
}

/* A very small one, decoded at the size it is shown at: the graphics card
 * would skip most of the picture when shrinking a larger one that far. */
SDL_Texture *art_thumb(Track *t, float size)
{
	Art *a;

	if (!t || t->missing)
		return NULL;
	a = request(cover_track(t), 'T', (int)(size * ui.scale + 0.5f));
	return a->state == ART_READY ? a->tex : NULL;
}

/* The cover at about @px pixels.  Until it is read, a copy of another size
 * stands in for it.  *none: there is no picture of this album. */
SDL_Texture *art_big(Track *t, int px, bool *none)
{
	int want = 0;
	Art *a;

	*none = !t || t->missing;
	if (*none)
		return NULL;
	t = cover_track(t);
	while (want < NR_BIG - 1 && big_sizes[want] < px)
		want++;
	a = request(t, 'B', big_sizes[want]);
	if (a->state == ART_READY)
		return a->tex;
	*none = a->state == ART_NONE;
	for (int i = NR_BIG + 1; i >= 0 && !*none; i--) {
		char *key = i > 1 ? art_key(t, 'B', big_sizes[i - 2]) : art_key(t, i ? 'L' : 'S', 0);
		Art *other = map_get(&art_map, key);

		free(key);
		if (other && other->state == ART_READY) {
			other->used = ui.now;
			return other->tex;
		}
	}
	return NULL;
}
