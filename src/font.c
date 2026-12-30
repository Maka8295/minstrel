/* Text: FreeType glyphs cached in texture atlases, with fontconfig finding
 * the theme's fonts and a fallback for whatever they lack (kana, kanji,
 * hangul, symbols). */
#include "ui.h"

#include <math.h>

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H

#define ATLAS 1024
#define MAX_FACES 24
#define GLYPH_SLOTS 16384

typedef struct {
	FT_Face face;
	char *file;
	int index;
	int cur_px;
} Face;

typedef struct {
	uint64_t key;		/* font << 56 | px << 32 | code point; 0: empty */
	int page;
	short x, y, w, h, left, top;
	float advance;
} Glyph;

static FT_Library ft;
static SDL_Renderer *ren;
static Face faces[MAX_FACES];
static int nfaces;
static int primary[NR_FONTS];
static Glyph glyphs[GLYPH_SLOTS];
static int nglyphs;
static SDL_Texture *pages[32];
static int npages, pen_x, pen_y, shelf_h;
/* which face draws a code point the primary font lacks */
static struct {
	int cp, face;
} fallback[4096];

static int face_open(const char *file, int index)
{
	for (int i = 0; i < nfaces; i++) {
		if (faces[i].index == index && !strcmp(faces[i].file, file))
			return i;
	}
	if (nfaces == MAX_FACES)
		return -1;
	if (FT_New_Face(ft, file, index, &faces[nfaces].face))
		return -1;
	faces[nfaces].file = xstrdup(file);
	faces[nfaces].index = index;
	faces[nfaces].cur_px = 0;
	return nfaces++;
}

/* the font file for a family; @must: a word its name has to contain */
static int fc_face(const char *family, const char *must, int weight)
{
	FcPattern *pat = FcNameParse((const FcChar8 *)family), *m;
	FcResult res;
	FcChar8 *file = NULL, *fam = NULL;
	int index = 0, f = -1;

	if (weight)
		FcPatternAddInteger(pat, FC_WEIGHT, weight);
	FcConfigSubstitute(NULL, pat, FcMatchPattern);
	FcDefaultSubstitute(pat);
	m = FcFontMatch(NULL, pat, &res);
	if (m) {
		FcPatternGetString(m, FC_FILE, 0, &file);
		FcPatternGetString(m, FC_FAMILY, 0, &fam);
		FcPatternGetInteger(m, FC_INDEX, 0, &index);
		if (file && (!must || (fam && strstr((const char *)fam, must))))
			f = face_open((const char *)file, index);
		FcPatternDestroy(m);
	}
	FcPatternDestroy(pat);
	return f;
}

static int fc_fallback(int cp)
{
	FcPattern *pat = FcPatternCreate(), *m;
	FcCharSet *cs = FcCharSetCreate();
	FcResult res;
	FcChar8 *file = NULL;
	int index = 0, f = -1;

	FcCharSetAddChar(cs, cp);
	FcPatternAddCharSet(pat, FC_CHARSET, cs);
	FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)"sans-serif");
	/* Han characters in their Japanese shapes */
	if ((cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFF00 && cp <= 0xFFEF))
		FcPatternAddString(pat, FC_LANG, (const FcChar8 *)"ja");
	FcPatternAddBool(pat, FC_SCALABLE, FcTrue);
	FcConfigSubstitute(NULL, pat, FcMatchPattern);
	FcDefaultSubstitute(pat);
	m = FcFontMatch(NULL, pat, &res);
	if (m) {
		FcPatternGetString(m, FC_FILE, 0, &file);
		FcPatternGetInteger(m, FC_INDEX, 0, &index);
		if (file)
			f = face_open((const char *)file, index);
		FcPatternDestroy(m);
	}
	FcCharSetDestroy(cs);
	FcPatternDestroy(pat);
	if (f >= 0 && !FT_Get_Char_Index(faces[f].face, cp))
		f = -1;
	return f;
}

