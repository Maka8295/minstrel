#ifndef MINSTREL_AUDIO_H
#define MINSTREL_AUDIO_H

#include "minstrel.h"
#include "dsp.h"

/* ---------- decoder.c ---------- */

typedef struct {
	int rate, channels;
	int bits;		/* significant bits of an integer source; 0: float (lossy) */
} PcmFormat;

typedef struct Decoder Decoder;

/* cue_start / cue_end in 1/75 s cut a section out of the file (0, 0: all) */
Decoder *dec_open(const char *path, int cue_start, int cue_end, char *err, size_t errlen);
const PcmFormat *dec_format(const Decoder *d);
/* frames decoded into *out (interleaved, full scale = 1.0); 0 at the end,
 * negative on error.  *out is valid until the next call. */
int dec_read(Decoder *d, const double **out);
int dec_seek(Decoder *d, int ms);
int64_t dec_position(const Decoder *d);	/* frames since the track start */
void dec_close(Decoder *d);

/* ---------- outputs ---------- */

typedef struct {
	int rate, channels;
	SampleFmt fmt;
	int valid_bits;		/* what the device really resolves */
	char desc[160];
} OutFormat;

typedef struct Output Output;

typedef struct {
	const char *name;
	/* Opens as close to rate/channels/bits as the device allows and
	 * reports what it got. */
	Output *(*open)(const char *device, int rate, int channels, int bits,
			OutFormat *got, char *err, size_t errlen);
	int (*write)(Output *o, const void *data, int frames);	/* blocks; <0: error */
	void (*pause)(Output *o, int on);
	void (*drop)(Output *o);
	void (*drain)(Output *o);
	int (*delay_ms)(Output *o);
	void (*close)(Output *o);
	/* the rate the device itself runs at when the driver knows it and it
	 * may differ from the stream's (a sound server); else NULL */
	int (*device_rate)(Output *o);
} OutputDriver;

extern const OutputDriver out_alsa, out_pipewire, out_file;
/* set while the player wants the device buffer thrown away: a blocked
 * write gives up instead of waiting for room */
extern volatile int out_interrupt;

typedef struct {
	char id[128];		/* what goes into the device setting */
	char label[192];
} OutDevice;
int alsa_list_devices(OutDevice *list, int max);

/* ---------- player.c ---------- */

enum { PLAYER_STOPPED, PLAYER_PLAYING, PLAYER_PAUSED };

/* how the sound gets from the file to the device, for the display */
typedef struct {
	bool active;
	char codec[24];
	PcmFormat src;
	OutFormat out;
	char backend[24];
	int stages;		/* DSP_* */
	double gain_db;		/* ReplayGain applied */
	double volume;
	bool bit_perfect;
	int device_rate;	/* 0: the same as out.rate, or not known */
	unsigned long clips;
} SignalPath;

/* events, delivered to the main thread through SDL */
enum {
	PEV_TRACK_STARTED,	/* data1: Track*, data2: nonzero if it followed on by itself */
	PEV_TRACK_FINISHED,	/* data1: Track* (played to its end) */
	PEV_NEXT_TAKEN,		/* data1: Track*; the decoder moved on to the track given by player_set_next */
	PEV_STOPPED,		/* nothing left to play; data2 nonzero: the device failed */
	PEV_ERROR,		/* data1: malloc'd message */
};
extern uint32_t player_event_type;

void player_init(void);
void player_shutdown(void);
void player_play(Track *t, int start_ms);
void player_load(Track *t, int start_ms);	/* the same, but paused; opens no device yet */
/* what follows gaplessly; NULL: nothing.  Has to be called after every
 * player_play(), player_load() and PEV_NEXT_TAKEN: the decoder waits for the answer. */
void player_set_next(Track *t);
void player_pause(bool on);
void player_stop(void);
void player_seek(int ms);
int player_state(void);
Track *player_track(void);
int player_position_ms(void);
void player_settings_changed(void);	/* cfg was edited */
void player_reopen_output(void);	/* the device settings changed */
void player_get_path(SignalPath *p);
/* for tests: a driver override such as "file:/tmp/out.raw" or "null" */
void player_set_output_override(const char *spec);

#endif
