/* The library: every track known, its cache on disk, and the scanner. */
#define _GNU_SOURCE
#include "minstrel.h"

#include <dirent.h>
#include <malloc.h>
#include <math.h>
#include <pthread.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

Track **lib_tracks;
int lib_ntracks;
unsigned lib_generation = 1;

static int lib_cap;
static Map by_key;
static bool dirty;
static int64_t last_save;

static Album **albums;
static int nalbums;
static unsigned albums_generation;

static const char *audio_exts[] = {
	"flac", "mp3", "m4a", "aac", "ogg", "oga", "opus", "wav", "wv", "ape",
	"aiff", "aif", "wma", "mpc", "tta", "tak", "dsf", "dff", "mka", "alac", NULL
};

bool is_audio_ext(const char *ext)
{
	for (int i = 0; audio_exts[i]; i++) {
		if (!strcasecmp(ext, audio_exts[i]))
			return true;
	}
	return false;
}

void track_refold(Track *t)
{
	Str all = { 0 };
	char year[16];

	free(t->s_title);
	free(t->s_artist);
	free(t->s_album);
	free(t->s_genre);
	free(t->s_all);
	t->s_title = sort_key(t->title);
	t->s_artist = sort_key(t->artist);
	t->s_album = sort_key(t->album);
	t->s_genre = fold_text(t->genre);
	str_add(&all, t->s_title);
	str_add(&all, " ");
	str_add(&all, t->s_artist);
	str_add(&all, " ");
	str_add(&all, t->s_album);
	str_add(&all, " ");
	if (t->album_artist[0]) {
		char *f = fold_text(t->album_artist);

		str_add(&all, f);
		str_add(&all, " ");
		free(f);
	}
	str_add(&all, t->s_genre);
	if (t->year) {
		snprintf(year, sizeof(year), " %d", t->year);
		str_add(&all, year);
	}
	t->s_all = all.s;
}

static void lib_append(Track *t)
{
	if (lib_ntracks == lib_cap) {
		lib_cap = lib_cap ? lib_cap * 2 : 4096;
		lib_tracks = xrealloc(lib_tracks, lib_cap * sizeof(Track *));
	}
	lib_tracks[lib_ntracks++] = t;
	map_put(&by_key, t->key, t);
}

Track *lib_find(const char *key)
{
	return map_get(&by_key, key);
}

Track *lib_find_or_placeholder(const char *key)
{
	Track *t = lib_find(key);
	const char *tab, *base, *dot;

	if (t)
		return t;
	t = xcalloc(1, sizeof(*t));
	t->key = xstrdup(key);
	tab = strchr(key, '\t');
	t->path = tab ? xstrndup(key, tab - key) : xstrdup(key);
	base = path_base(t->path);
	dot = strrchr(base, '.');
	t->title = xstrndup(base, dot && dot != base ? (size_t)(dot - base) : strlen(base));
	t->artist = xstrdup("");
	t->album = xstrdup("");
	t->album_artist = xstrdup("");
	t->genre = xstrdup("");
	t->codec = xstrdup("");
	t->rg_track = t->rg_album = t->rg_track_peak = t->rg_album_peak = NAN;
	t->missing = true;
	t->placeholder = true;
	t->added = wall_time();
	track_refold(t);
	lib_append(t);
	lib_generation++;
	return t;
}

void lib_mark_dirty(void)
{
	dirty = true;
}

/* ---------- cache file ---------- */

#define SEP '\x1f'

static char *lib_path(void)
{
	return xasprintf("%s/library", data_dir());
}

static void put_field(Str *b, const char *s)
{
	str_add(b, s ? s : "");
	str_addn(b, "\x1f", 1);
}