void font_init(SDL_Renderer *r)
{
	ren = r;
	FT_Init_FreeType(&ft);
	FcInit();
	primary[F_BODY] = fc_face("FantasqueSansM Nerd Font", "Fantasque", 0);
	if (primary[F_BODY] < 0)
		primary[F_BODY] = fc_face("monospace", NULL, 0);
	primary[F_BOLD] = fc_face("FantasqueSansM Nerd Font", "Fantasque", FC_WEIGHT_BOLD);
	if (primary[F_BOLD] < 0)
		primary[F_BOLD] = fc_face("monospace", NULL, FC_WEIGHT_BOLD);
	if (primary[F_BOLD] < 0)
		primary[F_BOLD] = primary[F_BODY];
	/* without Cloister Black the headings use the bold body font */
	primary[F_BLACK] = fc_face("Cloister Black", "Cloister", 0);
	if (primary[F_BLACK] < 0)
		primary[F_BLACK] = primary[F_BOLD];
}

void font_reset(void)
{
	memset(glyphs, 0, sizeof(glyphs));
	nglyphs = 0;
	for (int i = 0; i < npages; i++)
		SDL_DestroyTexture(pages[i]);
	npages = 0;
	pen_x = pen_y = shelf_h = 0;
}

void font_shutdown(void)
{
	font_reset();
	for (int i = 0; i < nfaces; i++) {
		FT_Done_Face(faces[i].face);
		free(faces[i].file);
	}
	nfaces = 0;
	FT_Done_FreeType(ft);
}

static int face_for(int font, int cp)
{
	int f = primary[font];
	unsigned slot;

	if (f >= 0 && FT_Get_Char_Index(faces[f].face, cp))
		return f;
	/* the blackletter face has no accents or symbols: try the body font */
	if (font == F_BLACK && primary[F_BOLD] >= 0 && FT_Get_Char_Index(faces[primary[F_BOLD]].face, cp))
		return primary[F_BOLD];
	slot = ((unsigned)cp * 2654435761u) % 4096;
	for (int i = 0; i < 8; i++) {
		unsigned s = (slot + i) % 4096;

		if (fallback[s].cp == cp)
			return fallback[s].face;
		if (!fallback[s].cp) {
			fallback[s].cp = cp;
			fallback[s].face = fc_fallback(cp);
			return fallback[s].face;
		}
	}
	return fc_fallback(cp);
}

static bool want_reset;

static bool atlas_place(int w, int h, int *page, int *x, int *y)
{
	if (w > ATLAS || h > ATLAS)
		return false;
	if (npages && pen_x + w + 1 > ATLAS) {
		pen_y += shelf_h + 1;
		pen_x = 0;
		shelf_h = 0;
	}
	if (!npages || pen_y + h + 1 > ATLAS) {
		SDL_Texture *t;
		void *zero;

		if (npages == 32) {
			/* full: start over at the next frame */
			want_reset = true;
			return false;
		}
		t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, ATLAS, ATLAS);
		if (!t)
			return false;
		zero = xcalloc(ATLAS * ATLAS, 4);
		SDL_UpdateTexture(t, NULL, zero, ATLAS * 4);
		free(zero);
		SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
		SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);
		pages[npages++] = t;
		pen_x = pen_y = shelf_h = 0;
	}
	*page = npages - 1;
	*x = pen_x;
	*y = pen_y;
	pen_x += w + 1;
	if (h > shelf_h)
		shelf_h = h;
	return true;
}

/* called between frames: empties the cache when it has filled up */
bool font_maintain(void)
{
	if (!want_reset && nglyphs < GLYPH_SLOTS * 3 / 4)
		return false;
	want_reset = false;
	font_reset();
	return true;
}

