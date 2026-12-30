/* Plays files through the real player into a file: engine_test OUT FILE... */
#include "audio.h"
#include <SDL3/SDL.h>

int main(int argc, char **argv)
{
	char spec[600];
	Track **t;
	int n = argc - 2, next = 1, seek_ms = -1;

	if (argc < 3)
		return 2;
	if (getenv("TEST_SEEK"))
		seek_ms = atoi(getenv("TEST_SEEK"));
	SDL_Init(SDL_INIT_EVENTS);
	config_defaults();
	if (getenv("TEST_BITS")) cfg.out_bits = atoi(getenv("TEST_BITS"));
	if (getenv("TEST_RATE")) cfg.out_rate = atoi(getenv("TEST_RATE"));
	if (getenv("TEST_VOLUME")) cfg.volume = atof(getenv("TEST_VOLUME"));
	if (getenv("TEST_EQ")) { cfg.eq_enabled = 1; cfg.eq_gain[5] = atof(getenv("TEST_EQ")); }
	if (getenv("TEST_DITHER")) cfg.dither = atoi(getenv("TEST_DITHER"));
	snprintf(spec, sizeof(spec), "file:%s", argv[1]);
	player_set_output_override(spec);
	player_init();
	t = xcalloc(n, sizeof(Track *));
	for (int i = 0; i < n; i++) {
		char *arg = argv[i + 2], *hash = strrchr(arg, '#');
		t[i] = NULL;
		if (hash && hash[1] >= '0' && hash[1] <= '9') {
			/* FILE#start-end in cue frames */
			int a = 0, b = 0;
			sscanf(hash + 1, "%d-%d", &a, &b);
			*hash = 0;
			t[i] = probe_file(arg, NULL);
			if (t[i]) { t[i]->is_cue = true; t[i]->cue_start = a; t[i]->cue_end = b; }
		} else {
			t[i] = probe_file(arg, NULL);
		}
		if (!t[i]) { fprintf(stderr, "cannot read %s\n", arg); return 1; }
		printf("%s: %s %d Hz %d bit %d ch %d ms\n", t[i]->title, t[i]->codec, t[i]->sample_rate, t[i]->bits, t[i]->channels, t[i]->duration_ms);
	}
	player_play(t[0], seek_ms > 0 ? seek_ms : 0);
	player_set_next(n > 1 ? t[next++] : NULL);
	for (;;) {
		SDL_Event e;
		if (!SDL_WaitEventTimeout(&e, 20000)) { fprintf(stderr, "timeout\n"); return 1; }
		if (e.type != player_event_type)
			continue;
		if (e.user.code == PEV_NEXT_TAKEN) {
			player_set_next(next < n ? t[next++] : NULL);
		} else if (e.user.code == PEV_TRACK_STARTED) {
			SignalPath p;
			printf("started: %s\n", ((Track *)e.user.data1)->title);
			(void)p;
		} else if (e.user.code == PEV_ERROR) {
			fprintf(stderr, "error: %s\n", (char *)e.user.data1);
		} else if (e.user.code == PEV_STOPPED) {
			break;
		}
	}
	player_shutdown();
	for (int i = 0; i < n; i++) {
		track_free_strings(t[i]);
		free(t[i]);
	}
	free(t);
	SDL_Quit();
	return 0;
}
