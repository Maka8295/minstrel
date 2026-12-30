/*
 * Minstrel - a music player
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 2 of the License, or (at your
 * option) any later version.
 */
#ifndef MINSTREL_H
#define MINSTREL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define APP_NAME "Minstrel"
#define APP_VERSION "0.3.0"

/* ---------- util.c ---------- */

void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t sz);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);
char *xasprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

typedef struct {
	char *s;
	size_t len, cap;
} Str;
void str_add(Str *b, const char *s);
void str_addn(Str *b, const char *s, size_t n);
void str_addf(Str *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

int utf8_next(const char **p);		/* decodes one code point, advances */
int utf8_put(char *out, int cp);	/* returns bytes written (no NUL) */
bool utf8_valid(const char *s);
/* lower case, accents stripped, full-width forms narrowed: for sorting and
 * searching.  Returns a new string. */
char *fold_text(const char *s);
/* like fold_text, and drops a leading "the " */
char *sort_key(const char *s);
/* bytes in some legacy encoding (Shift-JIS, Latin-1) to UTF-8 */
char *to_utf8(const char *s);

const char *path_base(const char *path);
const char *path_ext(const char *path);	/* without the dot, "" if none */
char *path_dir(const char *path);
bool file_exists(const char *path);
bool dir_exists(const char *path);
int mkdir_p(const char *path);
char *read_file(const char *path, size_t *len);
int write_file_atomic(const char *path, const char *data, size_t len);

int64_t now_ms(void);			/* monotonic */
int64_t wall_time(void);		/* seconds since the epoch */
void fmt_time(char *buf, size_t n, int ms);
void fmt_count(char *buf, size_t n, long v);	/* 12,345 */
void fmt_span(char *buf, size_t n, double seconds);	/* "3.4 days" */
void fmt_size(char *buf, size_t n, double bytes);

/* string -> pointer map */
typedef struct {
	char **keys;
	void **vals;
	size_t cap, n;
} Map;
void *map_get(const Map *m, const char *key);
void map_put(Map *m, const char *key, void *val);	/* key is copied */
void map_free(Map *m);

const char *config_dir(void);
const char *data_dir(void);

/* ---------- library ---------- */

typedef struct Track {
	char *key;		/* path, or path + '\t' + number for a cue track */
	char *path;
	char *title, *artist, *album, *album_artist, *genre, *codec;
	/* folded copies for sorting and searching */
	char *s_title, *s_artist, *s_album, *s_genre, *s_all;
	int year, track_no, disc_no;
	int cue_start, cue_end;	/* in 1/75 s; cue_end 0: until the end */
	bool is_cue;
	int duration_ms;
	int sample_rate, bits, channels, kbps;
	int64_t size, mtime;
	int64_t added, last_played;
	int plays, skips, rating;
	/* ReplayGain; NAN when there is no tag */
	float rg_track, rg_album, rg_track_peak, rg_album_peak;
	bool missing;		/* the file was not found by the last scan */
	bool placeholder;	/* known only by name (from a playlist) */
	struct Album *album_ref;
} Track;

typedef struct Album {
	char *title, *artist;	/* display */
	char *s_title, *s_artist;
	char *s_all;
	int year;
	Track **tracks;
	int n;
	int duration_s;
	int64_t added;
	char *genre;
} Album;

extern Track **lib_tracks;	/* everything known, including missing files */
extern int lib_ntracks;
extern unsigned lib_generation;	/* bumped whenever the above changes */

void lib_init(void);
void lib_load(void);
void lib_save(void);
void lib_mark_dirty(void);
void lib_autosave(void);
Track *lib_find(const char *key);
Track *lib_find_or_placeholder(const char *key);
void lib_scan_start(void);
bool lib_scanning(void);
int lib_scan_progress(void);
bool lib_pump(void);		/* take results from the scanner; true if changed */
void lib_shutdown(void);
/* albums of the present tracks; rebuilt when the library changed */
Album **lib_albums(int *n);
void track_refold(Track *t);
bool is_audio_ext(const char *ext);

/* ---------- probe.c ---------- */

typedef struct CueTrack {
	int number;
	char *title, *performer;
	int start;		/* 1/75 s */
} CueTrack;

typedef struct CueFile {
	char *file;		/* as written in the sheet */
	CueTrack *tracks;
	int n;
} CueFile;

typedef struct CueSheet {
	char *title, *performer, *genre, *date;
	CueFile *files;
	int n;
} CueSheet;

CueSheet *cue_parse(const char *text);
void cue_free(CueSheet *c);

/* Reads tags and format into a new Track (path, strings and numbers only).
 * *embedded_cue gets a cue sheet stored in the tags, if any. */
Track *probe_file(const char *path, char **embedded_cue);
void track_free_strings(Track *t);

/* ---------- settings ---------- */

#define EQ_BANDS 10

enum { RG_OFF, RG_TRACK, RG_ALBUM, NR_RG };
enum { REPEAT_OFF, REPEAT_ALL, REPEAT_ONE };

enum {
	COL_STATUS, COL_NO, COL_TITLE, COL_TIME, COL_ARTIST, COL_ALBUM, COL_GENRE,
	COL_YEAR, COL_RATING, COL_PLAYS, COL_LAST_PLAYED, COL_ADDED, COL_QUALITY,
	NR_COLS
};

typedef struct {
	char music_dir[1024];
	char backend[16];	/* auto, pipewire, alsa */
	char device[128];	/* ALSA device name, or PipeWire target; "" default */
	int out_rate;		/* 0: follow the track */
	int out_bits;		/* 0: the widest the device takes */
	int pw_switch_rate;	/* ask PipeWire to run the device at our rate */
	int buffer_ms;
	int resample_quality, resample_phase, resample_steep;
	int dither, clipping, crossfeed;
	int eq_enabled;
	double eq_preamp, eq_gain[EQ_BANDS];
	int rg_mode;
	double rg_preamp;
	int rg_limit;		/* lower the gain so that the peak never clips */
	double volume;		/* 0..1 */
	int shuffle, repeat;
	double ui_scale;
	int col_w[NR_COLS];
	int col_on[NR_COLS];
	int sort_col, sort_desc;
	int album_sort;
	int win_w, win_h;
	int sidebar_art;
	int simple;		/* the simple player instead of the library */
	int simple_list;	/* it shows the whole playlist, not only the album */
} Settings;

extern Settings cfg;
void config_defaults(void);
void config_load(void);
void config_save(void);

/* ---------- playlists ---------- */

typedef struct Playlist {
	char *name;
	Track **items;
	int n, cap;
	bool smart;
	char *query;		/* smart: search words */
	int builtin;		/* smart: one of the fixed lists below */
	bool dirty;
} Playlist;

enum { SMART_NONE, SMART_RECENTLY_ADDED, SMART_RECENTLY_PLAYED, SMART_MOST_PLAYED, SMART_TOP_RATED };

extern Playlist **playlists;
extern int nplaylists;

void pl_init(void);
void pl_save_all(void);
Playlist *pl_find(const char *name);
Playlist *pl_create(const char *name);		/* makes the name unique */
Playlist *pl_create_smart(const char *name, const char *query);
void pl_rename(Playlist *p, const char *name);
void pl_delete(Playlist *p);
void pl_add(Playlist *p, Track *t);
void pl_remove_at(Playlist *p, int idx);
void pl_move(Playlist *p, int from, int to);
int pl_import_file(const char *path, const char *name);	/* tracks added, -1 on error */
int pl_export(Playlist *p, const char *path);
int pl_import_cmus(void);
int pl_expand(void);		/* entries for files that were split by a cue sheet */
/* fills *out with the tracks a smart list currently holds */
int pl_smart_fill(Playlist *p, Track ***out);
bool track_matches(const Track *t, char **words, int nwords);
char **split_words(const char *query, int *n);	/* folded; free with free_words */
void free_words(char **w, int n);

#endif
