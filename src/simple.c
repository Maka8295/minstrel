/* The simple player: the cover as large as the window allows, the album that
 * is playing or the whole playlist album by album, and the few controls it
 * takes to listen to it.  The other face of the window is the library (app.c,
 * views.c). */
#include "app.h"

#include <math.h>
#include <strings.h>

enum { ID_MENU = 6000, ID_SCROLL };

enum {
	SM_LIBRARY = 1, SM_SHOW, SM_WHOLE, SM_PLAYLIST, SM_ALL, SM_INFO, SM_EQ, SM_PATH, SM_PREFS, SM_KEYS, SM_QUIT,
};

#define SEEK_H 26.0f
#define TRANSPORT_H 62.0f
#define TRACK_H 25.0f
#define COLUMN_MIN 290.0f
/* the list */
#define TABS_H 28.0f
#define DISC_H 26.0f
#define HEAD_H 44.0f		/* the heading of an album in a playlist */
#define HEAD_GAP 18.0f		/* above it, but for the first */
#define THUMB 40.0f
#define PIN_H (HEAD_H + 6)	/* the heading that stays at the top */

static void play_all(void)
{
	Track **list = xmalloc((lib_ntracks + 1) * sizeof(Track *));
	int n = 0;

	for (int i = 0; i < lib_ntracks; i++) {
		if (!lib_tracks[i]->missing)
			list[n++] = lib_tracks[i];
	}
	cfg.shuffle = 1;
	play_list(list, n, -1, "All Songs");
	free(list);
}

static void play_playlist(Playlist *p)
{
	Track **list = p->items;
	int n = p->n;

	if (p->smart)
		n = pl_smart_fill(p, &list);
	if (n)
		play_list(list, n, -1, p->name);
	else
		toast("%s is empty.", p->name);
	if (p->smart)
		free(list);
}

/* ---------- the menu ---------- */

static void open_menu(float x, float y, Track *t)
{
	menu_open(ID_MENU, x, y);
	menu_add("Full Library", SM_LIBRARY, 0);
	if (t)
		menu_add("Show This Song in the Library", SM_SHOW, 0);
	if (simple_is_list())
		menu_add_check("Show the Whole Playlist", SM_WHOLE, 0, cfg.simple_list);
	menu_sep();
	menu_add("Play", 0, 0);
	menu_add("    All Songs, Shuffled", SM_ALL, 0);
	/* the hand-made lists first, then those that fill themselves */
	for (int smart = 0; smart < 2; smart++) {
		for (int i = 0; i < nplaylists; i++) {
			char label[160];

			if (playlists[i]->smart != (smart == 1))
				continue;
			snprintf(label, sizeof(label), "    %s", playlists[i]->name);
			menu_add(label, SM_PLAYLIST, i);
		}
	}
	menu_sep();
	if (t)
		menu_add("Song Information", SM_INFO, 0);
	menu_add("Equalizer\xE2\x80\xA6", SM_EQ, 0);
	menu_add("Signal Path\xE2\x80\xA6", SM_PATH, 0);
	menu_add("Preferences\xE2\x80\xA6", SM_PREFS, 0);
	menu_add("Keys\xE2\x80\xA6", SM_KEYS, 0);
	menu_sep();
	menu_add("Quit", SM_QUIT, 0);
}

static void poll_menu(Track *t)
{
	int id;
	intptr_t arg;

	if (!menu_result(ID_MENU, &id, &arg))
		return;
	switch (id) {
	case SM_LIBRARY:
		set_simple(false);
		break;
	case SM_SHOW:
		view_reveal(t);
		break;
	case SM_WHOLE:
		simple_show_list(!cfg.simple_list);
		break;
	case SM_ALL:
		play_all();
		break;
	case SM_PLAYLIST:
		if (arg >= 0 && arg < nplaylists)
			play_playlist(playlists[arg]);
		break;
	case SM_INFO:
		app.info_track = t;
		app.dialog = DLG_INFO;
		break;
	case SM_EQ:
		app.dialog = DLG_EQ;
		break;
	case SM_PATH:
		app.dialog = DLG_PATH;
		break;
	case SM_PREFS:
		app.dialog = DLG_PREFS;
		break;
	case SM_KEYS:
		app.dialog = DLG_KEYS;
		break;
	case SM_QUIT:
		app.quit = true;
		break;
	}
}

