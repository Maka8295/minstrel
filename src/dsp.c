#include "dsp.h"

#include <math.h>
#include <soxr.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SHAPER_TAPS 5

const double dsp_eq_freqs[DSP_EQ_BANDS] = {
	31.25, 62.5, 125, 250, 500, 1000, 2000, 4000, 8000, 16000
};

struct biquad {
	double b0, b1, b2, a1, a2;
};

struct Dsp {
	int configured;
	int ch, in_rate, out_rate;
	DspSettings s;

	double gain;
	int have_gain;

	int eq_active, eq_nr;
	double eq_pre;
	struct biquad eq[DSP_EQ_BANDS];
	double eq_z[DSP_MAX_CH][DSP_EQ_BANDS][2];

	double cf_a0_lo, cf_b1_lo, cf_a0_hi, cf_a1_hi, cf_b1_hi, cf_gain;
	double cf_lo[2], cf_hi[2], cf_asis[2];

	soxr_t soxr;
	double *rs;
	size_t rs_cap;

	uint32_t rng;
	double err[DSP_MAX_CH][SHAPER_TAPS];
	double shape[SHAPER_TAPS];
	int shape_taps;

	double *work;
	size_t work_cap;

	unsigned long clips;
};

int sf_bytes(SampleFmt f)
{
	switch (f) {
	case SF_S16:
		return 2;
	case SF_S24_3:
		return 3;
	default:
		return 4;
	}
}

int sf_bits(SampleFmt f)
{
	switch (f) {
	case SF_S16:
		return 16;
	case SF_S24_3:
	case SF_S24_32:
		return 24;
	default:
		return 32;
	}
}

Dsp *dsp_new(void)
{
	Dsp *d = calloc(1, sizeof(*d));

	if (d)
		d->rng = 0x9E3779B9u;
	return d;
}

static void resampler_close(Dsp *d)
{
	if (d->soxr) {
		soxr_delete(d->soxr);
		d->soxr = NULL;
	}
}

void dsp_free(Dsp *d)
{
	if (!d)
		return;
	resampler_close(d);
	free(d->rs);
	free(d->work);
	free(d);
}

static int resampler_open(Dsp *d)
{
	static const unsigned long recipes[NR_RESAMPLE] = {
		SOXR_QQ, SOXR_LQ, SOXR_MQ, SOXR_HQ, SOXR_VHQ
	};
	static const unsigned long phases[NR_PHASES] = {
		SOXR_LINEAR_PHASE, SOXR_INTERMEDIATE_PHASE, SOXR_MINIMUM_PHASE
	};
	unsigned long recipe;
	soxr_quality_spec_t q;
	soxr_io_spec_t io;
	soxr_error_t err;

	resampler_close(d);
	if (d->in_rate == d->out_rate)
		return 0;
	recipe = recipes[d->s.resample_quality];
	/* the quick recipe is a cubic interpolator without a filter to shape */
	if (d->s.resample_quality != RESAMPLE_QUICK) {
		recipe |= phases[d->s.resample_phase];
		if (d->s.resample_steep)
			recipe |= SOXR_STEEP_FILTER;
	}
	q = soxr_quality_spec(recipe, 0);
	io = soxr_io_spec(SOXR_FLOAT64_I, SOXR_FLOAT64_I);
	d->soxr = soxr_create(d->in_rate, d->out_rate, d->ch, &err, &io, &q, NULL);
	if (!d->soxr || err) {
		d->soxr = NULL;
		return -1;
	}
	return 0;
}

static void eq_setup(Dsp *d)
{
	int i, nr = 0, active = 0;
	double rate = d->in_rate;

	if (d->s.eq_enabled) {
		if (fabs(d->s.eq_preamp) > 1e-9)
			active = 1;
		for (i = 0; i < DSP_EQ_BANDS; i++) {
			if (fabs(d->s.eq_gain[i]) > 1e-9)
				active = 1;
		}
	}
	d->eq_active = active;
	d->eq_pre = pow(10.0, d->s.eq_preamp / 20.0);
	d->eq_nr = 0;
	if (!active)
		return;
	for (i = 0; i < DSP_EQ_BANDS; i++) {
		/* RBJ peaking filter, one octave wide (Q = sqrt(2)) */
		double f = dsp_eq_freqs[i];
		double A, w0, alpha, a0;
		struct biquad *b;

		if (f >= rate * 0.45)
			break;
		if (fabs(d->s.eq_gain[i]) <= 1e-9)
			continue;
		A = pow(10.0, d->s.eq_gain[i] / 40.0);
		w0 = 2.0 * M_PI * f / rate;
		alpha = sin(w0) / (2.0 * M_SQRT2);
		a0 = 1.0 + alpha / A;
		b = &d->eq[nr++];
		b->b0 = (1.0 + alpha * A) / a0;
		b->b1 = (-2.0 * cos(w0)) / a0;
		b->b2 = (1.0 - alpha * A) / a0;
		b->a1 = (-2.0 * cos(w0)) / a0;
		b->a2 = (1.0 - alpha / A) / a0;
	}
	d->eq_nr = nr;
}

