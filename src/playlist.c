/* Playlists: plain lists kept as .m3u8 files, and smart lists that are
 * worked out from the library each time they are shown. */
#define _GNU_SOURCE
#include "minstrel.h"

#include <dirent.h>
#include <strings.h>
#include <unistd.h>

Playlist **playlists;
int nplaylists;

static char *pl_dir(void)
{
	char *d = xasprintf("%s/playlists", data_dir());

	mkdir_p(d);
	return d;
}

static char *pl_file(const char *name)
{
	char *safe = xstrdup(name);
	char *dir = pl_dir(), *path;

	for (char *p = safe; *p; p++) {
		if (*p == '/')
			*p = '_';
	}
	path = xasprintf("%s/%s.m3u8", dir, safe);
	free(dir);
	free(safe);
	return path;
}

static Playlist *pl_new(const char *name)
{
	Playlist *p = xcalloc(1, sizeof(*p));

	p->name = xstrdup(name);
	playlists = xrealloc(playlists, (nplaylists + 1) * sizeof(Playlist *));
	playlists[nplaylists++] = p;
	return p;
}

Playlist *pl_find(const char *name)
{
	for (int i = 0; i < nplaylists; i++) {
		if (!strcmp(playlists[i]->name, name))
			return playlists[i];
	}
	return NULL;
}

static char *unique_name(const char *name)
{
	char *n = xstrdup(name[0] ? name : "Playlist");

	for (int i = 2; pl_find(n); i++) {
		free(n);
		n = xasprintf("%s %d", name[0] ? name : "Playlist", i);
	}
	return n;
}

Playlist *pl_create(const char *name)
{
	char *n = unique_name(name);
	Playlist *p = pl_new(n);

	free(n);
	p->dirty = true;
	return p;
}

static void smart_save(void)
{
	Str b = { 0 };
	char *path = xasprintf("%s/smart-playlists", data_dir());

	for (int i = 0; i < nplaylists; i++) {
		Playlist *p = playlists[i];

		if (p->smart && !p->builtin)
			str_addf(&b, "%s\t%s\n", p->name, p->query);
	}
	write_file_atomic(path, b.s ? b.s : "", b.len);
	free(path);
	free(b.s);
}

Playlist *pl_create_smart(const char *name, const char *query)
{
	char *n = unique_name(name);
	Playlist *p = pl_new(n);

	free(n);
	p->smart = true;
	p->query = xstrdup(query);
	smart_save();
	return p;
}

void pl_add(Playlist *p, Track *t)
{
	if (p->smart)
		return;
	if (p->n == p->cap) {
		p->cap = p->cap ? p->cap * 2 : 32;
		p->items = xrealloc(p->items, p->cap * sizeof(Track *));
	}
	p->items[p->n++] = t;
	p->dirty = true;
}

void pl_remove_at(Playlist *p, int idx)
{
	if (p->smart || idx < 0 || idx >= p->n)
		return;
	memmove(&p->items[idx], &p->items[idx + 1], (p->n - idx - 1) * sizeof(Track *));
	p->n--;
	p->dirty = true;
}

void pl_move(Playlist *p, int from, int to)
{
	Track *t;

	if (p->smart || from < 0 || from >= p->n || to < 0 || to >= p->n || from == to)
		return;
	t = p->items[from];
	if (from < to)
		memmove(&p->items[from], &p->items[from + 1], (to - from) * sizeof(Track *));
	else
		memmove(&p->items[to + 1], &p->items[to], (from - to) * sizeof(Track *));
	p->items[to] = t;
	p->dirty = true;
}

void pl_rename(Playlist *p, const char *name)
{
	char *old, *n;

	if (p->builtin || !name[0] || !strcmp(p->name, name))
		return;
	old = pl_file(p->name);
	free(p->name);
	p->name = xstrdup("");
	n = unique_name(name);
	free(p->name);
	p->name = n;
	if (p->smart) {
		smart_save();
	} else {
		unlink(old);
		p->dirty = true;
	}
	free(old);
}

void pl_delete(Playlist *p)
{
	if (p->builtin)
		return;
	for (int i = 0; i < nplaylists; i++) {
		if (playlists[i] == p) {
			memmove(&playlists[i], &playlists[i + 1], (nplaylists - i - 1) * sizeof(Playlist *));
			nplaylists--;
			break;
		}
	}
	if (p->smart) {
		smart_save();
	} else {
		char *f = pl_file(p->name);

		unlink(f);
		free(f);
	}
	free(p->name);
	free(p->query);
	free(p->items);
	free(p);
}

