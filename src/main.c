#include "app.h"

#include <malloc.h>
#include <unistd.h>

#include <libavutil/log.h>

static const char *shot_path;
static int64_t last_frame;

static void usage(void)
{
	puts(APP_NAME " " APP_VERSION " - a music player\n"
	     "\n"
	     "  minstrel                 open the player\n"
	     "\n"
	     "Control a player that is already open:\n"
	     "  minstrel play-pause      (also: play, pause, stop, next, prev)\n"
	     "  minstrel volume +5       (also: volume -5, volume 80)\n"
	     "  minstrel seek +10        (also: seek -10, seek 90; in seconds)\n"
	     "  minstrel simple          (the simple player, or back to the library)\n"
	     "  minstrel shuffle | repeat | rescan | status | quit\n"
	     "\n"
	     "Options:\n"
	     "  --output SPEC            null, or file:PATH (raw samples), instead of a sound device\n"
	     "  --script FILE            drive the window from a script (for tests)\n"
	     "  --no-scan                do not read the music folder at start\n"
	     "  --version, --help");
}

static void update_scale(void)
{
	int pw, ph, ww, wh;
	float s, d;

	SDL_GetWindowSizeInPixels(ui.win, &pw, &ph);
	SDL_GetWindowSize(ui.win, &ww, &wh);
	d = ww > 0 ? (float)pw / ww : 1;
	s = SDL_GetWindowDisplayScale(ui.win);
	if (s <= 0)
		s = 1;
	/* where the window system scales for us the pixels say so */
	if (d > s)
		s = d;
	s *= (float)cfg.ui_scale;
	ui.density = d;
	if (s != ui.scale) {
		ui.scale = s;
		font_reset();
	}
}

static void frame(void)
{
	int64_t now = now_ms();

	/* never faster than the screen could show */
	if (now - last_frame < 6)
		SDL_Delay((Uint32)(6 - (now - last_frame)));
	last_frame = now_ms();
	if (font_maintain())
		ui.redraw = 2;
	update_scale();
	ui_begin_frame();
	SDL_SetRenderDrawColor(ui.ren, 0x1A, 0x18, 0x16, 255);
	SDL_RenderClear(ui.ren);
	app_frame();
	ui_end_frame();
	if (shot_path) {
		SDL_Surface *s = SDL_RenderReadPixels(ui.ren, NULL);

		if (s) {
			SDL_SavePNG(s, shot_path);
			SDL_DestroySurface(s);
		}
		shot_path = NULL;
	}
	SDL_RenderPresent(ui.ren);
}

static void handle(const SDL_Event *e)
{
	if (e->type == player_event_type) {
		app_player_event(e);
	} else if (e->type == art_event_type) {
		if (art_pump())
			ui.redraw = 2;
		ui.redraw = ui.redraw > 1 ? ui.redraw : 1;
	} else if (e->type == remote_event_type) {
		char reply[2048];
		int fd = (int)(intptr_t)e->user.data2;

		app_command(e->user.data1, reply, sizeof(reply));
		if (write(fd, reply, strlen(reply)) < 0) {
			/* the other side went away */
		}
		close(fd);
		free(e->user.data1);
		ui.redraw = 2;
	} else {
		switch (e->type) {
		case SDL_EVENT_QUIT:
		case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
			app.quit = true;
			break;
		case SDL_EVENT_WINDOW_RESIZED:
			if (!(SDL_GetWindowFlags(ui.win) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN))) {
				cfg.win_w = e->window.data1;
				cfg.win_h = e->window.data2;
			}
			break;
		default:
			break;
		}
		ui_event(e);
		ui.redraw = 2;
	}
}

