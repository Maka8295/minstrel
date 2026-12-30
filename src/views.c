/* What fills the middle of the window: the song table, the album grid,
 * the artist and genre browsers, a playlist, the Up Next queue. */
#include "app.h"

#include <math.h>
#include <time.h>

enum {
	ID_TABLE_SCROLL = 2100, ID_GRID_SCROLL, ID_PANE_SCROLL, ID_GROUP_SCROLL,
	ID_TRACK_MENU = 2200, ID_HEADER_MENU, ID_ALBUM_SORT,
	ID_COL_RESIZE = 2300,
};

enum {
	TM_PLAY = 1, TM_PLAY_ALBUM, TM_PLAY_NEXT, TM_QUEUE, TM_ADD_TO, TM_NEW_PL, TM_INFO, TM_RATE,
	TM_REMOVE, TM_SHOW_ALBUM, TM_SHOW_ARTIST, TM_SHOW_FILE, TM_TOGGLE_COL,
};

#define HEAD_H 46.0f
#define COLHEAD_H 26.0f
#define PANE_W 236.0f
#define COVER (group_narrow ? 84.0f : 150.0f)
#define BLOCK_HEAD 58.0f

static const char *col_names[NR_COLS] = {
	"", "#", "Name", "Time", "Artist", "Album", "Genre", "Year", "Rating", "Plays",
	"Last Played", "Date Added", "Quality"
};

typedef struct {
	int first, n;
	Album *album;
	float y, h;
} Block;

static Block *blocks;
static int nblocks;
static float group_h;
static bool group_narrow;
/* what a context menu acts on */
static Track **menu_tracks;
static int nmenu_tracks;
static int collapse_row = -1;

/* ---------- sorting ---------- */

static int sort_col, sort_desc;

/* text order with the blanks (missing tags) after everything else */
static int cmp_str(const char *a, const char *b)
{
	if (!a[0] || !b[0])
		return !a[0] - !b[0];
	return strcmp(a, b);
}

static int cmp_album_order(const Track *a, const Track *b)
{
	int r = cmp_str(a->s_album, b->s_album);

	if (r)
		return r;
	if (a->disc_no != b->disc_no)
		return a->disc_no - b->disc_no;
	if (a->track_no != b->track_no)
		return a->track_no - b->track_no;
	r = strcmp(a->s_title, b->s_title);
	return r ? r : strcmp(a->path, b->path);
}

static int cmp_artist_order(const Track *a, const Track *b)
{
	int r = cmp_str(a->s_artist, b->s_artist);

	return r ? r : cmp_album_order(a, b);
}

static int cmp_i64(int64_t a, int64_t b)
{
	return a < b ? -1 : a > b;
}

static int cmp_tracks(const Track *a, const Track *b)
{
	int r = 0;

	switch (sort_col) {
	case COL_TITLE:
		r = strcmp(a->s_title, b->s_title);
		break;
	case COL_TIME:
		r = a->duration_ms - b->duration_ms;
		break;
	case COL_ALBUM:
	case COL_NO:
		r = cmp_album_order(a, b);
		break;
	case COL_GENRE:
		r = cmp_str(a->s_genre, b->s_genre);
		break;
	case COL_YEAR:
		r = a->year - b->year;
		break;
	case COL_RATING:
		r = a->rating - b->rating;
		break;
	case COL_PLAYS:
		r = a->plays - b->plays;
		break;
	case COL_LAST_PLAYED:
		r = cmp_i64(a->last_played, b->last_played);
		break;
	case COL_ADDED:
		r = cmp_i64(a->added, b->added);
		break;
	case COL_QUALITY:
		r = a->bits != b->bits ? a->bits - b->bits :
			a->sample_rate != b->sample_rate ? a->sample_rate - b->sample_rate : a->kbps - b->kbps;
		break;
	default:
		break;
	}
	if (sort_desc && sort_col != COL_ARTIST)
		r = -r;
	if (sort_desc && sort_col == COL_ARTIST) {
		/* artists backwards, their albums still in order */
		r = cmp_str(a->s_artist, b->s_artist);
		if (a->s_artist[0] && b->s_artist[0])
			r = -r;
	}
	return r ? r : cmp_artist_order(a, b);
}

typedef struct {
	Track *t;
	int idx;
} RowPair;

static int cmp_pairs(const void *a, const void *b)
{
	return cmp_tracks(((const RowPair *)a)->t, ((const RowPair *)b)->t);
}

static int cmp_albums_of(const Album *a, const Album *b)
{
	int r;

	if (a == b)
		return 0;
	if (!a || !b)
		return a ? 1 : -1;
	r = cmp_str(a->s_artist, b->s_artist);
	if (r)
		return r;
	if (a->year != b->year)
		return a->year - b->year;
	r = strcmp(a->s_title, b->s_title);
	return r ? r : (a < b ? -1 : 1);
}

static int cmp_group(const void *x, const void *y)
{
	const Track *a = ((const RowPair *)x)->t, *b = ((const RowPair *)y)->t;
	int r = cmp_albums_of(a->album_ref, b->album_ref);

	if (r)
		return r;
	if (a->disc_no != b->disc_no)
		return a->disc_no - b->disc_no;
	if (a->track_no != b->track_no)
		return a->track_no - b->track_no;
	return strcmp(a->path, b->path);
}

static int album_sort;

static int cmp_album_ptrs(const void *x, const void *y)
{
	const Album *a = *(Album *const *)x, *b = *(Album *const *)y;
	int r = 0;

	switch (album_sort) {
	case 1:
		r = strcmp(a->s_title, b->s_title);
		break;
	case 2:
		r = b->year - a->year;
		break;
	case 3:
		r = -cmp_i64(a->added, b->added);
		break;
	}
	return r ? r : cmp_albums_of(a, b);
}

static int cmp_pane(const void *a, const void *b)
{
	return strcmp(((const PaneItem *)a)->key, ((const PaneItem *)b)->key);
}

const char *track_artist_key(const Track *t)
{
	return t->album_ref ? t->album_ref->s_artist : t->s_artist;
}

static const char *pane_key(const Track *t)
{
	return app.source == SRC_GENRES ? t->s_genre : track_artist_key(t);
}

static const char *pane_name(const Track *t)
{
	if (app.source == SRC_GENRES)
		return t->genre[0] ? t->genre : "Unknown Genre";
	if (t->album_ref)
		return t->album_ref->artist;
	return t->artist[0] ? t->artist : "Unknown Artist";
}

/* ---------- building the rows ---------- */

static void layout_blocks(void)
{
	float y = 16;

	nblocks = 0;
	for (int i = 0; i < app.nrows;) {
		Album *a = app.rows[i]->album_ref;
		int j = i;
		Block *b;

		while (j < app.nrows && app.rows[j]->album_ref == a)
			j++;
		blocks = xrealloc(blocks, (nblocks + 1) * sizeof(Block));
		b = &blocks[nblocks++];
		b->first = i;
		b->n = j - i;
		b->album = a;
		b->y = y;
		b->h = fmaxf(COVER + 8, BLOCK_HEAD + b->n * ROW_H) + 30;
		y += b->h;
		i = j;
	}
	group_h = y;
}

