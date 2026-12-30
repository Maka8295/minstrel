/* A small immediate-mode toolkit on SDL's renderer, drawn in the dungeonOS
 * manner: square bronze rules, a banded frame, brass for what is active. */
#include "ui.h"

#include <math.h>

UI ui;

static SDL_Rect clips[16];
static int nclips;
static char tip[200];
static SDL_Cursor *cursors[SDL_SYSTEM_CURSOR_COUNT];

/* ---------- drawing ---------- */

static float P(float v)
{
	return floorf(v * ui.scale + 0.5f);
}

static SDL_FRect px_rect(Rect r)
{
	SDL_FRect o;

	o.x = P(r.x);
	o.y = P(r.y);
	o.w = P(r.x + r.w) - o.x;
	o.h = P(r.y + r.h) - o.y;
	return o;
}

void fill(Rect r, Color c)
{
	SDL_FRect p = px_rect(r);

	SDL_SetRenderDrawColor(ui.ren, c.r, c.g, c.b, c.a);
	SDL_RenderFillRect(ui.ren, &p);
}

void outline(Rect r, float t, Color c)
{
	SDL_FRect p = px_rect(r), e;
	float w = floorf(t * ui.scale + 0.5f);

	if (w < 1)
		w = 1;
	SDL_SetRenderDrawColor(ui.ren, c.r, c.g, c.b, c.a);
	e = (SDL_FRect){ p.x, p.y, p.w, w };
	SDL_RenderFillRect(ui.ren, &e);
	e = (SDL_FRect){ p.x, p.y + p.h - w, p.w, w };
	SDL_RenderFillRect(ui.ren, &e);
	e = (SDL_FRect){ p.x, p.y + w, w, p.h - 2 * w };
	SDL_RenderFillRect(ui.ren, &e);
	e = (SDL_FRect){ p.x + p.w - w, p.y + w, w, p.h - 2 * w };
	SDL_RenderFillRect(ui.ren, &e);
}

/* the dungeonOS frame: a bronze rule with a band ruled inside it */
void frame_fill(Rect r, Color bg)
{
	float one = 1.0f / ui.scale;

	if (one > 1)
		one = 1;
	fill(r, bg);
	outline((Rect){ r.x + one, r.y + one, r.w - 2 * one, r.h - 2 * one }, 3, C_BAND);
	outline(r, 1, C_BRONZE);
}

static SDL_FColor fcol(Color c)
{
	return (SDL_FColor){ c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f };
}

void tri(float x1, float y1, float x2, float y2, float x3, float y3, Color c)
{
	SDL_Vertex v[3];
	SDL_FColor f = fcol(c);

	v[0] = (SDL_Vertex){ { x1 * ui.scale, y1 * ui.scale }, f, { 0, 0 } };
	v[1] = (SDL_Vertex){ { x2 * ui.scale, y2 * ui.scale }, f, { 0, 0 } };
	v[2] = (SDL_Vertex){ { x3 * ui.scale, y3 * ui.scale }, f, { 0, 0 } };
	SDL_RenderGeometry(ui.ren, NULL, v, 3, NULL, 0);
}

void line(float x1, float y1, float x2, float y2, float t, Color c)
{
	float dx = x2 - x1, dy = y2 - y1, len = sqrtf(dx * dx + dy * dy);
	float nx, ny;

	if (len < 0.001f)
		return;
	nx = -dy / len * t / 2;
	ny = dx / len * t / 2;
	tri(x1 + nx, y1 + ny, x2 + nx, y2 + ny, x2 - nx, y2 - ny, c);
	tri(x1 + nx, y1 + ny, x2 - nx, y2 - ny, x1 - nx, y1 - ny, c);
}

void disc(float cx, float cy, float r, Color c)
{
	const int n = 24;

	for (int i = 0; i < n; i++) {
		float a = i * 2 * (float)M_PI / n, b = (i + 1) * 2 * (float)M_PI / n;

		tri(cx, cy, cx + cosf(a) * r, cy + sinf(a) * r, cx + cosf(b) * r, cy + sinf(b) * r, c);
	}
}

static void arc(float cx, float cy, float r, float t, float a0, float a1, Color c)
{
	const int n = 20;

	for (int i = 0; i < n; i++) {
		float a = a0 + (a1 - a0) * i / n, b = a0 + (a1 - a0) * (i + 1) / n;

		line(cx + cosf(a) * r, cy + sinf(a) * r, cx + cosf(b) * r, cy + sinf(b) * r, t, c);
	}
}

void ring(float cx, float cy, float r, float t, Color c)
{
	arc(cx, cy, r, t, 0, 2 * (float)M_PI + 0.2f, c);
}

static void star(float cx, float cy, float r, bool filled, Color c)
{
	float px[10], py[10];

	for (int i = 0; i < 10; i++) {
		float a = -(float)M_PI / 2 + i * (float)M_PI / 5;
		float rr = i % 2 ? r * 0.42f : r;

		px[i] = cx + cosf(a) * rr;
		py[i] = cy + sinf(a) * rr;
	}
	for (int i = 0; i < 10; i++) {
		int j = (i + 1) % 10;

		if (filled)
			tri(cx, cy, px[i], py[i], px[j], py[j], c);
		else
			line(px[i], py[i], px[j], py[j], 1.0f, c);
	}
}