static void crossfeed_setup(Dsp *d)
{
	/* Bauer stereophonic-to-binaural, the maths of libbs2b */
	static const double fcut[NR_CROSSFEEDS] = { 0, 700, 700, 650 };
	static const double feed[NR_CROSSFEEDS] = { 0, 4.5, 6.0, 9.5 };
	double fc_lo, fc_hi, gb_lo, gb_hi, g_lo, g_hi, x;
	double rate = d->in_rate;

	if (d->s.crossfeed == CROSSFEED_OFF || d->ch != 2)
		return;
	fc_lo = fcut[d->s.crossfeed];
	gb_lo = feed[d->s.crossfeed] * -5.0 / 6.0 - 3.0;
	gb_hi = feed[d->s.crossfeed] / 6.0 - 3.0;
	g_lo = pow(10.0, gb_lo / 20.0);
	g_hi = 1.0 - pow(10.0, gb_hi / 20.0);
	fc_hi = fc_lo * pow(2.0, (gb_lo - 20.0 * log10(g_hi)) / 12.0);

	x = exp(-2.0 * M_PI * fc_lo / rate);
	d->cf_b1_lo = x;
	d->cf_a0_lo = g_lo * (1.0 - x);

	x = exp(-2.0 * M_PI * fc_hi / rate);
	d->cf_b1_hi = x;
	d->cf_a0_hi = 1.0 - g_hi * (1.0 - x);
	d->cf_a1_hi = -x;

	/* keeps the bass, which the mix boosts, at unity */
	d->cf_gain = 1.0 / (1.0 - g_hi + g_lo);
}

static void shaper_setup(Dsp *d)
{
	/* Error feedback: the quantisation error of the last samples is fed
	 * back so the noise moves to where the ear is least sensitive.
	 * 44.1/48 kHz: Lipshitz's 5-tap minimally audible curve.  Higher
	 * rates: a second order highpass that parks the noise above 20 kHz. */
	static const double lipshitz[SHAPER_TAPS] = {
		-2.033, 2.165, -1.959, 1.590, -0.6149
	};

	memset(d->shape, 0, sizeof(d->shape));
	if (d->out_rate >= 44100 && d->out_rate <= 48000) {
		memcpy(d->shape, lipshitz, sizeof(lipshitz));
		d->shape_taps = SHAPER_TAPS;
	} else if (d->out_rate > 48000) {
		d->shape[0] = -2.0;
		d->shape[1] = 1.0;
		d->shape_taps = 2;
	} else {
		d->shape_taps = 0;
	}
}

void dsp_reset(Dsp *d)
{
	memset(d->eq_z, 0, sizeof(d->eq_z));
	memset(d->cf_lo, 0, sizeof(d->cf_lo));
	memset(d->cf_hi, 0, sizeof(d->cf_hi));
	memset(d->cf_asis, 0, sizeof(d->cf_asis));
	memset(d->err, 0, sizeof(d->err));
	d->have_gain = 0;
	if (d->soxr)
		soxr_clear(d->soxr);
}

int dsp_configure(Dsp *d, int in_rate, int out_rate, int channels, const DspSettings *s)
{
	d->configured = 0;
	if (channels < 1 || channels > DSP_MAX_CH || in_rate <= 0 || out_rate <= 0)
		return -1;
	d->ch = channels;
	d->in_rate = in_rate;
	d->out_rate = out_rate;
	d->s = *s;
	if (resampler_open(d))
		return -1;
	eq_setup(d);
	crossfeed_setup(d);
	shaper_setup(d);
	dsp_reset(d);
	d->configured = 1;
	return 0;
}

void dsp_set(Dsp *d, const DspSettings *s)
{
	int rs_changed = d->s.resample_quality != s->resample_quality ||
		d->s.resample_phase != s->resample_phase ||
		d->s.resample_steep != s->resample_steep;
	int cf_changed = d->s.crossfeed != s->crossfeed;

	d->s = *s;
	if (!d->configured)
		return;
	if (rs_changed)
		resampler_open(d);
	eq_setup(d);
	if (cf_changed) {
		crossfeed_setup(d);
		memset(d->cf_lo, 0, sizeof(d->cf_lo));
		memset(d->cf_hi, 0, sizeof(d->cf_hi));
		memset(d->cf_asis, 0, sizeof(d->cf_asis));
	}
}