/* ---------- the cover ---------- */

/* an album without a picture gets a lettered sleeve */
static void sleeve(Rect r, const char *title, const char *artist)
{
	float size = r.w / 10.5f, inset = r.w / 14, lh, y;
	Rect in = { r.x + inset, r.y + inset, r.w - 2 * inset, r.h - 2 * inset };
	int lines;

	size = size < 14 ? 14 : size > 64 ? 64 : size;
	lh = size * 1.2f;
	frame_fill(r, C_SURFACE);
	if (r.w < 90) {
		icon(IC_NOTE, r.x + r.w / 2, r.y + r.h / 2, r.w * 0.4f, C_BAND);
		return;
	}
	outline(in, 1, C_BAND);
	lines = text_lines(F_BLACK, size, 0, 0, in.w - 24, lh, 4, 1, C_BRONZE, title, false);
	y = r.y + (r.h - lines * lh - size * 0.9f) / 2;
	text_lines(F_BLACK, size, in.x + 12, y, in.w - 24, lh, 4, 1, C_BRONZE, title, true);
	text_fit(F_BODY, size * 0.42f < 11 ? 11 : size * 0.42f, in.x + 12, y + lines * lh + size * 0.35f, in.w - 24, 1,
			C_COMMENT, artist);
}

static void big_cover(Rect box, Track *t, const char *title, const char *artist)
{
	bool none;
	SDL_Texture *tex = art_big(t, (int)(box.w * ui.scale), &none);
	Rect r = box;
	float tw, th;

	if (tex && SDL_GetTextureSize(tex, &tw, &th) && tw > 0 && th > 0) {
		/* the frame goes around the picture, which is not always square */
		float k = fminf((box.w - 8) / tw, (box.h - 8) / th);

		r.w = floorf(tw * k) + 8;
		r.h = floorf(th * k) + 8;
		r.x = box.x + floorf((box.w - r.w) / 2);
		r.y = box.y + floorf((box.h - r.h) / 2);
		frame_fill(r, C_BG_DARK);
		image_fit(tex, (Rect){ r.x + 4, r.y + 4, r.w - 8, r.h - 8 });
	} else if (none) {
		sleeve(r, title, artist);
	} else {
		frame_fill(r, C_BG_DARK);	/* being read */
	}
	if (rclicked(r))
		open_track_menu(&t, 1, ui.mx, ui.my);
}

/* ---------- the list: the album, or all that is being played ---------- */

typedef struct {
	enum { R_ALBUM, R_DISC, R_SONG } kind;
	int at;			/* the song; for a heading the first one under it */
	float y, h;
} Row;

static struct {
	Track **songs;		/* the album's, or app.ctx */
	int n;
	bool whole;		/* all that is being played, album by album */
	Row *rows;
	int nrows;
	int *row_of;		/* song -> its row */
	float height;
	/* what it was made from; an Album is rebuilt now and then, the
	 * tracks in it stay */
	Track *first;
	unsigned list_gen, rows_gen;

	float scroll;
	int sel;		/* a song, -1: none */
	bool show_sel;
	Track *followed;	/* the song the list last moved for */
} list = { .sel = -1 };

static bool same_album(const Track *a, const Track *b)
{
	const char *x, *y;

	if (a->album_ref || b->album_ref)
		return a->album_ref == b->album_ref;
	/* neither is on disk: go by what is known of them */
	x = strrchr(a->path, '/');
	y = strrchr(b->path, '/');
	return !strcmp(a->s_album, b->s_album) && x && y && x - a->path == y - b->path &&
		!strncmp(a->path, b->path, x - a->path);
}

bool simple_is_list(void)
{
	static unsigned list_gen, rows_gen;
	static bool yes;

	if (list_gen == app.list_gen && rows_gen == app.rows_gen)
		return yes;
	list_gen = app.list_gen;
	rows_gen = app.rows_gen;
	yes = false;
	for (int i = 1; i < app.nctx && !yes; i++)
		yes = !same_album(app.ctx[i - 1], app.ctx[i]);
	return yes;
}