void icon(int kind, float cx, float cy, float s, Color c)
{
	float h = s / 2, t = s < 14 ? 1.4f : s / 9;

	switch (kind) {
	case IC_PLAY:
		tri(cx - h * 0.62f, cy - h * 0.85f, cx - h * 0.62f, cy + h * 0.85f, cx + h * 0.85f, cy, c);
		break;
	case IC_PAUSE:
		fill((Rect){ cx - h * 0.7f, cy - h * 0.8f, h * 0.5f, h * 1.6f }, c);
		fill((Rect){ cx + h * 0.2f, cy - h * 0.8f, h * 0.5f, h * 1.6f }, c);
		break;
	case IC_PREV:
		fill((Rect){ cx - h * 0.85f, cy - h * 0.7f, h * 0.28f, h * 1.4f }, c);
		tri(cx + h * 0.85f, cy - h * 0.7f, cx + h * 0.85f, cy + h * 0.7f, cx - h * 0.45f, cy, c);
		break;
	case IC_NEXT:
		fill((Rect){ cx + h * 0.57f, cy - h * 0.7f, h * 0.28f, h * 1.4f }, c);
		tri(cx - h * 0.85f, cy - h * 0.7f, cx - h * 0.85f, cy + h * 0.7f, cx + h * 0.45f, cy, c);
		break;
	case IC_VOLUME:
	case IC_SPEAKER:
		fill((Rect){ cx - h * 0.9f, cy - h * 0.3f, h * 0.4f, h * 0.6f }, c);
		tri(cx - h * 0.5f, cy - h * 0.3f, cx - h * 0.5f, cy + h * 0.3f, cx, cy - h * 0.8f, c);
		tri(cx, cy - h * 0.8f, cx - h * 0.5f, cy + h * 0.3f, cx, cy + h * 0.8f, c);
		arc(cx, cy, h * 0.45f, t * 0.8f, -0.8f, 0.8f, c);
		if (kind == IC_VOLUME)
			arc(cx, cy, h * 0.85f, t * 0.8f, -0.8f, 0.8f, c);
		break;
	case IC_SEARCH:
		ring(cx - h * 0.15f, cy - h * 0.15f, h * 0.55f, t, c);
		line(cx + h * 0.25f, cy + h * 0.25f, cx + h * 0.85f, cy + h * 0.85f, t * 1.3f, c);
		break;
	case IC_SHUFFLE:
		line(cx - h * 0.9f, cy - h * 0.5f, cx - h * 0.4f, cy - h * 0.5f, t, c);
		line(cx - h * 0.4f, cy - h * 0.5f, cx + h * 0.3f, cy + h * 0.5f, t, c);
		line(cx + h * 0.3f, cy + h * 0.5f, cx + h * 0.6f, cy + h * 0.5f, t, c);
		line(cx - h * 0.9f, cy + h * 0.5f, cx - h * 0.4f, cy + h * 0.5f, t, c);
		line(cx - h * 0.4f, cy + h * 0.5f, cx + h * 0.3f, cy - h * 0.5f, t, c);
		line(cx + h * 0.3f, cy - h * 0.5f, cx + h * 0.6f, cy - h * 0.5f, t, c);
		tri(cx + h * 0.55f, cy - h * 0.85f, cx + h * 0.55f, cy - h * 0.15f, cx + h, cy - h * 0.5f, c);
		tri(cx + h * 0.55f, cy + h * 0.85f, cx + h * 0.55f, cy + h * 0.15f, cx + h, cy + h * 0.5f, c);
		break;
	case IC_REPEAT:
	case IC_REPEAT_ONE:
		line(cx - h * 0.8f, cy - h * 0.5f, cx + h * 0.45f, cy - h * 0.5f, t, c);
		line(cx - h * 0.8f, cy - h * 0.5f - t / 2, cx - h * 0.8f, cy + h * 0.1f, t, c);
		line(cx + h * 0.8f, cy + h * 0.5f, cx - h * 0.45f, cy + h * 0.5f, t, c);
		line(cx + h * 0.8f, cy + h * 0.5f + t / 2, cx + h * 0.8f, cy - h * 0.1f, t, c);
		tri(cx + h * 0.4f, cy - h * 0.9f, cx + h * 0.4f, cy - h * 0.1f, cx + h * 0.9f, cy - h * 0.5f, c);
		tri(cx - h * 0.4f, cy + h * 0.9f, cx - h * 0.4f, cy + h * 0.1f, cx - h * 0.9f, cy + h * 0.5f, c);
		if (kind == IC_REPEAT_ONE)
			fill((Rect){ cx - t / 2, cy - h * 0.28f, t, h * 0.56f }, c);
		break;
	case IC_PLUS:
		fill((Rect){ cx - h * 0.75f, cy - t / 2, h * 1.5f, t }, c);
		fill((Rect){ cx - t / 2, cy - h * 0.75f, t, h * 1.5f }, c);
		break;
	case IC_CROSS:
		line(cx - h * 0.6f, cy - h * 0.6f, cx + h * 0.6f, cy + h * 0.6f, t, c);
		line(cx - h * 0.6f, cy + h * 0.6f, cx + h * 0.6f, cy - h * 0.6f, t, c);
		break;
	case IC_CHECK:
		line(cx - h * 0.7f, cy, cx - h * 0.2f, cy + h * 0.55f, t * 1.2f, c);
		line(cx - h * 0.2f, cy + h * 0.55f, cx + h * 0.75f, cy - h * 0.6f, t * 1.2f, c);
		break;
	case IC_NOTE:
		disc(cx - h * 0.35f, cy + h * 0.5f, h * 0.36f, c);
		line(cx - h * 0.02f, cy + h * 0.5f, cx - h * 0.02f, cy - h * 0.8f, t, c);
		line(cx - h * 0.02f, cy - h * 0.8f, cx + h * 0.6f, cy - h * 0.45f, t * 1.4f, c);
		break;
	case IC_GEAR:
		ring(cx, cy, h * 0.45f, t * 1.3f, c);
		for (int i = 0; i < 8; i++) {
			float a = i * (float)M_PI / 4;

			line(cx + cosf(a) * h * 0.55f, cy + sinf(a) * h * 0.55f,
			     cx + cosf(a) * h * 0.9f, cy + sinf(a) * h * 0.9f, t * 1.5f, c);
		}
		break;
	case IC_STAR:
		star(cx, cy, h, true, c);
		break;
	case IC_STAR_EMPTY:
		star(cx, cy, h, false, c);
		break;
	case IC_LIST:
		for (int i = -1; i <= 1; i++)
			fill((Rect){ cx - h * 0.8f, cy + i * h * 0.55f - t / 2, h * 1.6f, t }, c);
		break;
	case IC_GRID:
		for (int i = 0; i < 4; i++)
			fill((Rect){ cx - h * 0.8f + (i & 1) * h * 0.9f, cy - h * 0.8f + (i >> 1) * h * 0.9f,
					h * 0.7f, h * 0.7f }, c);
		break;
	case IC_PERSON:
		disc(cx, cy - h * 0.4f, h * 0.38f, c);
		tri(cx - h * 0.75f, cy + h * 0.85f, cx + h * 0.75f, cy + h * 0.85f, cx, cy - h * 0.05f, c);
		break;
	case IC_TAG:
		line(cx, cy - h * 0.8f, cx + h * 0.8f, cy, t, c);
		line(cx + h * 0.8f, cy, cx, cy + h * 0.8f, t, c);
		line(cx, cy + h * 0.8f, cx - h * 0.8f, cy, t, c);
		line(cx - h * 0.8f, cy, cx, cy - h * 0.8f, t, c);
		break;
	case IC_QUEUE:
		fill((Rect){ cx - h * 0.8f, cy - h * 0.6f - t / 2, h * 1.6f, t }, c);
		fill((Rect){ cx - h * 0.8f, cy - t / 2, h * 0.8f, t }, c);
		fill((Rect){ cx - h * 0.8f, cy + h * 0.6f - t / 2, h * 0.8f, t }, c);
		tri(cx + h * 0.25f, cy - h * 0.15f, cx + h * 0.25f, cy + h * 0.85f, cx + h * 0.9f, cy + h * 0.35f, c);
		break;
	case IC_BACK:
		line(cx + h * 0.3f, cy - h * 0.7f, cx - h * 0.4f, cy, t * 1.2f, c);
		line(cx - h * 0.4f, cy, cx + h * 0.3f, cy + h * 0.7f, t * 1.2f, c);
		break;
	case IC_UP:
		tri(cx - h * 0.6f, cy + h * 0.35f, cx + h * 0.6f, cy + h * 0.35f, cx, cy - h * 0.45f, c);
		break;
	case IC_DOWN:
		tri(cx - h * 0.6f, cy - h * 0.35f, cx + h * 0.6f, cy - h * 0.35f, cx, cy + h * 0.45f, c);
		break;
	case IC_EQ:
		for (int i = -1; i <= 1; i++) {
			float x = cx + i * h * 0.6f;
			float ky = cy + (i == 0 ? -h * 0.3f : i < 0 ? h * 0.25f : h * 0.05f);

			fill((Rect){ x - t / 2, cy - h * 0.85f, t, h * 1.7f }, c);
			fill((Rect){ x - h * 0.22f, ky - h * 0.16f, h * 0.44f, h * 0.32f }, c);
		}
		break;
	case IC_DOT:
		disc(cx, cy, h * 0.5f, c);
		break;
	case IC_COVER:
		/* a cover with its songs beside it */
		fill((Rect){ cx - h, cy - h * 0.6f, h * 1.2f, h * 1.2f }, c);
		for (int i = -1; i <= 1; i++)
			fill((Rect){ cx + h * 0.42f, cy + i * h * 0.5f - t / 2, h * 0.58f, t }, c);
		break;
	case IC_LIBRARY:
		/* a window with a list down its side */
		outline((Rect){ cx - h * 0.95f, cy - h * 0.8f, h * 1.9f, h * 1.6f }, t, c);
		fill((Rect){ cx - h * 0.35f, cy - h * 0.8f, t, h * 1.6f }, c);
		fill((Rect){ cx - h * 0.05f, cy - h * 0.35f, h * 0.7f, t }, c);
		fill((Rect){ cx - h * 0.05f, cy + h * 0.15f, h * 0.7f, t }, c);
		break;
	}
}