void rebuild_rows(void)
{
	Track *cursor_track = app.cursor >= 0 && app.cursor < app.nrows ? app.rows[app.cursor] : NULL;
	Track *anchor = app.open_album && app.open_album->n ? app.open_album->tracks[0] : NULL;
	char **words;
	int nwords, nalb, n = 0, cap;
	Album **albs;
	RowPair *pairs;
	Track **smart = NULL;

	albs = lib_albums(&nalb);
	if (anchor)
		app.open_album = anchor->album_ref;
	words = split_words(app.search.buf, &nwords);
	cap = lib_ntracks + app.nupnext + app.nctx + 16;
	if (app.source == SRC_PLAYLIST && app.pl && !app.pl->smart && app.pl->n + 16 > cap)
		cap = app.pl->n + 16;
	pairs = xmalloc(cap * sizeof(RowPair));
	app.n_manual = 0;

	switch (app.source) {
	case SRC_SONGS:
		for (int i = 0; i < lib_ntracks; i++) {
			Track *t = lib_tracks[i];

			if (!t->missing && !t->placeholder && track_matches(t, words, nwords))
				pairs[n++] = (RowPair){ t, i };
		}
		sort_col = cfg.sort_col;
		sort_desc = cfg.sort_desc;
		qsort(pairs, n, sizeof(RowPair), cmp_pairs);
		break;
	case SRC_PLAYLIST: {
		Track **items = app.pl ? app.pl->items : NULL;
		int count = app.pl ? app.pl->n : 0;

		if (app.pl && app.pl->smart) {
			count = pl_smart_fill(app.pl, &smart);
			items = smart;
		}
		for (int i = 0; i < count; i++) {
			if (track_matches(items[i], words, nwords))
				pairs[n++] = (RowPair){ items[i], i };
		}
		if (app.pl_sort_col != COL_NO) {
			sort_col = app.pl_sort_col;
			sort_desc = app.pl_sort_desc;
			qsort(pairs, n, sizeof(RowPair), cmp_pairs);
		}
		break;
	}
	case SRC_UPNEXT:
		for (int i = 0; i < app.nupnext; i++)
			pairs[n++] = (RowPair){ app.upnext[i], i };
		app.n_manual = n;
		for (int pos = app.order_pos + 1; pos < app.nctx && n < app.n_manual + 200; pos++) {
			Track *t = app.ctx[app.order[pos]];

			if (!t->missing)
				pairs[n++] = (RowPair){ t, pos };
		}
		break;
	case SRC_ALBUMS:
		free(app.galbums);
		app.galbums = xmalloc((nalb + 1) * sizeof(Album *));
		app.ngalbums = 0;
		for (int i = 0; i < nalb; i++) {
			bool ok = nwords == 0;

			for (int k = 0; k < albs[i]->n && !ok; k++)
				ok = track_matches(albs[i]->tracks[k], words, nwords);
			if (ok)
				app.galbums[app.ngalbums++] = albs[i];
		}
		album_sort = cfg.album_sort;
		qsort(app.galbums, app.ngalbums, sizeof(Album *), cmp_album_ptrs);
		if (app.open_album) {
			for (int k = 0; k < app.open_album->n; k++)
				pairs[n++] = (RowPair){ app.open_album->tracks[k], k };
		}
		break;
	case SRC_ARTISTS:
	case SRC_GENRES: {
		Map idx = { 0 };
		bool found = false;

		for (int i = 0; i < app.npane; i++) {
			free(app.pane[i].name);
			free(app.pane[i].key);
		}
		app.npane = 0;
		for (int i = 0; i < lib_ntracks; i++) {
			Track *t = lib_tracks[i];
			const char *k;
			intptr_t at;

			if (t->missing || t->placeholder || !track_matches(t, words, nwords))
				continue;
			k = pane_key(t);
			at = (intptr_t)map_get(&idx, k);
			if (!at) {
				if ((app.npane & (app.npane + 1)) == 0)
					app.pane = xrealloc(app.pane, (app.npane + 1) * 2 * sizeof(PaneItem));
				app.pane[app.npane].name = xstrdup(pane_name(t));
				app.pane[app.npane].key = xstrdup(k);
				app.pane[app.npane].count = 0;
				at = ++app.npane;
				map_put(&idx, k, (void *)at);
			}
			app.pane[at - 1].count++;
			if (!app.pane_sel || !strcmp(app.pane_sel, k))
				pairs[n++] = (RowPair){ t, i };
		}
		map_free(&idx);
		qsort(app.pane, app.npane, sizeof(PaneItem), cmp_pane);
		for (int i = 0; i < app.npane && app.pane_sel; i++)
			found |= !strcmp(app.pane[i].key, app.pane_sel);
		if (app.pane_sel && !found && !nwords) {
			/* the chosen entry is gone */
			free(app.pane_sel);
			app.pane_sel = NULL;
		}
		qsort(pairs, n, sizeof(RowPair), cmp_group);
		break;
	}
	}

	app.rows = xrealloc(app.rows, (n + 1) * sizeof(Track *));
	app.row_idx = xrealloc(app.row_idx, (n + 1) * sizeof(int));
	app.sel = xrealloc(app.sel, (n + 1) * sizeof(bool));
	memset(app.sel, 0, (n + 1) * sizeof(bool));
	for (int i = 0; i < n; i++) {
		app.rows[i] = pairs[i].t;
		app.row_idx[i] = pairs[i].idx;
	}
	app.nrows = n;
	free(pairs);
	free(smart);
	free_words(words, nwords);

	/* keep the cursor on the track it was on */
	app.cursor = app.anchor = -1;
	if (cursor_track) {
		for (int i = 0; i < n; i++) {
			if (app.rows[i] == cursor_track) {
				app.cursor = app.anchor = i;
				app.sel[i] = true;
				break;
			}
		}
	}
	if (app.source == SRC_ARTISTS || app.source == SRC_GENRES ||
	    (app.source == SRC_ALBUMS && app.open_album))
		layout_blocks();
	app.rows_dirty = false;
	app.rows_gen++;
	app.rows_built = ui.now;
	collapse_row = -1;
}

int selection(Track ***out)
{
	Track **list = xmalloc((app.nrows + 1) * sizeof(Track *));
	int n = 0;

	for (int i = 0; i < app.nrows; i++) {
		if (app.sel[i])
			list[n++] = app.rows[i];
	}
	*out = list;
	return n;
}

void view_summary(char *buf, size_t n)
{
	double secs = 0, bytes = 0;
	int count = 0, nsel = 0;
	char c[32], span[32], size[32];
	const char *what = "songs";

	for (int i = 0; i < app.nrows; i++)
		nsel += app.sel[i];
	if (app.source == SRC_ALBUMS && !app.open_album) {
		fmt_count(c, sizeof(c), app.ngalbums);
		snprintf(buf, n, "%s albums", c);
		return;
	}
	for (int i = 0; i < app.nrows; i++) {
		Track *t = app.rows[i];

		if (nsel > 1 && !app.sel[i])
			continue;
		count++;
		secs += t->duration_ms / 1000.0;
		/* a cue track is a share of its file */
		bytes += t->is_cue ? 0 : (double)t->size;
	}
	fmt_count(c, sizeof(c), count);
	fmt_span(span, sizeof(span), secs);
	fmt_size(size, sizeof(size), bytes);
	if (count == 1)
		what = "song";
	if (bytes > 0)
		snprintf(buf, n, "%s %s%s  \xC2\xB7  %s  \xC2\xB7  %s", c, what, nsel > 1 ? " selected" : "", span, size);
	else
		snprintf(buf, n, "%s %s%s  \xC2\xB7  %s", c, what, nsel > 1 ? " selected" : "", span);
}