/* one turn of the loop: wait for something to do, at most @max_wait ms */
static void step(int max_wait)
{
	SDL_Event e;
	int wait = max_wait;
	int64_t now = now_ms();

	if (ui.redraw > 0) {
		wait = 0;
	} else {
		if (ui.wake_at) {
			int64_t d = ui.wake_at - now;

			if (d < 0)
				d = 0;
			if (wait < 0 || d < wait)
				wait = (int)d;
		}
		if (lib_scanning() && (wait < 0 || wait > 150))
			wait = 150;
		if (wait < 0 || wait > 5000)
			wait = 5000;
	}
	if (wait > 0 ? SDL_WaitEventTimeout(&e, wait) : SDL_PollEvent(&e)) {
		handle(&e);
		while (SDL_PollEvent(&e))
			handle(&e);
	}
	if (lib_pump()) {
		if (!lib_scanning() && pl_expand())
			pl_save_all();
		ui.redraw = 2;
	}
	lib_autosave();
	session_autosave();
	now = now_ms();
	if (ui.wake_at && now >= ui.wake_at && ui.redraw < 1)
		ui.redraw = 1;
	if (ui.redraw > 0) {
		ui.redraw--;
		frame();
	}
}

/* ---------- scripted input, for the tests ---------- */

static void pump(int ms)
{
	int64_t until = now_ms() + ms;

	while (now_ms() < until && !app.quit)
		step(10);
}

static void push_motion(float x, float y)
{
	SDL_Event e;

	SDL_zero(e);
	e.type = SDL_EVENT_MOUSE_MOTION;
	e.motion.x = x * ui.scale / ui.density;
	e.motion.y = y * ui.scale / ui.density;
	SDL_PushEvent(&e);
}

static void push_button(float x, float y, int button, bool down, int clicks)
{
	SDL_Event e;

	SDL_zero(e);
	e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
	e.button.button = button;
	e.button.down = down;
	e.button.clicks = clicks;
	e.button.x = x * ui.scale / ui.density;
	e.button.y = y * ui.scale / ui.density;
	SDL_PushEvent(&e);
}

static void do_click(float x, float y, int button, int clicks)
{
	push_motion(x, y);
	pump(40);
	push_button(x, y, button, true, clicks);
	pump(40);
	push_button(x, y, button, false, clicks);
	pump(60);
}

static void do_key(const char *spec)
{
	static const struct {
		const char *name;
		SDL_Keycode k;
	} names[] = {
		{ "space", SDLK_SPACE }, { "return", SDLK_RETURN }, { "escape", SDLK_ESCAPE },
		{ "up", SDLK_UP }, { "down", SDLK_DOWN }, { "left", SDLK_LEFT }, { "right", SDLK_RIGHT },
		{ "pagedown", SDLK_PAGEDOWN }, { "pageup", SDLK_PAGEUP }, { "home", SDLK_HOME }, { "end", SDLK_END },
		{ "delete", SDLK_DELETE }, { "backspace", SDLK_BACKSPACE }, { "f1", SDLK_F1 }, { "f5", SDLK_F5 },
		{ "comma", SDLK_COMMA }, { "slash", SDLK_SLASH },
	};
	SDL_Keymod mod = SDL_KMOD_NONE;
	SDL_Keycode k = 0;
	SDL_Event e;

	for (;;) {
		if (!strncmp(spec, "ctrl+", 5)) {
			mod |= SDL_KMOD_LCTRL;
			spec += 5;
		} else if (!strncmp(spec, "shift+", 6)) {
			mod |= SDL_KMOD_LSHIFT;
			spec += 6;
		} else {
			break;
		}
	}
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (!strcmp(spec, names[i].name))
			k = names[i].k;
	}
	if (!k && spec[0] && !spec[1])
		k = (SDL_Keycode)spec[0];
	if (!k)
		return;
	SDL_SetModState(mod);
	SDL_zero(e);
	e.type = SDL_EVENT_KEY_DOWN;
	e.key.key = k;
	e.key.mod = mod;
	e.key.down = true;
	SDL_PushEvent(&e);
	pump(80);
	SDL_SetModState(SDL_KMOD_NONE);
	pump(20);
}