void image_fit(SDL_Texture *tex, Rect r)
{
	float tw, th, k;
	SDL_FRect d;

	if (!tex || !SDL_GetTextureSize(tex, &tw, &th) || tw <= 0 || th <= 0)
		return;
	k = fminf(r.w / tw, r.h / th);
	d.w = tw * k;
	d.h = th * k;
	d.x = r.x + (r.w - d.w) / 2;
	d.y = r.y + (r.h - d.h) / 2;
	d = px_rect(d);
	SDL_RenderTexture(ui.ren, tex, NULL, &d);
}

void push_clip(Rect r)
{
	SDL_FRect p = px_rect(r);
	SDL_Rect c = { (int)p.x, (int)p.y, (int)p.w, (int)p.h };

	if (nclips > 0) {
		SDL_Rect out;

		if (!SDL_GetRectIntersection(&clips[nclips - 1], &c, &out))
			out = (SDL_Rect){ c.x, c.y, 0, 0 };
		c = out;
	}
	if (nclips < 16)
		clips[nclips++] = c;
	SDL_SetRenderClipRect(ui.ren, &c);
}

void pop_clip(void)
{
	if (nclips > 0)
		nclips--;
	SDL_SetRenderClipRect(ui.ren, nclips ? &clips[nclips - 1] : NULL);
}

