/* Writes what would go to the sound card into a file instead, or nowhere.
 * Used by the tests ("--output file:/path" and "--output null"). */
#include "audio.h"

#include <unistd.h>

struct Output {
	FILE *f;
	int frame_bytes, rate;
	bool realtime;
};

volatile int out_interrupt;

static Output *fopen_(const char *device, int rate, int channels, int bits,
		OutFormat *got, char *err, size_t errlen)
{
	static int opens;
	Output *o = xcalloc(1, sizeof(*o));

	got->rate = rate;
	got->channels = channels;
	got->fmt = bits == 16 ? SF_S16 : bits == 24 ? SF_S24_3 : bits == 1 ? SF_F32 : SF_S32;
	got->valid_bits = bits == 1 ? 24 : sf_bits(got->fmt);
	/* a fixed-rate device, to exercise the fallback */
	if (getenv("MINSTREL_TEST_RATE"))
		got->rate = atoi(getenv("MINSTREL_TEST_RATE"));
	o->rate = got->rate;
	o->frame_bytes = sf_bytes(got->fmt) * channels;
	if (!device || !device[0] || !strcmp(device, "null")) {
		o->realtime = true;
		snprintf(got->desc, sizeof(got->desc), "Null output");
		return o;
	}
	{
		char *name = opens ? xasprintf("%s.%d", device, opens) : xstrdup(device);
		char *info = xasprintf("%s.info", name);
		FILE *fi;

		o->f = fopen(name, "wb");
		if ((fi = fopen(info, "w"))) {
			fprintf(fi, "rate=%d channels=%d bits=%d float=%d\n", got->rate, channels,
					sf_bits(got->fmt), got->fmt == SF_F32);
			fclose(fi);
		}
		free(info);
		if (!o->f) {
			snprintf(err, errlen, "Cannot write %s", name);
			free(name);
			free(o);
			return NULL;
		}
		free(name);
		opens++;
	}
	snprintf(got->desc, sizeof(got->desc), "File");
	return o;
}

static int fwrite_(Output *o, const void *data, int frames)
{
	if (o->f)
		fwrite(data, o->frame_bytes, frames, o->f);
	if (o->realtime)
		usleep((useconds_t)((int64_t)frames * 1000000 / o->rate));
	return 0;
}

static void fpause(Output *o, int on)
{
	(void)o;
	(void)on;
}

static void fdrop(Output *o)
{
	(void)o;
}

static void fdrain(Output *o)
{
	if (o->f)
		fflush(o->f);
}

static int fdelay(Output *o)
{
	(void)o;
	return 0;
}

static void fclose_(Output *o)
{
	if (o->f)
		fclose(o->f);
	free(o);
}

const OutputDriver out_file = {
	"file", fopen_, fwrite_, fpause, fdrop, fdrain, fdelay, fclose_
};