static Glyph *glyph_get(int font, int px, int cp)
{
	uint64_t key = ((uint64_t)(font + 1) << 56) | ((uint64_t)px << 32) | (uint32_t)cp;
	unsigned slot = (unsigned)((key * 0x9E3779B97F4A7C15ULL) >> 50) % GLYPH_SLOTS;
	static Glyph blank;
	Glyph *g;
	int f;
	FT_GlyphSlot gs;

	for (;;) {
		g = &glyphs[slot];
		if (g->key == key)
			return g;
		if (!g->key)
			break;
		slot = (slot + 1) % GLYPH_SLOTS;
	}
	if (nglyphs >= GLYPH_SLOTS - 16) {
		want_reset = true;
		blank.advance = px * 0.5f;
		return &blank;
	}
	g->key = key;
	nglyphs++;
	g->w = g->h = 0;
	g->advance = px * 0.5f;
	if ((cp >= 0x200B && cp <= 0x200F) || cp == 0xFEFF || (cp >= 0x80 && cp < 0xA0)) {
		/* invisible by definition */
		g->advance = 0;
		return g;
	}
	f = face_for(font, cp);
	if (f < 0) {
		/* nothing installed draws it */
		cp = '?';
		f = face_for(font, cp);
		if (f < 0)
			return g;
	}
	if (faces[f].cur_px != px) {
		FT_Set_Pixel_Sizes(faces[f].face, 0, px);
		faces[f].cur_px = px;
	}
	if (FT_Load_Char(faces[f].face, cp, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT))
		return g;
	gs = faces[f].face->glyph;
	g->advance = gs->advance.x / 64.0f;
	g->left = gs->bitmap_left;
	g->top = gs->bitmap_top;
	if (gs->bitmap.width && gs->bitmap.rows && gs->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY) {
		int w = gs->bitmap.width, h = gs->bitmap.rows, page, x, y;

		if (atlas_place(w, h, &page, &x, &y)) {
			uint8_t *rgba = xmalloc((size_t)w * h * 4);
			SDL_Rect r = { x, y, w, h };

			for (int j = 0; j < h; j++) {
				for (int i = 0; i < w; i++) {
					uint8_t a = gs->bitmap.buffer[j * gs->bitmap.pitch + i];
					uint8_t *q = rgba + ((size_t)j * w + i) * 4;

					q[0] = q[1] = q[2] = 255;
					q[3] = a;
				}
			}
			SDL_UpdateTexture(pages[page], &r, rgba, w * 4);
			free(rgba);
			g->page = page;
			g->x = x;
			g->y = y;
			g->w = w;
			g->h = h;
		}
	}
	return g;
}

static int px_size(float size)
{
	int px = (int)(size * ui.scale + 0.5f);

	return px < 6 ? 6 : px > 200 ? 200 : px;
}

static float ascent(int font, int px)
{
	int f = primary[font];

	if (f < 0)
		return px * 0.8f;
	if (faces[f].cur_px != px) {
		FT_Set_Pixel_Sizes(faces[f].face, 0, px);
		faces[f].cur_px = px;
	}
	return faces[f].face->size->metrics.ascender / 64.0f;
}

float text_w(int font, float size, const char *s)
{
	int px = px_size(size);
	float w = 0;

	while (*s)
		w += glyph_get(font, px, utf8_next(&s))->advance;
	return w / ui.scale;
}

/* the baseline of a line whose top edge is at @y (pixels) */
static float base_of(int font, int px, float y)
{
	return floorf(y + ascent(font, px) + 0.5f);
}

/* how tall a capital is as drawn: what the eye centres a label by */
static int cap_height(int font, int px)
{
	int top = glyph_get(font, px, 'H')->top;

	return top > 0 ? top : px * 2 / 3;
}

static void draw_run(int font, int px, float x, float base, Color c, const char *s, const char *end)
{
	x = floorf(x + 0.5f);
	while (s < end && *s) {
		Glyph *g = glyph_get(font, px, utf8_next(&s));

		if (g->w) {
			SDL_FRect src = { g->x, g->y, g->w, g->h };
			SDL_FRect dst = { floorf(x + g->left), base - g->top, g->w, g->h };
			SDL_Texture *t = pages[g->page];

			SDL_SetTextureColorMod(t, c.r, c.g, c.b);
			SDL_SetTextureAlphaMod(t, c.a);
			SDL_RenderTexture(ren, t, &src, &dst);
		}
		x += g->advance;
	}
}