void shade(void)
{
	fill((Rect){ 0, 0, ui.w, ui.h }, (Color){ 10, 9, 8, 190 });
}

/* ---------- input ---------- */

bool in_rect(Rect r, float x, float y)
{
	return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static bool in_clip(void)
{
	SDL_Rect *c;
	float x = ui.mx * ui.scale, y = ui.my * ui.scale;

	if (!nclips)
		return true;
	c = &clips[nclips - 1];
	return x >= c->x && x < c->x + c->w && y >= c->y && y < c->y + c->h;
}

bool hover(Rect r)
{
	return ui.layer == ui.top_layer && !ui.active && in_rect(r, ui.mx, ui.my) && in_clip();
}

bool clicked(Rect r)
{
	return ui.pressed[0] && hover(r);
}

bool rclicked(Rect r)
{
	return ui.pressed[2] && hover(r);
}

bool typing(void)
{
	return ui.focus != 0;
}

static bool take_key(SDL_Keycode k)
{
	for (int i = 0; i < ui.nkeys; i++) {
		if (ui.keys[i] == k) {
			ui.keys[i] = ui.keys[--ui.nkeys];
			return true;
		}
	}
	return false;
}

bool key(SDL_Keycode k)
{
	if (ui.layer != ui.top_layer || ui.ctrl || ui.alt)
		return false;
	if (typing() && k >= 32 && k < 127)
		return false;
	return take_key(k);
}

bool key_mod(SDL_Keycode k, bool ctrl, bool shift)
{
	if (ui.layer != ui.top_layer || ui.ctrl != ctrl || ui.shift != shift || ui.alt)
		return false;
	return take_key(k);
}

void ui_set_layer(int layer)
{
	ui.layer = layer;
}

void ui_wake(int64_t at)
{
	if (!ui.wake_at || at < ui.wake_at)
		ui.wake_at = at;
}

void ui_event(const SDL_Event *e)
{
	switch (e->type) {
	case SDL_EVENT_MOUSE_MOTION:
		ui.mx = e->motion.x * ui.density / ui.scale;
		ui.my = e->motion.y * ui.density / ui.scale;
		ui.last_move = now_ms();
		break;
	case SDL_EVENT_MOUSE_BUTTON_DOWN:
	case SDL_EVENT_MOUSE_BUTTON_UP: {
		int b = e->button.button == SDL_BUTTON_LEFT ? 0 : e->button.button == SDL_BUTTON_MIDDLE ? 1 :
			e->button.button == SDL_BUTTON_RIGHT ? 2 : 3;

		ui.mx = e->button.x * ui.density / ui.scale;
		ui.my = e->button.y * ui.density / ui.scale;
		if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
			ui.down[b] = true;
			ui.pressed[b] = true;
			if (b == 0)
				ui.clicks = e->button.clicks;
		} else {
			ui.down[b] = false;
			ui.released[b] = true;
		}
		ui.last_move = now_ms();
		break;
	}
	case SDL_EVENT_MOUSE_WHEEL:
		ui.wheel += e->wheel.y;
		break;
	case SDL_EVENT_KEY_DOWN:
		if (ui.nkeys < 32)
			ui.keys[ui.nkeys++] = e->key.key;
		ui.last_move = now_ms();
		break;
	case SDL_EVENT_TEXT_INPUT:
		if (strlen(ui.text) + strlen(e->text.text) < sizeof(ui.text))
			strcat(ui.text, e->text.text);
		break;
	case SDL_EVENT_WINDOW_MOUSE_LEAVE:
		ui.mx = ui.my = -1000;
		break;
	}
}