void simple_show_list(bool on)
{
	cfg.simple_list = on;
	config_save();
	list.followed = NULL;	/* find the playing song in it */
	ui.redraw = 2;
}

/* A song that is on show: what is playing goes on from there if the song is
 * part of it, else its album does. */
void simple_play(Track *t)
{
	Album *a = t->album_ref;
	int here = app.order && app.order_pos < app.nctx ? app.order[app.order_pos] : 0, best = -1;

	/* it can be in there twice: the nearer one */
	for (int i = 0; i < app.nctx; i++) {
		if (app.ctx[i] == t && (best < 0 || abs(i - here) < abs(best - here)))
			best = i;
	}
	if (best >= 0) {
		play_from_list(best);
		return;
	}
	for (int i = 0; a && i < a->n; i++) {
		if (a->tracks[i] == t) {
			play_list(a->tracks, a->n, i, a->title);
			return;
		}
	}
	play_list(&t, 1, 0, t->title);
}

static void list_play(int i)
{
	Track *t = list.songs[i];

	if (t->missing)
		toast("\"%s\" is not on disk any more.", t->title);
	else if (list.whole)
		play_from_list(i);
	else
		simple_play(t);
}

static void add_row(int kind, int at, float h)
{
	list.rows[list.nrows++] = (Row){ kind, at, list.height, h };
	list.height += h;
}

/* puts the songs under the headings of their albums and discs */
static void make_list(Track **songs, int n, bool whole)
{
	bool other = list.whole != whole || (whole ? list.list_gen != app.list_gen : list.first != songs[0]);
	bool discs = false;
	int disc = 0;

	list.songs = songs;
	if (!other && list.n == n && list.rows_gen == app.rows_gen)
		return;
	if (other) {
		list.scroll = 0;
		list.sel = -1;
		list.followed = NULL;
	}
	list.n = n;
	list.whole = whole;
	list.first = songs[0];
	list.list_gen = app.list_gen;
	list.rows_gen = app.rows_gen;
	list.rows = xrealloc(list.rows, 3 * (n + 1) * sizeof(Row));
	list.row_of = xrealloc(list.row_of, (n + 1) * sizeof(int));
	list.nrows = 0;
	list.height = 0;
	for (int i = 0; i < n; i++) {
		if (i == 0 || (whole && !same_album(songs[i - 1], songs[i]))) {
			if (whole)
				add_row(R_ALBUM, i, i ? HEAD_GAP + HEAD_H : HEAD_H);
			/* does it go over several discs? */
			discs = false;
			for (int k = i + 1; k < n && !discs && (!whole || same_album(songs[i], songs[k])); k++)
				discs = songs[k]->disc_no != songs[i]->disc_no;
			disc = -1;
		}
		if (discs && songs[i]->disc_no != disc) {
			disc = songs[i]->disc_no;
			add_row(R_DISC, i, DISC_H);
		}
		list.row_of[i] = list.nrows;
		add_row(R_SONG, i, ROW_H);
	}
	if (list.sel >= n)
		list.sel = -1;
}

/* where in the list the song is that plays, -1: not in it */
static int find_song(Track *t)
{
	if (list.whole) {
		/* a playlist can have it twice; the order knows which one it
		 * is (towards its end the order is one ahead already) */
		for (int k = app.order_pos; k >= 0 && k >= app.order_pos - 1; k--) {
			if (k < app.nctx && app.ctx[app.order[k]] == t)
				return app.order[k];
		}
	}
	for (int i = 0; i < list.n; i++) {
		if (list.songs[i] == t)
			return i;
	}
	return -1;
}

/* the heading a row is under */
static int head_of(int k)
{
	while (k > 0 && list.rows[k].kind != R_ALBUM)
		k--;
	return k;
}

/* where the cover in it begins: a heading has the gap above it as well */
static float head_top(int k)
{
	return list.rows[k].y + list.rows[k].h - HEAD_H;
}

/* scrolls so that a song is in sight, with a row to spare around it; @pin of
 * the page is taken up at the top */
