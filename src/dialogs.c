/* The windows that open over the main one: preferences, equalizer, song
 * information, the signal path, and the small questions. */
#include "app.h"

#include <math.h>
#include <time.h>

enum {
	ID_PROMPT = 5000, ID_MUSIC_DIR, ID_DEVICE_FIELD,
	ID_DD = 5100,		/* dropdowns: ID_DD + n */
	ID_SL = 5200,		/* sliders */
};

static int last_dialog;
static TextField music_dir;
static char *volatile picked;	/* a path chosen in the system's file dialog */
static OutDevice devices[24];
static int ndevices;
static bool cramped;	/* the dialog did not fit the window */

static char scanned_dir[1024];	/* the music folder when the preferences opened */

static void close_dialog(void)
{
	if (app.dialog == DLG_PREFS && strcmp(scanned_dir, cfg.music_dir))
		lib_scan_start();
	app.dialog = DLG_NONE;
	ui.focus = 0;
	config_save();
	ui.redraw = 2;
}

/* the frame of a dialog; returns the space inside */
static Rect box(float w, float h, const char *title)
{
	Rect r, x;

	if (w > ui.w - 24)
		w = ui.w - 24;
	cramped = h > ui.h - 24;
	if (cramped)
		h = ui.h - 24;
	r = (Rect){ floorf((ui.w - w) / 2), floorf((ui.h - h) / 2), w, h };
	frame_fill(r, C_BG);
	text_in(F_BLACK, 26, (Rect){ r.x + 22, r.y + 6, r.w - 70, 42 }, 0, C_BRASS, title);
	x = (Rect){ r.x + r.w - 42, r.y + 15, 24, 24 };
	if (icon_button(x, IC_CROSS, false, "Close (Esc)") || (!menu_is_open() && key(SDLK_ESCAPE)))
		close_dialog();
	fill((Rect){ r.x + 22, r.y + 52, r.w - 44, 1 }, C_BAND);
	return (Rect){ r.x + 22, r.y + 64, r.w - 44, r.h - 78 };
}

static void label(float x, float y, const char *s)
{
	/* beside a control 28 high */
	text_in(F_BODY, 13, (Rect){ x, y, 168, 28 }, 0, C_FG, s);
}

static void hint(float x, float y, float w, const char *s)
{
	text_wrap(F_BODY, 11.5f, x, y, w, 15, C_COMMENT, s);
}

/* a note along the bottom edge of a dialog, on as many lines as it needs */
static void footnote(Rect c, const char *s)
{
	float lines = text_w(F_BODY, 11.5f, s) > c.w ? 2 : 1;

	if (cramped)
		return;
	text_wrap(F_BODY, 11.5f, c.x, c.y + c.h - 2 - lines * 15, c.w, 15, C_COMMENT, s);
}

static void audio_changed(bool device)
{
	if (device)
		player_reopen_output();
	else
		player_settings_changed();
}

static void folder_picked(void *userdata, const char *const *files, int filter)
{
	SDL_Event e;

	(void)userdata;
	(void)filter;
	if (!files || !files[0])
		return;
	free(picked);
	picked = xstrdup(files[0]);
	SDL_zero(e);
	e.type = art_event_type;	/* only to wake the window */
	SDL_PushEvent(&e);
}

/* ---------- preferences ---------- */

static void prefs_general(Rect c)
{
	static const char *const scales[] = { "80%", "90%", "100%", "110%", "125%", "150%", "175%", "200%" };
	static const double scale_v[] = { 0.8, 0.9, 1.0, 1.1, 1.25, 1.5, 1.75, 2.0 };
	float y = c.y, lx = c.x, fx = c.x + 170, fw = c.w - 170;
	int s = 2;
	char line[200], n[32];
	int present = 0;

	label(lx, y, "Music folder");
	if (textfield(ID_MUSIC_DIR, (Rect){ fx, y, fw - 100, 28 }, &music_dir, "/home/you/Music") ||
	    strcmp(music_dir.buf, cfg.music_dir)) {
		if (dir_exists(music_dir.buf) || !music_dir.buf[0])
			snprintf(cfg.music_dir, sizeof(cfg.music_dir), "%s", music_dir.buf);
	}
	if (button((Rect){ fx + fw - 92, y, 92, 28 }, "Browse\xE2\x80\xA6", false))
		SDL_ShowOpenFolderDialog(folder_picked, NULL, ui.win, cfg.music_dir, false);
	y += 34;
	if (music_dir.buf[0] && !dir_exists(music_dir.buf))
		text(F_BODY, 11.5f, fx, y, C_RUST, "There is no such folder.");
	else
		hint(fx, y, fw, "Read with its subfolders. Cue sheets split album-sized files into songs.");
	y += 26;
	for (int i = 0; i < lib_ntracks; i++)
		present += !lib_tracks[i]->missing;
	fmt_count(n, sizeof(n), present);
	if (lib_scanning())
		snprintf(line, sizeof(line), "Reading\xE2\x80\xA6 %d new or changed files so far", lib_scan_progress());
	else
		snprintf(line, sizeof(line), "%s songs in the library", n);
	label(lx, y, "Library");
	text_in(F_BODY, 13, (Rect){ fx, y, fw - 158, 28 }, 0, C_MUTED, line);
	if (button((Rect){ fx + fw - 150, y, 150, 28 }, "Look for New Music", false))
		lib_scan_start();
	y += 48;

	label(lx, y, "Interface size");
	for (int i = 0; i < 8; i++) {
		if (fabs(cfg.ui_scale - scale_v[i]) < 0.01)
			s = i;
	}
	if (dropdown(ID_DD + 0, (Rect){ fx, y, 140, 28 }, scales, 8, &s)) {
		cfg.ui_scale = scale_v[s];
		ui.scale = 0;	/* the main loop works it out again */
	}
	y += 44;
	if (checkbox((Rect){ fx, y, fw, 24 }, "Show the cover of the playing song in the sidebar", &cfg.sidebar_art))
		ui.redraw = 2;
	y += 44;
	label(lx, y, "Playlists");
	if (button((Rect){ fx, y, 210, 28 }, "Import Playlists from cmus", false)) {
		int k = pl_import_cmus();

			if (k)
				lib_scan_start();
		toast(k ? "Imported %d playlists." : "No new cmus playlists were found.", k);
	}
	y += 44;
	footnote(c, "Settings are kept in ~/.config/minstrel, the library and playlists in ~/.local/share/minstrel.");
}