void lib_save(void)
{
	Str b = { 0 };
	char *path;

	str_add(&b, "minstrel-library 2\n");
	for (int i = 0; i < lib_ntracks; i++) {
		Track *t = lib_tracks[i];

		if (t->placeholder)
			continue;
		put_field(&b, t->key);
		put_field(&b, t->path);
		put_field(&b, t->title);
		put_field(&b, t->artist);
		put_field(&b, t->album);
		put_field(&b, t->album_artist);
		put_field(&b, t->genre);
		put_field(&b, t->codec);
		str_addf(&b, "%d\x1f%d\x1f%d\x1f%d\x1f%d\x1f%d\x1f%d\x1f%d\x1f%d\x1f%d\x1f%d\x1f",
			t->year, t->track_no, t->disc_no, t->cue_start, t->cue_end, t->is_cue,
			t->duration_ms, t->sample_rate, t->bits, t->channels, t->kbps);
		str_addf(&b, "%lld\x1f%lld\x1f%lld\x1f%lld\x1f%d\x1f%d\x1f%d\x1f",
			(long long)t->size, (long long)t->mtime, (long long)t->added,
			(long long)t->last_played, t->plays, t->skips, t->rating);
		str_addf(&b, "%g\x1f%g\x1f%g\x1f%g\x1f%d\n",
			t->rg_track, t->rg_album, t->rg_track_peak, t->rg_album_peak, t->missing);
	}
	path = lib_path();
	write_file_atomic(path, b.s, b.len);
	free(path);
	free(b.s);
	dirty = false;
	last_save = now_ms();
}

void lib_autosave(void)
{
	if (dirty && now_ms() - last_save > 30000)
		lib_save();
}

void lib_load(void)
{
	char *path = lib_path();
	char *text = read_file(path, NULL);
	char *line, *next;
	bool old;

	free(path);
	if (!text)
		return;
	/* version 1 had read some cue sheets in the wrong encoding */
	old = !strncmp(text, "minstrel-library 1\n", 19);
	if (!old && strncmp(text, "minstrel-library 2\n", 19)) {
		free(text);
		return;
	}
	for (line = text + 19; *line; line = next) {
		char *f[32];
		int n = 0;
		char *p = line;
		Track *t;

		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		else
			next = line + strlen(line);
		while (n < 32) {
			char *sep = strchr(p, SEP);

			f[n++] = p;
			if (!sep)
				break;
			*sep = 0;
			p = sep + 1;
		}
		if (n < 31 || lib_find(f[0]))
			continue;
		t = xcalloc(1, sizeof(*t));
		t->key = xstrdup(f[0]);
		t->path = xstrdup(f[1]);
		t->title = xstrdup(f[2]);
		t->artist = xstrdup(f[3]);
		t->album = xstrdup(f[4]);
		t->album_artist = xstrdup(f[5]);
		t->genre = xstrdup(f[6]);
		t->codec = xstrdup(f[7]);
		t->year = atoi(f[8]);
		t->track_no = atoi(f[9]);
		t->disc_no = atoi(f[10]);
		t->cue_start = atoi(f[11]);
		t->cue_end = atoi(f[12]);
		t->is_cue = atoi(f[13]);
		t->duration_ms = atoi(f[14]);
		t->sample_rate = atoi(f[15]);
		t->bits = atoi(f[16]);
		t->channels = atoi(f[17]);
		t->kbps = atoi(f[18]);
		t->size = atoll(f[19]);
		t->mtime = atoll(f[20]);
		t->added = atoll(f[21]);
		t->last_played = atoll(f[22]);
		t->plays = atoi(f[23]);
		t->skips = atoi(f[24]);
		t->rating = atoi(f[25]);
		t->rg_track = strtof(f[26], NULL);
		t->rg_album = strtof(f[27], NULL);
		t->rg_track_peak = strtof(f[28], NULL);
		t->rg_album_peak = strtof(f[29], NULL);
		t->missing = atoi(f[30]);
		if (old && t->is_cue)
			t->mtime = 0;	/* read it again; plays and ratings stay */
		track_refold(t);
		lib_append(t);
	}
	free(text);
	lib_generation++;
	last_save = now_ms();
}

/* ---------- scanner ---------- */

typedef struct {
	int64_t mtime, size;
} Snap;

typedef struct Job {
	char *path;
	int64_t mtime, size;
	CueSheet *cue;		/* external sheet; owned by the scan */
	int cue_file;		/* which FILE of it */
	struct Job *next;
} Job;

typedef struct Result {
	Track *t;
	struct Result *next;
} Result;

