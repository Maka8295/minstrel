/* What was playing, kept over a restart: the list, the order it is played in,
 * the queue, the song and the place in it.  It comes back paused; the sound
 * device is not touched until somebody presses play. */
#include "app.h"

static bool dirty;
static int64_t last_save;

static char *session_path(void)
{
	return xasprintf("%s/session", data_dir());
}

void session_touch(void)
{
	dirty = true;
}

static bool writable(const Track *t)
{
	return !strchr(t->key, '\n');
}

void session_save(void)
{
	Track *t = app.now ? app.now : app.last;
	Str b = { 0 };
	char *path;
	int n = 0;

	/* nothing was played this time: what was kept before still holds */
	if (!t || !writable(t))
		return;
	str_add(&b, "minstrel-session 1\n");
	str_addf(&b, "track %s\n", t->key);
	str_addf(&b, "position %d\n", app.now ? player_position_ms() : 0);
	str_addf(&b, "order %d\n", app.order_pos);
	if (app.list_name && !strchr(app.list_name, '\n'))
		str_addf(&b, "name %s\n", app.list_name);
	for (int i = 0; i < app.nctx; i++)
		n += !writable(app.ctx[i]);
	if (!n && app.order) {
		/* the list in its own order, each line with the place of the
		 * song that is played at that point */
		str_addf(&b, "list %d\n", app.nctx);
		for (int i = 0; i < app.nctx; i++)
			str_addf(&b, "%d %s\n", app.order[i], app.ctx[i]->key);
	}
	for (int i = 0; i < app.nupnext; i++) {
		if (writable(app.upnext[i]))
			str_addf(&b, "queue %s\n", app.upnext[i]->key);
	}
	path = session_path();
	write_file_atomic(path, b.s, b.len);
	free(path);
	free(b.s);
	dirty = false;
	last_save = now_ms();
}

/* now and then, in case the machine goes down without a goodbye */
void session_autosave(void)
{
	if (dirty && now_ms() - last_save > 300000)
		session_save();
}

static char *next_line(char **p)
{
	char *line = *p, *nl;

	if (!*line)
		return NULL;
	nl = strchr(line, '\n');
	if (nl) {
		*nl = 0;
		*p = nl + 1;
	} else {
		*p = line + strlen(line);
	}
	return line;
}

/* the list as it was saved, less what the library no longer knows */
static void read_list(char **p, int n, int order_pos)
{
	Track **ctx = xcalloc(n + 1, sizeof(Track *));
	int *order = xcalloc(n + 1, sizeof(int)), *place = xmalloc((n + 1) * sizeof(int));
	bool *used = xcalloc(n + 1, sizeof(bool)), good = true;
	int kept = 0, got = 0, pos = 0;

	for (int i = 0; i < n; i++) {
		char *line = next_line(p), *key;

		if (!line) {
			good = false;
			break;
		}
		order[i] = (int)strtol(line, &key, 10);
		if (*key != ' ' || order[i] < 0 || order[i] >= n || used[order[i]]) {
			good = false;
			break;
		}
		used[order[i]] = true;
		place[i] = -1;
		if ((ctx[kept] = lib_find(key + 1)))
			place[i] = kept++;
	}
	if (good && kept) {
		app.ctx = ctx;
		app.nctx = kept;
		app.list_gen++;
		app.order = xmalloc((kept + 1) * sizeof(int));
		for (int i = 0; i < n; i++) {
			if (place[order[i]] < 0)
				continue;
			if (i < order_pos)
				pos++;
			app.order[got++] = place[order[i]];
		}
		app.order_pos = pos < kept ? pos : kept - 1;
	} else {
		free(ctx);
	}
	free(order);
	free(place);
	free(used);
}

/* the list is lost but the song is not: its album will do */
static void album_as_list(Track *t)
{
	Album *a;
	int n;

	lib_albums(&n);
	if (!(a = t->album_ref))
		return;
	app.nctx = a->n;
	app.list_gen++;
	app.ctx = xmalloc(a->n * sizeof(Track *));
	app.order = xmalloc((a->n + 1) * sizeof(int));
	for (int i = 0; i < a->n; i++) {
		app.ctx[i] = a->tracks[i];
		app.order[i] = i;
		if (a->tracks[i] == t)
			app.order_pos = i;
	}
}

/* a session from before the name was kept: a playlist can still be told by
 * its songs */
static void name_list(void)
{
	for (int i = 0; i < nplaylists && !app.list_name; i++) {
		Playlist *p = playlists[i];

		if (!p->smart && p->n == app.nctx && !memcmp(p->items, app.ctx, p->n * sizeof(Track *)))
			app.list_name = xstrdup(p->name);
	}
}

void session_restore(void)
{
	char *path = session_path(), *text = read_file(path, NULL), *p = text, *line;
	Track *t = NULL;
	int position = 0, order_pos = 0;

	free(path);
	if (!text)
		return;
	line = next_line(&p);
	if (!line || strcmp(line, "minstrel-session 1")) {
		free(text);
		return;
	}
	while ((line = next_line(&p))) {
		if (!strncmp(line, "track ", 6)) {
			t = lib_find(line + 6);
		} else if (!strncmp(line, "position ", 9)) {
			position = atoi(line + 9);
		} else if (!strncmp(line, "order ", 6)) {
			order_pos = atoi(line + 6);
		} else if (!strncmp(line, "name ", 5) && !app.list_name) {
			app.list_name = xstrdup(line + 5);
		} else if (!strncmp(line, "list ", 5)) {
			int n = atoi(line + 5);

			if (n > 0 && n < 10000000 && !app.ctx)
				read_list(&p, n, order_pos);
		} else if (!strncmp(line, "queue ", 6)) {
			Track *q = lib_find(line + 6);

			if (q) {
				app.upnext = xrealloc(app.upnext, (app.nupnext + 1) * sizeof(Track *));
				app.upnext[app.nupnext++] = q;
			}
		}
	}
	free(text);
	if (app.nctx)
		name_list();
	/* the song itself may be gone, or on a drive that is not there */
	if (!t || t->missing || !file_exists(t->path))
		return;
	if (!app.nctx)
		album_as_list(t);
	if (position < 0 || (t->duration_ms > 0 && position > t->duration_ms - 1000))
		position = 0;
	load_track(t, position);
}