static void run_eq(Dsp *d, double *buf, size_t frames)
{
	const int ch = d->ch;
	const double pre = d->eq_pre;
	size_t i;
	int c, k;

	for (c = 0; c < ch; c++) {
		for (k = 0; k < d->eq_nr; k++) {
			const struct biquad *b = &d->eq[k];
			double z1 = d->eq_z[c][k][0];
			double z2 = d->eq_z[c][k][1];

			/* transposed direct form II */
			for (i = 0; i < frames; i++) {
				double x = buf[i * ch + c];
				double y = b->b0 * x + z1;

				z1 = b->b1 * x - b->a1 * y + z2;
				z2 = b->b2 * x - b->a2 * y;
				buf[i * ch + c] = y;
			}
			if (fabs(z1) < 1e-30)
				z1 = 0;
			if (fabs(z2) < 1e-30)
				z2 = 0;
			d->eq_z[c][k][0] = z1;
			d->eq_z[c][k][1] = z2;
		}
	}
	if (pre != 1.0) {
		for (i = 0; i < frames * ch; i++)
			buf[i] *= pre;
	}
}

static void run_crossfeed(Dsp *d, double *buf, size_t frames)
{
	size_t i;

	for (i = 0; i < frames; i++) {
		double l = buf[i * 2];
		double r = buf[i * 2 + 1];

		d->cf_lo[0] = d->cf_a0_lo * l + d->cf_b1_lo * d->cf_lo[0];
		d->cf_lo[1] = d->cf_a0_lo * r + d->cf_b1_lo * d->cf_lo[1];
		d->cf_hi[0] = d->cf_a0_hi * l + d->cf_a1_hi * d->cf_asis[0] + d->cf_b1_hi * d->cf_hi[0];
		d->cf_hi[1] = d->cf_a0_hi * r + d->cf_a1_hi * d->cf_asis[1] + d->cf_b1_hi * d->cf_hi[1];
		d->cf_asis[0] = l;
		d->cf_asis[1] = r;

		buf[i * 2] = (d->cf_hi[0] + d->cf_lo[1]) * d->cf_gain;
		buf[i * 2 + 1] = (d->cf_hi[1] + d->cf_lo[0]) * d->cf_gain;
	}
}

static int rs_reserve(Dsp *d, size_t frames)
{
	if (frames * d->ch > d->rs_cap) {
		double *n = realloc(d->rs, frames * d->ch * sizeof(double));

		if (!n)
			return -1;
		d->rs = n;
		d->rs_cap = frames * d->ch;
	}
	return 0;
}

const double *dsp_process(Dsp *d, const double *in, size_t frames, double gain,
		size_t *out_frames, int *stages)
{
	const int ch = d->ch;
	size_t samples = frames * ch, i;
	double *buf;
	int st = 0;

	*out_frames = 0;
	*stages = 0;
	if (!d->configured || !frames)
		return in;

	if (!d->have_gain) {
		d->gain = gain;
		d->have_gain = 1;
	}
	st |= (gain != 1.0 || d->gain != 1.0) ? DSP_GAIN : 0;
	st |= d->eq_active ? DSP_EQ : 0;
	st |= (d->s.crossfeed != CROSSFEED_OFF && ch == 2) ? DSP_CROSSFEED : 0;
	st |= d->soxr ? DSP_RESAMPLE : 0;
	*stages = st;
	if (!st) {
		/* nothing to do: hand the decoder's samples straight on */
		*out_frames = frames;
		return in;
	}

	if (samples > d->work_cap) {
		double *n = realloc(d->work, samples * sizeof(double));

		if (!n)
			return in;
		d->work = n;
		d->work_cap = samples;
	}
	buf = d->work;
	memcpy(buf, in, samples * sizeof(double));

	if (st & DSP_GAIN) {
		/* ramped across the block so volume changes never click */
		const double g0 = d->gain, dg = (gain - g0) / frames;
		int c;

		for (i = 0; i < frames; i++) {
			double g = g0 + dg * (i + 1);

			for (c = 0; c < ch; c++)
				buf[i * ch + c] *= g;
		}
		d->gain = gain;
	}
	if (st & DSP_EQ)
		run_eq(d, buf, frames);
	if (st & DSP_CROSSFEED)
		run_crossfeed(d, buf, frames);

	if (d->soxr) {
		size_t want = (size_t)((double)frames * d->out_rate / d->in_rate) + 256;
		size_t idone, odone, total = 0;
		const double *p = buf;
		size_t left = frames;

		if (rs_reserve(d, want))
			return in;
		while (left) {
			if (total + 64 > want) {
				want *= 2;
				if (rs_reserve(d, want))
					break;
			}
			if (soxr_process(d->soxr, p, left, &idone, d->rs + total * ch, want - total, &odone))
				break;
			total += odone;
			p += idone * ch;
			left -= idone;
			if (!idone && !odone)
				break;
		}
		*out_frames = total;
		return d->rs;
	}
	*out_frames = frames;
	return buf;
}