static void bring_up(int i, float page, float pin)
{
	const Row *r = &list.rows[list.row_of[i]];
	float above = r->y - ROW_H - pin, below = r->y + r->h + ROW_H, top;

	if (above >= list.scroll && below <= list.scroll + page)
		return;
	if (above > list.scroll - page / 2 && below < list.scroll + page * 1.5f) {
		/* close by: no further than it takes */
		list.scroll = above < list.scroll ? above : below - page;
		return;
	}
	/* somewhere else: from the top of its album, if the song is in sight
	 * then */
	top = list.whole ? head_top(head_of(list.row_of[i])) : 0;
	list.scroll = below - top <= page ? top : r->y - page / 3 - pin / 2;
}

static void list_keys(int playing, float page)
{
	int move = 0;

	if (typing() || ui.layer != ui.top_layer)
		return;
	if (key(SDLK_UP))
		move = -1;
	if (key(SDLK_DOWN))
		move = 1;
	if (key(SDLK_PAGEUP))
		move = -(int)(page / ROW_H);
	if (key(SDLK_PAGEDOWN))
		move = (int)(page / ROW_H);
	if (key(SDLK_HOME))
		move = -list.n;
	if (key(SDLK_END))
		move = list.n;
	if (move) {
		int i = (list.sel < 0 ? playing : list.sel) + move;

		list.sel = i < 0 ? 0 : i >= list.n ? list.n - 1 : i;
		list.show_sel = true;
		ui.redraw = 2;
	}
	if ((key(SDLK_RETURN) || key(SDLK_KP_ENTER)) && list.sel >= 0)
		list_play(list.sel);
}

/* the heading of an album in a playlist */
static void draw_album(Rect r, int at, bool now)
{
	Track *t = list.songs[at];
	Album *a = t->album_ref;
	Rect pic = { r.x, r.y + r.h - HEAD_H, THUMB, THUMB };
	Rect all = { r.x, pic.y, r.w, HEAD_H };
	SDL_Texture *tex = art_thumb(t, THUMB);
	const char *title = a ? a->title : t->album;
	char sub[400], folder[256];
	bool hot = hover(all);

	if (!title[0]) {
		/* nothing is known of a file that is gone but where it was:
		 * the folder, or the one above for "CD1" and "Disc 2" */
		char *dir = path_dir(t->path);

		if (!strncasecmp(path_base(dir), "cd", 2) || !strncasecmp(path_base(dir), "disc", 4)) {
			char *up = path_dir(dir);

			free(dir);
			dir = up;
		}
		snprintf(folder, sizeof(folder), "%s", path_base(dir));
		free(dir);
		title = folder;
	}
	fill(pic, C_SURFACE);
	if (tex)
		image_fit(tex, pic);
	else
		icon(IC_NOTE, pic.x + THUMB / 2, pic.y + THUMB / 2, 18, C_BAND);
	outline(pic, 1, hot || now ? C_BRASS : C_BAND);
	snprintf(sub, sizeof(sub), "%s%s%.0d", a ? a->artist : t->artist[0] ? t->artist : "Not on disk",
			a && a->year ? "  \xC2\xB7  " : "", a ? a->year : 0);
	text_in(F_BLACK, 20, (Rect){ r.x + THUMB + 12, pic.y - 1, r.w - THUMB - 12, 25 }, 0, hot ? C_BRIGHT : C_BRASS, title);
	text_in(F_BODY, 12, (Rect){ r.x + THUMB + 12, pic.y + 23, r.w - THUMB - 12, 17 }, 0, C_MUTED, sub);
	if (hot) {
		tooltip("Double-click to go on from this album");
		if (ui.pressed[0] && ui.clicks >= 2)
			list_play(at);
		if (ui.pressed[2]) {
			int n = 1;

			while (at + n < list.n && same_album(t, list.songs[at + n]))
				n++;
			open_track_menu(list.songs + at, n, ui.mx, ui.my);
		}
	}
}