void view_reveal(Track *t)
{
	if (!t)
		return;
	set_source(SRC_SONGS, NULL);
	textfield_set(&app.search, "");
	app.last_query[0] = 0;
	rebuild_rows();
	for (int i = 0; i < app.nrows; i++) {
		if (app.rows[i] == t) {
			memset(app.sel, 0, app.nrows * sizeof(bool));
			app.sel[i] = true;
			app.cursor = app.anchor = i;
			app.show_cursor = true;
			break;
		}
	}
}

/* ---------- selection and the keyboard ---------- */

static void select_only(int row)
{
	memset(app.sel, 0, app.nrows * sizeof(bool));
	if (row >= 0 && row < app.nrows)
		app.sel[row] = true;
	app.cursor = app.anchor = row;
}

static void select_range(int a, int b)
{
	if (a > b) {
		int t = a;

		a = b;
		b = t;
	}
	memset(app.sel, 0, app.nrows * sizeof(bool));
	for (int i = a; i <= b && i < app.nrows; i++) {
		if (i >= 0)
			app.sel[i] = true;
	}
}

static void play_row(int row)
{
	if (row < 0 || row >= app.nrows)
		return;
	if (app.rows[row]->missing) {
		toast("\"%s\" is not on disk any more.", app.rows[row]->title);
		return;
	}
	if (app.source == SRC_UPNEXT) {
		/* jump ahead in the queue */
		if (row < app.n_manual) {
			Track *t = app.rows[row];

			for (int i = 0; i <= row; i++)
				queue_remove(0);
			queue_tracks(&t, 1, true);
			play_next_user();
		} else {
			app.order_pos = app.row_idx[row] - 1;
			play_next_user();
		}
		return;
	}
	play_list(app.rows, app.nrows, row, view_name());
}

static void remove_selected(void)
{
	int removed = 0;

	if (app.source == SRC_PLAYLIST && app.pl && !app.pl->smart) {
		/* from the back so the positions stay right; row_idx rises
		 * with the row only in playlist order, so gather first */
		int *idx = xmalloc((app.nrows + 1) * sizeof(int));
		int n = 0;

		for (int i = 0; i < app.nrows; i++) {
			if (app.sel[i])
				idx[n++] = app.row_idx[i];
		}
		for (int i = 0; i < n; i++) {
			for (int j = i + 1; j < n; j++) {
				if (idx[j] > idx[i]) {
					int t = idx[i];

					idx[i] = idx[j];
					idx[j] = t;
				}
			}
		}
		for (int i = 0; i < n; i++)
			pl_remove_at(app.pl, idx[i]);
		removed = n;
		free(idx);
		pl_save_all();
	} else if (app.source == SRC_UPNEXT) {
		for (int i = app.n_manual - 1; i >= 0; i--) {
			if (app.sel[i]) {
				queue_remove(i);
				removed++;
			}
		}
		refresh_next();
	} else {
		toast("Songs are removed from the library by removing the files; here they can only leave a playlist.");
		return;
	}
	if (removed) {
		int at = app.cursor;

		rebuild_rows();
		if (at >= app.nrows)
			at = app.nrows - 1;
		select_only(at);
	}
}

void open_track_menu(Track **tracks, int n, float x, float y)
{
	int listed = 0;

	free(menu_tracks);
	menu_tracks = xmalloc((n + 1) * sizeof(Track *));
	memcpy(menu_tracks, tracks, n * sizeof(Track *));
	nmenu_tracks = n;
	if (!n)
		return;
	menu_open(ID_TRACK_MENU, x, y);
	menu_add("Play", TM_PLAY, 0);
	/* "Play" goes on with the playlist from there */
	if (cfg.simple && simple_is_list() && tracks[0]->album_ref)
		menu_add("Play Just This Album", TM_PLAY_ALBUM, 0);
	menu_add("Play Next", TM_PLAY_NEXT, 0);
	menu_add("Add to Up Next", TM_QUEUE, 0);
	menu_sep();
	menu_add("Add to Playlist", 0, 0);
	for (int i = 0; i < nplaylists && listed < 40; i++) {
		if (!playlists[i]->smart) {
			char label[160];

			snprintf(label, sizeof(label), "    %s", playlists[i]->name);
			menu_add(label, TM_ADD_TO, i);
			listed++;
		}
	}
	menu_add("    New Playlist\xE2\x80\xA6", TM_NEW_PL, 0);
	menu_sep();
	menu_add("Rating", 0, 0);
	{
		static const char *stars[6] = {
			"    None", "    \xE2\x98\x85", "    \xE2\x98\x85\xE2\x98\x85", "    \xE2\x98\x85\xE2\x98\x85\xE2\x98\x85",
			"    \xE2\x98\x85\xE2\x98\x85\xE2\x98\x85\xE2\x98\x85", "    \xE2\x98\x85\xE2\x98\x85\xE2\x98\x85\xE2\x98\x85\xE2\x98\x85"
		};

		for (int i = 5; i >= 0; i--)
			menu_add_check(stars[i], TM_RATE, i, n == 1 && tracks[0]->rating == i);
	}
	menu_sep();
	if (n == 1) {
		menu_add("Get Info", TM_INFO, 0);
		menu_add("Show Album", TM_SHOW_ALBUM, 0);
		menu_add("Show Artist", TM_SHOW_ARTIST, 0);
		menu_add("Show in File Manager", TM_SHOW_FILE, 0);
	}
	if (!cfg.simple && ((app.source == SRC_PLAYLIST && app.pl && !app.pl->smart) || app.source == SRC_UPNEXT)) {
		menu_sep();
		menu_add(app.source == SRC_UPNEXT ? "Remove from Up Next" : "Remove from Playlist", TM_REMOVE, 0);
	}
}

void view_menu_result(int id, intptr_t arg)
{
	Track **t = menu_tracks;
	int n = nmenu_tracks;

	if (!n && id != TM_TOGGLE_COL)
		return;
	switch (id) {
	case TM_PLAY:
		if (cfg.simple)
			simple_play(t[0]);
		else if (n == 1 && app.cursor >= 0 && app.cursor < app.nrows && app.rows[app.cursor] == t[0])
			play_row(app.cursor);
		else
			play_list(t, n, 0, n > 1 && t[0]->album_ref && t[0]->album_ref == t[n - 1]->album_ref ?
					t[0]->album_ref->title : "Selected Songs");
		break;
	case TM_PLAY_ALBUM:
		if (t[0]->album_ref) {
			Album *a = t[0]->album_ref;
			int from = 0;

			for (int i = 0; i < a->n; i++) {
				if (a->tracks[i] == t[0])
					from = i;
			}
			play_list(a->tracks, a->n, from, a->title);
		}
		break;
	case TM_PLAY_NEXT:
		queue_tracks(t, n, true);
		break;
	case TM_QUEUE:
		queue_tracks(t, n, false);
		break;
	case TM_ADD_TO:
		if (arg >= 0 && arg < nplaylists) {
			Playlist *p = playlists[arg];

			for (int i = 0; i < n; i++)
				pl_add(p, t[i]);
			pl_save_all();
			toast(n == 1 ? "Added %d song to %s" : "Added %d songs to %s", n, p->name);
			if (app.pl == p)
				app.rows_dirty = true;
		}
		break;
	case TM_NEW_PL:
		free(app.held);
		app.held = xmalloc((n + 1) * sizeof(Track *));
		memcpy(app.held, t, n * sizeof(Track *));
		app.nheld = n;
		open_prompt(PROMPT_NEW_PL, n > 1 && t[0]->album[0] && t[0]->album_ref == t[n - 1]->album_ref ?
				t[0]->album : "", NULL);
		break;
	case TM_RATE:
		for (int i = 0; i < n; i++)
			rate_track(t[i], (int)arg);
		break;
	case TM_INFO:
		app.info_track = t[0];
		app.dialog = DLG_INFO;
		break;
	case TM_SHOW_ALBUM:
		if (t[0]->album_ref) {
			Album *a = t[0]->album_ref;

			set_source(SRC_ALBUMS, NULL);
			textfield_set(&app.search, "");
			app.last_query[0] = 0;
			app.open_album = a;
		}
		break;
	case TM_SHOW_ARTIST: {
		char *k = xstrdup(track_artist_key(t[0]));

		set_source(SRC_ARTISTS, NULL);
		textfield_set(&app.search, "");
		app.last_query[0] = 0;
		app.pane_sel = k;
		break;
	}
	case TM_SHOW_FILE: {
		char *dir = path_dir(t[0]->path);
		char *url = xasprintf("file://%s", dir);

		SDL_OpenURL(url);
		free(url);
		free(dir);
		break;
	}
	case TM_REMOVE:
		remove_selected();
		break;
	}
}

