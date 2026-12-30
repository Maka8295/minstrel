/* PipeWire output.  The stream is opened at the track's own rate in 32-bit
 * float, which carries 24-bit samples exactly.  Whether the device then
 * runs at that rate is PipeWire's decision; "pw_switch_rate" asks it to. */
#include "audio.h"

#include <pthread.h>
#include <time.h>

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

struct Output {
	struct pw_thread_loop *loop;
	struct pw_stream *stream;
	struct spa_hook listener;
	int rate, channels, stride;

	pthread_mutex_t mu;
	pthread_cond_t cv;
	float *ring;
	size_t cap, head, fill;		/* in samples */
	bool error, draining, drained, closing;
	int graph_rate;
};

static void on_process(void *data)
{
	Output *o = data;
	struct pw_buffer *b = pw_stream_dequeue_buffer(o->stream);
	struct spa_buffer *buf;
	float *dst;
	size_t want, n, first;

	if (!b)
		return;
	buf = b->buffer;
	dst = buf->datas[0].data;
	if (!dst) {
		pw_stream_queue_buffer(o->stream, b);
		return;
	}
	want = buf->datas[0].maxsize / sizeof(float);
	if (b->requested && b->requested * o->channels < want)
		want = b->requested * o->channels;
	want -= want % o->channels;

	pthread_mutex_lock(&o->mu);
	n = o->fill < want ? o->fill : want;
	n -= n % o->channels;
	first = o->cap - o->head < n ? o->cap - o->head : n;
	memcpy(dst, o->ring + o->head, first * sizeof(float));
	memcpy(dst + first, o->ring, (n - first) * sizeof(float));
	o->head = (o->head + n) % o->cap;
	o->fill -= n;
	pthread_cond_broadcast(&o->cv);
	pthread_mutex_unlock(&o->mu);

	/* nothing queued: a little silence keeps the graph running */
	if (n == 0) {
		n = want < (size_t)o->channels * 256 ? want : (size_t)o->channels * 256;
		memset(dst, 0, n * sizeof(float));
	}
	buf->datas[0].chunk->offset = 0;
	buf->datas[0].chunk->stride = o->stride;
	buf->datas[0].chunk->size = (uint32_t)(n * sizeof(float));
	pw_stream_queue_buffer(o->stream, b);
}

static void on_state(void *data, enum pw_stream_state old, enum pw_stream_state state, const char *error)
{
	Output *o = data;

	(void)old;
	(void)error;
	if (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED) {
		pthread_mutex_lock(&o->mu);
		if (!o->closing)
			o->error = true;
		pthread_cond_broadcast(&o->cv);
		pthread_mutex_unlock(&o->mu);
	}
	pw_thread_loop_signal(o->loop, false);
}

static void on_drained(void *data)
{
	Output *o = data;

	pthread_mutex_lock(&o->mu);
	o->drained = true;
	pthread_cond_broadcast(&o->cv);
	pthread_mutex_unlock(&o->mu);
}

static const struct pw_stream_events stream_events = {
	PW_VERSION_STREAM_EVENTS,
	.process = on_process,
	.state_changed = on_state,
	.drained = on_drained,
};

static void pw_close_(Output *o)
{
	if (o->loop) {
		pthread_mutex_lock(&o->mu);
		o->closing = true;
		pthread_mutex_unlock(&o->mu);
		pw_thread_loop_lock(o->loop);
		if (o->stream)
			pw_stream_destroy(o->stream);
		pw_thread_loop_unlock(o->loop);
		pw_thread_loop_stop(o->loop);
		pw_thread_loop_destroy(o->loop);
	}
	pthread_mutex_destroy(&o->mu);
	pthread_cond_destroy(&o->cv);
	free(o->ring);
	free(o);
}

