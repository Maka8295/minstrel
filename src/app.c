/* The window: transport bar on top, sources down the left, the view of
 * the chosen source in the middle, a status line below.  Also the play
 * order (the list being played, shuffle, repeat, the Up Next queue). */
#include "app.h"

#include <math.h>
#include <stdarg.h>

App app;

enum {
	ID_SEARCH = 1000, ID_VOLUME, ID_SEEK, ID_SIDE_SCROLL, ID_PL_MENU, ID_ADD_MENU,
};

enum {
	PM_PLAY = 1, PM_RENAME, PM_DELETE, PM_EXPORT, PM_NEW, PM_NEW_SMART, PM_IMPORT, PM_IMPORT_CMUS,
};

void toast(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(app.toast, sizeof(app.toast), fmt, ap);
	va_end(ap);
	app.toast_until = now_ms() + 5000;
	ui.redraw = 2;
}

/* ---------- play order ---------- */

static void order_build(int first)
{
	free(app.order);
	app.order = xmalloc((app.nctx + 1) * sizeof(int));
	for (int i = 0; i < app.nctx; i++)
		app.order[i] = i;
	if (cfg.shuffle && app.nctx > 1) {
		for (int i = app.nctx - 1; i > 0; i--) {
			int j = rand() % (i + 1);
			int t = app.order[i];

			app.order[i] = app.order[j];
			app.order[j] = t;
		}
		/* what plays now comes first */
		if (first >= 0) {
			for (int i = 0; i < app.nctx; i++) {
				if (app.order[i] == first) {
					app.order[i] = app.order[0];
					app.order[0] = first;
					break;
				}
			}
		}
		app.order_pos = 0;
	} else {
		app.order_pos = first >= 0 ? first : 0;
	}
}

void reshuffle(void)
{
	int cur = app.nctx && app.order ? app.order[app.order_pos] : -1;

	if (!app.nctx)
		return;
	order_build(cur);
	refresh_next();
}

/* what would follow the current track */
static bool peek_next(bool user)
{
	app.pending.valid = false;
	if (app.nupnext) {
		app.pending.t = app.upnext[0];
		app.pending.from_upnext = true;
		app.pending.valid = true;
		return true;
	}
	if (!app.nctx)
		return false;
	if (cfg.repeat == REPEAT_ONE && !user && app.now) {
		app.pending.t = app.now;
		app.pending.from_upnext = false;
		app.pending.order_pos = app.order_pos;
		app.pending.valid = true;
		return true;
	}
	for (int step = 1; step <= app.nctx; step++) {
		int pos = app.order_pos + step;
		Track *t;

		if (pos >= app.nctx) {
			if (cfg.repeat != REPEAT_ALL)
				return false;
			pos %= app.nctx;
		}
		t = app.ctx[app.order[pos]];
		if (t->missing)
			continue;
		app.pending.t = t;
		app.pending.from_upnext = false;
		app.pending.order_pos = pos;
		app.pending.valid = true;
		return true;
	}
	return false;
}

static void commit_pending(void)
{
	if (!app.pending.valid)
		return;
	if (app.pending.from_upnext) {
		if (app.nupnext && app.upnext[0] == app.pending.t)
			queue_remove(0);
	} else {
		app.order_pos = app.pending.order_pos;
	}
	app.pending.valid = false;
}

void refresh_next(void)
{
	if (player_state() == PLAYER_STOPPED)
		return;
	player_set_next(peek_next(false) ? app.pending.t : NULL);
	if (app.source == SRC_UPNEXT)
		app.rows_dirty = true;
}

static void update_title(void)
{
	if (app.now) {
		char *s = xasprintf("%s%s%s - %s", app.now->title, app.now->artist[0] ? " \xE2\x80\x94 " : "",
				app.now->artist, APP_NAME);

		SDL_SetWindowTitle(ui.win, s);
		free(s);
	} else {
		SDL_SetWindowTitle(ui.win, APP_NAME);
	}
}

static void set_now(Track *t)
{
	app.now = t;
	if (t) {
		app.last = t;
		app.ended = false;
		session_touch();
	}
	update_title();
	ui.redraw = 2;
}

static void start(Track *t)
{
	set_now(t);
	player_play(t, 0);
	refresh_next();
}

void load_track(Track *t, int ms)
{
	set_now(t);
	player_load(t, ms);
	refresh_next();
}

static void stop(void)
{
	player_stop();
	set_now(NULL);
}

/* @name: what the list is called, for the simple player and "minstrel status" */
void play_list(Track **list, int n, int start_at, const char *name)
{
	Track **copy;
	char *called;

	if (n <= 0)
		return;
	if (start_at < 0) {
		/* "play this list": from the top, or anywhere when shuffling */
		start_at = cfg.shuffle ? rand() % n : 0;
	}
	/* skip to something that exists */
	for (int i = 0; i < n && list[start_at]->missing; i++)
		start_at = (start_at + 1) % n;
	if (list[start_at]->missing) {
		toast("These files are not on disk any more.");
		return;
	}
	copy = xmalloc(n * sizeof(Track *));
	memcpy(copy, list, n * sizeof(Track *));
	called = name ? xstrdup(name) : NULL;
	free(app.ctx);
	free(app.list_name);
	app.ctx = copy;
	app.nctx = n;
	app.list_name = called;
	app.list_gen++;
	order_build(start_at);
	start(app.ctx[app.order[app.order_pos]]);
}