static struct {
	pthread_t thread;
	bool running, started;
	volatile bool cancel;
	volatile bool finished;	/* results complete; main applies the rest */
	char root[1024];
	bool root_ok;
	bool again;		/* asked for while one was running */
	char **extra;		/* files outside the folder that playlists use */
	int nextra;
	Map snap;		/* path -> Snap, as of the start */
	Map seen;		/* paths found on disk */
	volatile int count;

	pthread_mutex_t mu;
	pthread_cond_t job_cv, room_cv;
	Job *jobs, *jobs_tail;
	int njobs;
	bool no_more_jobs;
	Result *results, *results_tail;
	CueSheet **sheets;
	int nsheets;
} sc = {
	.mu = PTHREAD_MUTEX_INITIALIZER,
	.job_cv = PTHREAD_COND_INITIALIZER,
	.room_cv = PTHREAD_COND_INITIALIZER,
};

static void push_result(Track *t)
{
	Result *r = xmalloc(sizeof(*r));

	r->t = t;
	r->next = NULL;
	pthread_mutex_lock(&sc.mu);
	if (sc.results_tail)
		sc.results_tail->next = r;
	else
		sc.results = r;
	sc.results_tail = r;
	pthread_mutex_unlock(&sc.mu);
	sc.count++;
}

static void set(char **dst, const char *s)
{
	free(*dst);
	*dst = xstrdup(s ? s : "");
}

/* The first of the sheet's tracks that belong to this file, or -1 when the
 * sheet does not describe it: single songs are sometimes tagged with the
 * sheet of their whole album.  Where the times start over, what came before
 * is another file's (sides of an LP listed under one FILE line). */
static int cue_first(const Track *base, const CueFile *f)
{
	int total_cf = (int)((int64_t)base->duration_ms * 75 / 1000);
	int first = 0;

	for (int i = 1; i < f->n; i++) {
		if (f->tracks[i].start < f->tracks[i - 1].start)
			first = i;
	}
	if (f->n - first < 2 || f->tracks[f->n - 1].start >= total_cf)
		return -1;
	return first;
}

/* turn one probed file into the tracks of a cue sheet's FILE entry */
static void emit_cue_tracks(Track *base, const CueSheet *c, const CueFile *f, int first)
{
	int total_cf = (int)((int64_t)base->duration_ms * 75 / 1000);

	for (int i = first; i < f->n; i++) {
		const CueTrack *ct = &f->tracks[i];
		Track *t = xcalloc(1, sizeof(*t));
		int end = i + 1 < f->n ? f->tracks[i + 1].start : 0;

		*t = *base;
		t->key = xasprintf("%s\t%02d", base->path, ct->number);
		t->path = xstrdup(base->path);
		t->codec = xstrdup(base->codec);
		t->title = xstrdup(ct->title && ct->title[0] ? ct->title : "");
		if (!t->title[0]) {
			free(t->title);
			t->title = xasprintf("Track %d", ct->number);
		}
		t->artist = xstrdup(ct->performer && ct->performer[0] ? ct->performer :
				c->performer && c->performer[0] ? c->performer : base->artist);
		t->album = xstrdup(c->title && c->title[0] ? c->title : base->album);
		t->album_artist = xstrdup(c->performer && c->performer[0] ? c->performer : base->album_artist);
		t->genre = xstrdup(c->genre && c->genre[0] ? c->genre : base->genre);
		if (c->date && atoi(c->date) > 0)
			t->year = atoi(c->date);
		t->track_no = ct->number;
		t->is_cue = true;
		t->cue_start = ct->start;
		t->cue_end = end;
		t->duration_ms = (int)((int64_t)((end ? end : total_cf) - ct->start) * 1000 / 75);
		if (t->duration_ms < 0)
			t->duration_ms = 0;
		t->s_title = t->s_artist = t->s_album = t->s_genre = t->s_all = NULL;
		/* gain tags of the whole file describe the album */
		t->rg_track = base->rg_album;
		t->rg_track_peak = base->rg_album_peak;
		push_result(t);
	}
}