static void prefs_playback(Rect c)
{
	static const char *const rg[] = { "Off", "Each song to the same loudness", "Each album to the same loudness" };
	static const char *const cf[] = { "Off", "Mild (Bauer default)", "Chu Moy", "Jan Meier (subtle)" };
	float y = c.y, lx = c.x, fx = c.x + 170, fw = c.w - 170;
	char buf[64];

	label(lx, y, "Volume levelling");
	if (dropdown(ID_DD + 10, (Rect){ fx, y, 300, 28 }, rg, 3, &cfg.rg_mode))
		audio_changed(false);
	y += 34;
	hint(fx, y, fw, "Uses the ReplayGain tags in your files. Songs without tags play as they are.");
	y += 30;
	label(lx, y, "Levelling pre-amp");
	if (slider(ID_SL + 0, (Rect){ fx, y + 4, 240, 20 }, &cfg.rg_preamp, -12, 12)) {
		cfg.rg_preamp = round(cfg.rg_preamp * 2) / 2;
		audio_changed(false);
	}
	snprintf(buf, sizeof(buf), "%+.1f dB", cfg.rg_preamp);
	text_in(F_BODY, 13, (Rect){ fx + 254, y, 100, 28 }, 0, C_MUTED, buf);
	y += 36;
	if (checkbox((Rect){ fx, y, fw, 24 }, "Never raise a song so far that it clips", &cfg.rg_limit))
		audio_changed(false);
	y += 46;

	label(lx, y, "Headphone crossfeed");
	if (dropdown(ID_DD + 11, (Rect){ fx, y, 300, 28 }, cf, 4, &cfg.crossfeed))
		audio_changed(false);
	y += 34;
	hint(fx, y, fw, "Feeds a little of each channel to the other ear, as speakers do.");
	y += 34;

	label(lx, y, "Equalizer");
	if (button((Rect){ fx, y, 170, 28 }, cfg.eq_enabled ? "Equalizer (on)\xE2\x80\xA6" : "Equalizer\xE2\x80\xA6", false))
		app.dialog = DLG_EQ;
	y += 48;

	label(lx, y, "Between songs");
	text_in(F_BODY, 13, (Rect){ fx, y, fw, 28 }, 0, C_MUTED, "Songs follow each other without a gap, always.");
	y += 34;
	hint(fx, y, fw, "Live albums and mixes play through as one piece; nothing needs switching on.");
	footnote(c, "Anything on this page changes the samples, so the status line will say PROCESSED instead of BIT-PERFECT.");
}