static Output *popen_(const char *device, int rate, int channels, int bits,
		OutFormat *got, char *err, size_t errlen)
{
	static bool inited;
	Output *o = xcalloc(1, sizeof(*o));
	struct pw_properties *props;
	struct spa_audio_info_raw info;
	const struct spa_pod *params[1];
	uint8_t pod[1024];
	struct spa_pod_builder b = SPA_POD_BUILDER_INIT(pod, sizeof(pod));
	enum pw_stream_state state;
	const char *error = NULL;
	int r;

	(void)bits;
	if (!inited) {
		pw_init(NULL, NULL);
		inited = true;
	}
	pthread_mutex_init(&o->mu, NULL);
	pthread_cond_init(&o->cv, NULL);
	o->rate = rate;
	o->channels = channels;
	o->stride = (int)sizeof(float) * channels;
	/* about a fifth of a second between us and the server */
	o->cap = (size_t)rate * channels * (cfg.buffer_ms < 50 ? 50 : cfg.buffer_ms) / 1000;
	o->cap -= o->cap % channels;
	o->ring = xcalloc(o->cap, sizeof(float));

	o->loop = pw_thread_loop_new("minstrel-audio", NULL);
	if (!o->loop) {
		snprintf(err, errlen, "Cannot start PipeWire");
		goto fail;
	}
	props = pw_properties_new(
			PW_KEY_MEDIA_TYPE, "Audio",
			PW_KEY_MEDIA_CATEGORY, "Playback",
			PW_KEY_MEDIA_ROLE, "Music",
			PW_KEY_APP_NAME, APP_NAME,
			PW_KEY_APP_ID, "minstrel",
			PW_KEY_APP_ICON_NAME, "minstrel",
			PW_KEY_NODE_NAME, "minstrel",
			PW_KEY_NODE_DESCRIPTION, APP_NAME,
			NULL);
	pw_properties_setf(props, PW_KEY_NODE_RATE, "1/%d", rate);
	if (cfg.pw_switch_rate)
		pw_properties_set(props, PW_KEY_NODE_FORCE_RATE, "0");
	if (device && device[0])
		pw_properties_set(props, PW_KEY_TARGET_OBJECT, device);

	pw_thread_loop_lock(o->loop);
	o->stream = pw_stream_new_simple(pw_thread_loop_get_loop(o->loop), APP_NAME, props, &stream_events, o);
	if (!o->stream) {
		pw_thread_loop_unlock(o->loop);
		snprintf(err, errlen, "Cannot reach PipeWire");
		goto fail;
	}
	memset(&info, 0, sizeof(info));
	info.format = SPA_AUDIO_FORMAT_F32;
	info.rate = rate;
	info.channels = channels;
	if (channels == 1) {
		info.position[0] = SPA_AUDIO_CHANNEL_MONO;
	} else if (channels == 2) {
		info.position[0] = SPA_AUDIO_CHANNEL_FL;
		info.position[1] = SPA_AUDIO_CHANNEL_FR;
	} else if (channels == 6) {
		static const uint32_t pos51[6] = {
			SPA_AUDIO_CHANNEL_FL, SPA_AUDIO_CHANNEL_FR, SPA_AUDIO_CHANNEL_FC,
			SPA_AUDIO_CHANNEL_LFE, SPA_AUDIO_CHANNEL_RL, SPA_AUDIO_CHANNEL_RR
		};

		memcpy(info.position, pos51, sizeof(pos51));
	} else {
		info.flags = SPA_AUDIO_FLAG_UNPOSITIONED;
	}
	params[0] = spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &info);
	r = pw_stream_connect(o->stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
			PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS, params, 1);
	if (r < 0 || pw_thread_loop_start(o->loop) < 0) {
		pw_thread_loop_unlock(o->loop);
		snprintf(err, errlen, "Cannot connect to PipeWire");
		goto fail;
	}
	/* wait until the server has the stream, or says no */
	for (int i = 0; i < 4; i++) {
		state = pw_stream_get_state(o->stream, &error);
		if (state == PW_STREAM_STATE_PAUSED || state == PW_STREAM_STATE_STREAMING ||
		    state == PW_STREAM_STATE_ERROR)
			break;
		pw_thread_loop_timed_wait(o->loop, 1);
	}
	state = pw_stream_get_state(o->stream, &error);
	pw_thread_loop_unlock(o->loop);
	if (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED ||
	    state == PW_STREAM_STATE_CONNECTING) {
		snprintf(err, errlen, "PipeWire is not available%s%s", error ? ": " : "", error ? error : "");
		goto fail;
	}
	o->error = false;
	got->rate = rate;
	got->channels = channels;
	got->fmt = SF_F32;
	got->valid_bits = 24;
	snprintf(got->desc, sizeof(got->desc), "PipeWire%s%s", device && device[0] ? " " : "",
			device && device[0] ? device : "");
	return o;