static int page_rows(Rect body)
{
	int n = (int)(body.h / ROW_H) - 1;

	return n < 1 ? 1 : n;
}

static void list_keys(Rect body)
{
	int move = 0;
	bool shift = ui.shift;

	if (typing() || ui.layer != ui.top_layer || !app.nrows)
		return;
	if (key_mod(SDLK_A, true, false)) {
		for (int i = 0; i < app.nrows; i++)
			app.sel[i] = true;
		return;
	}
	if (key_mod(SDLK_I, true, false) && app.cursor >= 0) {
		app.info_track = app.rows[app.cursor];
		app.dialog = DLG_INFO;
		return;
	}
	if (ui.ctrl || ui.alt)
		return;
	for (int i = 0; i < ui.nkeys; i++) {
		switch (ui.keys[i]) {
		case SDLK_UP:
			move = -1;
			break;
		case SDLK_DOWN:
			move = 1;
			break;
		case SDLK_PAGEUP:
			move = -page_rows(body);
			break;
		case SDLK_PAGEDOWN:
			move = page_rows(body);
			break;
		case SDLK_HOME:
			move = -app.nrows;
			break;
		case SDLK_END:
			move = app.nrows;
			break;
		default:
			continue;
		}
		ui.keys[i] = 0;
	}
	if (move) {
		int c = app.cursor < 0 ? (move > 0 ? 0 : app.nrows - 1) : app.cursor + move;

		c = c < 0 ? 0 : c >= app.nrows ? app.nrows - 1 : c;
		if (shift && app.anchor >= 0) {
			select_range(app.anchor, c);
			app.cursor = c;
		} else {
			select_only(c);
		}
		app.show_cursor = true;
		ui.redraw = 2;
	}
	if (key(SDLK_RETURN) || key(SDLK_KP_ENTER))
		play_row(app.cursor);
	if (key(SDLK_DELETE) || key(SDLK_BACKSPACE))
		remove_selected();
}

/* mouse on a row; returns true when the row was double-clicked */
static void row_mouse(int row, Rect r)
{
	if (clicked(r)) {
		if (ui.clicks >= 2) {
			select_only(row);
			play_row(row);
			return;
		}
		if (ui.ctrl) {
			app.sel[row] = !app.sel[row];
			app.cursor = app.anchor = row;
		} else if (ui.shift && app.anchor >= 0) {
			select_range(app.anchor, row);
			app.cursor = row;
		} else if (app.sel[row]) {
			/* maybe the start of a drag of the whole selection;
			 * if not, the release narrows it to this row */
			collapse_row = row;
			app.cursor = row;
		} else {
			select_only(row);
		}
		app.drag.armed = true;
		app.drag.x0 = ui.mx;
		app.drag.y0 = ui.my;
	}
	if (collapse_row == row && ui.released[0] && !app.drag.active) {
		if (in_rect(r, ui.mx, ui.my))
			select_only(row);
		collapse_row = -1;
	}
	if (rclicked(r)) {
		Track **t;
		int n;

		if (!app.sel[row])
			select_only(row);
		app.cursor = row;
		n = selection(&t);
		open_track_menu(t, n, ui.mx, ui.my);
		free(t);
	}
}

static void stars(float x, float cy, Track *t, bool interactive)
{
	for (int k = 1; k <= 5; k++) {
		Rect s = { x + (k - 1) * 15, cy - 8, 15, 16 };
		bool hot = interactive && hover(s);

		if (t->rating >= k)
			icon(IC_STAR, s.x + 7, cy, 11, hot ? C_BRIGHT : C_BRASS);
		else if (interactive && hover((Rect){ x, cy - 8, 75, 16 }))
			icon(IC_DOT, s.x + 7, cy, 4, hot ? C_BRIGHT : C_BAND);
		if (hot && ui.pressed[0]) {
			rate_track(t, t->rating == k ? 0 : k);
			ui.pressed[0] = false;	/* not a row click */
		}
	}
}

/* what the list in front is called, with the search that narrowed it */
const char *view_name(void)
{
	static char name[700];
	const char *s = "Songs";

	switch (app.source) {
	case SRC_PLAYLIST:
		s = app.pl ? app.pl->name : "";
		break;
	case SRC_ALBUMS:
		s = app.open_album ? app.open_album->title : "Albums";
		break;
	case SRC_ARTISTS:
	case SRC_GENRES:
		s = app.source == SRC_GENRES ? "All Genres" : "All Artists";
		for (int i = 0; i < app.npane && app.pane_sel; i++) {
			if (!strcmp(app.pane[i].key, app.pane_sel))
				s = app.pane[i].name;
		}
		break;
	}
	if (app.search.buf[0] && app.source != SRC_ALBUMS)
		snprintf(name, sizeof(name), "%s \xE2\x80\x9C%s\xE2\x80\x9D", s, app.search.buf);
	else
		snprintf(name, sizeof(name), "%s", s);
	return name;
}

/* ---------- the strip above a view ---------- */

static void play_buttons(Rect area, float *right)
{
	float bw = area.w < 480 ? 68 : 84;
	Rect b1 = { *right - bw, area.y + 10, bw, 26 };
	Rect b2 = { *right - bw - 8 - bw, area.y + 10, bw, 26 };

	if (!app.nrows)
		return;
	if (button(b1, "Shuffle", false)) {
		cfg.shuffle = 1;
		play_list(app.rows, app.nrows, -1, view_name());
	}
	if (button(b2, "Play", true))
		play_list(app.rows, app.nrows, 0, view_name());
	*right = b2.x - 14;
}

static void view_head(Rect area, const char *title, const char *sub, bool buttons)
{
	float right = area.x + area.w - 16, tw;

	fill((Rect){ area.x, area.y, area.w, HEAD_H }, C_BG);
	if (buttons)
		play_buttons(area, &right);
	tw = text_w(F_BLACK, 26, title);
	if (tw > right - area.x - 24)
		tw = right - area.x - 24;
	text_in(F_BLACK, 26, (Rect){ area.x + 18, area.y, tw + 4, HEAD_H }, 0, C_BRASS, title);
	/* a little lower, so that it stands on the title's baseline */
	if (sub)
		text_in(F_BODY, 12.5f, (Rect){ area.x + 18 + tw + 16, area.y + 5, right - (area.x + 18 + tw + 16), HEAD_H }, 0,
				C_COMMENT, sub);
	fill((Rect){ area.x, area.y + HEAD_H - 1, area.w, 1 }, C_SURFACE);
}