static int cmp_cue_order(const void *a, const void *b)
{
	const Track *x = *(Track *const *)a, *y = *(Track *const *)b;
	int r = strcmp(x->path, y->path);

	return r ? r : x->track_no - y->track_no;
}

/* Playlists from elsewhere name an album-sized file as one entry; here a
 * cue sheet makes it several songs.  Put those in its place. */
int pl_expand(void)
{
	Track **cue = NULL;
	Map first = { 0 };	/* path -> position in cue + 1 */
	int ncue = 0, count = 0;

	for (int i = 0; i < lib_ntracks; i++)
		ncue += lib_tracks[i]->is_cue;
	if (!ncue)
		return 0;
	cue = xmalloc(ncue * sizeof(Track *));
	ncue = 0;
	for (int i = 0; i < lib_ntracks; i++) {
		if (lib_tracks[i]->is_cue)
			cue[ncue++] = lib_tracks[i];
	}
	qsort(cue, ncue, sizeof(Track *), cmp_cue_order);
	for (int i = ncue - 1; i >= 0; i--)
		map_put(&first, cue[i]->path, (void *)(intptr_t)(i + 1));
	for (int k = 0; k < nplaylists; k++) {
		Playlist *p = playlists[k];
		Track **old = p->items;
		int n = p->n;
		bool any = false;

		if (p->smart)
			continue;
		for (int i = 0; i < n && !any; i++)
			any = old[i]->placeholder && map_get(&first, old[i]->key);
		if (!any)
			continue;
		p->items = NULL;
		p->n = p->cap = 0;
		for (int i = 0; i < n; i++) {
			int at = old[i]->placeholder ? (int)(intptr_t)map_get(&first, old[i]->key) : 0;

			if (!at) {
				pl_add(p, old[i]);
				continue;
			}
			for (int c = at - 1; c < ncue && !strcmp(cue[c]->path, old[i]->key); c++)
				pl_add(p, cue[c]);
			count++;
		}
		free(old);
		p->dirty = true;
	}
	map_free(&first);
	free(cue);
	return count;
}

static void pl_save(Playlist *p)
{
	Str b = { 0 };
	char *path = pl_file(p->name);

	str_add(&b, "#EXTM3U\n");
	for (int i = 0; i < p->n; i++) {
		str_add(&b, p->items[i]->key);
		str_add(&b, "\n");
	}
	write_file_atomic(path, b.s, b.len);
	free(path);
	free(b.s);
	p->dirty = false;
}

void pl_save_all(void)
{
	for (int i = 0; i < nplaylists; i++) {
		if (playlists[i]->dirty && !playlists[i]->smart)
			pl_save(playlists[i]);
	}
}

/* reads the lines of an m3u-like file into @p; relative names are taken
 * from the file's directory */
