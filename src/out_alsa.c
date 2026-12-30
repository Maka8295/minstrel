/* ALSA output.  With a "hw:" device this is the exclusive, untouched path
 * to the sound card: no mixer, no resampler, the card runs at the rate and
 * word length of the music. */
#include "audio.h"

#include <alsa/asoundlib.h>

struct Output {
	snd_pcm_t *pcm;
	int frame_bytes;
	int rate;
	bool can_pause, paused;
};

static void aclose(Output *o)
{
	if (o->pcm)
		snd_pcm_close(o->pcm);
	free(o);
}

static Output *aopen(const char *device, int rate, int channels, int bits,
		OutFormat *got, char *err, size_t errlen)
{
	static const struct {
		snd_pcm_format_t f;
		SampleFmt sf;
		int bits;
	} fmts[] = {
		{ SND_PCM_FORMAT_S32_LE, SF_S32, 32 },
		{ SND_PCM_FORMAT_S24_3LE, SF_S24_3, 24 },
		{ SND_PCM_FORMAT_S24_LE, SF_S24_32, 24 },
		{ SND_PCM_FORMAT_S16_LE, SF_S16, 16 },
	};
	Output *o = xcalloc(1, sizeof(*o));
	snd_pcm_hw_params_t *hw;
	snd_pcm_sw_params_t *sw;
	snd_pcm_uframes_t buffer, period;
	unsigned int urate = rate, uch = channels, buffer_us;
	int r, pick = -1, sbits;
	const char *dev = device && device[0] ? device : "default";

	if ((r = snd_pcm_open(&o->pcm, dev, SND_PCM_STREAM_PLAYBACK, 0)) < 0) {
		snprintf(err, errlen, "Cannot open the sound device \"%s\": %s", dev, snd_strerror(r));
		o->pcm = NULL;
		goto fail;
	}
	snd_pcm_hw_params_alloca(&hw);
	snd_pcm_hw_params_any(o->pcm, hw);
	/* never let ALSA's plug layer resample behind our back */
	snd_pcm_hw_params_set_rate_resample(o->pcm, hw, 0);
	snd_pcm_hw_params_set_access(o->pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED);

	/* the widest format not above what was asked for, else the next up */
	for (int pass = 0; pass < 2 && pick < 0; pass++) {
		for (size_t i = 0; i < sizeof(fmts) / sizeof(fmts[0]); i++) {
			bool wanted = !bits || fmts[i].bits <= bits;

			if (pass == 0 && !wanted)
				continue;
			if (snd_pcm_hw_params_test_format(o->pcm, hw, fmts[i].f) == 0) {
				pick = (int)i;
				if (pass == 0)
					break;
				/* second pass: keep going to the narrowest that fits */
			}
		}
	}
	if (pick < 0) {
		snprintf(err, errlen, "The sound device \"%s\" takes none of the PCM formats", dev);
		goto fail;
	}
	snd_pcm_hw_params_set_format(o->pcm, hw, fmts[pick].f);
	if (snd_pcm_hw_params_set_channels_near(o->pcm, hw, &uch) < 0) {
		snprintf(err, errlen, "The sound device \"%s\" cannot play %d channels", dev, channels);
		goto fail;
	}
	if (snd_pcm_hw_params_set_rate_near(o->pcm, hw, &urate, NULL) < 0) {
		snprintf(err, errlen, "The sound device \"%s\" cannot play %d Hz", dev, rate);
		goto fail;
	}
	buffer_us = (unsigned)cfg.buffer_ms * 1000;
	snd_pcm_hw_params_set_buffer_time_near(o->pcm, hw, &buffer_us, NULL);
	if ((r = snd_pcm_hw_params(o->pcm, hw)) < 0) {
		snprintf(err, errlen, "Cannot set up the sound device \"%s\": %s", dev, snd_strerror(r));
		goto fail;
	}
	snd_pcm_hw_params_get_buffer_size(hw, &buffer);
	snd_pcm_hw_params_get_period_size(hw, &period, NULL);
	o->can_pause = snd_pcm_hw_params_can_pause(hw);
	sbits = snd_pcm_hw_params_get_sbits(hw);

	snd_pcm_sw_params_alloca(&sw);
	snd_pcm_sw_params_current(o->pcm, sw);
	snd_pcm_sw_params_set_start_threshold(o->pcm, sw, buffer > period ? buffer - period : buffer);
	snd_pcm_sw_params_set_avail_min(o->pcm, sw, period);
	snd_pcm_sw_params(o->pcm, sw);
	snd_pcm_prepare(o->pcm);

	got->rate = urate;
	got->channels = uch;
	got->fmt = fmts[pick].sf;
	got->valid_bits = sbits > 0 && sbits <= fmts[pick].bits ? sbits : fmts[pick].bits;
	snprintf(got->desc, sizeof(got->desc), "ALSA %s", dev);
	o->frame_bytes = sf_bytes(got->fmt) * uch;
	o->rate = urate;
	return o;
fail:
	aclose(o);
	return NULL;
}