const double *dsp_drain(Dsp *d, size_t *out_frames)
{
	size_t total = 0, odone, want = 16384;

	*out_frames = 0;
	if (!d->configured || !d->soxr)
		return NULL;
	if (rs_reserve(d, want))
		return NULL;
	do {
		if (total + 1024 > want) {
			want *= 2;
			if (rs_reserve(d, want))
				break;
		}
		if (soxr_process(d->soxr, NULL, 0, NULL, d->rs + total * d->ch, want - total, &odone))
			break;
		total += odone;
	} while (odone);
	soxr_clear(d->soxr);
	*out_frames = total;
	return d->rs;
}

static inline double rnd(Dsp *d)
{
	/* xorshift32, uniform in [-0.5, 0.5) */
	uint32_t x = d->rng;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	d->rng = x;
	return x * (1.0 / 4294967296.0) - 0.5;
}

int dsp_quantize(Dsp *d, const double *in, size_t frames, int ch,
		SampleFmt fmt, int altered, void *out)
{
	const int bits = sf_bits(fmt);
	const double scale = ldexp(1.0, bits - 1);
	const double maxv = scale - 1.0, minv = -scale;
	int soft = altered && d->s.clipping == CLIP_SOFT;
	int dither = altered ? d->s.dither : DITHER_OFF;
	unsigned char *o = out;
	size_t i;
	int c;

	if (ch > DSP_MAX_CH)
		ch = DSP_MAX_CH;
	if (fmt == SF_F32) {
		float *f = out;

		for (i = 0; i < frames * ch; i++) {
			double x = in[i];

			if (altered) {
				double a = fabs(x);

				if (a > 1.0)
					d->clips++;
				if (soft && a > 0.9) {
					a = 0.9 + 0.1 * tanh((a - 0.9) / 0.1);
					x = x < 0 ? -a : a;
				}
			}
			f[i] = (float)x;
		}
		return 0;
	}
	/* 32-bit words are below any converter's noise floor */
	if (bits == 32)
		dither = DITHER_OFF;
	if (dither == DITHER_SHAPED && d->shape_taps == 0)
		dither = DITHER_TPDF;

	for (i = 0; i < frames; i++) {
		for (c = 0; c < ch; c++) {
			double x = in[i * ch + c];
			double v, q;
			int32_t s;

			if (altered) {
				double a = fabs(x);

				if (a > 1.0)
					d->clips++;
				if (soft && a > 0.9) {
					/* smooth knee over the last 0.9 dB */
					a = 0.9 + 0.1 * tanh((a - 0.9) / 0.1);
					x = x < 0 ? -a : a;
				}
			}
			v = x * scale;
			switch (dither) {
			case DITHER_RECT:
				q = floor(v + rnd(d) + 0.5);
				break;
			case DITHER_TPDF:
				q = floor(v + rnd(d) + rnd(d) + 0.5);
				break;
			case DITHER_SHAPED: {
				double *e = d->err[c];
				double u = v;
				int t;

				for (t = 0; t < d->shape_taps; t++)
					u += d->shape[t] * e[t];
				q = floor(u + rnd(d) + rnd(d) + 0.5);
				if (q > maxv)
					q = maxv;
				else if (q < minv)
					q = minv;
				for (t = d->shape_taps - 1; t > 0; t--)
					e[t] = e[t - 1];
				e[0] = q - u;
				/* a clipped sample must not wind up the loop */
				if (e[0] > 2.0)
					e[0] = 2.0;
				else if (e[0] < -2.0)
					e[0] = -2.0;
				break;
			}
			default:
				q = floor(v + 0.5);
				break;
			}
			if (q > maxv)
				q = maxv;
			else if (q < minv)
				q = minv;
			s = (int32_t)q;
			switch (fmt) {
			case SF_S16: {
				int16_t w = (int16_t)s;

				memcpy(o, &w, 2);
				o += 2;
				break;
			}
			case SF_S24_3:
				o[0] = s;
				o[1] = s >> 8;
				o[2] = s >> 16;
				o += 3;
				break;
			default:
				memcpy(o, &s, 4);
				o += 4;
				break;
			}
		}
	}
	return dither != DITHER_OFF;
}

unsigned long dsp_take_clips(Dsp *d)
{
	unsigned long n = d->clips;

	d->clips = 0;
	return n;
}