void ui_begin_frame(void)
{
	SDL_Keymod m = SDL_GetModState();
	int pw, ph;

	ui.shift = (m & SDL_KMOD_SHIFT) != 0;
	ui.ctrl = (m & SDL_KMOD_CTRL) != 0;
	ui.alt = (m & SDL_KMOD_ALT) != 0;
	SDL_GetCurrentRenderOutputSize(ui.ren, &pw, &ph);
	ui.w = pw / ui.scale;
	ui.h = ph / ui.scale;
	ui.now = now_ms();
	ui.layer = 0;
	ui.cursor = SDL_SYSTEM_CURSOR_DEFAULT;
	ui.focus_seen = false;
	ui.animating = false;
	ui.wake_at = 0;
	ui.frame++;
	tip[0] = 0;
	nclips = 0;
	SDL_SetRenderClipRect(ui.ren, NULL);
	SDL_SetRenderDrawBlendMode(ui.ren, SDL_BLENDMODE_BLEND);
}

void ui_end_frame(void)
{
	static int cur = -1;
	static bool text_on;

	if (tip[0]) {
		if (ui.now - ui.last_move > 600) {
			float w = text_w(F_BODY, 12, tip) + 16;
			float x = ui.mx + 14, y = ui.my + 18;

			if (x + w > ui.w - 4)
				x = ui.w - 4 - w;
			if (y + 24 > ui.h - 4)
				y = ui.my - 28;
			fill((Rect){ x, y, w, 24 }, C_SURFACE);
			outline((Rect){ x, y, w, 24 }, 1, C_BRONZE);
			text_in(F_BODY, 12, (Rect){ x + 8, y, w, 24 }, 0, C_FG, tip);
		} else {
			ui_wake(ui.last_move + 620);
		}
	}
	if (ui.cursor != cur) {
		if (!cursors[ui.cursor])
			cursors[ui.cursor] = SDL_CreateSystemCursor(ui.cursor);
		if (cursors[ui.cursor])
			SDL_SetCursor(cursors[ui.cursor]);
		cur = ui.cursor;
	}
	/* a text field that was not drawn this frame lost the keyboard */
	if (ui.focus && !ui.focus_seen)
		ui.focus = 0;
	if (ui.next_focus) {
		ui.focus = ui.next_focus;
		ui.next_focus = 0;
		ui.redraw = 2;
	}
	if ((ui.focus != 0) != text_on) {
		text_on = ui.focus != 0;
		if (text_on)
			SDL_StartTextInput(ui.win);
		else
			SDL_StopTextInput(ui.win);
	}
	if (!ui.down[0] && !ui.down[2])
		ui.active = 0;
	memset(ui.pressed, 0, sizeof(ui.pressed));
	memset(ui.released, 0, sizeof(ui.released));
	ui.wheel = 0;
	ui.nkeys = 0;
	ui.text[0] = 0;
	ui.clicks = 0;
}

/* ---------- widgets ---------- */

void tooltip(const char *s)
{
	snprintf(tip, sizeof(tip), "%s", s);
}

bool button(Rect r, const char *label, bool primary)
{
	bool hot = hover(r);

	fill(r, hot ? C_BAND : C_SURFACE);
	outline(r, 1, primary ? C_BRASS : C_BRONZE);
	if (hot || primary)
		fill((Rect){ r.x + 1, r.y + 1, 3, r.h - 2 }, C_BRASS);
	/* the bar takes its part of the width: centre in what is left */
	text_in(F_BODY, 13, (Rect){ r.x + (primary ? 8 : 5), r.y, r.w - (primary ? 13 : 10), r.h }, 1,
			hot ? C_BRIGHT : primary ? C_BRASS : C_FG, label);
	return hot && ui.pressed[0];
}

bool icon_button(Rect r, int ic, bool on, const char *tip_text)
{
	bool hot = hover(r);
	float s = fminf(r.w, r.h) * 0.5f;

	if (hot)
		fill(r, C_SURFACE);
	icon(ic, r.x + r.w / 2, r.y + r.h / 2, s, on ? C_BRASS : hot ? C_BRIGHT : C_MUTED);
	if (hot && tip_text)
		tooltip(tip_text);
	return hot && ui.pressed[0];
}

bool checkbox(Rect r, const char *label, int *v)
{
	Rect box = { r.x, r.y + (r.h - 16) / 2, 16, 16 };
	bool hot = hover(r);

	fill(box, C_SURFACE);
	outline(box, 1, hot ? C_BRASS : C_BRONZE);
	if (*v)
		icon(IC_CHECK, box.x + 8, box.y + 8, 12, C_BRASS);
	text_in(F_BODY, 13, (Rect){ r.x + 24, r.y, r.w - 24, r.h }, 0, hot ? C_BRIGHT : C_FG, label);
	if (hot && ui.pressed[0]) {
		*v = !*v;
		return true;
	}
	return false;
}