/* Another song of the list that is playing.  When it is shuffled the song is
 * taken from its place in the order and put in here: what was heard stays
 * behind, what is still to come stays ahead, and "previous" leads back. */
void play_from_list(int i)
{
	int at = 0, *o = app.order;

	if (i < 0 || i >= app.nctx || app.ctx[i]->missing)
		return;
	while (at < app.nctx - 1 && o[at] != i)
		at++;
	if (!cfg.shuffle) {
		app.order_pos = at;
	} else if (at != app.order_pos) {
		memmove(&o[at], &o[at + 1], (app.nctx - at - 1) * sizeof(int));
		if (at < app.order_pos)
			app.order_pos--;
		memmove(&o[app.order_pos + 2], &o[app.order_pos + 1], (app.nctx - app.order_pos - 2) * sizeof(int));
		o[++app.order_pos] = i;
	}
	start(app.ctx[i]);
}

void play_next_user(void)
{
	Track *t;

	if (!peek_next(true)) {
		stop();
		app.ended = true;
		return;
	}
	t = app.pending.t;
	commit_pending();
	start(t);
}

void play_prev_user(void)
{
	if (player_state() != PLAYER_STOPPED && player_position_ms() > 3000) {
		player_seek(0);
		return;
	}
	if (!app.nctx)
		return;
	for (int pos = app.order_pos - 1; pos >= 0; pos--) {
		Track *t = app.ctx[app.order[pos]];

		if (!t->missing) {
			app.order_pos = pos;
			start(t);
			return;
		}
	}
	if (player_state() != PLAYER_STOPPED)
		player_seek(0);
}

/* the list that was playing before the stop: from the same song, or from the
 * beginning when it had come to its end */
static bool play_again(void)
{
	if (!app.nctx)
		return false;
	if (app.ended)
		order_build(-1);
	for (int pos = app.order_pos; pos < app.nctx; pos++) {
		Track *t = app.ctx[app.order[pos]];

		if (!t->missing) {
			app.order_pos = pos;
			start(t);
			return true;
		}
	}
	return false;
}

void toggle_pause(void)
{
	int st = player_state();

	if (st == PLAYER_PLAYING) {
		player_pause(true);
	} else if (st == PLAYER_PAUSED) {
		player_pause(false);
	} else {
		/* stopped: what is selected, else the list that was played
		 * last, else whatever is in front */
		int from = -1;

		for (int i = 0; i < app.nrows && from < 0 && !cfg.simple; i++) {
			if (app.sel[i])
				from = i;
		}
		if (from >= 0 || !play_again())
			play_list(app.rows, app.nrows, from, view_name());
	}
	ui.redraw = 2;
}

void queue_tracks(Track **t, int n, bool front)
{
	Track **add = xmalloc((n + 1) * sizeof(Track *));
	int added = 0;

	for (int i = 0; i < n; i++) {
		if (!t[i]->missing)
			add[added++] = t[i];
	}
	if (!added) {
		free(add);
		return;
	}
	app.upnext = xrealloc(app.upnext, (app.nupnext + added) * sizeof(Track *));
	if (front) {
		memmove(app.upnext + added, app.upnext, app.nupnext * sizeof(Track *));
		memcpy(app.upnext, add, added * sizeof(Track *));
	} else {
		memcpy(app.upnext + app.nupnext, add, added * sizeof(Track *));
	}
	app.nupnext += added;
	if (added == 1)
		toast("%s \"%s\"", front ? "Playing next:" : "Added to Up Next:", add[0]->title);
	else
		toast("%s %d songs", front ? "Playing next:" : "Added to Up Next:", added);
	free(add);
	if (player_state() == PLAYER_STOPPED) {
		/* nothing playing: start the queue */
		play_next_user();
	} else {
		refresh_next();
	}
	app.rows_dirty = true;
}

void queue_remove(int idx)
{
	if (idx < 0 || idx >= app.nupnext)
		return;
	memmove(&app.upnext[idx], &app.upnext[idx + 1], (app.nupnext - idx - 1) * sizeof(Track *));
	app.nupnext--;
	if (app.source == SRC_UPNEXT)
		app.rows_dirty = true;
}

void set_volume(double v)
{
	cfg.volume = v < 0 ? 0 : v > 1 ? 1 : v;
	player_settings_changed();
	ui.redraw = 2;
}

void rate_track(Track *t, int rating)
{
	t->rating = rating < 0 ? 0 : rating > 5 ? 5 : rating;
	lib_mark_dirty();
}

void app_player_event(const SDL_Event *e)
{
	Track *t = e->user.data1;

	switch (e->user.code) {
	case PEV_NEXT_TAKEN:
		if (app.pending.valid && app.pending.t == t)
			commit_pending();
		refresh_next();
		break;
	case PEV_TRACK_STARTED:
		set_now(t);
		app.error_streak = 0;
		if (app.source == SRC_UPNEXT)
			app.rows_dirty = true;
		break;
	case PEV_TRACK_FINISHED:
		if (t) {
			t->plays++;
			t->last_played = wall_time();
			lib_mark_dirty();
			if (app.source == SRC_PLAYLIST && app.pl && app.pl->builtin)
				app.rows_dirty = true;
		}
		break;
	case PEV_STOPPED:
		set_now(NULL);
		app.ended = !e->user.data2;
		/* a file that would not play: try the one after it */
		if (!e->user.data2 && now_ms() - app.last_error < 3000 && app.error_streak < 5) {
			app.error_streak++;
			play_next_user();
		}
		break;
	case PEV_ERROR:
		toast("%s", (char *)e->user.data1);
		free(e->user.data1);
		app.last_error = now_ms();
		break;
	}
	ui.redraw = 2;
}