/* ---------- the song table ---------- */

static void fmt_date(char *buf, size_t n, int64_t when)
{
	time_t t = (time_t)when;
	struct tm tm;

	if (!when) {
		buf[0] = 0;
		return;
	}
	localtime_r(&t, &tm);
	strftime(buf, n, "%Y-%m-%d", &tm);
}

static void fmt_quality(char *buf, size_t n, const Track *t)
{
	if (t->bits > 1)
		snprintf(buf, n, "%s %d/%g", t->codec, t->bits, t->sample_rate / 1000.0);
	else if (t->kbps)
		snprintf(buf, n, "%s %dk", t->codec, t->kbps);
	else
		snprintf(buf, n, "%s", t->codec);
}

static void table_draw(Rect area)
{
	bool playlist = app.source == SRC_PLAYLIST, upnext = app.source == SRC_UPNEXT;
	bool natural = playlist && app.pl_sort_col == COL_NO;
	int cur_col = playlist ? app.pl_sort_col : upnext ? -1 : cfg.sort_col;
	int cur_desc = playlist ? app.pl_sort_desc : cfg.sort_desc;
	Rect head = { area.x, area.y, area.w - 10, COLHEAD_H };
	Rect body = { area.x, area.y + COLHEAD_H, area.w - 10, area.h - COLHEAD_H };
	float colx[NR_COLS + 1], colw[NR_COLS], fixed = 0, flex = 0, k = 1, x;
	static const bool flexible[NR_COLS] = { [COL_TITLE] = 1, [COL_ARTIST] = 1, [COL_ALBUM] = 1, [COL_GENRE] = 1 };
	static const int give_up[] = {
		COL_QUALITY, COL_ADDED, COL_LAST_PLAYED, COL_YEAR, COL_PLAYS, COL_GENRE, COL_RATING, COL_ALBUM
	};
	bool on[NR_COLS];
	int first, last, id;
	intptr_t arg;
	Track *playing = player_state() != PLAYER_STOPPED ? app.now : NULL;
	bool can_reorder = natural && !app.pl->smart && !app.search.buf[0];

	/* a narrow window: do without the lesser columns for now */
	for (int c = 0; c < NR_COLS; c++)
		on[c] = cfg.col_on[c];
	for (int i = 0; i < (int)(sizeof(give_up) / sizeof(give_up[0])); i++) {
		float need = 0;

		for (int c = 0; c < NR_COLS; c++)
			need += !on[c] ? 0 : c == COL_TITLE ? 190 : flexible[c] ? 120 : cfg.col_w[c];
		if (need <= body.w)
			break;
		on[give_up[i]] = false;
	}
	/* fit the columns: the text ones give and take */
	for (int c = 0; c < NR_COLS; c++) {
		if (!on[c])
			continue;
		if (flexible[c])
			flex += cfg.col_w[c];
		else
			fixed += cfg.col_w[c];
	}
	if (flex > 0)
		k = (body.w - fixed) / flex;
	if (k < 0.3f)
		k = 0.3f;
	x = area.x;
	for (int c = 0; c < NR_COLS; c++) {
		colx[c] = x;
		colw[c] = !on[c] ? 0 : flexible[c] ? cfg.col_w[c] * k : cfg.col_w[c];
		x += colw[c];
	}
	colx[NR_COLS] = x;

	/* column heads */
	fill((Rect){ area.x, area.y, area.w, COLHEAD_H }, C_BG_DARK);
	fill((Rect){ area.x, area.y + COLHEAD_H - 1, area.w, 1 }, C_BAND);
	for (int c = 0; c < NR_COLS; c++) {
		Rect h = { colx[c], area.y, colw[c], COLHEAD_H };
		Rect grip = { colx[c] + colw[c] - 4, area.y, 8, COLHEAD_H };
		bool sorted = c == cur_col;
		bool hot;

		if (!on[c])
			continue;
		if (c > COL_STATUS && (hover(grip) || ui.active == (uint64_t)(ID_COL_RESIZE + c))) {
			ui.cursor = SDL_SYSTEM_CURSOR_EW_RESIZE;
			if (ui.pressed[0])
				ui.active = ID_COL_RESIZE + c;
		}
		if (ui.active == (uint64_t)(ID_COL_RESIZE + c)) {
			float w = (ui.mx - colx[c]) / (flexible[c] ? k : 1);

			cfg.col_w[c] = (int)(w < 30 ? 30 : w > 900 ? 900 : w);
			ui.redraw = 2;
		}
		hot = hover(h) && !hover(grip) && c != COL_STATUS;
		if (hot)
			fill(h, C_SURFACE);
		text_in(F_BODY, 12, (Rect){ h.x + 8, h.y, h.w - (sorted ? 26 : 12), h.h }, c == COL_TIME || c == COL_PLAYS || c == COL_NO ? 2 : 0,
				sorted ? C_BRASS : C_MUTED, col_names[c]);
		if (sorted && !(playlist && c == COL_NO))
			icon(cur_desc ? IC_DOWN : IC_UP, h.x + h.w - 10, h.y + 13, 8, C_BRASS);
		if (c > COL_STATUS)
			fill((Rect){ h.x + h.w - 1, h.y + 6, 1, h.h - 12 }, C_SURFACE);
		if (hot && ui.pressed[0] && !upnext) {
			if (playlist) {
				if (app.pl_sort_col == c && c != COL_NO)
					app.pl_sort_desc = !app.pl_sort_desc;
				else
					app.pl_sort_desc = 0;
				app.pl_sort_col = c;
			} else {
				if (cfg.sort_col == c)
					cfg.sort_desc = !cfg.sort_desc;
				else
					cfg.sort_desc = c == COL_RATING || c == COL_PLAYS || c == COL_LAST_PLAYED || c == COL_ADDED;
				cfg.sort_col = c;
			}
			app.rows_dirty = true;
		}
	}
	if (rclicked(head)) {
		menu_open(ID_HEADER_MENU, ui.mx, ui.my);
		for (int c = COL_NO; c < NR_COLS; c++) {
			if (c != COL_TITLE)
				menu_add_check(col_names[c], TM_TOGGLE_COL, c, cfg.col_on[c]);
		}
	}
	if (menu_result(ID_HEADER_MENU, &id, &arg) && arg > 0 && arg < NR_COLS)
		cfg.col_on[arg] = !cfg.col_on[arg];

	/* rows */
	if (hover(body) && ui.wheel != 0) {
		app.scroll_table -= ui.wheel * ROW_H * 3;
		ui.wheel = 0;
	}
	if (app.show_cursor && app.cursor >= 0) {
		float cy = app.cursor * ROW_H;

		if (cy < app.scroll_table)
			app.scroll_table = cy;
		if (cy + ROW_H > app.scroll_table + body.h)
			app.scroll_table = cy + ROW_H - body.h;
		app.show_cursor = false;
	}
	{
		float max = app.nrows * ROW_H - body.h;

		if (app.scroll_table > max)
			app.scroll_table = max;
		if (app.scroll_table < 0)
			app.scroll_table = 0;
	}
	app.scroll_table = floorf(app.scroll_table);
	first = (int)(app.scroll_table / ROW_H);
	last = first + (int)(body.h / ROW_H) + 2;
	if (last > app.nrows)
		last = app.nrows;

	push_clip(body);
	app.drop_row = -1;
	for (int i = first; i < last; i++) {
		Track *t = app.rows[i];
		Rect r = { body.x, body.y + i * ROW_H - app.scroll_table, body.w, ROW_H };
		bool is_playing = t == playing && (!upnext);
		bool dim = t->missing || (upnext && i >= app.n_manual);
		Color fg = t->missing ? C_COMMENT : is_playing ? C_BRASS : C_FG;
		Color sub = t->missing ? C_COMMENT : dim ? C_COMMENT : C_MUTED;
		char buf[96];

		if (app.sel[i])
			fill(r, C_BAND);
		else if (i & 1)
			fill(r, C_ROW);
		if (app.sel[i] && i == app.cursor)
			fill((Rect){ r.x, r.y, 3, r.h }, C_BRASS);
		if (upnext && i == app.n_manual && i > 0)
			fill((Rect){ r.x, r.y, r.w, 1 }, C_BRONZE);

		if (on[COL_RATING] && !t->missing)
			stars(colx[COL_RATING] + 8, r.y + r.h / 2, t, true);
		row_mouse(i, r);

		if (is_playing)
			icon(player_state() == PLAYER_PAUSED ? IC_PAUSE : IC_SPEAKER, colx[COL_STATUS] + 13, r.y + 12, 11, C_BRASS);
		else if (t->missing)
			text_in(F_BODY, 12, (Rect){ colx[COL_STATUS] + 9, r.y, 12, r.h }, 0, C_RUST, "!");
		for (int c = COL_NO; c < NR_COLS; c++) {
			const char *s = NULL;
			int align = 0;
			Color col = sub;
			float cw = colw[c] - 14;

			if (!on[c] || cw < 6)
				continue;
			buf[0] = 0;
			switch (c) {
			case COL_NO:
				if (playlist || upnext)
					snprintf(buf, sizeof(buf), "%d", natural || upnext ? i + 1 : app.row_idx[i] + 1);
				else if (t->track_no)
					snprintf(buf, sizeof(buf), "%d", t->track_no);
				s = buf;
				align = 2;
				col = C_COMMENT;
				break;
			case COL_TITLE:
				s = t->title;
				col = fg;
				break;
			case COL_TIME:
				fmt_time(buf, sizeof(buf), t->duration_ms);
				s = t->duration_ms ? buf : "";
				align = 2;
				break;
			case COL_ARTIST:
				s = t->artist;
				break;
			case COL_ALBUM:
				s = t->album;
				break;
			case COL_GENRE:
				s = t->genre;
				break;
			case COL_YEAR:
				if (t->year)
					snprintf(buf, sizeof(buf), "%d", t->year);
				s = buf;
				break;
			case COL_PLAYS:
				if (t->plays)
					snprintf(buf, sizeof(buf), "%d", t->plays);
				s = buf;
				align = 2;
				break;
			case COL_LAST_PLAYED:
				fmt_date(buf, sizeof(buf), t->last_played);
				s = buf;
				break;
			case COL_ADDED:
				fmt_date(buf, sizeof(buf), t->added);
				s = buf;
				break;
			case COL_QUALITY:
				fmt_quality(buf, sizeof(buf), t);
				s = buf;
				break;
			default:
				continue;
			}
			if (s && s[0])
				text_in(F_BODY, 13, (Rect){ colx[c] + 8, r.y, cw, r.h }, align, col, s);
		}
		/* where dragged songs would land in this playlist */
		if (app.drag.active && can_reorder && in_rect(r, ui.mx, ui.my)) {
			bool below = ui.my > r.y + r.h / 2;

			app.drop_row = i + (below ? 1 : 0);
			fill((Rect){ r.x, below ? r.y + r.h - 1 : r.y - 1, r.w, 2 }, C_BRASS);
		}
	}
	pop_clip();

	if (app.drag.active && can_reorder && app.drop_row >= 0 && !ui.down[0]) {
		/* move the selected rows to the drop position */
		Playlist *p = app.pl;
		Track **moved = xmalloc((p->n + 1) * sizeof(Track *));
		Track **rest = xmalloc((p->n + 1) * sizeof(Track *));
		int nm = 0, nr = 0, at = 0;

		for (int i = 0; i < p->n; i++) {
			if (i < app.nrows && app.sel[i]) {
				moved[nm++] = p->items[i];
			} else {
				if (i < app.drop_row)
					at++;
				rest[nr++] = p->items[i];
			}
		}
		memcpy(p->items, rest, at * sizeof(Track *));
		memcpy(p->items + at, moved, nm * sizeof(Track *));
		memcpy(p->items + at + nm, rest + at, (nr - at) * sizeof(Track *));
		p->dirty = true;
		pl_save_all();
		free(moved);
		free(rest);
		rebuild_rows();
		memset(app.sel, 0, app.nrows * sizeof(bool));
		for (int i = at; i < at + nm && i < app.nrows; i++)
			app.sel[i] = true;
		app.cursor = app.anchor = at;
	}

	scrollbar(ID_TABLE_SCROLL, (Rect){ area.x + area.w - 10, body.y, 10, body.h }, &app.scroll_table, app.nrows * ROW_H);
	list_keys(body);
}