static void run_job(Job *j)
{
	char *embedded = NULL;
	bool cut = false;
	Track *t = probe_file(j->path, &embedded);

	if (!t) {
		free(embedded);
		return;
	}
	t->mtime = j->mtime;
	t->size = j->size;
	if (j->cue) {
		const CueFile *f = &j->cue->files[j->cue_file];
		int first = cue_first(t, f);

		if (first >= 0) {
			emit_cue_tracks(t, j->cue, f, first);
			cut = true;
		}
	} else if (embedded) {
		CueSheet *c = cue_parse(embedded);
		int first = c->n ? cue_first(t, &c->files[0]) : -1;

		if (first >= 0) {
			if (!c->title || !c->title[0])
				set(&c->title, t->album);
			if (!c->performer || !c->performer[0])
				set(&c->performer, t->album_artist[0] ? t->album_artist : t->artist);
			emit_cue_tracks(t, c, &c->files[0], first);
			cut = true;
		}
		cue_free(c);
	}
	free(embedded);
	if (!cut) {
		push_result(t);
		return;
	}
	track_free_strings(t);
	free(t);
}

static void *worker_main(void *arg)
{
	(void)arg;
	for (;;) {
		Job *j;

		pthread_mutex_lock(&sc.mu);
		while (!sc.jobs && !sc.no_more_jobs)
			pthread_cond_wait(&sc.job_cv, &sc.mu);
		j = sc.jobs;
		if (!j) {
			pthread_mutex_unlock(&sc.mu);
			return NULL;
		}
		sc.jobs = j->next;
		if (!sc.jobs)
			sc.jobs_tail = NULL;
		sc.njobs--;
		pthread_cond_signal(&sc.room_cv);
		pthread_mutex_unlock(&sc.mu);
		if (!sc.cancel)
			run_job(j);
		free(j->path);
		free(j);
	}
}

static void add_job(const char *path, int64_t mtime, int64_t size, CueSheet *cue, int cue_file)
{
	Job *j = xcalloc(1, sizeof(*j));

	j->path = xstrdup(path);
	j->mtime = mtime;
	j->size = size;
	j->cue = cue;
	j->cue_file = cue_file;
	pthread_mutex_lock(&sc.mu);
	while (sc.njobs > 256 && !sc.cancel)
		pthread_cond_wait(&sc.room_cv, &sc.mu);
	if (sc.jobs_tail)
		sc.jobs_tail->next = j;
	else
		sc.jobs = j;
	sc.jobs_tail = j;
	sc.njobs++;
	pthread_cond_signal(&sc.job_cv);
	pthread_mutex_unlock(&sc.mu);
}

typedef struct {
	char *name;
	int64_t mtime, size;
	CueSheet *cue;
	int cue_file;
	int64_t cue_mtime;
} Entry;

static int entry_cmp(const void *a, const void *b)
{
	return strcmp(((const Entry *)a)->name, ((const Entry *)b)->name);
}

/* the audio file a cue sheet's FILE line means: the extension is often wrong */
static Entry *cue_target(Entry *files, int n, const char *name)
{
	const char *dot = strrchr(name, '.');
	size_t stem = dot ? (size_t)(dot - name) : strlen(name);

	for (int i = 0; i < n; i++) {
		if (!strcmp(files[i].name, name))
			return &files[i];
	}
	for (int i = 0; i < n; i++) {
		const char *d = strrchr(files[i].name, '.');

		if (d && (size_t)(d - files[i].name) == stem && !strncasecmp(files[i].name, name, stem))
			return &files[i];
	}
	return NULL;
}

