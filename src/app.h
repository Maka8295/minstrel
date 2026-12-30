#ifndef MINSTREL_APP_H
#define MINSTREL_APP_H

#include "ui.h"
#include "audio.h"

enum { SRC_SONGS, SRC_ALBUMS, SRC_ARTISTS, SRC_GENRES, SRC_UPNEXT, SRC_PLAYLIST };
enum { DLG_NONE, DLG_PREFS, DLG_EQ, DLG_INFO, DLG_PROMPT, DLG_CONFIRM, DLG_PATH, DLG_KEYS };
enum { PROMPT_NEW_PL, PROMPT_RENAME_PL, PROMPT_SMART_PL, PROMPT_IMPORT, PROMPT_EXPORT, PROMPT_NEW_PL_WITH };

#define TOP_H 78.0f
#define SIDE_W 224.0f
#define STATUS_H 26.0f
#define ROW_H 24.0f

typedef struct {
	char *name;		/* as shown */
	char *key;		/* folded, what tracks are matched by */
	int count;
} PaneItem;

typedef struct {
	int source;
	Playlist *pl;
	Album *open_album;	/* albums view: the album whose tracks are shown */
	char *pane_sel;		/* artists / genres: the chosen entry's key, NULL: all */

	TextField search;
	char last_query[512];

	/* the tracks of the view in front, in the order shown */
	Track **rows;
	int *row_idx;		/* playlist: position in the playlist */
	bool *sel;
	int nrows, cursor, anchor;
	int n_manual;		/* up next: how many rows are the hand-made queue */
	bool rows_dirty;
	unsigned rows_gen;
	int64_t rows_built;
	Album **galbums;
	int ngalbums;
	PaneItem *pane;
	int npane;
	float scroll_table, scroll_grid, scroll_pane, scroll_group, scroll_side;
	bool show_cursor;	/* scroll so that the cursor row is in sight */
	int pl_sort_col, pl_sort_desc;

	/* what plays, and in which order */
	Track **ctx;
	int nctx;
	char *list_name;	/* the playlist, album, artist... it is; NULL: not known */
	unsigned list_gen;	/* another one with every list that is started */
	int *order;
	int order_pos;
	Track *now;
	Track *last;		/* what played most recently, also when nothing does now */
	bool ended;		/* the list was played to its end */
	Track **upnext;
	int nupnext;
	struct {
		bool valid, from_upnext;
		Track *t;
		int order_pos;
	} pending;
	int error_streak;
	int64_t last_error;

	char toast[400];
	int64_t toast_until;

	int dialog, prompt_kind, prefs_tab;
	TextField prompt;
	Playlist *dlg_pl;
	Track *info_track;
	Track **held;		/* tracks waiting for a new playlist's name */
	int nheld;

	struct {
		bool armed, active;
		float x0, y0;
	} drag;
	int drop_row;		/* playlist reorder target, -1: none */
	bool quit;
} App;

extern App app;
extern uint32_t art_event_type;

/* app.c */
void app_init(void);
void app_shutdown(void);
void app_frame(void);
void app_player_event(const SDL_Event *e);
void app_command(const char *cmd, char *reply, size_t n);
void toast(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void set_source(int source, Playlist *pl);
void play_list(Track **list, int n, int start, const char *name);
void play_from_list(int i);	/* go to another song of the list that is playing */
void play_next_user(void);
void play_prev_user(void);
void toggle_pause(void);
void queue_tracks(Track **t, int n, bool front);
void queue_remove(int idx);
void refresh_next(void);
void reshuffle(void);
void set_volume(double v);
void open_prompt(int kind, const char *initial, Playlist *pl);
void rate_track(Track *t, int rating);

void set_simple(bool on);
void load_track(Track *t, int ms);	/* paused, ready to go on */
/* controls that both faces of the window use */
void transport(float cx, float cy);
void shuffle_button(Rect r);
void repeat_button(Rect r);
void volume_row(Rect r);
void seek_row(Rect r, Track *t, bool edges);

/* simple.c */
void simple_draw(Rect win);
void simple_play(Track *t);
bool simple_is_list(void);	/* what plays is more than one album */
void simple_show_list(bool on);	/* all of it, or only the album */

/* session.c */
void session_touch(void);
void session_save(void);
void session_autosave(void);
void session_restore(void);

/* views.c */
void view_poll_menu(void);
void open_track_menu(Track **tracks, int n, float x, float y);
void view_draw(Rect area);
void rebuild_rows(void);
int selection(Track ***out);	/* the selected tracks, in view order; caller frees */
void view_menu_result(int id, intptr_t arg);
void view_reveal(Track *t);
void view_summary(char *buf, size_t n);
const char *track_artist_key(const Track *t);
const char *view_name(void);	/* what the list in front is called */

/* dialogs.c */
void dialog_draw(void);

/* art.c */
void art_init(SDL_Renderer *r);
void art_shutdown(void);
bool art_pump(void);
SDL_Texture *art_get(Track *t, bool large);
SDL_Texture *art_big(Track *t, int px, bool *none);
SDL_Texture *art_thumb(Track *t, float size);	/* sharp at exactly that size */

/* remote.c */
void remote_start(void);
void remote_stop(void);
int remote_send(const char *cmd, char *reply, size_t n);	/* client side; 0 when a player answered */
extern uint32_t remote_event_type;

#endif
