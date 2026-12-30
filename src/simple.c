/* The simple player: the cover as large as the window allows, the album that
 * is playing, and the few controls it takes to listen to it.  The other face
 * of the window is the library (app.c, views.c). */
#include "app.h"

#include <math.h>

enum { ID_MENU = 6000, ID_SCROLL };

enum {
	SM_LIBRARY = 1, SM_SHOW, SM_PLAYLIST, SM_ALL, SM_INFO, SM_EQ, SM_PATH, SM_PREFS, SM_KEYS, SM_QUIT,
};

#define DISC_H 26.0f
#define SEEK_H 26.0f
#define TRANSPORT_H 62.0f
#define TRACK_H 25.0f
#define COLUMN_MIN 290.0f

/* the song list */
static float scroll;
static int sel = -1;
static Track *shown_album;	/* its first track: the Album itself is rebuilt now and then */
static Track *shown_song;
static bool show_sel;

static void play_all(void)
{
	Track **list = xmalloc((lib_ntracks + 1) * sizeof(Track *));
	int n = 0;

	for (int i = 0; i < lib_ntracks; i++) {
		if (!lib_tracks[i]->missing)
			list[n++] = lib_tracks[i];
	}
	cfg.shuffle = 1;
	play_list(list, n, -1);
	free(list);
}

static void play_playlist(Playlist *p)
{
	Track **list = p->items;
	int n = p->n;

	if (p->smart)
		n = pl_smart_fill(p, &list);
	if (n)
		play_list(list, n, -1);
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

/* ---------- the songs of the album ---------- */

static void list_keys(Album *a, float page)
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
		move = -a->n;
	if (key(SDLK_END))
		move = a->n;
	if (move) {
		if (sel < 0) {
			/* from the song that plays */
			for (int i = 0; i < a->n; i++) {
				if (a->tracks[i] == shown_song)
					sel = i;
			}
		}
		sel += move;
		sel = sel < 0 ? 0 : sel >= a->n ? a->n - 1 : sel;
		show_sel = true;
		ui.redraw = 2;
	}
	if ((key(SDLK_RETURN) || key(SDLK_KP_ENTER)) && sel >= 0)
		play_list(a->tracks, a->n, sel);
}

static void song_list(Rect r, Album *a, Track *t)
{
	bool discs = a->tracks[0]->disc_no != a->tracks[a->n - 1]->disc_no;
	bool various = !strcmp(a->artist, "Various Artists") && r.w > 400;
	int state = player_state(), disc = -1, target = -1;
	float content = 0, y = 0, row_w;

	if (a->tracks[0] != shown_album) {
		shown_album = a->tracks[0];
		shown_song = NULL;
		sel = -1;
		scroll = 0;
	}
	if (show_sel)
		target = sel;
	for (int i = 0; i < a->n; i++) {
		/* follow the music from song to song */
		if (a->tracks[i] == t && t != shown_song) {
			target = i;
			shown_song = t;
		}
	}
	for (int i = 0; i < a->n; i++) {
		if (discs && a->tracks[i]->disc_no != disc) {
			disc = a->tracks[i]->disc_no;
			content += DISC_H;
		}
		if (i == target) {
			if (content - ROW_H < scroll)
				scroll = content - ROW_H;
			if (content + 2 * ROW_H > scroll + r.h)
				scroll = content + 2 * ROW_H - r.h;
		}
		content += ROW_H;
	}
	show_sel = false;
	if (hover(r) && ui.wheel != 0) {
		scroll -= ui.wheel * ROW_H * 3;
		ui.wheel = 0;
	}
	if (scroll > content - r.h)
		scroll = content - r.h;
	if (scroll < 0)
		scroll = 0;
	scroll = floorf(scroll);

	row_w = content > r.h ? r.w - 14 : r.w;
	push_clip(r);
	disc = -1;
	y = r.y - scroll;
	for (int i = 0; i < a->n; i++) {
		Track *s = a->tracks[i];
		Rect row, num;
		bool now = s == app.now && state != PLAYER_STOPPED, hot, on_num;
		float title_w;
		char buf[32];

		if (discs && s->disc_no != disc) {
			disc = s->disc_no;
			snprintf(buf, sizeof(buf), "Disc %d", disc);
			if (y + DISC_H > r.y && y < r.y + r.h)
				text_in(F_BODY, 11.5f, (Rect){ r.x + 4, y + 4, r.w - 20, DISC_H - 4 }, 0, C_COMMENT, buf);
			y += DISC_H;
		}
		row = (Rect){ r.x, y, row_w, ROW_H };
		num = (Rect){ r.x, y, 28, ROW_H };
		y += ROW_H;
		if (row.y + row.h < r.y || row.y > r.y + r.h)
			continue;
		hot = hover(row);
		on_num = hot && in_rect(num, ui.mx, ui.my);
		if (i == sel) {
			fill(row, C_BAND);
			fill((Rect){ row.x, row.y, 3, row.h }, C_BRASS);
		} else if (hot) {
			fill(row, C_SURFACE);
		}
		if (hot) {
			icon(now && state == PLAYER_PLAYING ? IC_PAUSE : IC_PLAY, num.x + 14, row.y + ROW_H / 2, 11,
					on_num ? C_BRIGHT : C_BRASS);
		} else if (now) {
			icon(state == PLAYER_PAUSED ? IC_PAUSE : IC_SPEAKER, num.x + 14, row.y + ROW_H / 2, 11, C_BRASS);
		} else if (s->track_no) {
			snprintf(buf, sizeof(buf), "%d", s->track_no);
			text_in(F_BODY, 12.5f, (Rect){ num.x, row.y, 21, ROW_H }, 2, C_COMMENT, buf);
		}
		title_w = row.w - 34 - 60;
		if (various) {
			float aw = floorf(title_w * 0.4f);

			title_w -= aw + 10;
			text_in(F_BODY, 12.5f, (Rect){ row.x + 34 + title_w + 10, row.y, aw, ROW_H }, 0, C_MUTED, s->artist);
		}
		text_in(F_BODY, 13, (Rect){ row.x + 34, row.y, title_w, ROW_H }, 0,
				now ? C_BRASS : i == sel || hot ? C_BRIGHT : C_FG, s->title);
		fmt_time(buf, sizeof(buf), s->duration_ms);
		text_in(F_BODY, 12.5f, (Rect){ row.x + row.w - 58, row.y, 56, ROW_H }, 2, C_MUTED, buf);

		if (clicked(row)) {
			if (on_num && now)
				toggle_pause();
			else if (on_num || ui.clicks >= 2)
				play_list(a->tracks, a->n, i);
			else
				sel = i;
			ui.redraw = 2;
		}
		if (rclicked(row)) {
			sel = i;
			open_track_menu(&s, 1, ui.mx, ui.my);
		}
	}
	pop_clip();
	scrollbar(ID_SCROLL, (Rect){ r.x + r.w - 10, r.y, 10, r.h }, &scroll, content);
	list_keys(a, r.h);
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
	bool with_artist, with_own = false, with_volume, with_list;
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
	with_list = a && left >= 16 + 2 * ROW_H;
	list_h = with_list ? left - 16 : 0;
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
		fill((Rect){ c.x, y + 5, c.w, 1 }, C_BAND);
		song_list((Rect){ c.x, y + 16, c.w, list_h }, a, t);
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
	float above = fminf(w, fminf(h - gap - need, fmaxf(h * 0.5f, h - gap - need - 8 * ROW_H)));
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