static void run_script(const char *file)
{
	char *text = read_file(file, NULL), *line, *save = NULL;

	if (!text) {
		fprintf(stderr, "minstrel: cannot read %s\n", file);
		return;
	}
	pump(300);
	for (line = strtok_r(text, "\n", &save); line && !app.quit; line = strtok_r(NULL, "\n", &save)) {
		float x, y, x2, y2, d;
		char arg[1024];
		int n;

		if (line[0] == '#' || !line[0])
			continue;
		if (sscanf(line, "wait %d", &n) == 1) {
			pump(n);
		} else if (sscanf(line, "click %f %f", &x, &y) == 2) {
			do_click(x, y, SDL_BUTTON_LEFT, 1);
		} else if (sscanf(line, "dclick %f %f", &x, &y) == 2) {
			do_click(x, y, SDL_BUTTON_LEFT, 1);
			do_click(x, y, SDL_BUTTON_LEFT, 2);
		} else if (sscanf(line, "rclick %f %f", &x, &y) == 2) {
			do_click(x, y, SDL_BUTTON_RIGHT, 1);
		} else if (sscanf(line, "move %f %f", &x, &y) == 2) {
			push_motion(x, y);
			pump(60);
		} else if (sscanf(line, "drag %f %f %f %f", &x, &y, &x2, &y2) == 4) {
			push_motion(x, y);
			pump(40);
			push_button(x, y, SDL_BUTTON_LEFT, true, 1);
			pump(40);
			for (int i = 1; i <= 8; i++) {
				push_motion(x + (x2 - x) * i / 8, y + (y2 - y) * i / 8);
				pump(30);
			}
			push_button(x2, y2, SDL_BUTTON_LEFT, false, 1);
			pump(80);
		} else if (sscanf(line, "wheel %f %f %f", &x, &y, &d) == 3) {
			SDL_Event e;

			push_motion(x, y);
			pump(30);
			SDL_zero(e);
			e.type = SDL_EVENT_MOUSE_WHEEL;
			e.wheel.y = d;
			SDL_PushEvent(&e);
			pump(60);
		} else if (sscanf(line, "key %1000s", arg) == 1) {
			do_key(arg);
		} else if (!strncmp(line, "type ", 5)) {
			SDL_Event e;
			static char keep[16][256];
			static int nkeep;
			char *slot = keep[nkeep++ % 16];

			snprintf(slot, 256, "%s", line + 5);
			SDL_zero(e);
			e.type = SDL_EVENT_TEXT_INPUT;
			e.text.text = slot;
			SDL_PushEvent(&e);
			pump(120);
		} else if (!strncmp(line, "shot ", 5)) {
			static char path[1024];

			snprintf(path, sizeof(path), "%s", line + 5);
			shot_path = path;
			ui.redraw = 1;
			pump(120);
		} else if (!strncmp(line, "cmd ", 4)) {
			char reply[2048];

			app_command(line + 4, reply, sizeof(reply));
			fputs(reply, stdout);
			pump(60);
		} else if (!strcmp(line, "quit")) {
			app.quit = true;
		} else {
			fprintf(stderr, "minstrel: script: what is \"%s\"?\n", line);
		}
	}
	free(text);
}

static bool is_command(const char *s)
{
	static const char *cmds[] = {
		"play-pause", "toggle", "play", "pause", "stop", "next", "prev", "previous", "volume",
		"seek", "shuffle", "repeat", "simple", "rescan", "status", "quit", "raise", NULL
	};

	for (int i = 0; cmds[i]; i++) {
		if (!strcmp(s, cmds[i]))
			return true;
	}
	return false;
}