static void draw_song(Rect r, int i, bool now)
{
	Track *s = list.songs[i];
	/* in a playlist in line with the headings and their covers */
	float tx = list.whole ? THUMB + 12 : 34, title_w = r.w - tx - 60;
	Rect num = { r.x, r.y, tx - 6, r.h };
	float ic = r.x + tx - 19;
	int state = player_state();
	bool hot = hover(r), on_num = hot && in_rect(num, ui.mx, ui.my);
	char buf[32];

	if (i == list.sel) {
		fill(r, C_BAND);
		fill((Rect){ r.x, r.y, 3, r.h }, C_BRASS);
	} else if (hot) {
		fill(r, C_SURFACE);
	}
	if (s->missing) {
		text_in(F_BODY, 12.5f, (Rect){ num.x, r.y, num.w - 7, r.h }, 2, C_RUST, "!");
	} else if (hot) {
		icon(now && state == PLAYER_PLAYING ? IC_PAUSE : IC_PLAY, ic, r.y + r.h / 2, 11, on_num ? C_BRIGHT : C_BRASS);
	} else if (now) {
		icon(state == PLAYER_PLAYING ? IC_SPEAKER : IC_PAUSE, ic, r.y + r.h / 2, 11, C_BRASS);
	} else if (s->track_no) {
		snprintf(buf, sizeof(buf), "%d", s->track_no);
		text_in(F_BODY, 12.5f, (Rect){ num.x, r.y, num.w - 7, r.h }, 2, C_COMMENT, buf);
	}
	if (s->album_ref && !strcmp(s->album_ref->artist, "Various Artists") && r.w > 400) {
		float aw = floorf(title_w * 0.4f);

		title_w -= aw + 10;
		text_in(F_BODY, 12.5f, (Rect){ r.x + tx + title_w + 10, r.y, aw, r.h }, 0, C_MUTED, s->artist);
	}
	text_in(F_BODY, 13, (Rect){ r.x + tx, r.y, title_w, r.h }, 0,
			s->missing ? C_COMMENT : now ? C_BRASS : i == list.sel || hot ? C_BRIGHT : C_FG, s->title);
	if (s->duration_ms) {
		fmt_time(buf, sizeof(buf), s->duration_ms);
		text_in(F_BODY, 12.5f, (Rect){ r.x + r.w - 58, r.y, 56, r.h }, 2, C_MUTED, buf);
	}
	if (clicked(r)) {
		if (on_num && now && state != PLAYER_STOPPED)
			toggle_pause();
		else if (on_num || ui.clicks >= 2)
			list_play(i);
		else
			list.sel = i;
		ui.redraw = 2;
	}
	if (rclicked(r)) {
		list.sel = i;
		open_track_menu(&s, 1, ui.mx, ui.my);
	}
}