static void prefs_audio(Rect c)
{
	static const char *const backends[] = { "Automatic", "PipeWire (shared with other programs)", "ALSA (straight to the device)" };
	static const char *const backend_id[] = { "auto", "pipewire", "alsa" };
	static const char *const rates[] = { "Same as the song (best)", "44.1 kHz", "48 kHz", "88.2 kHz", "96 kHz", "176.4 kHz", "192 kHz" };
	static const int rate_v[] = { 0, 44100, 48000, 88200, 96000, 176400, 192000 };
	static const char *const bits[] = { "The most the device takes", "16-bit", "24-bit", "32-bit" };
	static const int bits_v[] = { 0, 16, 24, 32 };
	static const char *const quality[] = { "Quick", "Low", "Medium", "High", "Very high (best)" };
	static const char *const phase[] = { "Linear phase", "Intermediate phase", "Minimum phase" };
	static const char *const dither[] = { "Off", "Rectangular", "Triangular (TPDF)", "Noise shaped (best)" };
	static const char *const clip[] = { "Hard", "Soft knee" };
	float y = c.y, lx = c.x, fx = c.x + 170, fw = c.w - 170, half = (c.w - 170 - 12) / 2;
	int b = 0, r = 0, bd = 0, d = 0;
	const char *names[26];
	double buf_ms = cfg.buffer_ms;
	char txt[64];
	bool alsa;

	for (int i = 0; i < 3; i++) {
		if (!strcmp(cfg.backend, backend_id[i]))
			b = i;
	}
	alsa = b == 2;
	label(lx, y, "Play through");
	if (dropdown(ID_DD + 20, (Rect){ fx, y, fw, 28 }, backends, 3, &b)) {
		snprintf(cfg.backend, sizeof(cfg.backend), "%s", backend_id[b]);
		cfg.device[0] = 0;
		audio_changed(true);
	}
	y += 36;
	label(lx, y, "Device");
	if (alsa) {
		names[0] = "System default";
		for (int i = 0; i < ndevices; i++) {
			names[i + 1] = devices[i].label;
			if (!strcmp(cfg.device, devices[i].id))
				d = i + 1;
		}
		if (dropdown(ID_DD + 21, (Rect){ fx, y, fw, 28 }, names, ndevices + 1, &d)) {
			snprintf(cfg.device, sizeof(cfg.device), "%s", d ? devices[d - 1].id : "");
			audio_changed(true);
		}
		y += 32;
		hint(fx, y, fw, d ? "Exclusive: no mixer, no resampling; the card runs at the song's own rate."
				: "Pick your DAC or sound card here for an untouched path to it.");
	} else {
		text_in(F_BODY, 13, (Rect){ fx, y, fw, 28 }, 0, C_MUTED, "The system's current output");
		y += 32;
		if (checkbox((Rect){ fx, y - 4, fw, 24 }, "Ask PipeWire to run the device at the song's sample rate", &cfg.pw_switch_rate))
			audio_changed(true);
	}
	y += 34;

	for (int i = 0; i < 7; i++) {
		if (cfg.out_rate == rate_v[i])
			r = i;
	}
	for (int i = 0; i < 4; i++) {
		if (cfg.out_bits == bits_v[i])
			bd = i;
	}
	label(lx, y, "Sample rate");
	if (dropdown(ID_DD + 22, (Rect){ fx, y, half, 28 }, rates, 7, &r)) {
		cfg.out_rate = rate_v[r];
		audio_changed(false);
	}
	if (dropdown(ID_DD + 23, (Rect){ fx + half + 12, y, half, 28 }, bits, 4, &bd)) {
		cfg.out_bits = bits_v[bd];
		audio_changed(false);
	}
	y += 32;
	hint(fx, y, fw, "If the device cannot play a song's rate, the resampler below converts it.");
	y += 30;

	label(lx, y, "Resampler");
	if (dropdown(ID_DD + 24, (Rect){ fx, y, half, 28 }, quality, 5, &cfg.resample_quality))
		audio_changed(false);
	if (dropdown(ID_DD + 25, (Rect){ fx + half + 12, y, half, 28 }, phase, 3, &cfg.resample_phase))
		audio_changed(false);
	y += 34;
	if (checkbox((Rect){ fx, y, fw, 24 }, "Steep filter (keeps more of the top octave, rings a little longer)", &cfg.resample_steep))
		audio_changed(false);
	y += 38;

	label(lx, y, "Dither");
	if (dropdown(ID_DD + 26, (Rect){ fx, y, half, 28 }, dither, 4, &cfg.dither))
		audio_changed(false);
	y += 32;
	hint(fx, y, fw, "Only added when samples were recomputed, never to an untouched song.");
	y += 30;
	label(lx, y, "When too loud");
	if (dropdown(ID_DD + 27, (Rect){ fx, y, half, 28 }, clip, 2, &cfg.clipping))
		audio_changed(false);
	y += 40;
	label(lx, y, "Buffer");
	if (slider(ID_SL + 1, (Rect){ fx, y + 4, 240, 20 }, &buf_ms, 40, 1000)) {
		cfg.buffer_ms = (int)(buf_ms / 10) * 10;
		audio_changed(false);
	}
	snprintf(txt, sizeof(txt), "%d ms", cfg.buffer_ms);
	text_in(F_BODY, 13, (Rect){ fx + 254, y, 100, 28 }, 0, C_MUTED, txt);
	footnote(c, "For the best sound: volume at 100%, levelling, crossfeed and equalizer off. The status line then reads BIT-PERFECT.");
}

static void prefs_draw(void)
{
	static const char *tabs[] = { "General", "Playback", "Audio Quality" };
	Rect c = box(720, 560, "Preferences");
	float x = c.x;

	if (picked) {
		textfield_set(&music_dir, picked);
		if (dir_exists(picked)) {
			snprintf(cfg.music_dir, sizeof(cfg.music_dir), "%s", picked);
			lib_scan_start();
		}
		free(picked);
		picked = NULL;
	}
	for (int i = 0; i < 3; i++) {
		float w = text_w(F_BODY, 13.5f, tabs[i]) + 32;
		Rect t = { x, c.y, w, 30 };
		bool sel = app.prefs_tab == i, hot = hover(t);

		if (sel) {
			fill(t, C_BAND);
			fill((Rect){ t.x, t.y + t.h - 2, t.w, 2 }, C_BRASS);
		} else if (hot) {
			fill(t, C_SURFACE);
		}
		text_in(F_BODY, 13.5f, t, 1, sel ? C_BRIGHT : C_FG, tabs[i]);
		if (hot && ui.pressed[0]) {
			app.prefs_tab = i;
			ui.focus = 0;
		}
		x += w + 4;
	}
	fill((Rect){ c.x, c.y + 30, c.w, 1 }, C_BAND);
	c.y += 50;
	c.h -= 50;
	if (app.prefs_tab == 0)
		prefs_general(c);
	else if (app.prefs_tab == 1)
		prefs_playback(c);
	else
		prefs_audio(c);
}

