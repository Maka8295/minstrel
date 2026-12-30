/* The signal chain on its own. */
#include "dsp.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
static void check(int ok, const char *what, double v)
{
	printf("%s %s (%.4g)\n", ok ? "ok  " : "FAIL", what, v);
	fails += !ok;
}

/* amplitude of frequency f in the left channel of interleaved stereo */
static double level(const double *x, size_t n, double f, double rate)
{
	double s = 0, c = 0;

	for (size_t i = 0; i < n; i++) {
		s += x[i * 2] * sin(2 * M_PI * f * i / rate);
		c += x[i * 2] * cos(2 * M_PI * f * i / rate);
	}
	return 2 * sqrt(s * s + c * c) / n;
}

static double *sine(size_t n, double f, double rate, double a)
{
	double *x = malloc(n * 2 * sizeof(double));

	for (size_t i = 0; i < n; i++)
		x[i * 2] = x[i * 2 + 1] = a * sin(2 * M_PI * f * i / rate);
	return x;
}

int main(void)
{
	DspSettings s = { .resample_quality = RESAMPLE_VERY_HIGH };
	Dsp *d = dsp_new();
	size_t n, N = 44100;
	int st;
	double *x = sine(N, 1000, 44100, 0.25), v;
	const double *y;

	/* idle: the very same buffer comes back */
	dsp_configure(d, 44100, 44100, 2, &s);
	y = dsp_process(d, x, N, 1.0, &n, &st);
	check(y == x && n == N && st == 0, "an idle chain passes the samples through", st);

	/* every 24-bit value survives the trip through double */
	{
		int bad = 0;

		for (int32_t k = -8388608; k < 8388607; k += 997) {
			double in[2] = { k / 8388608.0, -k / 8388608.0 };
			int32_t out[2];

			dsp_quantize(d, in, 1, 2, SF_S24_32, 0, out);
			bad += out[0] != k;
		}
		check(!bad, "24-bit integers come out as they went in", bad);
	}

	y = dsp_process(d, x, N, 1.0, &n, &st);
	y = dsp_process(d, x, N, 0.5, &n, &st);	/* the ramp */
	y = dsp_process(d, x, N, 0.5, &n, &st);
	v = 20 * log10(level(y, n, 1000, 44100) / 0.25);
	check(fabs(v + 6.0206) < 0.01, "half gain is -6.02 dB", v);

	s.eq_enabled = 1;
	s.eq_gain[5] = 6;
	dsp_configure(d, 44100, 44100, 2, &s);
	y = dsp_process(d, x, N, 1.0, &n, &st);
	v = 20 * log10(level(y + 22050 * 2, 22050, 1000, 44100) / 0.25);
	check(fabs(v - 6) < 0.05, "+6 dB on the 1 kHz band", v);
	s.eq_enabled = 0;

	/* 44.1 -> 48: the tone keeps its level, what is not the tone is tiny */
	dsp_configure(d, 44100, 48000, 2, &s);
	y = dsp_process(d, x, N, 1.0, &n, &st);
	{
		size_t from = 9600, m = 24000;	/* 500 whole cycles */
		double a = level(y + from * 2, m, 1000, 48000), rms = 0, sn = 0, cs = 0;

		for (size_t i = 0; i < m; i++) {
			sn += y[(from + i) * 2] * sin(2 * M_PI * 1000 * i / 48000.0) * 2 / m;
			cs += y[(from + i) * 2] * cos(2 * M_PI * 1000 * i / 48000.0) * 2 / m;
		}
		for (size_t i = 0; i < m; i++) {
			double e = y[(from + i) * 2] - sn * sin(2 * M_PI * 1000 * i / 48000.0) -
				cs * cos(2 * M_PI * 1000 * i / 48000.0);
			rms += e * e;
		}
		v = 20 * log10(a / 0.25);
		check(fabs(v) < 0.001, "resampling keeps the level (dB off)", v);
		v = 10 * log10(rms / m / (a * a / 2));
		check(v < -140, "resampling residue below -140 dB", v);
	}

	/* a tone far below one 16-bit step survives only with dither */
	{
		double *q = sine(N, 1000, 44100, 0.4 / 32768);
		int16_t *o = malloc(N * 4);
		double *back = malloc(N * 2 * sizeof(double));

		for (int mode = 0; mode < 2; mode++) {
			s.dither = mode ? DITHER_TPDF : DITHER_OFF;
			dsp_configure(d, 44100, 44100, 2, &s);
			dsp_quantize(d, q, N, 2, SF_S16, 1, o);
			for (size_t i = 0; i < N * 2; i++)
				back[i] = o[i] / 32768.0;
			v = level(back, N, 1000, 44100) * 32768;
			if (mode)
				check(fabs(v - 0.4) < 0.03, "dither keeps a 0.4 LSB tone", v);
			else
				check(v < 0.01, "without dither it is lost", v);
		}
		free(q);
		free(o);
		free(back);
	}
	free(x);
	dsp_free(d);
	return fails != 0;
}