static void song_list(Rect r, Track *t)
{
	int playing = find_song(t), head, pinned = -1, lo = 0, hi = list.nrows;
	bool live = app.now && player_state() != PLAYER_STOPPED;
	float w = list.height > r.h ? r.w - 14 : r.w, pin = list.whole && r.h >= 220 ? PIN_H : 0, pin_y = 0;
	Rect page = r;
	unsigned gen = app.list_gen;

	/* follow the music from song to song, and the arrow keys */
	if (list.show_sel && list.sel >= 0)
		bring_up(list.sel, r.h, pin);
	else if (playing >= 0 && t != list.followed)
		bring_up(playing, r.h, pin);
	list.followed = t;
	list.show_sel = false;
	if (hover(r) && ui.wheel != 0) {
		list.scroll -= ui.wheel * ROW_H * 3;
		ui.wheel = 0;
	}
	if (list.scroll > list.height - r.h)
		list.scroll = list.height - r.h;
	if (list.scroll < 0)
		list.scroll = 0;
	list.scroll = floorf(list.scroll);

	head = playing >= 0 && list.whole ? head_of(list.row_of[playing]) : -1;
	/* from the first row that reaches into the page to the last */
	while (lo < hi) {
		int mid = (lo + hi) / 2;

		if (list.rows[mid].y + list.rows[mid].h <= list.scroll)
			lo = mid + 1;
		else
			hi = mid;
	}
	/* the album at the top keeps its heading in sight, until the next one
	 * pushes it out */
	if (pin > 0 && lo < list.nrows && head_top(head_of(lo)) < list.scroll) {
		int next = lo + 1;

		pinned = head_of(lo);
		while (next < list.nrows && list.rows[next].kind != R_ALBUM)
			next++;
		if (next < list.nrows)
			pin_y = fminf(0, head_top(next) - list.scroll - PIN_H);
		page.y += PIN_H + pin_y;
		page.h -= PIN_H + pin_y;
	}
	push_clip(page);
	for (int k = lo; k < list.nrows && list.rows[k].y < list.scroll + r.h; k++) {
		const Row *row = &list.rows[k];
		Rect at = { r.x, r.y + row->y - list.scroll, w, row->h };

		if (row->kind == R_SONG) {
			draw_song(at, row->at, live && row->at == playing);
		} else if (row->kind == R_ALBUM) {
			draw_album(at, row->at, live && k == head);
		} else {
			char disc[24];

			snprintf(disc, sizeof(disc), "Disc %d", list.songs[row->at]->disc_no);
			text_in(F_BODY, 11.5f, (Rect){ at.x + (list.whole ? THUMB + 12 : 4), at.y + 4, at.w - 20, at.h - 4 }, 0,
					C_COMMENT, disc);
		}
		/* a click has started another list: this one is history */
		if (app.list_gen != gen)
			break;
	}
	pop_clip();
	if (pinned >= 0 && app.list_gen == gen) {
		push_clip(r);
		draw_album((Rect){ r.x, r.y + pin_y, w, HEAD_H }, list.rows[pinned].at, live && pinned == head);
		fill((Rect){ r.x, r.y + pin_y + PIN_H - 1, w, 1 }, C_SURFACE);
		pop_clip();
	}
	scrollbar(ID_SCROLL, (Rect){ r.x + r.w - 10, r.y, 10, r.h }, &list.scroll, list.height);
	if (app.list_gen == gen)
		list_keys(playing, r.h - pin);
}

/* "Album" and the name of the playlist, over the list */
static void draw_tabs(Rect r)
{
	const char *name = app.list_name && app.list_name[0] ? app.list_name : "Playlist";
	char place[48] = "";
	float album_w = floorf(text_w(F_BODY, 13, "Album")) + 28, place_w = 0, name_w;

	if (r.w > 380) {
		char at[16], of[16];

		fmt_count(at, sizeof(at), app.order_pos + 1);
		fmt_count(of, sizeof(of), app.nctx);
		snprintf(place, sizeof(place), "%s of %s", at, of);
		place_w = text_w(F_BODY, 11.5f, place) + 14;
	}
	name_w = fminf(floorf(text_w(F_BODY, 13, name)) + 46, r.w - album_w - 4 - place_w);
	for (int i = 0; i < 2; i++) {
		Rect t = { r.x + (i ? album_w + 4 : 0), r.y, i ? name_w : album_w, r.h };
		bool on = (cfg.simple_list != 0) == (i == 1), hot = hover(t);
		Color c = on ? C_BRIGHT : hot ? C_FG : C_MUTED;

		if (on)
			fill(t, C_SURFACE);
		if (i) {
			icon(IC_LIST, t.x + 17, t.y + t.h / 2, 11, on ? C_BRASS : c);
			text_in(F_BODY, 13, (Rect){ t.x + 32, t.y, t.w - 42, t.h }, 0, c, name);
		} else {
			text_in(F_BODY, 13, t, 1, c, "Album");
		}
		if (on)
			fill((Rect){ t.x, t.y + t.h - 2, t.w, 2 }, C_BRASS);
		if (hot) {
			tooltip(i ? "Everything that is being played (Ctrl+P)" : "Only the album (Ctrl+P)");
			/* on the open one: back to the playing song */
			if (ui.pressed[0])
				simple_show_list(i == 1);
		}
	}
	if (place_w > 0)
		text_in(F_BODY, 11.5f, r, 2, C_COMMENT, place);
}

/* ---------- everything beside or below the cover ---------- */