bool slider(uint64_t id, Rect r, double *v, double lo, double hi)
{
	double f = (*v - lo) / (hi - lo);
	float cy = r.y + r.h / 2, x;
	bool changed = false;

	if (hover(r) && ui.pressed[0])
		ui.active = id;
	if (ui.active == id && ui.layer == ui.top_layer) {
		double nf = (ui.mx - r.x - 5) / (r.w - 10);

		nf = nf < 0 ? 0 : nf > 1 ? 1 : nf;
		if (nf != f) {
			f = nf;
			*v = lo + f * (hi - lo);
			changed = true;
		}
	}
	f = f < 0 ? 0 : f > 1 ? 1 : f;
	x = r.x + 5 + (float)f * (r.w - 10);
	fill((Rect){ r.x, cy - 2, r.w, 4 }, C_SURFACE);
	outline((Rect){ r.x, cy - 2, r.w, 4 }, 1, C_BAND);
	fill((Rect){ r.x, cy - 2, x - r.x, 4 }, C_BRONZE);
	fill((Rect){ x - 4, cy - 8, 8, 16 }, ui.active == id || hover(r) ? C_BRASS : C_FG);
	return changed;
}

bool vslider(uint64_t id, Rect r, double *v, double lo, double hi)
{
	double f = (*v - lo) / (hi - lo);
	float cx = r.x + r.w / 2, y, mid;
	bool changed = false;

	if (hover(r) && ui.pressed[0]) {
		ui.active = id;
		/* a double click puts it back in the middle */
		if (ui.clicks >= 2) {
			*v = (lo + hi) / 2;
			ui.active = 0;
			return true;
		}
	}
	if (ui.active == id && ui.layer == ui.top_layer) {
		double nf = 1.0 - (ui.my - r.y - 5) / (r.h - 10);

		nf = nf < 0 ? 0 : nf > 1 ? 1 : nf;
		if (nf != f) {
			f = nf;
			*v = lo + f * (hi - lo);
			changed = true;
		}
	}
	f = f < 0 ? 0 : f > 1 ? 1 : f;
	y = r.y + 5 + (float)(1.0 - f) * (r.h - 10);
	mid = r.y + r.h / 2;
	fill((Rect){ cx - 2, r.y, 4, r.h }, C_SURFACE);
	outline((Rect){ cx - 2, r.y, 4, r.h }, 1, C_BAND);
	if (y < mid)
		fill((Rect){ cx - 2, y, 4, mid - y }, C_BRONZE);
	else
		fill((Rect){ cx - 2, mid, 4, y - mid }, C_BRONZE);
	fill((Rect){ cx - 6, mid - 0.5f, 12, 1 }, C_BAND);
	fill((Rect){ cx - 8, y - 4, 16, 8 }, ui.active == id || hover(r) ? C_BRASS : C_FG);
	return changed;
}

bool dropdown(uint64_t id, Rect r, const char *const *opts, int n, int *v)
{
	bool hot = hover(r);
	int mid;
	intptr_t arg;

	fill(r, hot ? C_BAND : C_SURFACE);
	outline(r, 1, C_BRONZE);
	text_in(F_BODY, 13, (Rect){ r.x + 8, r.y, r.w - 30, r.h }, 0, hot ? C_BRIGHT : C_FG,
			*v >= 0 && *v < n ? opts[*v] : "");
	icon(IC_DOWN, r.x + r.w - 14, r.y + r.h / 2, 9, C_MUTED);
	if (hot && ui.pressed[0]) {
		menu_open(id, r.x, r.y + r.h);
		for (int i = 0; i < n; i++)
			menu_add_check(opts[i], 1, i, i == *v);
	}
	if (menu_result(id, &mid, &arg)) {
		*v = (int)arg;
		return true;
	}
	return false;
}

void textfield_set(TextField *t, const char *s)
{
	snprintf(t->buf, sizeof(t->buf), "%s", s);
	t->cursor = (int)strlen(t->buf);
	t->all = false;
}

static int prev_char(const char *s, int i)
{
	if (i <= 0)
		return 0;
	i--;
	while (i > 0 && ((unsigned char)s[i] & 0xC0) == 0x80)
		i--;
	return i;
}

static int next_char(const char *s, int i)
{
	if (!s[i])
		return i;
	i++;
	while (((unsigned char)s[i] & 0xC0) == 0x80)
		i++;
	return i;
}

static void tf_insert(TextField *t, const char *s)
{
	size_t len = strlen(t->buf), n = strlen(s);

	if (t->all) {
		t->buf[0] = 0;
		t->cursor = 0;
		t->all = false;
		len = 0;
	}
	if (len + n >= sizeof(t->buf))
		return;
	memmove(t->buf + t->cursor + n, t->buf + t->cursor, len - t->cursor + 1);
	memcpy(t->buf + t->cursor, s, n);
	t->cursor += (int)n;
}