/* ---------- sources ---------- */

/* the two faces of the window: the library, and the simple player */
void set_simple(bool on)
{
	if (cfg.simple == on)
		return;
	cfg.simple = on;
	app.drag.armed = app.drag.active = false;
	ui.focus = 0;
	config_save();
	ui.redraw = 2;
}

void set_source(int source, Playlist *pl)
{
	set_simple(false);
	app.source = source;
	app.pl = pl;
	app.open_album = NULL;
	free(app.pane_sel);
	app.pane_sel = NULL;
	app.rows_dirty = true;
	app.scroll_table = app.scroll_group = app.scroll_pane = 0;
	app.cursor = app.anchor = -1;
	app.pl_sort_col = COL_NO;
	app.pl_sort_desc = 0;
	ui.redraw = 2;
}

void open_prompt(int kind, const char *initial, Playlist *pl)
{
	app.dialog = DLG_PROMPT;
	app.prompt_kind = kind;
	app.dlg_pl = pl;
	textfield_set(&app.prompt, initial ? initial : "");
	app.prompt.all = app.prompt.buf[0] != 0;
	ui.next_focus = 5000;	/* the prompt's field */
	ui.redraw = 2;
}

/* ---------- transport bar ---------- */

static void transport_button(Rect r, int ic, float size, bool framed, const char *tip_text, void (*act)(void))
{
	bool hot = hover(r);

	if (framed)
		frame_fill(r, hot ? C_BAND : C_SURFACE);
	else if (hot)
		fill(r, C_SURFACE);
	icon(ic, r.x + r.w / 2, r.y + r.h / 2, size, hot ? C_BRIGHT : framed ? C_BRASS : C_FG);
	if (hot)
		tooltip(tip_text);
	if (hot && ui.pressed[0])
		act();
}

void transport(float cx, float cy)
{
	bool playing = player_state() == PLAYER_PLAYING;

	transport_button((Rect){ cx - 67, cy - 18, 36, 36 }, IC_PREV, 18, false, "Previous (Ctrl+Left)", play_prev_user);
	transport_button((Rect){ cx - 25, cy - 25, 50, 50 }, playing ? IC_PAUSE : IC_PLAY, 20, true,
			playing ? "Pause (Space)" : "Play (Space)", toggle_pause);
	transport_button((Rect){ cx + 31, cy - 18, 36, 36 }, IC_NEXT, 18, false, "Next (Ctrl+Right)", play_next_user);
}

void shuffle_button(Rect r)
{
	if (icon_button(r, IC_SHUFFLE, cfg.shuffle, cfg.shuffle ? "Shuffle is on" : "Shuffle")) {
		cfg.shuffle = !cfg.shuffle;
		reshuffle();
	}
}

void repeat_button(Rect r)
{
	if (icon_button(r, cfg.repeat == REPEAT_ONE ? IC_REPEAT_ONE : IC_REPEAT, cfg.repeat != REPEAT_OFF,
			cfg.repeat == REPEAT_OFF ? "Repeat" : cfg.repeat == REPEAT_ALL ? "Repeating all" : "Repeating this song")) {
		cfg.repeat = (cfg.repeat + 1) % 3;
		refresh_next();
	}
}

void volume_row(Rect r)
{
	double v = cfg.volume;
	char label[64];

	icon(v <= 0 ? IC_SPEAKER : IC_VOLUME, r.x + 12, r.y + r.h / 2, 16, C_MUTED);
	if (slider(ID_VOLUME, (Rect){ r.x + 28, r.y + r.h / 2 - 10, r.w - 28, 20 }, &v, 0, 1))
		set_volume(v);
	if (hover(r)) {
		if (ui.wheel != 0) {
			set_volume(cfg.volume + ui.wheel * 0.05);
			ui.wheel = 0;
		}
		snprintf(label, sizeof(label), cfg.volume >= 1 ? "Volume 100%% (untouched)" : "Volume %d%%",
				(int)(cfg.volume * 100 + 0.5));
		tooltip(label);
	}
}

/* The scrub line, with the time gone on its left and the time to go on its
 * right.  @edges: those keep to the ends of the row, not to the line. */