/* ---------- albums as a grid of covers ---------- */

static void cover(Track *t, Rect r, bool large)
{
	SDL_Texture *tex = art_get(t, large);

	fill(r, C_BG_DARK);
	if (tex) {
		image_fit(tex, r);
	} else {
		outline(r, 1, C_SURFACE);
		icon(IC_NOTE, r.x + r.w / 2, r.y + r.h / 2, r.w * 0.28f, C_SURFACE);
	}
}

static void grid_draw(Rect area)
{
	const float cell = 160, text_h = 50, min_gap = 22;
	Rect body = { area.x, area.y, area.w - 10, area.h };
	int cols = (int)((body.w - min_gap) / (cell + min_gap));
	float gap, row_h = cell + text_h + 14, content;
	int rows, first, last;

	if (cols < 1)
		cols = 1;
	gap = (body.w - cols * cell) / (cols + 1);
	rows = (app.ngalbums + cols - 1) / cols;
	content = rows * row_h + 18;
	if (hover(body) && ui.wheel != 0) {
		app.scroll_grid -= ui.wheel * 90;
		ui.wheel = 0;
	}
	if (!typing() && ui.layer == ui.top_layer) {
		if (key(SDLK_PAGEDOWN))
			app.scroll_grid += body.h - row_h / 2;
		if (key(SDLK_PAGEUP))
			app.scroll_grid -= body.h - row_h / 2;
		if (key(SDLK_HOME))
			app.scroll_grid = 0;
		if (key(SDLK_END))
			app.scroll_grid = content;
	}
	if (app.scroll_grid > content - body.h)
		app.scroll_grid = content - body.h;
	if (app.scroll_grid < 0)
		app.scroll_grid = 0;
	app.scroll_grid = floorf(app.scroll_grid);
	first = (int)(app.scroll_grid / row_h);
	last = first + (int)(body.h / row_h) + 2;

	push_clip(body);
	for (int row = first; row < last && row < rows; row++) {
		for (int c = 0; c < cols; c++) {
			int i = row * cols + c;
			Album *a;
			Rect cr, hit;
			bool hot;
			char sub[300];

			if (i >= app.ngalbums)
				break;
			a = app.galbums[i];
			cr = (Rect){ body.x + gap + c * (cell + gap), body.y + 18 + row * row_h - app.scroll_grid, cell, cell };
			hit = (Rect){ cr.x - 6, cr.y - 6, cell + 12, cell + text_h + 6 };
			hot = hover(hit);
			if (hot)
				fill(hit, C_SURFACE);
			cover(a->tracks[0], cr, false);
			outline(cr, 1, hot ? C_BRASS : C_BAND);
			text_fit(F_BOLD, 13, cr.x, cr.y + cell + 7, cell, 0, hot ? C_BRIGHT : C_FG, a->title);
			if (a->year)
				snprintf(sub, sizeof(sub), "%s \xC2\xB7 %d", a->artist, a->year);
			else
				snprintf(sub, sizeof(sub), "%s", a->artist);
			text_fit(F_BODY, 12, cr.x, cr.y + cell + 25, cell, 0, C_MUTED, sub);
			if (hot && ui.pressed[0]) {
				app.open_album = a;
				app.rows_dirty = true;
				app.scroll_group = 0;
				if (ui.clicks >= 2)
					play_list(a->tracks, a->n, 0, a->title);
			}
			if (rclicked(hit))
				open_track_menu(a->tracks, a->n, ui.mx, ui.my);
		}
	}
	pop_clip();
	scrollbar(ID_GRID_SCROLL, (Rect){ area.x + area.w - 10, area.y, 10, area.h }, &app.scroll_grid, content);
}