static void scan_dir(const char *dir, int depth)
{
	DIR *d = opendir(dir);
	struct dirent *de;
	Entry *files = NULL;
	char **subdirs = NULL, **cues = NULL;
	int nfiles = 0, nsub = 0, ncues = 0;

	if (!d || depth > 32) {
		if (d)
			closedir(d);
		return;
	}
	while ((de = readdir(d)) && !sc.cancel) {
		char *full;
		struct stat st;

		/* hidden, but not "...And Oceans" */
		if (de->d_name[0] == '.' && (de->d_name[1] != '.' || !de->d_name[2]))
			continue;
		full = xasprintf("%s/%s", dir, de->d_name);
		if (stat(full, &st)) {
			free(full);
			continue;
		}
		if (S_ISDIR(st.st_mode)) {
			subdirs = xrealloc(subdirs, (nsub + 1) * sizeof(char *));
			subdirs[nsub++] = full;
			continue;
		}
		if (S_ISREG(st.st_mode)) {
			const char *ext = path_ext(de->d_name);

			if (!strcasecmp(ext, "cue")) {
				cues = xrealloc(cues, (ncues + 1) * sizeof(char *));
				cues[ncues++] = full;
				continue;
			}
			if (is_audio_ext(ext)) {
				files = xrealloc(files, (nfiles + 1) * sizeof(Entry));
				memset(&files[nfiles], 0, sizeof(Entry));
				files[nfiles].name = xstrdup(de->d_name);
				files[nfiles].mtime = st.st_mtime;
				files[nfiles].size = st.st_size;
				nfiles++;
			}
		}
		free(full);
	}
	closedir(d);

	/* sheets that cut one file into several tracks */
	for (int i = 0; i < ncues && nfiles; i++) {
		struct stat st;
		char *text = read_file(cues[i], NULL);
		CueSheet *c;
		bool used = false;

		if (!text)
			continue;
		c = cue_parse(text);
		free(text);
		stat(cues[i], &st);
		for (int k = 0; k < c->n; k++) {
			Entry *e;

			if (c->files[k].n < 2)
				continue;
			e = cue_target(files, nfiles, path_base(c->files[k].file));
			if (e && !e->cue) {
				e->cue = c;
				e->cue_file = k;
				e->cue_mtime = st.st_mtime;
				used = true;
			}
		}
		if (used) {
			pthread_mutex_lock(&sc.mu);
			sc.sheets = xrealloc(sc.sheets, (sc.nsheets + 1) * sizeof(CueSheet *));
			sc.sheets[sc.nsheets++] = c;
			pthread_mutex_unlock(&sc.mu);
		} else {
			cue_free(c);
		}
	}

	if (nfiles)
		qsort(files, nfiles, sizeof(Entry), entry_cmp);
	for (int i = 0; i < nfiles && !sc.cancel; i++) {
		Entry *e = &files[i];
		char *full = xasprintf("%s/%s", dir, e->name);
		int64_t mtime = e->mtime > e->cue_mtime ? e->mtime : e->cue_mtime;
		Snap *s = map_get(&sc.snap, full);

		map_put(&sc.seen, full, (void *)1);
		if (!s || s->mtime != mtime || s->size != e->size)
			add_job(full, mtime, e->size, e->cue, e->cue_file);
		free(full);
	}
	for (int i = 0; i < nfiles; i++)
		free(files[i].name);
	free(files);
	for (int i = 0; i < ncues; i++)
		free(cues[i]);
	free(cues);
	for (int i = 0; i < nsub; i++) {
		if (!sc.cancel)
			scan_dir(subdirs[i], depth + 1);
		free(subdirs[i]);
	}
	free(subdirs);
}

static void *scan_main(void *arg)
{
	pthread_t workers[8];
	int nworkers = (int)sysconf(_SC_NPROCESSORS_ONLN);

	(void)arg;
	if (nworkers > 8)
		nworkers = 8;
	if (nworkers < 1)
		nworkers = 1;
	for (int i = 0; i < nworkers; i++)
		pthread_create(&workers[i], NULL, worker_main, NULL);
	sc.root_ok = dir_exists(sc.root);
	if (sc.root_ok)
		scan_dir(sc.root, 0);
	for (int i = 0; i < sc.nextra && !sc.cancel; i++) {
		struct stat st;

		if (map_get(&sc.seen, sc.extra[i]) || stat(sc.extra[i], &st) || !S_ISREG(st.st_mode))
			continue;
		map_put(&sc.seen, sc.extra[i], (void *)1);
		if (!map_get(&sc.snap, sc.extra[i]))
			add_job(sc.extra[i], st.st_mtime, st.st_size, NULL, 0);
	}
	pthread_mutex_lock(&sc.mu);
	sc.no_more_jobs = true;
	pthread_cond_broadcast(&sc.job_cv);
	pthread_mutex_unlock(&sc.mu);
	for (int i = 0; i < nworkers; i++)
		pthread_join(workers[i], NULL);
	sc.finished = true;
	return NULL;
}