fail:
	pw_close_(o);
	return NULL;
}

static int pwrite_(Output *o, const void *data, int frames)
{
	const float *src = data;
	size_t left = (size_t)frames * o->channels;

	pthread_mutex_lock(&o->mu);
	while (left) {
		size_t room, tail, n, first;

		if (o->error) {
			pthread_mutex_unlock(&o->mu);
			return -1;
		}
		room = o->cap - o->fill;
		if (!room) {
			struct timespec ts;

			/* a flush was asked for: the rest is not wanted */
			if (out_interrupt)
				break;
			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_nsec += 100000000;
			if (ts.tv_nsec >= 1000000000) {
				ts.tv_nsec -= 1000000000;
				ts.tv_sec++;
			}
			pthread_cond_timedwait(&o->cv, &o->mu, &ts);
			continue;
		}
		n = left < room ? left : room;
		tail = (o->head + o->fill) % o->cap;
		first = o->cap - tail < n ? o->cap - tail : n;
		memcpy(o->ring + tail, src, first * sizeof(float));
		memcpy(o->ring, src + first, (n - first) * sizeof(float));
		o->fill += n;
		src += n;
		left -= n;
	}
	pthread_mutex_unlock(&o->mu);
	return 0;
}

static void ppause(Output *o, int on)
{
	pw_thread_loop_lock(o->loop);
	pw_stream_set_active(o->stream, !on);
	pw_thread_loop_unlock(o->loop);
}

static void pdrop(Output *o)
{
	pthread_mutex_lock(&o->mu);
	o->fill = 0;
	o->head = 0;
	pthread_cond_broadcast(&o->cv);
	pthread_mutex_unlock(&o->mu);
	pw_thread_loop_lock(o->loop);
	pw_stream_flush(o->stream, false);
	pw_thread_loop_unlock(o->loop);
}

static void pdrain(Output *o)
{
	struct timespec ts;

	clock_gettime(CLOCK_REALTIME, &ts);
	ts.tv_sec += 3;
	pthread_mutex_lock(&o->mu);
	while (o->fill && !o->error) {
		if (pthread_cond_timedwait(&o->cv, &o->mu, &ts) != 0)
			break;
	}
	o->drained = false;
	pthread_mutex_unlock(&o->mu);
	pw_thread_loop_lock(o->loop);
	pw_stream_flush(o->stream, true);
	pw_thread_loop_unlock(o->loop);
	pthread_mutex_lock(&o->mu);
	while (!o->drained && !o->error) {
		if (pthread_cond_timedwait(&o->cv, &o->mu, &ts) != 0)
			break;
	}
	pthread_mutex_unlock(&o->mu);
}

static int pdelay(Output *o)
{
	size_t fill;
	struct pw_time t;
	int ms;

	pthread_mutex_lock(&o->mu);
	fill = o->fill;
	pthread_mutex_unlock(&o->mu);
	ms = (int)(fill / o->channels * 1000 / o->rate);
	pw_thread_loop_lock(o->loop);
	if (pw_stream_get_time_n(o->stream, &t, sizeof(t)) == 0 && t.rate.denom) {
		/* the graph's clock: the rate the device runs at */
		if (t.rate.num == 1)
			o->graph_rate = (int)t.rate.denom;
		ms += (int)(t.delay * 1000 * t.rate.num / t.rate.denom);
		ms += (int)(t.buffered * 1000 / o->rate);
	}
	pw_thread_loop_unlock(o->loop);
	return ms < 0 ? 0 : ms > 3000 ? 3000 : ms;
}

static int prate(Output *o)
{
	return o->graph_rate;
}

const OutputDriver out_pipewire = {
	"pipewire", popen_, pwrite_, ppause, pdrop, pdrain, pdelay, pw_close_, prate
};