/* ---------- equalizer ---------- */

static const struct {
	const char *name;
	double pre, g[EQ_BANDS];
} presets[] = {
	{ "Flat", 0, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
	{ "Bass Boost", -4, { 6, 5, 4, 2, 0, 0, 0, 0, 0, 0 } },
	{ "Bass Reducer", 0, { -6, -5, -4, -2, 0, 0, 0, 0, 0, 0 } },
	{ "Treble Boost", -4, { 0, 0, 0, 0, 0, 1, 2, 4, 5, 6 } },
	{ "Loudness", -5, { 6, 4, 0, 0, -2, 0, -1, -4, 4, 2 } },
	{ "Rock", -4, { 5, 4, 3, 1, -1, -1, 1, 3, 4, 5 } },
	{ "Classical", -4, { 4, 3, 2, 2, -1, -1, 0, 2, 3, 4 } },
	{ "Vocal", -3, { -2, -3, -3, 1, 3, 3, 2, 1, 0, -2 } },
	{ "Dungeon Synth", -3, { 3, 3, 2, 0, -1, 0, 1, 2, 3, 2 } },
};

static void eq_draw(void)
{
	static const char *freq[EQ_BANDS] = { "31", "62", "125", "250", "500", "1k", "2k", "4k", "8k", "16k" };
	const char *names[16];
	Rect c = box(640, 440, "Equalizer");
	float bx = c.x + 96, bw = (c.w - 96) / EQ_BANDS, top = c.y + 62, sh = 220;
	int np = sizeof(presets) / sizeof(presets[0]), cur = -1;
	char buf[32];
	bool changed = false;

	for (int i = 0; i < np; i++) {
		bool same = true;

		names[i] = presets[i].name;
		for (int k = 0; k < EQ_BANDS; k++)
			same &= fabs(cfg.eq_gain[k] - presets[i].g[k]) < 0.01;
		if (same && cur < 0)
			cur = i;
	}
	names[np] = "Custom";
	if (cur < 0)
		cur = np;
	if (checkbox((Rect){ c.x, c.y + 4, 80, 24 }, "On", &cfg.eq_enabled))
		changed = true;
	if (dropdown(ID_DD + 40, (Rect){ c.x + 96, c.y + 2, 220, 28 }, names, np + 1, &cur) && cur < np) {
		memcpy(cfg.eq_gain, presets[cur].g, sizeof(cfg.eq_gain));
		cfg.eq_preamp = presets[cur].pre;
		cfg.eq_enabled = 1;
		changed = true;
	}
	text_in(F_BODY, 11.5f, (Rect){ c.x + 330, c.y + 2, c.w - 330, 28 }, 0, C_COMMENT, "Double-click a slider to set it back to 0.");

	text_fit(F_BODY, 11.5f, c.x, top - 20, 60, 1, C_MUTED, "Pre-amp");
	if (vslider(ID_SL + 20, (Rect){ c.x + 14, top, 32, sh }, &cfg.eq_preamp, -12, 12)) {
		cfg.eq_preamp = round(cfg.eq_preamp * 2) / 2;
		changed = true;
	}
	snprintf(buf, sizeof(buf), cfg.eq_preamp ? "%+.1f" : "0", cfg.eq_preamp);
	text_fit(F_BODY, 11.5f, c.x, top + sh + 8, 60, 1, C_FG, buf);
	fill((Rect){ c.x + 74, top - 10, 1, sh + 40 }, C_BAND);
	text_in(F_BODY, 10.5f, (Rect){ bx - 20, top - 5, 24, 20 }, 2, C_COMMENT, "+12");
	text_in(F_BODY, 10.5f, (Rect){ bx - 20, top + sh / 2 - 10, 24, 20 }, 2, C_COMMENT, "0");
	text_in(F_BODY, 10.5f, (Rect){ bx - 20, top + sh - 15, 24, 20 }, 2, C_COMMENT, "-12");
	for (int i = 0; i < EQ_BANDS; i++) {
		Rect s = { bx + i * bw + bw / 2 - 16, top, 32, sh };

		if (vslider(ID_SL + 21 + i, s, &cfg.eq_gain[i], -12, 12)) {
			cfg.eq_gain[i] = round(cfg.eq_gain[i] * 2) / 2;
			cfg.eq_enabled = 1;
			changed = true;
		}
		snprintf(buf, sizeof(buf), cfg.eq_gain[i] ? "%+.1f" : "0", cfg.eq_gain[i]);
		text_fit(F_BODY, 11.5f, bx + i * bw, top + sh + 8, bw, 1, cfg.eq_gain[i] ? C_FG : C_COMMENT, buf);
		text_fit(F_BODY, 11.5f, bx + i * bw, top + sh + 26, bw, 1, C_MUTED, freq[i]);
	}
	footnote(c, "Boosting bands makes the result louder; lower the pre-amp by about as much to keep it from clipping.");
	if (changed)
		player_settings_changed();
}

/* ---------- song information ---------- */

static void info_row(float x, float *y, float w, const char *name, const char *value)
{
	if (!value || !value[0])
		return;
	text_in(F_BODY, 12, (Rect){ x, *y, 100, 22 }, 0, C_COMMENT, name);
	text_in(F_BODY, 13, (Rect){ x + 104, *y, w - 104, 22 }, 0, C_FG, value);
	*y += 22;
}

static void info_draw(void)
{
	Track *t = app.info_track;
	Rect c = box(760, 470, "Song Information");
	Rect ar = { c.x, c.y, 250, 250 };
	float x = c.x + 274, w = c.w - 274, y = c.y;
	char buf[400], a[64], b[64];
	SDL_Texture *tex;
	time_t when;
	struct tm tm;

	if (!t) {
		close_dialog();
		return;
	}
	tex = art_get(t, true);
	fill(ar, C_BG_DARK);
	if (tex)
		image_fit(tex, ar);
	else
		icon(IC_NOTE, ar.x + 125, ar.y + 125, 70, C_SURFACE);
	outline(ar, 1, C_BAND);
	text_in(F_BODY, 12, (Rect){ c.x, c.y + 262, 58, 22 }, 0, C_COMMENT, "Rating");
	for (int k = 1; k <= 5; k++) {
		Rect s = { c.x + 60 + (k - 1) * 22, c.y + 262, 22, 22 };

		icon(t->rating >= k ? IC_STAR : IC_STAR_EMPTY, s.x + 11, s.y + 11, 16, hover(s) ? C_BRIGHT : C_BRASS);
		if (clicked(s))
			rate_track(t, t->rating == k ? 0 : k);
	}

	text_fit(F_BOLD, 17, x, y, w, 0, C_BRIGHT, t->title);
	y += 30;
	info_row(x, &y, w, "Artist", t->artist);
	info_row(x, &y, w, "Album", t->album);
	info_row(x, &y, w, "Album artist", t->album_artist);
	info_row(x, &y, w, "Genre", t->genre);
	buf[0] = 0;
	if (t->year)
		snprintf(buf, sizeof(buf), "%d", t->year);
	info_row(x, &y, w, "Year", buf);
	buf[0] = 0;
	if (t->track_no && t->disc_no)
		snprintf(buf, sizeof(buf), "%d, disc %d", t->track_no, t->disc_no);
	else if (t->track_no)
		snprintf(buf, sizeof(buf), "%d", t->track_no);
	info_row(x, &y, w, "Track", buf);
	fmt_time(a, sizeof(a), t->duration_ms);
	info_row(x, &y, w, "Length", a);
	y += 8;
	if (t->bits > 1)
		snprintf(buf, sizeof(buf), "%s \xC2\xB7 %g kHz \xC2\xB7 %d-bit \xC2\xB7 %s (lossless)", t->codec, t->sample_rate / 1000.0,
				t->bits, t->channels == 1 ? "mono" : t->channels == 2 ? "stereo" : "multichannel");
	else
		snprintf(buf, sizeof(buf), "%s \xC2\xB7 %g kHz \xC2\xB7 %d kbit/s \xC2\xB7 %s", t->codec, t->sample_rate / 1000.0,
				t->kbps, t->channels == 1 ? "mono" : t->channels == 2 ? "stereo" : "multichannel");
	info_row(x, &y, w, "Format", buf);
	if (!isnan(t->rg_track) || !isnan(t->rg_album)) {
		a[0] = b[0] = 0;
		if (!isnan(t->rg_track))
			snprintf(a, sizeof(a), "song %+.2f dB", t->rg_track);
		if (!isnan(t->rg_album))
			snprintf(b, sizeof(b), "%salbum %+.2f dB", a[0] ? "  \xC2\xB7  " : "", t->rg_album);
		snprintf(buf, sizeof(buf), "%s%s", a, b);
	} else {
		snprintf(buf, sizeof(buf), "no ReplayGain tags");
	}
	info_row(x, &y, w, "Levelling", buf);
	snprintf(buf, sizeof(buf), "%d", t->plays);
	if (t->last_played) {
		when = (time_t)t->last_played;
		localtime_r(&when, &tm);
		strftime(a, sizeof(a), "%Y-%m-%d %H:%M", &tm);
		snprintf(buf, sizeof(buf), "%d, last on %s", t->plays, a);
	}
	info_row(x, &y, w, "Plays", buf);
	if (t->added) {
		when = (time_t)t->added;
		localtime_r(&when, &tm);
		strftime(a, sizeof(a), "%Y-%m-%d", &tm);
		info_row(x, &y, w, "Added", a);
	}
	if (t->is_cue) {
		fmt_time(a, sizeof(a), t->cue_start * 1000 / 75);
		snprintf(buf, sizeof(buf), "from %s of the file below (cue sheet)", a);
		info_row(x, &y, w, "Section", buf);
	} else {
		fmt_size(a, sizeof(a), (double)t->size);
		info_row(x, &y, w, "Size", a);
	}
	if (t->missing)
		info_row(x, &y, w, "Status", "the file was not found the last time the folder was read");

	text_in(F_BODY, 12, (Rect){ c.x, c.y + c.h - 74, 40, 22 }, 0, C_COMMENT, "File");
	{
		/* a long path: show its end, which says the most */
		float pw = text_w(F_BODY, 12.5f, t->path);
		const char *p = t->path;

		while (pw > c.w - 44 && *p) {
			utf8_next(&p);
			pw = text_w(F_BODY, 12.5f, p) + 14;
		}
		snprintf(buf, sizeof(buf), "%s%s", p != t->path ? "\xE2\x80\xA6" : "", p);
		text_in(F_BODY, 12.5f, (Rect){ c.x + 44, c.y + c.h - 74, c.w - 40, 22 }, 0, C_MUTED, buf);
	}
	if (button((Rect){ c.x, c.y + c.h - 34, 190, 30 }, "Show in File Manager", false)) {
		char *dir = path_dir(t->path);
		char *url = xasprintf("file://%s", dir);

		SDL_OpenURL(url);
		free(url);
		free(dir);
	}
	if (button((Rect){ c.x + c.w - 110, c.y + c.h - 34, 110, 30 }, "Done", true) || key(SDLK_RETURN))
		close_dialog();
}

/* ---------- signal path ---------- */

static void path_stage(float x, float *y, float w, const char *name, const char *detail, bool changes)
{
	Rect r = { x, *y, w, 40 };

	fill(r, C_SURFACE);
	fill((Rect){ x, *y, 3, 40 }, changes ? C_BRASS : C_MOSS);
	text(F_BOLD, 13, x + 14, *y + 4, C_FG, name);
	text_fit(F_BODY, 12, x + 14, *y + 21, w - 24, 0, C_MUTED, detail);
	*y += 40;
	fill((Rect){ x + 24, *y, 2, 8 }, C_BAND);
	*y += 8;
}

static void path_draw(void)
{
	static const char *q[] = { "quick", "low", "medium", "high", "very high" };
	static const char *ph[] = { "linear phase", "intermediate phase", "minimum phase" };
	static const char *dn[] = { "off", "rectangular", "triangular", "noise shaped" };
	Rect c = box(600, 520, "Signal Path");
	SignalPath p;
	float y = c.y, w = c.w;
	char buf[300];
	bool pw;

	player_get_path(&p);
	pw = !strcmp(p.backend, "pipewire");
	if (!p.active || player_state() == PLAYER_STOPPED) {
		text(F_BODY, 13.5f, c.x, c.y + 10, C_MUTED, "Nothing is playing.");
		return;
	}
	ui_wake(ui.now + 500);
	if (p.src.bits)
		snprintf(buf, sizeof(buf), "%s, lossless  \xC2\xB7  %g kHz  \xC2\xB7  %d-bit  \xC2\xB7  %d channel%s", p.codec,
				p.src.rate / 1000.0, p.src.bits, p.src.channels, p.src.channels == 1 ? "" : "s");
	else
		snprintf(buf, sizeof(buf), "%s, lossy: decoded to floating point  \xC2\xB7  %g kHz  \xC2\xB7  %d channel%s", p.codec,
				p.src.rate / 1000.0, p.src.channels, p.src.channels == 1 ? "" : "s");
	path_stage(c.x, &y, w, "The file", buf, false);
	if (p.stages & DSP_GAIN) {
		if (p.gain_db != 0 && p.volume < 1)
			snprintf(buf, sizeof(buf), "levelling %+.1f dB and volume %d%%, computed in 64-bit float", p.gain_db,
					(int)(cbrt(p.volume) * 100 + 0.5));
		else if (p.gain_db != 0)
			snprintf(buf, sizeof(buf), "levelling %+.1f dB, computed in 64-bit float", p.gain_db);
		else
			snprintf(buf, sizeof(buf), "volume %d%%, computed in 64-bit float", (int)(cbrt(p.volume) * 100 + 0.5));
		path_stage(c.x, &y, w, "Gain", buf, true);
	}
	if (p.stages & DSP_EQ)
		path_stage(c.x, &y, w, "Equalizer", "ten bands, 64-bit float", true);
	if (p.stages & DSP_CROSSFEED)
		path_stage(c.x, &y, w, "Crossfeed", "Bauer stereophonic-to-binaural", true);
	if (p.stages & DSP_RESAMPLE) {
		snprintf(buf, sizeof(buf), "%g kHz to %g kHz with libsoxr, %s quality, %s%s", p.src.rate / 1000.0,
				p.out.rate / 1000.0, q[cfg.resample_quality], ph[cfg.resample_phase],
				cfg.resample_steep ? ", steep filter" : "");
		path_stage(c.x, &y, w, "Resampler", buf, true);
	}
	if (p.stages & DSP_DITHER) {
		snprintf(buf, sizeof(buf), "%s, down to %d bits", dn[cfg.dither], sf_bits(p.out.fmt));
		path_stage(c.x, &y, w, "Dither", buf, true);
	}
	snprintf(buf, sizeof(buf), "%s  \xC2\xB7  %g kHz  \xC2\xB7  %s", p.out.desc, p.out.rate / 1000.0,
			p.out.fmt == SF_F32 ? "32-bit float" : p.out.fmt == SF_S16 ? "16-bit" :
			p.out.fmt == SF_S32 ? "32-bit" : "24-bit");
	path_stage(c.x, &y, w, "Output", buf, false);
	if (pw && p.device_rate) {
		snprintf(buf, sizeof(buf), "the device runs at %g kHz, so PipeWire converts %g kHz to it with its own resampler",
				p.device_rate / 1000.0, p.out.rate / 1000.0);
		path_stage(c.x, &y, w, "PipeWire", buf, true);
	} else if (pw) {
		path_stage(c.x, &y, w, "PipeWire", "the device runs at the same rate: no conversion, only its mixer and volume", false);
	}
	y += 6;
	if (p.bit_perfect && pw && p.device_rate) {
		text(F_BOLD, 13.5f, c.x, y, C_BRASS, "Untouched by Minstrel, resampled by PipeWire");
		y += 22;
		y += text_wrap(F_BODY, 12.5f, c.x, y, w, 17, C_MUTED,
				"To avoid that: set the sample rate under Preferences, Audio Quality to the device's rate "
				"(Minstrel's resampler is the better one), let PipeWire switch rates, or play through ALSA.");
	} else if (p.bit_perfect) {
		text(F_BOLD, 13.5f, c.x, y, C_SAGE, pw ? "Bit-perfect as far as PipeWire" : "Bit-perfect");
		y += 22;
		y += text_wrap(F_BODY, 12.5f, c.x, y, w, 17, C_MUTED, pw ?
				"PipeWire gets exactly the samples in the file. It still mixes in other programs and applies the system volume; "
				"for an exclusive path choose ALSA and your DAC under Preferences, Audio Quality." :
				"The samples handed to the device are exactly the ones in the file.");
	} else {
		text(F_BOLD, 13.5f, c.x, y, C_BRASS, "Processed");
		y += 22;
		y += text_wrap(F_BODY, 12.5f, c.x, y, w, 17, C_MUTED, !p.src.bits && !p.stages ?
				"A lossy file has no exact samples to preserve; it is decoded at full precision." :
				"The stages marked in brass change the samples, at 64-bit precision and rounded once at the end.");
	}
	y += 6;
	if (p.clips) {
		snprintf(buf, sizeof(buf), "%lu samples were over full scale and had to be limited. Lower the pre-amp.", p.clips);
		text_fit(F_BODY, 12, c.x, y, w, 0, C_RUST, buf);
	}
	if (button((Rect){ c.x + c.w - 190, c.y + c.h - 34, 190, 30 }, "Audio Preferences\xE2\x80\xA6", false)) {
		app.dialog = DLG_PREFS;
		app.prefs_tab = 2;
	}
}

/* ---------- prompts ---------- */

static void prompt_accept(void)
{
	const char *s = app.prompt.buf;
	Playlist *p;
	int n;

	while (*s == ' ')
		s++;
	if (!*s)
		return;
	switch (app.prompt_kind) {
	case PROMPT_NEW_PL:
		p = pl_create(s);
		for (int i = 0; i < app.nheld; i++)
			pl_add(p, app.held[i]);
		pl_save_all();
		if (app.nheld)
			toast(app.nheld == 1 ? "Made \"%s\" with %d song." : "Made \"%s\" with %d songs.", p->name, app.nheld);
		else
			set_source(SRC_PLAYLIST, p);
		app.nheld = 0;
		break;
	case PROMPT_RENAME_PL:
		if (app.dlg_pl)
			pl_rename(app.dlg_pl, s);
		pl_save_all();
		break;
	case PROMPT_SMART_PL:
		p = pl_create_smart(s, app.search.buf);
		textfield_set(&app.search, "");
		set_source(SRC_PLAYLIST, p);
		break;
	case PROMPT_IMPORT:
		n = pl_import_file(s, NULL);
		if (n < 0) {
			toast("Could not read %s", s);
			return;
		}
		pl_save_all();
		lib_scan_start();
		toast("Imported %d songs.", n);
		set_source(SRC_PLAYLIST, playlists[nplaylists - 1]);
		break;
	case PROMPT_EXPORT:
		if (app.dlg_pl && pl_export(app.dlg_pl, s) == 0)
			toast("Wrote %s", s);
		else
			toast("Could not write %s", s);
		break;
	}
	close_dialog();
}

static void prompt_draw(void)
{
	static const char *titles[] = { "New Playlist", "Rename Playlist", "New Smart Playlist", "Import a Playlist", "Export Playlist" };
	static const char *labels[] = {
		"Name of the playlist", "New name", "Name of the smart playlist",
		"Path of an .m3u, .m3u8 or .pls file", "Write the playlist to"
	};
	static const char *ok[] = { "Create", "Rename", "Create", "Import", "Export" };
	int k = app.prompt_kind;
	Rect c = box(520, 220, titles[k]);
	bool enter;
	char buf[600];

	if (picked) {
		textfield_set(&app.prompt, picked);
		free(picked);
		picked = NULL;
	}
	text(F_BODY, 12.5f, c.x, c.y, C_MUTED, labels[k]);
	enter = textfield(ID_PROMPT, (Rect){ c.x, c.y + 22, c.w - (k == PROMPT_IMPORT ? 100 : 0), 30 }, &app.prompt, "");
	if (k == PROMPT_IMPORT && button((Rect){ c.x + c.w - 92, c.y + 22, 92, 30 }, "Browse\xE2\x80\xA6", false))
		SDL_ShowOpenFileDialog(folder_picked, NULL, ui.win, NULL, 0, cfg.music_dir, false);
	if (k == PROMPT_NEW_PL && app.nheld) {
		snprintf(buf, sizeof(buf), app.nheld == 1 ? "%d song will be put in it." : "%d songs will be put in it.", app.nheld);
		hint(c.x, c.y + 62, c.w, buf);
	} else if (k == PROMPT_SMART_PL) {
		snprintf(buf, sizeof(buf), "It will always hold the songs matching \"%s\".", app.search.buf);
		hint(c.x, c.y + 62, c.w, buf);
	} else if (k == PROMPT_NEW_PL) {
		hint(c.x, c.y + 62, c.w, "Fill it by dragging songs onto it, or with Add to Playlist in a song's right-click menu.");
	}
	if (button((Rect){ c.x + c.w - 110, c.y + c.h - 34, 110, 30 }, ok[k], true) || enter)
		prompt_accept();
	else if (button((Rect){ c.x + c.w - 110 - 118, c.y + c.h - 34, 110, 30 }, "Cancel", false))
		close_dialog();
}

static void confirm_draw(void)
{
	Rect c = box(500, 190, "Delete Playlist");
	char buf[400];

	if (!app.dlg_pl) {
		close_dialog();
		return;
	}
	snprintf(buf, sizeof(buf), "Delete the playlist \"%s\"?", app.dlg_pl->name);
	text_fit(F_BODY, 13.5f, c.x, c.y + 4, c.w, 0, C_FG, buf);
	hint(c.x, c.y + 30, c.w, "The songs stay in your library and on disk.");
	if (button((Rect){ c.x + c.w - 110, c.y + c.h - 34, 110, 30 }, "Delete", true) || key(SDLK_RETURN)) {
		if (app.pl == app.dlg_pl)
			set_source(SRC_SONGS, NULL);
		pl_delete(app.dlg_pl);
		app.dlg_pl = NULL;
		close_dialog();
	} else if (button((Rect){ c.x + c.w - 110 - 118, c.y + c.h - 34, 110, 30 }, "Cancel", false)) {
		close_dialog();
	}
}

static void keys_draw(void)
{
	static const char *rows[][2] = {
		{ "Space", "Play or pause" },
		{ "Enter", "Play the selected song" },
		{ "Ctrl + Right / Left", "Next / previous song" },
		{ "Right / Left", "Forward / back ten seconds" },
		{ "Ctrl + Up / Down", "Volume" },
		{ "Ctrl + F  or  /", "Search" },
		{ "Ctrl + 1 2 3 4", "Songs, Albums, Artists, Genres" },
		{ "Ctrl + U", "Up Next" },
		{ "Ctrl + M", "Simple player / full library" },
		{ "Ctrl + P", "In the simple player: album / whole playlist" },
		{ "Ctrl + L", "Show the playing song" },
		{ "Ctrl + N", "New playlist" },
		{ "Ctrl + I", "Song information" },
		{ "Ctrl + S  /  Ctrl + R", "Shuffle / repeat" },
		{ "Ctrl + E", "Equalizer" },
		{ "Ctrl + ,", "Preferences" },
		{ "Delete", "Remove from the playlist or queue" },
		{ "F5", "Look for new music" },
		{ "Ctrl + Q", "Quit" },
	};
	Rect c = box(580, 568, "Keys");
	float y = c.y;

	for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
		text_in(F_BOLD, 13, (Rect){ c.x, y, 210, 24 }, 0, C_BRASS, rows[i][0]);
		text_in(F_BODY, 13, (Rect){ c.x + 220, y, c.w - 220, 24 }, 0, C_FG, rows[i][1]);
		y += 24;
	}
	footnote(c, "The mouse: double-click plays, right-click opens a menu, drag songs onto a playlist.");
}

void dialog_draw(void)
{
	if (app.dialog != last_dialog) {
		/* just opened */
		if (app.dialog == DLG_PREFS) {
			textfield_set(&music_dir, cfg.music_dir);
			snprintf(scanned_dir, sizeof(scanned_dir), "%s", cfg.music_dir);
			ndevices = alsa_list_devices(devices, 24);
		}
		last_dialog = app.dialog;
	}
	switch (app.dialog) {
	case DLG_PREFS:
		prefs_draw();
		break;
	case DLG_EQ:
		eq_draw();
		break;
	case DLG_INFO:
		info_draw();
		break;
	case DLG_PROMPT:
		prompt_draw();
		break;
	case DLG_CONFIRM:
		confirm_draw();
		break;
	case DLG_PATH:
		path_draw();
		break;
	case DLG_KEYS:
		keys_draw();
		break;
	}
	if (!app.dialog)
		last_dialog = 0;
}