/* ---------- albums with their songs (album page, artists, genres) ---------- */

static void group_draw(Rect area)
{
	Rect body = { area.x, area.y, area.w - 10, area.h };
	Track *playing = player_state() != PLAYER_STOPPED ? app.now : NULL;
	float left, tx, right;

	if ((body.w < 640) != group_narrow) {
		group_narrow = body.w < 640;
		layout_blocks();
	}
	left = body.x + (group_narrow ? 12 : 22);
	tx = left + COVER + (group_narrow ? 14 : 26);
	right = body.x + body.w - (group_narrow ? 8 : 18);

	if (hover(body) && ui.wheel != 0) {
		app.scroll_group -= ui.wheel * ROW_H * 3;
		ui.wheel = 0;
	}
	if (app.show_cursor && app.cursor >= 0) {
		/* find the cursor row's place */
		for (int b = 0; b < nblocks; b++) {
			Block *bl = &blocks[b];

			if (app.cursor >= bl->first && app.cursor < bl->first + bl->n) {
				float cy = bl->y + BLOCK_HEAD + (app.cursor - bl->first) * ROW_H;

				if (cy - BLOCK_HEAD < app.scroll_group)
					app.scroll_group = cy - BLOCK_HEAD;
				if (cy + ROW_H + 8 > app.scroll_group + body.h)
					app.scroll_group = cy + ROW_H + 8 - body.h;
				break;
			}
		}
		app.show_cursor = false;
	}
	if (app.scroll_group > group_h - body.h)
		app.scroll_group = group_h - body.h;
	if (app.scroll_group < 0)
		app.scroll_group = 0;
	app.scroll_group = floorf(app.scroll_group);

	push_clip(body);
	for (int b = 0; b < nblocks; b++) {
		Block *bl = &blocks[b];
		float y = body.y + bl->y - app.scroll_group;
		Album *a = bl->album;
		Track *t0 = app.rows[bl->first];
		Rect cr = { left, y, COVER, COVER };
		char sub[400], span[32];
		int secs = 0;
		bool various;

		if (y + bl->h < body.y)
			continue;
		if (y > body.y + body.h)
			break;
		cover(t0, cr, false);
		outline(cr, 1, C_BAND);
		if (hover(cr)) {
			outline(cr, 1, C_BRASS);
			tooltip("Double-click to play the album");
			if (ui.pressed[0] && ui.clicks >= 2)
				play_list(app.rows + bl->first, bl->n, 0, a ? a->title : NULL);
			if (ui.pressed[2])
				open_track_menu(app.rows + bl->first, bl->n, ui.mx, ui.my);
		}
		for (int i = 0; i < bl->n; i++)
			secs += app.rows[bl->first + i]->duration_ms / 1000;
		fmt_span(span, sizeof(span), secs);
		text_fit(F_BLACK, 23, tx, y - 2, right - tx, 0, C_BRASS, a ? a->title : t0->album);
		snprintf(sub, sizeof(sub), "%s%s%.0d  \xC2\xB7  %d %s, %s", a ? a->artist : t0->artist,
				a && a->year ? "  \xC2\xB7  " : "", a ? a->year : 0, bl->n, bl->n == 1 ? "song" : "songs", span);
		text_fit(F_BODY, 12.5f, tx, y + 29, right - tx, 0, C_MUTED, sub);
		fill((Rect){ tx, y + BLOCK_HEAD - 7, right - tx, 1 }, C_SURFACE);
		various = a && !strcmp(a->artist, "Various Artists");

		for (int i = 0; i < bl->n; i++) {
			int row = bl->first + i;
			Track *t = app.rows[row];
			Rect r = { tx - 6, y + BLOCK_HEAD + i * ROW_H, right - tx + 12, ROW_H };
			bool is_playing = t == playing;
			bool other_artist = !group_narrow && (various || (a && t->artist[0] && strcmp(t->artist, a->artist)));
			float name_w = right - tx - 40 - 60 - (group_narrow ? 0 : 90) - (other_artist ? 200 : 0);
			char buf[32];

			if (r.y + r.h < body.y || r.y > body.y + body.h)
				continue;
			if (app.sel[row]) {
				fill(r, C_BAND);
				if (row == app.cursor)
					fill((Rect){ r.x, r.y, 3, r.h }, C_BRASS);
			} else if (hover(r)) {
				fill(r, C_ROW);
			}
			if (!group_narrow)
				stars(right - 60 - 84, r.y + r.h / 2, t, true);
			row_mouse(row, r);
			if (is_playing) {
				icon(player_state() == PLAYER_PAUSED ? IC_PAUSE : IC_SPEAKER, tx + 16, r.y + 12, 11, C_BRASS);
			} else if (t->track_no) {
				snprintf(buf, sizeof(buf), "%d", t->track_no);
				text_in(F_BODY, 12.5f, (Rect){ tx, r.y, 26, r.h }, 2, C_COMMENT, buf);
			}
			text_in(F_BODY, 13, (Rect){ tx + 38, r.y, name_w, r.h }, 0, is_playing ? C_BRASS : C_FG, t->title);
			if (other_artist)
				text_in(F_BODY, 12.5f, (Rect){ tx + 38 + name_w + 10, r.y, 190, r.h }, 0, C_MUTED, t->artist);
			fmt_time(buf, sizeof(buf), t->duration_ms);
			text_in(F_BODY, 12.5f, (Rect){ right - 56, r.y, 52, r.h }, 2, C_MUTED, buf);
		}
	}
	pop_clip();
	scrollbar(ID_GROUP_SCROLL, (Rect){ area.x + area.w - 10, area.y, 10, area.h }, &app.scroll_group, group_h);
	list_keys(body);
}