void seek_row(Rect r, Track *t, bool edges)
{
	static int drag_ms = -1;
	bool live = t == app.now && player_state() != PLAYER_STOPPED;
	int pos = live ? player_position_ms() : 0, dur = t->duration_ms;
	char a[32], b[32] = "-";
	float f, tw;
	Rect bar, hit;

	/* the most the times can take: "-4:22", or "-1:02:33" in a long mix */
	fmt_time(b + 1, sizeof(b) - 1, dur);
	tw = fmaxf(text_w(F_BODY, 11.5f, b) + 3, 40);
	bar = (Rect){ r.x + tw + 6, r.y + (r.h - 6) / 2, r.w - 2 * tw - 12, 6 };
	hit = (Rect){ bar.x - 4, r.y, bar.w + 8, r.h };
	if (live && hover(hit)) {
		ui.cursor = SDL_SYSTEM_CURSOR_POINTER;
		if (ui.pressed[0])
			ui.active = ID_SEEK;
	}
	if (live && ui.active == ID_SEEK && dur > 0) {
		float g = (ui.mx - bar.x) / bar.w;

		g = g < 0 ? 0 : g > 1 ? 1 : g;
		drag_ms = (int)(g * dur);
		if (!ui.down[0]) {
			player_seek(drag_ms);
			drag_ms = -1;
		}
	} else if (drag_ms >= 0) {
		player_seek(drag_ms);
		drag_ms = -1;
	}
	if (drag_ms >= 0)
		pos = drag_ms;
	if (pos > dur && dur > 0)
		pos = dur;
	f = dur > 0 ? (float)pos / dur : 0;
	fmt_time(a, sizeof(a), pos);
	fmt_time(b + 1, sizeof(b) - 1, dur - pos);
	text_in(F_BODY, 11.5f, (Rect){ r.x, r.y, tw, r.h }, edges ? 0 : 2, C_MUTED, a);
	text_in(F_BODY, 11.5f, (Rect){ r.x + r.w - tw, r.y, tw, r.h }, edges ? 2 : 0, C_MUTED, b);
	fill(bar, C_BG_DARK);
	outline(bar, 1, C_BAND);
	fill((Rect){ bar.x, bar.y, bar.w * f, bar.h }, C_BRASS);
	fill((Rect){ bar.x + bar.w * f - 1.5f, bar.y - 3, 3, bar.h + 6 }, C_BRIGHT);
	if (player_state() == PLAYER_PLAYING)
		ui_wake(ui.now + 250);
}

static void draw_lcd(Rect r)
{
	Track *t = app.now;
	float pad = 8, tx, tw;

	frame_fill(r, C_SURFACE);
	if (!t) {
		text_in(F_BLACK, 34, r, 1, C_BRONZE, APP_NAME);
	} else {
		Rect ar = { r.x + pad, r.y + pad, r.h - 2 * pad, r.h - 2 * pad };
		SDL_Texture *cover = art_thumb(t, ar.h);
		char sub[600];

		fill(ar, C_BG_DARK);
		if (cover)
			image_fit(cover, ar);
		else
			icon(IC_NOTE, ar.x + ar.w / 2, ar.y + ar.h / 2, 22, C_BAND);
		if (hover(ar)) {
			ui.cursor = SDL_SYSTEM_CURSOR_POINTER;
			outline(ar, 1, C_BRASS);
			tooltip("Simple player (Ctrl+M)");
			if (ui.pressed[0])
				set_simple(true);
		}
		tx = ar.x + ar.w + 12;
		tw = r.x + r.w - 70 - tx;
		text_fit(F_BOLD, 15, tx, r.y + 9, tw, 1, C_BRIGHT, t->title);
		snprintf(sub, sizeof(sub), "%s%s%s", t->artist, t->artist[0] && t->album[0] ? " \xE2\x80\x94 " : "", t->album);
		text_fit(F_BODY, 12.5f, tx, r.y + 28, tw, 1, C_MUTED, sub);
		seek_row((Rect){ tx, r.y + r.h - 24, r.x + r.w - 12 - tx, 20 }, t, false);
	}
	shuffle_button((Rect){ r.x + r.w - 62, r.y + 8, 24, 20 });
	repeat_button((Rect){ r.x + r.w - 34, r.y + 8, 24, 20 });
}

static void draw_topbar(void)
{
	Rect bar = { 0, 0, ui.w, TOP_H };
	/* the search field and the button right of it */
	float search_w = ui.w < 900 ? 170 : 230, right_w = search_w + 36 + 36;
	float lcd_x = 316, lcd_w = ui.w - lcd_x - right_w;
	Rect sr;

	fill(bar, C_BG_DARK);
	fill((Rect){ 0, TOP_H - 1, ui.w, 1 }, C_BAND);

	transport(85, 40);
	volume_row((Rect){ 166, 24, 132, 32 });

	if (lcd_w > 640) {
		lcd_x += (lcd_w - 640) / 2;
		lcd_w = 640;
		/* centred in the window when there is room */
		if ((ui.w - 640) / 2 > 316 && (ui.w + 640) / 2 < ui.w - right_w)
			lcd_x = (ui.w - 640) / 2;
	}
	if (lcd_w < 200)
		lcd_w = 200;
	draw_lcd((Rect){ lcd_x, 7, lcd_w, TOP_H - 15 });

	if (icon_button((Rect){ ui.w - 18 - 28, 25, 28, 28 }, IC_COVER, false, "Simple player: the album, with a large cover (Ctrl+M)"))
		set_simple(true);
	sr = (Rect){ ui.w - search_w - 18 - 36, 25, search_w, 28 };
	{
		Rect field = { sr.x + 26, sr.y, sr.w - 26, sr.h };
		bool had = app.search.buf[0] != 0;

		fill((Rect){ sr.x, sr.y, 27, sr.h }, C_SURFACE);
		icon(IC_SEARCH, sr.x + 14, sr.y + 14, 13, ui.focus == ID_SEARCH ? C_BRASS : C_MUTED);
		if (ui.focus == ID_SEARCH && key(SDLK_ESCAPE)) {
			if (app.search.buf[0])
				textfield_set(&app.search, "");
			else
				ui.focus = 0;
		}
		textfield(ID_SEARCH, field, &app.search, "Search");
		outline(sr, 1, ui.focus == ID_SEARCH ? C_BRASS : C_BRONZE);
		if (had) {
			Rect x = { sr.x + sr.w - 24, sr.y + 4, 20, 20 };

			fill(x, C_SURFACE);
			if (icon_button(x, IC_CROSS, false, "Clear the search"))
				textfield_set(&app.search, "");
		}
	}
	if (strcmp(app.search.buf, app.last_query)) {
		snprintf(app.last_query, sizeof(app.last_query), "%s", app.search.buf);
		app.rows_dirty = true;
		app.scroll_table = app.scroll_grid = app.scroll_group = 0;
	}
}