/* one line, cut to @maxw with an ellipsis; positions in pixels */
static void fit_run(int font, int px, float x, float base, float maxw, int align, Color c, const char *s)
{
	float total = 0, dots, used = 0, ox;
	const char *p = s, *cut = s;

	if (maxw <= 0)
		return;
	while (*p) {
		total += glyph_get(font, px, utf8_next(&p))->advance;
		if (total > maxw)
			break;
	}
	if (total <= maxw) {
		ox = align == 1 ? (maxw - total) / 2 : align == 2 ? maxw - total : 0;
		draw_run(font, px, x + ox, base, c, s, s + strlen(s));
		return;
	}
	dots = glyph_get(font, px, 0x2026)->advance;
	p = s;
	while (*p) {
		const char *q = p;
		float a = glyph_get(font, px, utf8_next(&q))->advance;

		if (used + a + dots > maxw)
			break;
		used += a;
		p = q;
		cut = p;
	}
	/* no trailing space before the dots */
	while (cut > s && cut[-1] == ' ') {
		cut--;
		used -= glyph_get(font, px, ' ')->advance;
	}
	ox = align == 2 ? maxw - used - dots : 0;
	draw_run(font, px, x + ox, base, c, s, cut);
	draw_run(font, px, x + ox + used, base, c, "\xE2\x80\xA6", "\xE2\x80\xA6" + 3);
}

void text(int font, float size, float x, float y, Color c, const char *s)
{
	int px = px_size(size);

	draw_run(font, px, x * ui.scale, base_of(font, px, y * ui.scale), c, s, s + strlen(s));
}

void text_fit(int font, float size, float x, float y, float w, int align, Color c, const char *s)
{
	int px = px_size(size);

	fit_run(font, px, x * ui.scale, base_of(font, px, y * ui.scale), w * ui.scale, align, c, s);
}

/* A label in the middle of a box.  Centred on the height of its capitals,
 * on whole pixels; an odd pixel goes above, where the tall letters (l, h, f)
 * reach a little higher than the capitals. */
void text_in(int font, float size, Rect r, int align, Color c, const char *s)
{
	int px = px_size(size);
	/* the edges where px_rect() puts them */
	float top = floorf(r.y * ui.scale + 0.5f), bottom = floorf((r.y + r.h) * ui.scale + 0.5f);

	fit_run(font, px, r.x * ui.scale, floorf((top + bottom + cap_height(font, px)) / 2 + 0.5f),
			r.w * ui.scale, align, c, s);
}

/* Up to @max lines, broken at spaces and between kana and kanji, the last one
 * cut with an ellipsis.  Returns how many lines it takes; @draw false only
 * counts them. */
int text_lines(int font, float size, float x, float y, float w, float line_h, int max, int align,
		Color c, const char *s, bool draw)
{
	int px = px_size(size), n = 0;
	float maxw = w * ui.scale;

	while (*s && n < max) {
		const char *p = s, *brk = NULL;
		float used = 0, base = base_of(font, px, (y + n * line_h) * ui.scale);

		while (*p) {
			const char *q = p;
			int cp = utf8_next(&q);
			float a = glyph_get(font, px, cp)->advance;

			if (p > s && (cp == ' ' || (cp >= 0x2E80 && cp < 0xFF60)))
				brk = p;
			if (cp != ' ' && used + a > maxw)
				break;
			used += a;
			p = q;
		}
		n++;
		if (!*p || !brk || n == max) {
			/* the rest fits, or has to */
			if (draw)
				fit_run(font, px, x * ui.scale, base, maxw, align, c, s);
			break;
		}
		if (draw) {
			char *part = xstrndup(s, brk - s);

			fit_run(font, px, x * ui.scale, base, maxw, align, c, part);
			free(part);
		}
		for (s = brk; *s == ' '; s++)
			;
	}
	return n;
}

/* word-wrapped text; returns the height used */
float text_wrap(int font, float size, float x, float y, float w, float line_h, Color c, const char *s)
{
	int px = px_size(size);
	float maxw = w * ui.scale, used = 0, space = glyph_get(font, px, ' ')->advance, y0 = y;
	const char *line = s, *p = s, *last_break = NULL;

	while (*p) {
		const char *word = p;
		float ww = 0;

		while (*p && *p != ' ')
			ww += glyph_get(font, px, utf8_next(&p))->advance;
		if (used > 0 && used + ww > maxw && last_break) {
			draw_run(font, px, x * ui.scale, base_of(font, px, y * ui.scale), c, line, last_break);
			y += line_h;
			line = word;
			used = 0;
		}
		used += ww;
		last_break = p;
		while (*p == ' ') {
			used += space;
			p++;
		}
	}
	if (*line)
		draw_run(font, px, x * ui.scale, base_of(font, px, y * ui.scale), c, line, line + strlen(line));
	return y + line_h - y0;
}