static void pane_draw(Rect area)
{
	Rect body = { area.x, area.y, area.w - 10, area.h };
	float content = (app.npane + 1) * 26.0f + 8;
	int first, last;
	char buf[64], n[32];

	fill(area, C_BG_DARK);
	fill((Rect){ area.x + area.w - 1, area.y, 1, area.h }, C_SURFACE);
	if (hover(body) && ui.wheel != 0) {
		app.scroll_pane -= ui.wheel * 78;
		ui.wheel = 0;
	}
	if (app.scroll_pane > content - body.h)
		app.scroll_pane = content - body.h;
	if (app.scroll_pane < 0)
		app.scroll_pane = 0;
	app.scroll_pane = floorf(app.scroll_pane);
	first = (int)(app.scroll_pane / 26) - 1;
	last = first + (int)(body.h / 26) + 3;
	push_clip(body);
	for (int i = first < -1 ? -1 : first; i < last && i < app.npane; i++) {
		Rect r = { body.x, body.y + 4 + (i + 1) * 26 - app.scroll_pane, body.w, 26 };
		bool sel = i < 0 ? !app.pane_sel : app.pane_sel && !strcmp(app.pane_sel, app.pane[i].key);
		bool hot = hover(r);
		const char *name;

		if (i < 0) {
			fmt_count(n, sizeof(n), app.npane);
			snprintf(buf, sizeof(buf), "All %s %s", n, app.source == SRC_GENRES ? "Genres" : "Artists");
			name = buf;
		} else {
			name = app.pane[i].name;
		}
		if (sel) {
			fill(r, C_BAND);
			fill((Rect){ r.x, r.y, 3, r.h }, C_BRASS);
		} else if (hot) {
			fill(r, C_SURFACE);
		}
		text_in(i < 0 ? F_BOLD : F_BODY, 13, (Rect){ r.x + 14, r.y, r.w - 22, r.h }, 0, sel ? C_BRIGHT : C_FG, name);
		if (hot && ui.pressed[0]) {
			free(app.pane_sel);
			app.pane_sel = i < 0 ? NULL : xstrdup(app.pane[i].key);
			app.rows_dirty = true;
			app.scroll_group = 0;
			app.cursor = app.anchor = -1;
		}
	}
	pop_clip();
	scrollbar(ID_PANE_SCROLL, (Rect){ area.x + area.w - 11, area.y, 10, area.h }, &app.scroll_pane, content);
}

/* ---------- the view as a whole ---------- */

static void empty_library(Rect area)
{
	float cx = area.x + area.w / 2, y = area.y + area.h / 2 - 90;
	const char *title = "No music here yet";
	char line[1200];

	text(F_BLACK, 34, cx - text_w(F_BLACK, 34, title) / 2, y, C_BRASS, title);
	if (lib_scanning())
		snprintf(line, sizeof(line), "Reading %s \xE2\x80\xA6", cfg.music_dir);
	else if (!dir_exists(cfg.music_dir))
		snprintf(line, sizeof(line), "The music folder %s does not exist.", cfg.music_dir);
	else
		snprintf(line, sizeof(line), "Nothing playable was found in %s.", cfg.music_dir);
	text_fit(F_BODY, 13.5f, area.x + 30, y + 54, area.w - 60, 1, C_MUTED, line);
	if (!lib_scanning()) {
		if (button((Rect){ cx - 170, y + 96, 164, 32 }, "Choose Music Folder", true)) {
			app.dialog = DLG_PREFS;
			app.prefs_tab = 0;
		}
		if (button((Rect){ cx + 6, y + 96, 164, 32 }, "Look Again", false))
			lib_scan_start();
	}
}

void view_poll_menu(void)
{
	int id;
	intptr_t arg;

	if (menu_result(ID_TRACK_MENU, &id, &arg))
		view_menu_result(id, arg);
}

void view_draw(Rect area)
{
	Rect inner = { area.x, area.y + HEAD_H, area.w, area.h - HEAD_H };
	char sub[200], n[32];
	int present = 0;

	if (app.rows_dirty)
		rebuild_rows();
	view_poll_menu();
	if (app.rows_dirty)
		rebuild_rows();

	for (int i = 0; i < lib_ntracks && !present; i++)
		present = !lib_tracks[i]->missing;
	if (!present && app.source != SRC_PLAYLIST && app.source != SRC_UPNEXT) {
		empty_library(area);
		return;
	}

	switch (app.source) {
	case SRC_SONGS:
		view_head(area, "Songs", app.search.buf[0] ? "matching the search" : NULL, true);
		table_draw(inner);
		break;
	case SRC_PLAYLIST:
		if (!app.pl)
			break;
		view_head(area, app.pl->name, app.pl->smart ? (app.pl->builtin ? "kept up to date by Minstrel" :
				app.pl->query) : app.pl->n ? NULL : "empty: drag songs here, or right-click a song and choose Add to Playlist", true);
		table_draw(inner);
		break;
	case SRC_UPNEXT:
		view_head(area, "Up Next", app.nrows ? (app.n_manual ? "queued songs first, then the rest of what is playing" :
				"what follows in the list being played") : "nothing is waiting", false);
		if (app.nupnext && button((Rect){ area.x + area.w - 16 - 110, area.y + 10, 110, 26 }, "Clear Queue", false)) {
			app.nupnext = 0;
			refresh_next();
			app.rows_dirty = true;
		}
		table_draw(inner);
		break;
	case SRC_ALBUMS:
		if (app.open_album) {
			Rect back = { area.x + 12, area.y + 10, 96, 26 };

			fill((Rect){ area.x, area.y, area.w, HEAD_H }, C_BG);
			fill((Rect){ area.x, area.y + HEAD_H - 1, area.w, 1 }, C_SURFACE);
			if (button(back, "\xE2\x80\xB9  Albums", false) || (!typing() && (key(SDLK_ESCAPE) || key(SDLK_BACKSPACE)))) {
				app.open_album = NULL;
				app.rows_dirty = true;
				ui.redraw = 2;
				break;
			}
			{
				float right = area.x + area.w - 16;

				play_buttons(area, &right);
			}
			group_draw(inner);
		} else {
			static const char *const sorts[] = { "By Artist", "By Title", "By Year", "Recently Added" };
			int s = cfg.album_sort;

			fmt_count(n, sizeof(n), app.ngalbums);
			snprintf(sub, sizeof(sub), "%s", n);
			view_head(area, "Albums", sub, false);
			if (dropdown(ID_ALBUM_SORT, (Rect){ area.x + area.w - 16 - 170, area.y + 10, 170, 26 }, sorts, 4, &s)) {
				cfg.album_sort = s;
				app.rows_dirty = true;
			}
			grid_draw(inner);
		}
		break;
	case SRC_ARTISTS:
	case SRC_GENRES: {
		float pw = area.w < 760 ? 172 : PANE_W;
		Rect pane = { area.x, area.y, pw, area.h };
		Rect rest = { area.x + pw, area.y, area.w - pw, area.h };
		Rect rin = { rest.x, rest.y + HEAD_H, rest.w, rest.h - HEAD_H };
		const char *title = app.source == SRC_GENRES ? "All Genres" : "All Artists";

		for (int i = 0; i < app.npane && app.pane_sel; i++) {
			if (!strcmp(app.pane[i].key, app.pane_sel))
				title = app.pane[i].name;
		}
		pane_draw(pane);
		snprintf(sub, sizeof(sub), "%d %s", nblocks, nblocks == 1 ? "album" : "albums");
		view_head(rest, title, sub, true);
		group_draw(rin);
		break;
	}
	}
}