/* ---------- sidebar ---------- */

static bool side_item(float *y, float w, int ic, const char *label, bool selected, Rect *out)
{
	Rect r = { 0, *y, w, 26 };
	bool hot = hover(r);

	*y += 26;
	if (out)
		*out = r;
	if (selected) {
		fill(r, C_BAND);
		fill((Rect){ 0, r.y, 3, r.h }, C_BRASS);
	} else if (hot) {
		fill(r, C_SURFACE);
	}
	icon(ic, 24, r.y + 13, 12, selected ? C_BRASS : C_MUTED);
	text_in(F_BODY, 13.5f, (Rect){ 42, r.y, w - 50, r.h }, 0, selected ? C_BRIGHT : C_FG, label);
	return hot && ui.pressed[0];
}

static void side_header(float *y, float w, const char *label)
{
	*y += 14;
	text_in(F_BODY, 11, (Rect){ 16, *y, w - 32, 15 }, 0, C_COMMENT, label);
	fill((Rect){ 16 + text_w(F_BODY, 11, label) + 8, *y + 7, w - 32 - text_w(F_BODY, 11, label) - 8, 1 }, C_SURFACE);
	*y += 20;
}

static void playlist_menu(Playlist *p, float x, float y)
{
	menu_open(ID_PL_MENU, x, y);
	app.dlg_pl = p;
	menu_add("Play", PM_PLAY, 0);
	menu_sep();
	if (!p->builtin) {
		menu_add("Rename\xE2\x80\xA6", PM_RENAME, 0);
		menu_add("Delete", PM_DELETE, 0);
	}
	menu_add("Export as M3U\xE2\x80\xA6", PM_EXPORT, 0);
}