void lib_scan_start(void)
{
	size_t n;

	if (sc.running) {
		sc.again = true;
		return;
	}
	if (!cfg.music_dir[0])
		return;
	sc.again = false;
	snprintf(sc.root, sizeof(sc.root), "%s", cfg.music_dir);
	n = strlen(sc.root);
	while (n > 1 && sc.root[n - 1] == '/')
		sc.root[--n] = 0;
	for (int i = 0; i < lib_ntracks; i++) {
		Track *t = lib_tracks[i];
		Snap *s;

		if (t->placeholder || t->missing || map_get(&sc.snap, t->path))
			continue;
		s = xmalloc(sizeof(*s));
		s->mtime = t->mtime;
		s->size = t->size;
		map_put(&sc.snap, t->path, s);
	}
	for (int i = 0; i < nplaylists; i++) {
		for (int k = 0; k < playlists[i]->n; k++) {
			Track *t = playlists[i]->items[k];

			if (!strncmp(t->path, sc.root, n) && t->path[n] == '/')
				continue;
			if ((sc.nextra & (sc.nextra + 1)) == 0)
				sc.extra = xrealloc(sc.extra, (sc.nextra + 1) * 2 * sizeof(char *));
			sc.extra[sc.nextra++] = xstrdup(t->path);
		}
	}
	sc.cancel = false;
	sc.finished = false;
	sc.no_more_jobs = false;
	sc.count = 0;
	sc.running = true;
	sc.started = true;
	pthread_create(&sc.thread, NULL, scan_main, NULL);
}

bool lib_scanning(void)
{
	return sc.running;
}

int lib_scan_progress(void)
{
	return sc.count;
}

/* a scanned track replaces what was known under the same key, keeping the
 * play statistics */
static void merge(Track *r)
{
	Track *old = lib_find(r->key);

	if (!old) {
		r->added = wall_time();
		track_refold(r);
		lib_append(r);
		return;
	}
	r->added = old->added ? old->added : wall_time();
	r->last_played = old->last_played;
	r->plays = old->plays;
	r->skips = old->skips;
	r->rating = old->rating;
	r->album_ref = old->album_ref;
	track_free_strings(old);
	*old = *r;
	old->missing = false;
	old->placeholder = false;
	track_refold(old);
	free(r);
}

static void scan_finish(void)
{
	pthread_join(sc.thread, NULL);
	if (sc.root_ok && !sc.cancel) {
		for (int i = 0; i < lib_ntracks; i++) {
			Track *t = lib_tracks[i];
			bool seen = map_get(&sc.seen, t->path) != NULL;

			if (!t->placeholder && t->missing == seen) {
				t->missing = !seen;
				dirty = true;
			}
		}
	}
	for (size_t i = 0; i < sc.snap.cap; i++)
		free(sc.snap.vals[i]);
	map_free(&sc.snap);
	map_free(&sc.seen);
	for (int i = 0; i < sc.nsheets; i++)
		cue_free(sc.sheets[i]);
	free(sc.sheets);
	sc.sheets = NULL;
	sc.nsheets = 0;
	for (int i = 0; i < sc.nextra; i++)
		free(sc.extra[i]);
	sc.nextra = 0;
	sc.running = false;
	lib_generation++;
	/* the C library keeps what eight threads once needed; give it back */
	malloc_trim(0);
	if (sc.again && !sc.cancel)
		lib_scan_start();
}

bool lib_pump(void)
{
	Result *r;
	bool changed = false;
	bool finished = sc.finished;	/* read before draining */

	if (!sc.running)
		return false;
	pthread_mutex_lock(&sc.mu);
	r = sc.results;
	sc.results = sc.results_tail = NULL;
	pthread_mutex_unlock(&sc.mu);
	while (r) {
		Result *next = r->next;

		merge(r->t);
		free(r);
		r = next;
		changed = true;
	}
	if (changed) {
		dirty = true;
		lib_generation++;
	}
	if (finished) {
		scan_finish();
		changed = true;
	}
	return changed;
}