static int awrite(Output *o, const void *data, int frames)
{
	const char *p = data;

	while (frames > 0) {
		snd_pcm_sframes_t n = snd_pcm_writei(o->pcm, p, frames);

		if (n == -EAGAIN)
			continue;
		if (n < 0) {
			/* underrun or suspend: recover and carry on */
			n = snd_pcm_recover(o->pcm, (int)n, 1);
			if (n < 0)
				return -1;
			continue;
		}
		p += n * o->frame_bytes;
		frames -= (int)n;
	}
	return 0;
}

static void apause(Output *o, int on)
{
	if (o->can_pause) {
		snd_pcm_pause(o->pcm, on);
	} else if (on) {
		snd_pcm_drop(o->pcm);
	} else {
		snd_pcm_prepare(o->pcm);
	}
	o->paused = on;
}

static void adrop(Output *o)
{
	snd_pcm_drop(o->pcm);
	snd_pcm_prepare(o->pcm);
}

static void adrain(Output *o)
{
	snd_pcm_drain(o->pcm);
	snd_pcm_prepare(o->pcm);
}

static int adelay(Output *o)
{
	snd_pcm_sframes_t d = 0;

	if (snd_pcm_delay(o->pcm, &d) < 0 || d < 0)
		return 0;
	return (int)(d * 1000 / o->rate);
}

const OutputDriver out_alsa = {
	"alsa", aopen, awrite, apause, adrop, adrain, adelay, aclose
};

int alsa_list_devices(OutDevice *list, int max)
{
	int n = 0, card = -1;

	while (n < max && snd_card_next(&card) == 0 && card >= 0) {
		snd_ctl_t *ctl;
		snd_ctl_card_info_t *info;
		char name[32];
		int dev = -1;

		snprintf(name, sizeof(name), "hw:%d", card);
		if (snd_ctl_open(&ctl, name, 0) < 0)
			continue;
		snd_ctl_card_info_alloca(&info);
		snd_ctl_card_info(ctl, info);
		while (n < max && snd_ctl_pcm_next_device(ctl, &dev) == 0 && dev >= 0) {
			snd_pcm_info_t *pi;

			snd_pcm_info_alloca(&pi);
			snd_pcm_info_set_device(pi, dev);
			snd_pcm_info_set_subdevice(pi, 0);
			snd_pcm_info_set_stream(pi, SND_PCM_STREAM_PLAYBACK);
			if (snd_ctl_pcm_info(ctl, pi) < 0)
				continue;
			/* by card id, which survives a reboot; the number may not */
			snprintf(list[n].id, sizeof(list[n].id), "hw:CARD=%s,DEV=%d",
					snd_ctl_card_info_get_id(info), dev);
			snprintf(list[n].label, sizeof(list[n].label), "%s: %s",
					snd_ctl_card_info_get_name(info), snd_pcm_info_get_name(pi));
			n++;
		}
		snd_ctl_close(ctl);
	}
	return n;
}