static void draw_sidebar(Rect area)
{
	float w = area.w, y, content;
	/* the cover gives way when it would leave no room for the playlists */
	float art_h = cfg.sidebar_art && app.now && area.h - w > 340 ? w : 0;
	Rect list = { area.x, area.y, w, area.h - art_h };
	Rect r, plus;
	int id;
	intptr_t arg;
	bool dragging = app.drag.active;

	fill(area, C_BG_DARK);
	fill((Rect){ area.x + w - 1, area.y, 1, area.h }, C_BAND);

	push_clip(list);
	y = area.y - app.scroll_side;
	side_header(&y, w, "LIBRARY");
	if (side_item(&y, w - 1, IC_NOTE, "Songs", app.source == SRC_SONGS, NULL))
		set_source(SRC_SONGS, NULL);
	if (side_item(&y, w - 1, IC_GRID, "Albums", app.source == SRC_ALBUMS, NULL))
		set_source(SRC_ALBUMS, NULL);
	if (side_item(&y, w - 1, IC_PERSON, "Artists", app.source == SRC_ARTISTS, NULL))
		set_source(SRC_ARTISTS, NULL);
	if (side_item(&y, w - 1, IC_TAG, "Genres", app.source == SRC_GENRES, NULL))
		set_source(SRC_GENRES, NULL);
	{
		char label[64];

		if (app.nupnext)
			snprintf(label, sizeof(label), "Up Next (%d)", app.nupnext);
		else
			snprintf(label, sizeof(label), "Up Next");
		if (side_item(&y, w - 1, IC_QUEUE, label, app.source == SRC_UPNEXT, &r))
			set_source(SRC_UPNEXT, NULL);
		if (dragging && in_rect(r, ui.mx, ui.my)) {
			outline(r, 1, C_BRASS);
			if (!ui.down[0]) {
				Track **t;
				int n = selection(&t);

				queue_tracks(t, n, false);
				free(t);
			}
		}
	}

	side_header(&y, w, "PLAYLISTS");
	plus = (Rect){ w - 30, y - 24, 20, 20 };
	if (icon_button(plus, IC_PLUS, false, "New playlist")) {
		menu_open(ID_ADD_MENU, plus.x, plus.y + 22);
		menu_add("New Playlist\xE2\x80\xA6", PM_NEW, 0);
		menu_add("New Smart Playlist from the Search\xE2\x80\xA6", PM_NEW_SMART, 0);
		menu_sep();
		menu_add("Import a Playlist File\xE2\x80\xA6", PM_IMPORT, 0);
		menu_add("Import Playlists from cmus", PM_IMPORT_CMUS, 0);
	}
	for (int i = 0; i < nplaylists; i++) {
		Playlist *p = playlists[i];
		bool sel = app.source == SRC_PLAYLIST && app.pl == p;

		if (side_item(&y, w - 1, p->smart ? IC_GEAR : IC_LIST, p->name, sel, &r)) {
			set_source(SRC_PLAYLIST, p);
			if (ui.clicks >= 2) {
				/* a double click plays it */
				rebuild_rows();
				play_list(app.rows, app.nrows, -1, view_name());
			}
		}
		if (rclicked(r))
			playlist_menu(p, ui.mx, ui.my);
		/* songs dragged onto a playlist */
		if (dragging && !p->smart && in_rect(r, ui.mx, ui.my) && in_rect(list, ui.mx, ui.my)) {
			outline(r, 1, C_BRASS);
			if (!ui.down[0]) {
				Track **t;
				int n = selection(&t);

				for (int k = 0; k < n; k++)
					pl_add(p, t[k]);
				free(t);
				pl_save_all();
				toast(n == 1 ? "Added %d song to %s" : "Added %d songs to %s", n, p->name);
				if (sel)
					app.rows_dirty = true;
			}
		}
	}
	content = y + app.scroll_side - area.y + 12;
	pop_clip();
	if (hover(list) && ui.wheel != 0) {
		app.scroll_side -= ui.wheel * 52;
		ui.wheel = 0;
	}
	if (app.scroll_side > content - list.h)
		app.scroll_side = content - list.h;
	if (app.scroll_side < 0)
		app.scroll_side = 0;

	if (art_h > 0) {
		Rect ar = { area.x, area.y + area.h - art_h, w - 1, art_h };
		SDL_Texture *t = art_get(app.now, true);

		fill(ar, C_BG_DARK);
		fill((Rect){ ar.x, ar.y, ar.w, 1 }, C_BAND);
		ar = (Rect){ ar.x + 8, ar.y + 9, ar.w - 16, ar.h - 17 };
		if (t) {
			image_fit(t, ar);
		} else {
			outline(ar, 1, C_SURFACE);
			icon(IC_NOTE, ar.x + ar.w / 2, ar.y + ar.h / 2, 56, C_SURFACE);
		}
		if (clicked(ar) && ui.clicks >= 2)
			view_reveal(app.now);
	}

	if (menu_result(ID_PL_MENU, &id, &arg) && app.dlg_pl) {
		Playlist *p = app.dlg_pl;

		switch (id) {
		case PM_PLAY:
			set_source(SRC_PLAYLIST, p);
			rebuild_rows();
			play_list(app.rows, app.nrows, -1, view_name());
			break;
		case PM_RENAME:
			open_prompt(PROMPT_RENAME_PL, p->name, p);
			break;
		case PM_DELETE:
			app.dialog = DLG_CONFIRM;
			break;
		case PM_EXPORT: {
			char *def = xasprintf("%s/%s.m3u8", cfg.music_dir, p->name);

			open_prompt(PROMPT_EXPORT, def, p);
			free(def);
			break;
		}
		}
	}
	if (menu_result(ID_ADD_MENU, &id, &arg)) {
		switch (id) {
		case PM_NEW:
			app.nheld = 0;
			open_prompt(PROMPT_NEW_PL, "", NULL);
			break;
		case PM_NEW_SMART:
			if (!app.search.buf[0])
				toast("Type something into the search box first; the smart playlist keeps that search.");
			else
				open_prompt(PROMPT_SMART_PL, app.search.buf, NULL);
			break;
		case PM_IMPORT:
			open_prompt(PROMPT_IMPORT, "", NULL);
			break;
		case PM_IMPORT_CMUS: {
			int n = pl_import_cmus();

			if (n)
				lib_scan_start();
			toast(n ? "Imported %d playlists." : "No new cmus playlists were found.", n);
			break;
		}
		}
	}
}

/* ---------- status line ---------- */

static void describe_path(char *buf, size_t n, const SignalPath *p)
{
	char src[64], out[64];

	if (p->src.bits)
		snprintf(src, sizeof(src), "%s %g kHz / %d-bit", p->codec, p->src.rate / 1000.0, p->src.bits);
	else
		snprintf(src, sizeof(src), "%s %g kHz", p->codec, p->src.rate / 1000.0);
	snprintf(out, sizeof(out), "%s %g kHz / %s", !strcmp(p->backend, "pipewire") ? "PipeWire" :
			!strcmp(p->backend, "alsa") ? "ALSA" : p->backend, p->out.rate / 1000.0,
			p->out.fmt == SF_F32 ? "32-bit float" : p->out.fmt == SF_S16 ? "16-bit" :
			p->out.fmt == SF_S32 ? "32-bit" : "24-bit");
	snprintf(buf, n, "%s  \xE2\x86\x92  %s", src, out);
}

