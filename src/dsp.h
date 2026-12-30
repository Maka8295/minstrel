#ifndef MINSTREL_DSP_H
#define MINSTREL_DSP_H

#include <stddef.h>

/*
 * Everything between the decoder and the sound card.
 *
 * Samples travel as 64-bit floats from the decoder on.  A double holds any
 * 32-bit integer exactly, so when no stage changes the signal the integers
 * that reach the device are the integers the decoder produced: the path is
 * bit-perfect without needing a separate bypass.
 *
 *   gain (ReplayGain x volume, ramped) -> equalizer -> crossfeed
 *     -> resampler (libsoxr) -> clip guard -> dither / noise shaping
 */

#define DSP_EQ_BANDS 10
#define DSP_MAX_CH 8

enum { DITHER_OFF, DITHER_RECT, DITHER_TPDF, DITHER_SHAPED, NR_DITHERS };
enum { RESAMPLE_QUICK, RESAMPLE_LOW, RESAMPLE_MEDIUM, RESAMPLE_HIGH, RESAMPLE_VERY_HIGH, NR_RESAMPLE };
enum { PHASE_LINEAR, PHASE_INTERMEDIATE, PHASE_MINIMUM, NR_PHASES };
enum { CROSSFEED_OFF, CROSSFEED_DEFAULT, CROSSFEED_CMOY, CROSSFEED_JMEIER, NR_CROSSFEEDS };
enum { CLIP_HARD, CLIP_SOFT, NR_CLIPS };

/* what the device takes */
typedef enum {
	SF_S16,
	SF_S24_3,	/* packed, 3 bytes */
	SF_S24_32,	/* 24 bits in the low bytes of a 32-bit word */
	SF_S32,
	SF_F32,
} SampleFmt;

int sf_bytes(SampleFmt f);
int sf_bits(SampleFmt f);

typedef struct {
	int resample_quality, resample_phase, resample_steep;
	int dither, clipping, crossfeed;
	int eq_enabled;
	double eq_preamp;
	double eq_gain[DSP_EQ_BANDS];
} DspSettings;

extern const double dsp_eq_freqs[DSP_EQ_BANDS];

typedef struct Dsp Dsp;

Dsp *dsp_new(void);
void dsp_free(Dsp *d);

/* 0 on success, -1 when the rates differ and no resampler could be made */
int dsp_configure(Dsp *d, int in_rate, int out_rate, int channels, const DspSettings *s);
void dsp_set(Dsp *d, const DspSettings *s);
void dsp_reset(Dsp *d);

/* which stages are changing the signal right now */
enum {
	DSP_GAIN = 1, DSP_EQ = 2, DSP_CROSSFEED = 4, DSP_RESAMPLE = 8,
	DSP_DITHER = 16,
};

/* Runs the chain over @frames of interleaved input.  The result is in an
 * internal buffer valid until the next call; *out_frames may differ from
 * @frames when resampling.  *stages gets a DSP_* mask. */
const double *dsp_process(Dsp *d, const double *in, size_t frames, double gain,
		size_t *out_frames, int *stages);

/* what the resampler still holds (end of the stream) */
const double *dsp_drain(Dsp *d, size_t *out_frames);

/* Round to the device format.  @altered: the samples no longer sit on the
 * source's own grid (a stage ran, or the source had more bits than the
 * device); only then is dither added.  Returns 1 when dither was applied. */
int dsp_quantize(Dsp *d, const double *in, size_t frames, int channels,
		SampleFmt fmt, int altered, void *out);

unsigned long dsp_take_clips(Dsp *d);

#endif