void lib_shutdown(void)
{
	if (sc.running) {
		sc.cancel = true;
		pthread_mutex_lock(&sc.mu);
		pthread_cond_broadcast(&sc.room_cv);
		pthread_mutex_unlock(&sc.mu);
		while (!sc.finished)
			usleep(10000);
		lib_pump();
	}
	if (dirty)
		lib_save();
}

void lib_init(void)
{
}

/* ---------- albums ---------- */

static int track_order_cmp(const void *a, const void *b)
{
	const Track *x = *(Track *const *)a, *y = *(Track *const *)b;

	if (x->disc_no != y->disc_no)
		return x->disc_no - y->disc_no;
	if (x->track_no != y->track_no)
		return x->track_no - y->track_no;
	return strcmp(x->path, y->path);
}

Album **lib_albums(int *n)
{
	Map groups = { 0 };
	Str key = { 0 };

	if (albums_generation == lib_generation) {
		*n = nalbums;
		return albums;
	}
	for (int i = 0; i < nalbums; i++) {
		Album *a = albums[i];

		free(a->title);
		free(a->artist);
		free(a->s_title);
		free(a->s_artist);
		free(a->s_all);
		free(a->genre);
		free(a->tracks);
		free(a);
	}
	nalbums = 0;
	for (int i = 0; i < lib_ntracks; i++) {
		Track *t = lib_tracks[i];
		Album *a;
		char *dir;

		t->album_ref = NULL;
		if (t->missing || t->placeholder)
			continue;
		dir = path_dir(t->path);
		key.len = 0;
		str_add(&key, t->s_album);
		str_add(&key, "\x1f");
		if (t->album[0] && t->album_artist[0]) {
			char *f = fold_text(t->album_artist);

			str_add(&key, f);
			free(f);
		} else {
			str_add(&key, dir);
		}
		a = map_get(&groups, key.s);
		if (!a) {
			a = xcalloc(1, sizeof(*a));
			a->title = xstrdup(t->album[0] ? t->album : path_base(dir));
			a->artist = xstrdup(t->album_artist[0] ? t->album_artist : t->artist);
			a->genre = xstrdup(t->genre);
			map_put(&groups, key.s, a);
			albums = xrealloc(albums, (nalbums + 1) * sizeof(Album *));
			albums[nalbums++] = a;
		} else if (!t->album_artist[0] && strcmp(a->artist, t->artist) &&
			   strcmp(a->artist, "Various Artists")) {
			/* no album artist and the track artists differ */
			bool tagged = false;

			for (int k = 0; k < a->n; k++)
				tagged |= a->tracks[k]->album_artist[0] != 0;
			if (!tagged) {
				free(a->artist);
				a->artist = xstrdup("Various Artists");
			}
		}
		if ((a->n & (a->n + 1)) == 0)
			a->tracks = xrealloc(a->tracks, (a->n + 1) * 2 * sizeof(Track *));
		a->tracks[a->n++] = t;
		a->duration_s += t->duration_ms / 1000;
		if (t->year > a->year)
			a->year = t->year;
		if (t->added > a->added)
			a->added = t->added;
		t->album_ref = a;
		free(dir);
	}
	for (int i = 0; i < nalbums; i++) {
		Album *a = albums[i];
		Str all = { 0 };

		if (!a->artist[0]) {
			free(a->artist);
			a->artist = xstrdup("Unknown Artist");
		}
		qsort(a->tracks, a->n, sizeof(Track *), track_order_cmp);
		a->s_title = sort_key(a->title);
		a->s_artist = sort_key(a->artist);
		str_add(&all, a->s_title);
		str_add(&all, " ");
		str_add(&all, a->s_artist);
		a->s_all = all.s;
	}
	map_free(&groups);
	free(key.s);
	albums_generation = lib_generation;
	*n = nalbums;
	return albums;
}