static void draw_status(Rect r)
{
	char buf[300], path[200] = "";
	SignalPath p;
	float pw = 0;
	Rect line;

	fill(r, C_BG_DARK);
	fill((Rect){ r.x, r.y, r.w, 1 }, C_BAND);
	player_get_path(&p);
	if (p.active && player_state() != PLAYER_STOPPED) {
		Rect hit;
		bool shared = !strcmp(p.backend, "pipewire");
		const char *badge = !p.bit_perfect ? "PROCESSED" : !shared ? "BIT-PERFECT" :
			p.device_rate ? "RESAMPLED BY PIPEWIRE" : "BIT-PERFECT TO PIPEWIRE";
		bool good = p.bit_perfect && !(shared && p.device_rate);
		float bw = text_w(F_BODY, 10.5f, badge) + 12;

		describe_path(path, sizeof(path), &p);
		pw = text_w(F_BODY, 12, path) + bw + 30;
		hit = (Rect){ r.x + r.w - pw, r.y + 1, pw, r.h - 1 };
		if (hover(hit)) {
			fill(hit, C_SURFACE);
			tooltip("Show the signal path");
			if (ui.pressed[0])
				app.dialog = DLG_PATH;
		}
		text_in(F_BODY, 12, (Rect){ hit.x + 10, r.y + 1, pw, r.h - 1 }, 0, C_MUTED, path);
		outline((Rect){ r.x + r.w - bw - 10, r.y + 5, bw, 17 }, 1, good ? C_MOSS : C_BRONZE);
		text_in(F_BODY, 10.5f, (Rect){ r.x + r.w - bw - 10, r.y + 5, bw, 17 }, 1, good ? C_SAGE : C_MUTED, badge);
	}
	line = (Rect){ r.x + 12, r.y + 1, r.w - pw - 24, r.h - 1 };
	if (app.toast[0] && ui.now < app.toast_until) {
		char *nl = strchr(app.toast, '\n');

		/* one line here; the rest of a long message follows the dash */
		if (nl)
			*nl = ' ';
		text_in(F_BODY, 12.5f, line, 0, C_BRASS, app.toast);
		ui_wake(app.toast_until + 10);
	} else if (lib_scanning()) {
		char n[32];

		fmt_count(n, sizeof(n), lib_scan_progress());
		snprintf(buf, sizeof(buf), "Reading the music folder\xE2\x80\xA6 %s new or changed", n);
		text_in(F_BODY, 12.5f, line, 0, C_SAGE, buf);
	} else {
		view_summary(buf, sizeof(buf));
		text_in(F_BODY, 12.5f, line, 0, C_MUTED, buf);
	}
}

/* ---------- shortcuts ---------- */

static void global_keys(void)
{
	if (key_mod(SDLK_Q, true, false))
		app.quit = true;
	if (key_mod(SDLK_M, true, false))
		set_simple(!cfg.simple);
	if (key_mod(SDLK_P, true, false) && cfg.simple && simple_is_list())
		simple_show_list(!cfg.simple_list);
	if (key_mod(SDLK_F, true, false) || (!typing() && key(SDLK_SLASH))) {
		set_simple(false);
		ui.next_focus = ID_SEARCH;
		app.search.all = app.search.buf[0] != 0;
	}
	if (key_mod(SDLK_RIGHT, true, false))
		play_next_user();
	if (key_mod(SDLK_LEFT, true, false))
		play_prev_user();
	if (key_mod(SDLK_UP, true, false))
		set_volume(cfg.volume + 0.05);
	if (key_mod(SDLK_DOWN, true, false))
		set_volume(cfg.volume - 0.05);
	if (key_mod(SDLK_N, true, false)) {
		app.nheld = 0;
		open_prompt(PROMPT_NEW_PL, "", NULL);
	}
	if (key_mod(SDLK_COMMA, true, false))
		app.dialog = DLG_PREFS;
	if (key_mod(SDLK_E, true, false))
		app.dialog = DLG_EQ;
	if (key_mod(SDLK_L, true, false) && app.now)
		view_reveal(app.now);
	if (key_mod(SDLK_1, true, false))
		set_source(SRC_SONGS, NULL);
	if (key_mod(SDLK_2, true, false))
		set_source(SRC_ALBUMS, NULL);
	if (key_mod(SDLK_3, true, false))
		set_source(SRC_ARTISTS, NULL);
	if (key_mod(SDLK_4, true, false))
		set_source(SRC_GENRES, NULL);
	if (key_mod(SDLK_U, true, false) && !typing())
		set_source(SRC_UPNEXT, NULL);
	if (key_mod(SDLK_S, true, false)) {
		cfg.shuffle = !cfg.shuffle;
		reshuffle();
		toast(cfg.shuffle ? "Shuffle on" : "Shuffle off");
	}
	if (key_mod(SDLK_R, true, false)) {
		cfg.repeat = (cfg.repeat + 1) % 3;
		refresh_next();
		toast(cfg.repeat == REPEAT_OFF ? "Repeat off" : cfg.repeat == REPEAT_ALL ? "Repeat all" : "Repeat this song");
	}
	if (key(SDLK_F5)) {
		lib_scan_start();
		toast("Looking for new music\xE2\x80\xA6");
	}
	if (key(SDLK_F1))
		app.dialog = DLG_KEYS;
	if (!typing() && key(SDLK_SPACE))
		toggle_pause();
	if (!typing() && ui.layer == ui.top_layer) {
		/* seeking with the plain arrow keys */
		if (key(SDLK_RIGHT) && player_state() != PLAYER_STOPPED)
			player_seek(player_position_ms() + 10000);
		if (key(SDLK_LEFT) && player_state() != PLAYER_STOPPED)
			player_seek(player_position_ms() - 10000);
	}
}

/* ---------- frame ---------- */