static void controls(Rect r, Track *t)
{
	float cx = r.x + floorf(r.w / 2), cy = r.y + r.h / 2;
	/* the pictures in line with the text above, not their boxes */
	Rect menu = { r.x - 8, cy - 15, 30, 30 };

	transport(cx, cy);
	if (r.w >= 220) {
		shuffle_button((Rect){ cx - 105, cy - 15, 30, 30 });
		repeat_button((Rect){ cx + 75, cy - 15, 30, 30 });
	}
	if (r.w >= COLUMN_MIN - 2) {
		if (icon_button(menu, IC_LIST, false, "Menu"))
			open_menu(menu.x, menu.y + 32, t);
		if (icon_button((Rect){ r.x + r.w - 22, cy - 15, 30, 30 }, IC_LIBRARY, false, "Full library (Ctrl+M)"))
			set_simple(false);
	}
}

/* What there is room for, from the most to the least needed: the controls,
 * the song, the album, the volume, the list. */
static void column(Rect c, Track *t, Album *a, bool beside)
{
	const char *title = a ? a->title : t->album, *artist = a ? a->artist : t->artist;
	bool own_artist = t->artist[0] && strcmp(t->artist, artist);
	float left = c.h - SEEK_H - TRANSPORT_H - TRACK_H, y = c.y, used, list_h;
	float size = c.w > 420 ? 32 : 26, line_h = size * 1.15f;
	int lines = 0, room = (int)((left - 34) / line_h);
	bool with_artist, with_own = false, with_volume, with_list, tabs = simple_is_list();
	float over = tabs ? TABS_H + 20 : 16;	/* between the volume and the list */
	char sub[400];

	if (title[0] && left >= line_h + 34) {
		lines = text_lines(F_BLACK, size, 0, 0, c.w, line_h, room < 2 ? 1 : 2, 0, C_BRASS, title, false);
		left -= lines * line_h + 14;
	}
	with_artist = left >= 22;
	left -= with_artist ? 22 : 0;
	if (own_artist && left >= 20) {
		with_own = true;
		left -= 20;
	}
	with_volume = left >= 30;
	left -= with_volume ? 30 : 0;
	with_list = (a || tabs) && left >= over + 2 * ROW_H;
	list_h = with_list ? left - over : 0;
	used = c.h - left;
	/* without a list the rest stands in the middle, beside the cover */
	if (!with_list && beside)
		y += floorf((c.h - used) / 2);

	if (lines) {
		/* the letters begin a little below the top of their line */
		text_lines(F_BLACK, size, c.x, y - 4, c.w, line_h, lines, 0, C_BRASS, title, true);
		y += lines * line_h;
	}
	if (with_artist) {
		snprintf(sub, sizeof(sub), "%s%s%.0d", artist, a && a->year ? "  \xC2\xB7  " : "", a ? a->year : 0);
		text_in(F_BODY, 14, (Rect){ c.x, y, c.w, 22 }, 0, C_MUTED, sub);
		y += 22;
	}
	if (lines)
		y += 14;
	text_in(F_BOLD, 17, (Rect){ c.x, y, c.w, TRACK_H }, 0, C_BRIGHT, t->title);
	y += TRACK_H;
	if (with_own) {
		text_in(F_BODY, 13, (Rect){ c.x, y, c.w, 20 }, 0, C_MUTED, t->artist);
		y += 20;
	}
	seek_row((Rect){ c.x, y, c.w, SEEK_H }, t, true);
	y += SEEK_H;
	controls((Rect){ c.x, y, c.w, TRANSPORT_H }, t);
	y += TRANSPORT_H;
	if (with_volume) {
		float w = fminf(c.w, 238);

		volume_row((Rect){ c.x + floorf((c.w - w) / 2), y, w, 24 });
		y += 30;
	}
	if (with_list) {
		if (tabs)
			draw_tabs((Rect){ c.x, y + 6, c.w, TABS_H });
		fill((Rect){ c.x, tabs ? y + 6 + TABS_H : y + 5, c.w, 1 }, C_BAND);
		if (tabs && (cfg.simple_list || !a))
			make_list(app.ctx, app.nctx, true);
		else
			make_list(a->tracks, a->n, false);
		song_list((Rect){ c.x, y + over, c.w, list_h }, t);
	}
}

/* Where the cover goes: beside the rest or above it, whichever lets it be
 * larger. */
