#ifndef MINSTREL_UI_H
#define MINSTREL_UI_H

#include "minstrel.h"

#include <SDL3/SDL.h>

typedef SDL_FRect Rect;
typedef SDL_Color Color;

#define HEXC(v) ((Color){ (v) >> 16 & 255, (v) >> 8 & 255, (v) & 255, 255 })
/* the dungeonOS palette */
#define C_BG_DARK HEXC(0x141210)
#define C_BG      HEXC(0x1A1816)
#define C_ROW     HEXC(0x1E1B19)
#define C_SURFACE HEXC(0x24201C)
#define C_BAND    HEXC(0x463D34)
#define C_BRONZE  HEXC(0x7E705D)
#define C_FG      HEXC(0xC8B8A0)
#define C_BRIGHT  HEXC(0xE4D6BF)
#define C_MUTED   HEXC(0x9D8E7C)
#define C_COMMENT HEXC(0x6F675E)
#define C_MOSS    HEXC(0x6E7F5A)
#define C_SAGE    HEXC(0x879376)
#define C_BRASS   HEXC(0xA88A5B)
#define C_RUST    HEXC(0x8A5748)

enum { F_BODY, F_BOLD, F_BLACK, NR_FONTS };

enum {
	IC_PLAY, IC_PAUSE, IC_PREV, IC_NEXT, IC_VOLUME, IC_SEARCH, IC_SHUFFLE,
	IC_REPEAT, IC_REPEAT_ONE, IC_PLUS, IC_CROSS, IC_CHECK, IC_NOTE, IC_GEAR,
	IC_STAR, IC_STAR_EMPTY, IC_LIST, IC_GRID, IC_PERSON, IC_TAG, IC_QUEUE,
	IC_BACK, IC_UP, IC_DOWN, IC_SPEAKER, IC_EQ, IC_DOT, IC_COVER, IC_LIBRARY,
};

typedef struct {
	char buf[512];
	int cursor;
	bool all;		/* everything selected: typing replaces it */
} TextField;

typedef struct {
	SDL_Window *win;
	SDL_Renderer *ren;
	float scale;		/* logical units to pixels */
	float density;		/* window coordinates to pixels */
	float w, h;		/* logical size of the window */

	float mx, my;
	bool down[4], pressed[4], released[4];
	int clicks;
	float wheel;
	bool shift, ctrl, alt;
	SDL_Keycode keys[32];
	int nkeys;
	char text[128];

	int layer, top_layer;	/* 0 window, 1 dialog, 2 menu */
	uint64_t active;	/* the widget being dragged */
	uint64_t focus;		/* the text field with the keyboard */
	uint64_t next_focus;
	bool focus_seen;
	int cursor;		/* SDL_SystemCursor wanted this frame */
	int redraw;		/* frames still to draw */
	int64_t now;
	bool animating;
	int64_t wake_at;	/* draw again at this time; 0: no need */
	int64_t last_move;
	unsigned frame;
} UI;

extern UI ui;

/* ---------- font.c ---------- */
void font_init(SDL_Renderer *ren);
void font_shutdown(void);
void font_reset(void);		/* the scale changed */
bool font_maintain(void);	/* between frames; true: draw again */
float text_w(int font, float size, const char *s);
void text(int font, float size, float x, float y, Color c, const char *s);
/* draws inside the width, cutting with an ellipsis; align 0 left, 1 centre, 2 right */
void text_fit(int font, float size, float x, float y, float w, int align, Color c, const char *s);

/* in the middle of a box, cut with an ellipsis if need be: for anything that
 * has a frame, a row or a control around it */
void text_in(int font, float size, Rect r, int align, Color c, const char *s);
float text_wrap(int font, float size, float x, float y, float w, float line_h, Color c, const char *s);
int text_lines(int font, float size, float x, float y, float w, float line_h, int max, int align,
		Color c, const char *s, bool draw);

/* ---------- ui.c ---------- */
void ui_begin_frame(void);
void ui_end_frame(void);
void ui_event(const SDL_Event *e);
void ui_set_layer(int layer);
void ui_wake(int64_t at);	/* draw again at that time, if nothing happens before */

void fill(Rect r, Color c);
void outline(Rect r, float t, Color c);
void frame_fill(Rect r, Color bg);
void line(float x1, float y1, float x2, float y2, float t, Color c);
void tri(float x1, float y1, float x2, float y2, float x3, float y3, Color c);
void disc(float cx, float cy, float r, Color c);
void ring(float cx, float cy, float r, float t, Color c);
void icon(int kind, float cx, float cy, float size, Color c);
void image_fit(SDL_Texture *tex, Rect r);
void push_clip(Rect r);
void pop_clip(void);
void shade(void);		/* dim everything drawn so far */

bool in_rect(Rect r, float x, float y);
bool hover(Rect r);
bool clicked(Rect r);		/* left button went down inside */
bool rclicked(Rect r);
bool key(SDL_Keycode k);	/* pressed this frame; consumes it */
bool key_mod(SDL_Keycode k, bool ctrl, bool shift);
bool typing(void);		/* a text field has the keyboard */

bool button(Rect r, const char *label, bool primary);
bool icon_button(Rect r, int ic, bool on, const char *tip);
bool checkbox(Rect r, const char *label, int *v);
bool slider(uint64_t id, Rect r, double *v, double lo, double hi);
bool vslider(uint64_t id, Rect r, double *v, double lo, double hi);
bool dropdown(uint64_t id, Rect r, const char *const *opts, int n, int *v);
/* true when Enter was pressed in it */
bool textfield(uint64_t id, Rect r, TextField *t, const char *placeholder);
void textfield_set(TextField *t, const char *s);
void scrollbar(uint64_t id, Rect r, float *scroll, float content_h);
void tooltip(const char *s);

/* popup menu; one at a time */
void menu_open(uint64_t owner, float x, float y);
void menu_add(const char *label, int id, intptr_t arg);
void menu_add_check(const char *label, int id, intptr_t arg, bool checked);
void menu_sep(void);
bool menu_is_open(void);
void menu_draw(void);
/* the choice made in a menu opened by @owner, once */
bool menu_result(uint64_t owner, int *id, intptr_t *arg);

#endif