void app_frame(void)
{
	Rect side = { 0, TOP_H, SIDE_W, ui.h - TOP_H - STATUS_H };
	Rect main_area = { SIDE_W, TOP_H, ui.w - SIDE_W, ui.h - TOP_H - STATUS_H };
	Rect status = { 0, ui.h - STATUS_H, ui.w, STATUS_H };
	static unsigned seen_gen;

	if (seen_gen != lib_generation && (ui.now - app.rows_built > 700 || !lib_scanning())) {
		seen_gen = lib_generation;
		app.rows_dirty = true;
	} else if (seen_gen != lib_generation) {
		ui_wake(ui.now + 300);
	}

	ui.top_layer = menu_is_open() ? 2 : app.dialog ? 1 : 0;
	ui_set_layer(0);
	fill((Rect){ 0, 0, ui.w, ui.h }, C_BG);

	/* a drag of songs begins once the pointer has moved a little */
	if (app.drag.armed) {
		if (!ui.down[0]) {
			app.drag.armed = false;
		} else if (fabsf(ui.mx - app.drag.x0) + fabsf(ui.my - app.drag.y0) > 8) {
			app.drag.armed = false;
			app.drag.active = true;
		}
	}

	if (cfg.simple) {
		simple_draw((Rect){ 0, 0, ui.w, ui.h });
	} else {
		draw_topbar();
		view_draw(main_area);
		draw_sidebar(side);
		draw_status(status);
	}
	global_keys();

	if (app.drag.active) {
		Track **t;
		int n = selection(&t);
		char label[300];

		if (n == 1)
			snprintf(label, sizeof(label), "%s", t[0]->title);
		else
			snprintf(label, sizeof(label), "%d songs", n);
		free(t);
		if (n) {
			float w = text_w(F_BODY, 12.5f, label) + 20;

			if (w > 280)
				w = 280;
			fill((Rect){ ui.mx + 12, ui.my + 10, w, 24 }, C_BAND);
			outline((Rect){ ui.mx + 12, ui.my + 10, w, 24 }, 1, C_BRASS);
			text_in(F_BODY, 12.5f, (Rect){ ui.mx + 22, ui.my + 10, w - 20, 24 }, 0, C_BRIGHT, label);
		}
		ui.redraw = 2;
		if (!ui.down[0])
			app.drag.active = false;
	}

	if (app.dialog) {
		ui_set_layer(1);
		shade();
		dialog_draw();
		ui_set_layer(0);
	}
	menu_draw();
}

void app_init(void)
{
	app.cursor = app.anchor = -1;
	app.drop_row = -1;
	app.rows_dirty = true;
	app.pl_sort_col = COL_NO;
	srand((unsigned)wall_time());
}

void app_shutdown(void)
{
	pl_save_all();
	config_save();
}

/* ---------- commands from outside (the command line, hotkeys) ---------- */

void app_command(const char *cmd, char *reply, size_t n)
{
	int st = player_state();

	reply[0] = 0;
	if (!strcmp(cmd, "play-pause") || !strcmp(cmd, "toggle")) {
		toggle_pause();
	} else if (!strcmp(cmd, "play")) {
		if (st != PLAYER_PLAYING)
			toggle_pause();
	} else if (!strcmp(cmd, "pause")) {
		if (st == PLAYER_PLAYING)
			player_pause(true);
	} else if (!strcmp(cmd, "stop")) {
		stop();
	} else if (!strcmp(cmd, "next")) {
		play_next_user();
	} else if (!strcmp(cmd, "prev") || !strcmp(cmd, "previous")) {
		play_prev_user();
	} else if (!strncmp(cmd, "volume ", 7)) {
		const char *a = cmd + 7;

		if (*a == '+' || *a == '-')
			set_volume(cfg.volume + atof(a) / 100.0);
		else
			set_volume(atof(a) / 100.0);
	} else if (!strncmp(cmd, "seek ", 5)) {
		const char *a = cmd + 5;

		if (st != PLAYER_STOPPED) {
			if (*a == '+' || *a == '-')
				player_seek(player_position_ms() + atoi(a) * 1000);
			else
				player_seek(atoi(a) * 1000);
		}
	} else if (!strcmp(cmd, "shuffle")) {
		cfg.shuffle = !cfg.shuffle;
		reshuffle();
	} else if (!strcmp(cmd, "repeat")) {
		cfg.repeat = (cfg.repeat + 1) % 3;
		refresh_next();
	} else if (!strcmp(cmd, "simple")) {
		set_simple(!cfg.simple);
	} else if (!strcmp(cmd, "rescan")) {
		lib_scan_start();
	} else if (!strcmp(cmd, "raise")) {
		SDL_RaiseWindow(ui.win);
	} else if (!strcmp(cmd, "quit")) {
		app.quit = true;
	} else if (!strcmp(cmd, "status")) {
		Track *t = app.now;

		st = player_state();
		snprintf(reply, n, "status %s\n", st == PLAYER_PLAYING ? "playing" : st == PLAYER_PAUSED ? "paused" : "stopped");
		if (t && st != PLAYER_STOPPED) {
			size_t len = strlen(reply);

			snprintf(reply + len, n - len,
				"title %s\nartist %s\nalbum %s\nfile %s\nduration %d\nposition %d\n",
				t->title, t->artist, t->album, t->path, t->duration_ms / 1000,
				player_position_ms() / 1000);
		}
		if (app.nctx) {
			size_t len = strlen(reply);

			snprintf(reply + len, n - len, "list %s\nplace %d\nsongs %d\n",
				app.list_name ? app.list_name : "", app.order_pos + 1, app.nctx);
		}
		{
			size_t len = strlen(reply);

			snprintf(reply + len, n - len, "volume %d\nshuffle %d\nrepeat %d\nsimple %d\n",
				(int)(cfg.volume * 100 + 0.5), cfg.shuffle, cfg.repeat, cfg.simple);
		}
		return;
	} else {
		snprintf(reply, n, "unknown command: %s\n", cmd);
		return;
	}
	snprintf(reply, n, "ok\n");
	ui.redraw = 2;
}