static void playing(Rect win, Track *t)
{
	Album *a = t->album_ref;
	float pad = fminf(win.w, win.h) < 460 ? 12 : 22, gap = pad + 6;
	float w = win.w - 2 * pad, h = win.h - 2 * pad;
	/* title, artist, song, scrub line, controls and volume, or just the
	 * song and its controls in a low window */
	float need = h < 420 ? SEEK_H + TRANSPORT_H + TRACK_H : 262;
	float beside = fminf(h, w - gap - COLUMN_MIN);
	/* half of a tall window, a little less when there is a long list to show */
	float share = cfg.simple_list && simple_is_list() ? 0.42f : 0.5f;
	float above = fminf(w, fminf(h - gap - need, fmaxf(h * share, h - gap - need - 8 * ROW_H)));
	const char *title = a ? a->title : t->album[0] ? t->album : t->title;
	const char *artist = a ? a->artist : t->artist;
	float side, cw, x;

	if (beside >= above) {
		side = floorf(beside);
		if (side < 60) {
			/* no room for a picture at all */
			column((Rect){ win.x + pad, win.y + pad, w, h }, t, a, true);
			return;
		}
		cw = fminf(w - side - gap, 680);
		x = win.x + floorf((win.w - side - gap - cw) / 2);
		big_cover((Rect){ x, win.y + floorf((win.h - side) / 2), side, side }, t, title, artist);
		column((Rect){ x + side + gap, win.y + pad, cw, h }, t, a, true);
	} else {
		side = floorf(above);
		cw = fminf(w, fmaxf(side, 680));
		x = win.x + floorf((win.w - cw) / 2);
		big_cover((Rect){ win.x + floorf((win.w - side) / 2), win.y + pad, side, side }, t, title, artist);
		column((Rect){ x, win.y + pad + side + gap, cw, h - side - gap }, t, a, false);
	}
}

/* before anything was ever played */
static void nothing(Rect win)
{
	float cx = win.x + win.w / 2, y = win.y + win.h / 2 - 80;
	int songs = 0;
	char line[80], n[32];

	for (int i = 0; i < lib_ntracks; i++)
		songs += !lib_tracks[i]->missing;
	fmt_count(n, sizeof(n), songs);
	text_in(F_BLACK, 44, (Rect){ win.x, y, win.w, 56 }, 1, C_BRASS, APP_NAME);
	if (lib_scanning())
		snprintf(line, sizeof(line), "Reading your music\xE2\x80\xA6");
	else if (songs)
		snprintf(line, sizeof(line), "%s songs, and nothing playing yet.", n);
	else
		snprintf(line, sizeof(line), "There is no music in the library yet.");
	text_in(F_BODY, 13.5f, (Rect){ win.x + 12, y + 60, win.w - 24, 24 }, 1, C_MUTED, line);
	if (songs && button((Rect){ cx - 156, y + 104, 150, 32 }, "Shuffle All Songs", true))
		play_all();
	if (button((Rect){ songs ? cx + 6 : cx - 75, y + 104, 150, 32 }, "Open the Library", !songs))
		set_simple(false);
	if (icon_button((Rect){ win.x + 14, win.y + 14, 30, 30 }, IC_LIST, false, "Menu"))
		open_menu(win.x + 14, win.y + 46, NULL);
}

void simple_draw(Rect win)
{
	Track *t;

	if (app.rows_dirty)
		rebuild_rows();		/* also brings the albums up to date */
	view_poll_menu();
	t = app.now ? app.now : app.last;
	poll_menu(t);
	fill(win, C_BG_DARK);
	if (t)
		playing(win, t);
	else
		nothing(win);

	if (app.toast[0] && ui.now < app.toast_until) {
		float w = fminf(text_w(F_BODY, 12.5f, app.toast) + 32, win.w - 24);
		Rect r = { win.x + floorf((win.w - w) / 2), win.y + win.h - 42, w, 28 };
		char *nl = strchr(app.toast, '\n');

		if (nl)
			*nl = ' ';
		fill(r, C_SURFACE);
		outline(r, 1, C_BRASS);
		text_in(F_BODY, 12.5f, (Rect){ r.x + 14, r.y, r.w - 28, r.h }, 1, C_BRASS, app.toast);
		ui_wake(app.toast_until + 10);
	}
}