int main(int argc, char **argv)
{
	const char *script = NULL, *output = NULL;
	static const char *renderers[] = { "opengl", "opengles2", "software", NULL };
	bool scan = true;
	char reply[2048];

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
			usage();
			return 0;
		} else if (!strcmp(argv[i], "--version")) {
			puts(APP_NAME " " APP_VERSION);
			return 0;
		} else if (!strcmp(argv[i], "--script") && i + 1 < argc) {
			script = argv[++i];
		} else if (!strcmp(argv[i], "--output") && i + 1 < argc) {
			output = argv[++i];
		} else if (!strcmp(argv[i], "--no-scan")) {
			scan = false;
		} else if (is_command(argv[i])) {
			char cmd[256];

			if (i + 1 < argc && (!strcmp(argv[i], "volume") || !strcmp(argv[i], "seek")))
				snprintf(cmd, sizeof(cmd), "%s %s", argv[i], argv[i + 1]);
			else
				snprintf(cmd, sizeof(cmd), "%s", argv[i]);
			if (remote_send(cmd, reply, sizeof(reply)) < 0) {
				fputs("minstrel: no player is running\n", stderr);
				return 1;
			}
			if (strcmp(reply, "ok\n"))
				fputs(reply, stdout);
			return 0;
		} else {
			fprintf(stderr, "minstrel: unknown argument %s (try --help)\n", argv[i]);
			return 2;
		}
	}
	/* one player at a time */
	if (!script && remote_send("raise", reply, sizeof(reply)) == 0 && reply[0]) {
		puts("Minstrel is already running.");
		return 0;
	}

	/* The player sits open all day.  By default every thread gets a heap of
	 * its own and none of them gives much back: after a first look through
	 * the music folder that came to 200 MB.  Two shared ones, and large
	 * buffers returned as soon as they are done with. */
	mallopt(M_ARENA_MAX, 2);
	mallopt(M_MMAP_THRESHOLD, 512 * 1024);

	av_log_set_level(AV_LOG_QUIET);
	config_load();
	SDL_SetAppMetadata(APP_NAME, APP_VERSION, "minstrel");
	SDL_SetHint(SDL_HINT_VIDEO_WAYLAND_SCALE_TO_DISPLAY, "0");
	/* SDL is made for games and keeps the screen awake; music should not
	 * stop anybody's machine from locking or going to sleep */
	SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
	if (!SDL_Init(SDL_INIT_VIDEO)) {
		fprintf(stderr, "minstrel: cannot open a window: %s\n", SDL_GetError());
		return 1;
	}
	ui.win = SDL_CreateWindow(APP_NAME, cfg.win_w, cfg.win_h, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
	if (!ui.win) {
		fprintf(stderr, "minstrel: cannot open a window: %s\n", SDL_GetError());
		return 1;
	}
	SDL_SetWindowMinimumSize(ui.win, 320, 160);
	for (int i = 0; !ui.ren; i++) {
		ui.ren = SDL_CreateRenderer(ui.win, renderers[i]);
		if (!renderers[i])
			break;
	}
	if (!ui.ren) {
		fprintf(stderr, "minstrel: cannot draw: %s\n", SDL_GetError());
		return 1;
	}
	/* the frames are paced here; waiting for the screen can block for
	 * good while the window is on a hidden workspace */
	SDL_SetRenderVSync(ui.ren, 0);
	ui.scale = 0;
	font_init(ui.ren);
	update_scale();

	lib_init();
	lib_load();
	pl_init();
	if (output)
		player_set_output_override(output);
	player_init();
	art_init(ui.ren);
	remote_start();
	app_init();
	session_restore();
	if (scan)
		lib_scan_start();
	ui.redraw = 3;

	if (script)
		run_script(script);
	while (!app.quit)
		step(-1);

	remote_stop();
	session_save();
	player_shutdown();
	app_shutdown();
	lib_shutdown();
	art_shutdown();
	font_shutdown();
	SDL_DestroyRenderer(ui.ren);
	SDL_DestroyWindow(ui.win);
	SDL_Quit();
	return 0;
}
