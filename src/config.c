#include "minstrel.h"
#include "dsp.h"

Settings cfg;

static const int default_w[NR_COLS] = {
	[COL_STATUS] = 26, [COL_NO] = 40, [COL_TITLE] = 340, [COL_TIME] = 62,
	[COL_ARTIST] = 220, [COL_ALBUM] = 260, [COL_GENRE] = 130, [COL_YEAR] = 56,
	[COL_RATING] = 96, [COL_PLAYS] = 60, [COL_LAST_PLAYED] = 130,
	[COL_ADDED] = 110, [COL_QUALITY] = 130,
};

void config_defaults(void)
{
	const char *home = getenv("HOME");
	int i;

	memset(&cfg, 0, sizeof(cfg));
	snprintf(cfg.music_dir, sizeof(cfg.music_dir), "%s/Music", home ? home : "");
	strcpy(cfg.backend, "auto");
	cfg.buffer_ms = 200;
	cfg.resample_quality = RESAMPLE_VERY_HIGH;
	cfg.resample_phase = PHASE_LINEAR;
	cfg.dither = DITHER_SHAPED;
	cfg.clipping = CLIP_SOFT;
	cfg.rg_mode = RG_OFF;
	cfg.rg_limit = 1;
	cfg.volume = 1.0;
	cfg.ui_scale = 1.0;
	cfg.win_w = 1360;
	cfg.win_h = 860;
	cfg.sidebar_art = 1;
	cfg.sort_col = COL_ARTIST;
	for (i = 0; i < NR_COLS; i++) {
		cfg.col_w[i] = default_w[i];
		cfg.col_on[i] = 1;
	}
	cfg.col_on[COL_YEAR] = 0;
	cfg.col_on[COL_LAST_PLAYED] = 0;
	cfg.col_on[COL_ADDED] = 0;
	cfg.col_on[COL_QUALITY] = 0;
}

#define INT(name) { #name, 'i', &cfg.name, 0 }
#define DBL(name) { #name, 'd', &cfg.name, 0 }
#define STR(name) { #name, 's', cfg.name, sizeof(cfg.name) }

static const struct {
	const char *name;
	char type;
	void *p;
	size_t size;
} opts[] = {
	STR(music_dir), STR(backend), STR(device),
	INT(out_rate), INT(out_bits), INT(pw_switch_rate), INT(buffer_ms),
	INT(resample_quality), INT(resample_phase), INT(resample_steep),
	INT(dither), INT(clipping), INT(crossfeed),
	INT(eq_enabled), DBL(eq_preamp),
	INT(rg_mode), DBL(rg_preamp), INT(rg_limit),
	DBL(volume), INT(shuffle), INT(repeat), DBL(ui_scale),
	INT(sort_col), INT(sort_desc), INT(album_sort),
	INT(win_w), INT(win_h), INT(sidebar_art), INT(simple), INT(simple_list),
};

static int clampi(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static void sanitize(void)
{
	int i;

	cfg.resample_quality = clampi(cfg.resample_quality, 0, NR_RESAMPLE - 1);
	cfg.resample_phase = clampi(cfg.resample_phase, 0, NR_PHASES - 1);
	cfg.dither = clampi(cfg.dither, 0, NR_DITHERS - 1);
	cfg.clipping = clampi(cfg.clipping, 0, NR_CLIPS - 1);
	cfg.crossfeed = clampi(cfg.crossfeed, 0, NR_CROSSFEEDS - 1);
	cfg.rg_mode = clampi(cfg.rg_mode, 0, NR_RG - 1);
	cfg.repeat = clampi(cfg.repeat, 0, 2);
	cfg.buffer_ms = clampi(cfg.buffer_ms, 20, 2000);
	cfg.sort_col = clampi(cfg.sort_col, 0, NR_COLS - 1);
	cfg.album_sort = clampi(cfg.album_sort, 0, 3);
	if (cfg.volume < 0)
		cfg.volume = 0;
	if (cfg.volume > 1)
		cfg.volume = 1;
	if (cfg.ui_scale < 0.5 || cfg.ui_scale > 3)
		cfg.ui_scale = 1;
	if (cfg.rg_preamp < -15 || cfg.rg_preamp > 15)
		cfg.rg_preamp = 0;
	if (cfg.eq_preamp < -12 || cfg.eq_preamp > 12)
		cfg.eq_preamp = 0;
	for (i = 0; i < EQ_BANDS; i++) {
		if (cfg.eq_gain[i] < -12 || cfg.eq_gain[i] > 12)
			cfg.eq_gain[i] = 0;
	}
	for (i = 0; i < NR_COLS; i++)
		cfg.col_w[i] = clampi(cfg.col_w[i], 24, 1200);
	cfg.col_on[COL_TITLE] = 1;
	cfg.col_on[COL_STATUS] = 1;
	cfg.win_w = clampi(cfg.win_w, 320, 8000);
	cfg.win_h = clampi(cfg.win_h, 160, 8000);
	cfg.simple = cfg.simple != 0;
}

void config_load(void)
{
	char *path, *text, *line, *save = NULL;
	size_t i;

	config_defaults();
	path = xasprintf("%s/config", config_dir());
	text = read_file(path, NULL);
	free(path);
	if (!text)
		return;
	for (line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		char *eq = strchr(line, '=');
		int n;

		if (!eq || line[0] == '#')
			continue;
		*eq++ = 0;
		if (sscanf(line, "eq_gain%d", &n) == 1 && n >= 0 && n < EQ_BANDS) {
			cfg.eq_gain[n] = atof(eq);
			continue;
		}
		if (sscanf(line, "col_w%d", &n) == 1 && n >= 0 && n < NR_COLS) {
			cfg.col_w[n] = atoi(eq);
			continue;
		}
		if (sscanf(line, "col_on%d", &n) == 1 && n >= 0 && n < NR_COLS) {
			cfg.col_on[n] = atoi(eq) != 0;
			continue;
		}
		for (i = 0; i < sizeof(opts) / sizeof(opts[0]); i++) {
			if (strcmp(opts[i].name, line))
				continue;
			if (opts[i].type == 'i')
				*(int *)opts[i].p = atoi(eq);
			else if (opts[i].type == 'd')
				*(double *)opts[i].p = atof(eq);
			else
				snprintf(opts[i].p, opts[i].size, "%s", eq);
		}
	}
	free(text);
	sanitize();
}

void config_save(void)
{
	Str b = { 0 };
	char *path;
	size_t i;

	str_add(&b, "# Minstrel settings; written by the program\n");
	for (i = 0; i < sizeof(opts) / sizeof(opts[0]); i++) {
		if (opts[i].type == 'i')
			str_addf(&b, "%s=%d\n", opts[i].name, *(int *)opts[i].p);
		else if (opts[i].type == 'd')
			str_addf(&b, "%s=%g\n", opts[i].name, *(double *)opts[i].p);
		else
			str_addf(&b, "%s=%s\n", opts[i].name, (char *)opts[i].p);
	}
	for (i = 0; i < EQ_BANDS; i++)
		str_addf(&b, "eq_gain%d=%g\n", (int)i, cfg.eq_gain[i]);
	for (i = 0; i < NR_COLS; i++) {
		str_addf(&b, "col_w%d=%d\n", (int)i, cfg.col_w[i]);
		str_addf(&b, "col_on%d=%d\n", (int)i, cfg.col_on[i]);
	}
	path = xasprintf("%s/config", config_dir());
	write_file_atomic(path, b.s, b.len);
	free(path);
	free(b.s);
}