static int load_lines(Playlist *p, const char *path, bool own_format)
{
	char *text = read_file(path, NULL);
	char *dir = path_dir(path);
	char *line, *save = NULL;
	int n = 0;

	if (!text) {
		free(dir);
		return -1;
	}
	for (line = strtok_r(text, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
		char *key, *u;

		if (!strncmp(line, "\xEF\xBB\xBF", 3))
			line += 3;
		if (!line[0] || line[0] == '#' || line[0] == '[')
			continue;
		if (!own_format) {
			/* PLS: FileN=path */
			if (!strncasecmp(line, "File", 4) && strchr(line, '='))
				line = strchr(line, '=') + 1;
			else if (!strncasecmp(line, "Title", 5) || !strncasecmp(line, "Length", 6) ||
				 !strncasecmp(line, "NumberOf", 8) || !strncasecmp(line, "Version", 7))
				continue;
			if (!strncmp(line, "file://", 7))
				line += 7;
			if (strstr(line, "://"))
				continue;
			for (char *q = line; *q; q++) {
				if (*q == '\\')
					*q = '/';
			}
		}
		u = to_utf8(line);
		key = u[0] == '/' ? xstrdup(u) : xasprintf("%s/%s", dir, u);
		free(u);
		pl_add(p, lib_find_or_placeholder(key));
		free(key);
		n++;
	}
	free(text);
	free(dir);
	return n;
}

int pl_import_file(const char *path, const char *name)
{
	char *base = NULL;
	Playlist *p;
	int n;

	if (!file_exists(path))
		return -1;
	if (!name) {
		const char *b = path_base(path);
		const char *dot = strrchr(b, '.');

		base = xstrndup(b, dot && dot != b ? (size_t)(dot - b) : strlen(b));
		name = base;
	}
	p = pl_create(name);
	n = load_lines(p, path, false);
	free(base);
	pl_expand();
	return n;
}

int pl_export(Playlist *p, const char *path)
{
	Str b = { 0 };
	Track **items = p->items;
	int n = p->n, r;

	if (p->smart)
		n = pl_smart_fill(p, &items);
	str_add(&b, "#EXTM3U\n");
	for (int i = 0; i < n; i++) {
		Track *t = items[i];

		str_addf(&b, "#EXTINF:%d,%s - %s\n%s\n", t->duration_ms / 1000, t->artist, t->title, t->path);
	}
	r = write_file_atomic(path, b.s, b.len);
	free(b.s);
	if (p->smart)
		free(items);
	return r;
}

int pl_import_cmus(void)
{
	static const char *dirs[] = { "cmusplus", "cmus" };
	const char *home = getenv("HOME");
	int count = 0;

	for (int k = 0; k < 2 && !count; k++) {
		char *dir = xasprintf("%s/.config/%s/playlists", home ? home : "", dirs[k]);
		DIR *d = opendir(dir);
		struct dirent *de;

		while (d && (de = readdir(d))) {
			char *path;
			Playlist *p;

			if (de->d_name[0] == '.')
				continue;
			path = xasprintf("%s/%s", dir, de->d_name);
			if (file_exists(path) && !pl_find(de->d_name)) {
				p = pl_create(de->d_name);
				if (load_lines(p, path, false) <= 0)
					pl_delete(p);
				else
					count++;
			}
			free(path);
		}
		if (d)
			closedir(d);
		free(dir);
	}
	pl_expand();
	pl_save_all();
	return count;
}

/* ---------- searching ---------- */

char **split_words(const char *query, int *n)
{
	char *f = fold_text(query);
	char **w = NULL;
	char *tok, *save = NULL;

	*n = 0;
	for (tok = strtok_r(f, " ", &save); tok; tok = strtok_r(NULL, " ", &save)) {
		w = xrealloc(w, (*n + 1) * sizeof(char *));
		w[(*n)++] = xstrdup(tok);
	}
	free(f);
	return w;
}

void free_words(char **w, int n)
{
	for (int i = 0; i < n; i++)
		free(w[i]);
	free(w);
}

bool track_matches(const Track *t, char **words, int nwords)
{
	for (int i = 0; i < nwords; i++) {
		if (!strstr(t->s_all, words[i]))
			return false;
	}
	return true;
}

/* ---------- smart lists ---------- */

static int cmp_added(const void *a, const void *b)
{
	const Track *x = *(Track *const *)a, *y = *(Track *const *)b;

	if (x->added != y->added)
		return x->added > y->added ? -1 : 1;
	return strcmp(x->path, y->path);
}

static int cmp_played(const void *a, const void *b)
{
	const Track *x = *(Track *const *)a, *y = *(Track *const *)b;

	return x->last_played > y->last_played ? -1 : x->last_played < y->last_played;
}

static int cmp_plays(const void *a, const void *b)
{
	const Track *x = *(Track *const *)a, *y = *(Track *const *)b;

	if (x->plays != y->plays)
		return y->plays - x->plays;
	return x->last_played > y->last_played ? -1 : x->last_played < y->last_played;
}

static int cmp_rating(const void *a, const void *b)
{
	const Track *x = *(Track *const *)a, *y = *(Track *const *)b;

	if (x->rating != y->rating)
		return y->rating - x->rating;
	return strcmp(x->s_artist, y->s_artist);
}

static int cmp_library(const void *a, const void *b)
{
	const Track *x = *(Track *const *)a, *y = *(Track *const *)b;
	int r = strcmp(x->s_artist, y->s_artist);

	if (!r)
		r = strcmp(x->s_album, y->s_album);
	if (!r)
		r = x->disc_no - y->disc_no;
	if (!r)
		r = x->track_no - y->track_no;
	return r ? r : strcmp(x->path, y->path);
}

int pl_smart_fill(Playlist *p, Track ***out)
{
	Track **list = xmalloc((lib_ntracks + 1) * sizeof(Track *));
	char **words = NULL;
	int nwords = 0, n = 0, limit = 0;
	int64_t newest = 0;

	if (!p->builtin)
		words = split_words(p->query ? p->query : "", &nwords);
	if (p->builtin == SMART_RECENTLY_ADDED) {
		for (int i = 0; i < lib_ntracks; i++) {
			if (!lib_tracks[i]->missing && lib_tracks[i]->added > newest)
				newest = lib_tracks[i]->added;
		}
	}
	for (int i = 0; i < lib_ntracks; i++) {
		Track *t = lib_tracks[i];
		bool ok;

		if (t->missing || t->placeholder)
			continue;
		switch (p->builtin) {
		case SMART_RECENTLY_ADDED:
			/* what came in during the fortnight before the newest arrival */
			ok = t->added > newest - 14 * 86400;
			break;
		case SMART_RECENTLY_PLAYED:
			ok = t->last_played > 0;
			break;
		case SMART_MOST_PLAYED:
			ok = t->plays > 0;
			break;
		case SMART_TOP_RATED:
			ok = t->rating >= 4;
			break;
		default:
			ok = nwords > 0 && track_matches(t, words, nwords);
			break;
		}
		if (ok)
			list[n++] = t;
	}
	switch (p->builtin) {
	case SMART_RECENTLY_ADDED:
		qsort(list, n, sizeof(Track *), cmp_added);
		limit = 500;
		break;
	case SMART_RECENTLY_PLAYED:
		qsort(list, n, sizeof(Track *), cmp_played);
		limit = 100;
		break;
	case SMART_MOST_PLAYED:
		qsort(list, n, sizeof(Track *), cmp_plays);
		limit = 25;
		break;
	case SMART_TOP_RATED:
		qsort(list, n, sizeof(Track *), cmp_rating);
		break;
	default:
		qsort(list, n, sizeof(Track *), cmp_library);
		break;
	}
	if (limit && n > limit)
		n = limit;
	free_words(words, nwords);
	*out = list;
	return n;
}

static void add_builtin(const char *name, int kind)
{
	Playlist *p = pl_new(name);

	p->smart = true;
	p->builtin = kind;
}

void pl_init(void)
{
	char *dir, *path, *text;
	DIR *d;
	struct dirent *de;
	bool first_run;
	char **names = NULL;
	int nnames = 0;

	add_builtin("Recently Added", SMART_RECENTLY_ADDED);
	add_builtin("Recently Played", SMART_RECENTLY_PLAYED);
	add_builtin("Top 25 Most Played", SMART_MOST_PLAYED);
	add_builtin("My Top Rated", SMART_TOP_RATED);

	path = xasprintf("%s/smart-playlists", data_dir());
	text = read_file(path, NULL);
	free(path);
	if (text) {
		char *line, *save = NULL;

		for (line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
			char *tab = strchr(line, '\t');
			Playlist *p;

			if (!tab)
				continue;
			*tab = 0;
			if (pl_find(line))
				continue;
			p = pl_new(line);
			p->smart = true;
			p->query = xstrdup(tab + 1);
		}
		free(text);
	}

	dir = xasprintf("%s/playlists", data_dir());
	first_run = !dir_exists(dir);
	mkdir_p(dir);
	d = opendir(dir);
	while (d && (de = readdir(d))) {
		size_t len = strlen(de->d_name);

		if (len > 5 && !strcmp(de->d_name + len - 5, ".m3u8")) {
			names = xrealloc(names, (nnames + 1) * sizeof(char *));
			names[nnames++] = xstrndup(de->d_name, len - 5);
		}
	}
	if (d)
		closedir(d);
	for (int i = 0; i < nnames; i++) {
		for (int j = i + 1; j < nnames; j++) {
			if (strcasecmp(names[i], names[j]) > 0) {
				char *t = names[i];

				names[i] = names[j];
				names[j] = t;
			}
		}
	}
	for (int i = 0; i < nnames; i++) {
		if (!pl_find(names[i])) {
			Playlist *p = pl_new(names[i]);

			path = xasprintf("%s/%s.m3u8", dir, names[i]);
			load_lines(p, path, true);
			p->dirty = false;
			free(path);
		}
		free(names[i]);
	}
	free(names);
	free(dir);
	/* the first start: bring the playlists over from cmus */
	if (first_run)
		pl_import_cmus();
}