bool textfield(uint64_t id, Rect r, TextField *t, const char *placeholder)
{
	bool focused = ui.focus == id, enter = false;
	bool hot = hover(r);
	float tx = r.x + 8;

	if (hot)
		ui.cursor = SDL_SYSTEM_CURSOR_TEXT;
	if (ui.pressed[0] && ui.layer == ui.top_layer) {
		if (hot) {
			/* put the cursor where the click was */
			int best = 0;
			float bestd = 1e9f;
			char save;

			for (int i = 0;; i = next_char(t->buf, i)) {
				float w, d;

				save = t->buf[i];
				t->buf[i] = 0;
				w = text_w(F_BODY, 13, t->buf);
				t->buf[i] = save;
				d = fabsf(tx + w - ui.mx);
				if (d < bestd) {
					bestd = d;
					best = i;
				}
				if (!t->buf[i])
					break;
			}
			t->cursor = best;
			t->all = ui.clicks >= 2;
			if (!focused)
				ui.next_focus = id;
			focused = true;
		} else if (focused && !menu_is_open()) {
			ui.focus = 0;
			focused = false;
		}
	}
	if (focused) {
		ui.focus_seen = true;
		if (t->cursor > (int)strlen(t->buf))
			t->cursor = (int)strlen(t->buf);
		if (ui.text[0] && !ui.ctrl) {
			tf_insert(t, ui.text);
			ui.text[0] = 0;
		}
		if (ui.ctrl) {
			if (take_key(SDLK_A)) {
				t->all = true;
			} else if (take_key(SDLK_V)) {
				char *clip = SDL_GetClipboardText();

				if (clip) {
					for (char *p = clip; *p; p++) {
						if (*p == '\n' || *p == '\r' || *p == '\t')
							*p = ' ';
					}
					tf_insert(t, clip);
					SDL_free(clip);
				}
			} else if (take_key(SDLK_C) || take_key(SDLK_X)) {
				SDL_SetClipboardText(t->buf);
			} else if (take_key(SDLK_U)) {
				t->buf[0] = 0;
				t->cursor = 0;
			}
		} else {
			if (take_key(SDLK_BACKSPACE)) {
				if (t->all) {
					t->buf[0] = 0;
					t->cursor = 0;
					t->all = false;
				} else if (t->cursor > 0) {
					int p = prev_char(t->buf, t->cursor);

					memmove(t->buf + p, t->buf + t->cursor, strlen(t->buf + t->cursor) + 1);
					t->cursor = p;
				}
			}
			if (take_key(SDLK_DELETE)) {
				if (t->all) {
					t->buf[0] = 0;
					t->cursor = 0;
					t->all = false;
				} else if (t->buf[t->cursor]) {
					int n = next_char(t->buf, t->cursor);

					memmove(t->buf + t->cursor, t->buf + n, strlen(t->buf + n) + 1);
				}
			}
			if (take_key(SDLK_LEFT)) {
				t->cursor = t->all ? 0 : prev_char(t->buf, t->cursor);
				t->all = false;
			}
			if (take_key(SDLK_RIGHT)) {
				t->cursor = t->all ? (int)strlen(t->buf) : next_char(t->buf, t->cursor);
				t->all = false;
			}
			if (take_key(SDLK_HOME)) {
				t->cursor = 0;
				t->all = false;
			}
			if (take_key(SDLK_END)) {
				t->cursor = (int)strlen(t->buf);
				t->all = false;
			}
			if (take_key(SDLK_RETURN) || take_key(SDLK_KP_ENTER))
				enter = true;
		}
	}

	fill(r, C_SURFACE);
	outline(r, 1, focused ? C_BRASS : C_BRONZE);
	push_clip((Rect){ r.x + 2, r.y, r.w - 4, r.h });
	if (!t->buf[0] && placeholder && !focused) {
		text_in(F_BODY, 13, (Rect){ tx, r.y, r.w - 12, r.h }, 0, C_COMMENT, placeholder);
	} else {
		float full = text_w(F_BODY, 13, t->buf), cw, off = 0;
		char save = t->buf[t->cursor];

		t->buf[t->cursor] = 0;
		cw = text_w(F_BODY, 13, t->buf);
		t->buf[t->cursor] = save;
		/* keep the cursor in sight in a long line */
		if (cw > r.w - 20)
			off = cw - (r.w - 20);
		if (focused && t->all && t->buf[0])
			fill((Rect){ tx - off - 2, r.y + 4, full + 4, r.h - 8 }, C_BAND);
		text_in(F_BODY, 13, (Rect){ tx - off, r.y, full + 8, r.h }, 0, C_FG, t->buf);
		if (focused && !t->all) {
			if ((ui.now / 530) % 2 == 0)
				fill((Rect){ tx - off + cw, r.y + 5, 1.5f, r.h - 10 }, C_BRASS);
			ui_wake((ui.now / 530 + 1) * 530);
		}
	}
	pop_clip();
	return enter;
}

void scrollbar(uint64_t id, Rect r, float *scroll, float content_h)
{
	float max = content_h - r.h, th, ty;
	static float grab;

	if (max <= 0) {
		*scroll = 0;
		return;
	}
	if (*scroll > max)
		*scroll = max;
	if (*scroll < 0)
		*scroll = 0;
	th = r.h * r.h / content_h;
	if (th < 28)
		th = 28;
	ty = r.y + (r.h - th) * (*scroll / max);
	if (hover(r) && ui.pressed[0]) {
		ui.active = id;
		if (ui.my >= ty && ui.my < ty + th)
			grab = ui.my - ty;
		else
			grab = th / 2;
	}
	if (ui.active == id) {
		float f = (ui.my - grab - r.y) / (r.h - th);

		f = f < 0 ? 0 : f > 1 ? 1 : f;
		*scroll = f * max;
		ty = r.y + (r.h - th) * f;
	}
	fill(r, C_BG_DARK);
	fill((Rect){ r.x + 2, ty, r.w - 4, th }, ui.active == id ? C_BRASS : hover(r) ? C_BRONZE : C_BAND);
}

/* ---------- popup menu ---------- */

typedef struct {
	char label[160];
	int id;
	intptr_t arg;
	bool sep, checked, checkable;
} MenuItem;

static struct {
	bool open;
	uint64_t owner;
	float x, y;
	MenuItem items[96];
	int n;
	unsigned opened_frame;
	float scroll;
	/* the last choice */
	bool have;
	uint64_t res_owner;
	int res_id;
	intptr_t res_arg;
} menu;

void menu_open(uint64_t owner, float x, float y)
{
	menu.open = true;
	menu.owner = owner;
	menu.x = x;
	menu.y = y;
	menu.n = 0;
	menu.scroll = 0;
	menu.opened_frame = ui.frame;
	menu.have = false;
	ui.redraw = 2;
}

static MenuItem *menu_new(const char *label, int id, intptr_t arg)
{
	MenuItem *m;

	if (menu.n == 96)
		return &menu.items[95];
	m = &menu.items[menu.n++];
	memset(m, 0, sizeof(*m));
	snprintf(m->label, sizeof(m->label), "%s", label);
	m->id = id;
	m->arg = arg;
	return m;
}

void menu_add(const char *label, int id, intptr_t arg)
{
	menu_new(label, id, arg);
}

void menu_add_check(const char *label, int id, intptr_t arg, bool checked)
{
	MenuItem *m = menu_new(label, id, arg);

	m->checkable = true;
	m->checked = checked;
}

void menu_sep(void)
{
	if (menu.n && !menu.items[menu.n - 1].sep)
		menu_new("", 0, 0)->sep = true;
}

bool menu_is_open(void)
{
	return menu.open;
}

bool menu_result(uint64_t owner, int *id, intptr_t *arg)
{
	if (!menu.have || menu.res_owner != owner)
		return false;
	menu.have = false;
	*id = menu.res_id;
	*arg = menu.res_arg;
	return true;
}

void menu_draw(void)
{
	float w = 120, h = 8, x, y, iy, view_h;
	bool any_check = false, fresh = menu.opened_frame == ui.frame;
	Rect r;

	if (!menu.open)
		return;
	while (menu.n && menu.items[menu.n - 1].sep)
		menu.n--;
	ui.layer = 2;
	for (int i = 0; i < menu.n; i++) {
		float tw = text_w(F_BODY, 13, menu.items[i].label) + 44;

		if (tw > w)
			w = tw;
		h += menu.items[i].sep ? 9 : 24;
		any_check |= menu.items[i].checkable;
	}
	if (w > 420)
		w = 420;
	view_h = h > ui.h - 16 ? ui.h - 16 : h;
	x = menu.x + w > ui.w - 4 ? ui.w - 4 - w : menu.x;
	y = menu.y + view_h > ui.h - 4 ? ui.h - 4 - view_h : menu.y;
	if (x < 4)
		x = 4;
	if (y < 4)
		y = 4;
	r = (Rect){ x, y, w, view_h };
	if (in_rect(r, ui.mx, ui.my) && ui.layer == ui.top_layer) {
		menu.scroll -= ui.wheel * 48;
		ui.wheel = 0;
	}
	if (menu.scroll > h - view_h)
		menu.scroll = h - view_h;
	if (menu.scroll < 0)
		menu.scroll = 0;
	fill((Rect){ x + 3, y + 3, w, view_h }, (Color){ 0, 0, 0, 90 });
	fill(r, C_SURFACE);
	outline(r, 1, C_BRONZE);
	push_clip((Rect){ x + 1, y + 1, w - 2, view_h - 2 });
	iy = y + 4 - menu.scroll;
	for (int i = 0; i < menu.n; i++) {
		MenuItem *m = &menu.items[i];
		Rect ir = { x + 1, iy, w - 2, 24 };
		bool hot;

		if (m->sep) {
			fill((Rect){ x + 8, iy + 4, w - 16, 1 }, C_BAND);
			iy += 9;
			continue;
		}
		hot = !fresh && hover(ir);
		if (hot) {
			fill(ir, C_BAND);
			fill((Rect){ ir.x, ir.y, 3, ir.h }, C_BRASS);
		}
		if (m->checked)
			icon(IC_CHECK, x + 14, iy + 12, 10, C_BRASS);
		text_in(F_BODY, 13, (Rect){ x + (any_check ? 28 : 12), iy, w - (any_check ? 40 : 24), 24 }, 0,
				m->id ? (hot ? C_BRIGHT : C_FG) : C_COMMENT, m->label);
		if (hot && ui.pressed[0] && m->id) {
			menu.open = false;
			menu.have = true;
			menu.res_owner = menu.owner;
			menu.res_id = m->id;
			menu.res_arg = m->arg;
			ui.redraw = 3;
		}
		iy += 24;
	}
	pop_clip();
	if (!fresh && ui.layer == ui.top_layer) {
		if ((ui.pressed[0] || ui.pressed[2]) && !in_rect(r, ui.mx, ui.my))
			menu.open = false;
		if (take_key(SDLK_ESCAPE))
			menu.open = false;
	}
	ui.layer = 0;
}
