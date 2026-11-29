/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include "api.h"
#include "draw.h"
#include "lane.h"

enum { PAGE = 8, PANEL_VISIBLE_ROWS = 7, ART_SLOTS = 20, SETTINGS_COUNT = 9, LOG_VISIBLE_LINES = 20 };
enum page { LIBRARY, DETAIL, SETTINGS, PHONE, DOWNLOADS, LOGVIEW };

typedef struct {
    int y, h, is_open;
    int left_x1;
    int right_x0;
    int verbs_sig;
} panel_slot_span;

enum {
    PANEL_LEFT = 80,
    PANEL_RIGHT = 1840,
    PANEL_LIST_TOP = 196,
    PANEL_LIST_BOTTOM = 1000,
    PANEL_ROW = 92,
    PANEL_OPEN_ROW = 240,
    PANEL_EDGE = 24,
    PANEL_HEADER_BOTTOM = 112,
    PANEL_WHEEL_BOX_X = 552,
    PANEL_WHEEL_BOX_Y = 132,
    PANEL_WHEEL_BOX_W = 816,
    PANEL_WHEEL_BOX_H = 816,
};

typedef struct {
    char id[10];
    uint32_t *pixels;
    uint32_t *thumb64;
    uint32_t accent;
    int opaque;
    uint32_t gen;
} artwork;

typedef struct {
    const char *key, *en, *es, *help_en, *help_es;
    size_t offset;
    int min, max;
} setting;

extern const setting fields[SETTINGS_COUNT];
extern const int setting_start[4];

typedef struct {
    enum page page;
    enum section section;
    int spanish, online, selected, in_sidebar, visible_count;
    const int *indices, *counts;
    const library *catalog;
    const game *focused;
    const artwork *art;
    const settings *config;
    int config_ready, category, setting_row;
    enum action holding;
    int held, wheel, wheel_at; /* held: thousandths of the hold; wheel_at: -1 before pointing */
    const downloads *links;
    const destinations *dests;
    const activity_info *activity;
    const coexist_info *coexist;
    int db_corrupt, coexist_prompt;
    int links_ready, dest_ready, dest, link_writing, waiting;
    int loading_library, loading_links, loading_config, loading_destinations, loading_log;
    const char *query, *feedback, *entered_url, *local_url, *log_text;
    int log_ready, log_scroll, log_lines;
    uint32_t catalog_gen, art_gen, links_gen, config_gen, dests_gen, log_gen;
    char art_last_id[10];
} panel_view;

/* Full-screen reference render. */
void panel_draw(const panel_view *v, canvas c);

/* Layout geometry & surgical partial-redraw primitives (pixel-exact with panel_draw). */
int panel_list_first(int selected, int visible_count);
int panel_compute_library_slots(const panel_view *v, panel_slot_span out[PANEL_VISIBLE_ROWS]);
void panel_draw_closed_row_clipped(const panel_view *v, canvas c, int vis_index, int y, rect clip);
void panel_draw_open_row_content_clipped(const panel_view *v, canvas c, int y, rect clip);
rect panel_header_rect(void);
rect panel_footer_rect(void);
rect panel_section_bar_rect(void);
rect panel_list_rect(void);
rect panel_wheel_sector_rect(int idx);
int panel_open_row_y(const panel_view *v);
rect panel_open_row_rect(const panel_view *v);
rect panel_hold_bar_rect(const panel_view *v);
rect panel_detail_verbs_rect(void);
rect panel_settings_sidebar_rect(void);
rect panel_settings_sidebar_item_rect(int category);
rect panel_settings_body_rect(void);
rect panel_settings_row_rect(int row, int count);
rect panel_settings_help_rect(void);
rect panel_phone_addr_rect(void);
rect panel_downloads_dest_rect(void);
rect panel_downloads_status_rect(void);
rect panel_downloads_body_rect(void);
int panel_find_cover_rect(const panel_view *v, const char *id, rect *out);

void panel_draw_header_region(const panel_view *v, canvas c);
void panel_draw_footer_region(const panel_view *v, canvas c);
void panel_draw_section_bar_region(const panel_view *v, canvas c);
void panel_draw_library_list_region(const panel_view *v, canvas c, rect clip);
void panel_draw_library_body_region(const panel_view *v, canvas c, rect clip);
void panel_draw_open_row_region(const panel_view *v, canvas c);
void panel_draw_hold_bar_delta(const panel_view *v, canvas c, int prev_held, rect *out_damage);
void panel_draw_cover_region(const panel_view *v, canvas c, const char *id, rect r);
void panel_draw_wheel_open(const panel_view *v, canvas c, uint32_t *wheel_base);
void panel_draw_wheel_restore(canvas c, int idx, const uint32_t *wheel_base);
void panel_draw_wheel_selected(const panel_view *v, canvas c, int idx);
void panel_draw_detail_verbs_region(const panel_view *v, canvas c);
void panel_draw_settings_sidebar_region(const panel_view *v, canvas c);
void panel_draw_settings_sidebar_item_region(const panel_view *v, canvas c, int category);
void panel_draw_settings_body_region(const panel_view *v, canvas c);
void panel_draw_settings_row_region(const panel_view *v, canvas c, int row);
void panel_draw_settings_help_region(const panel_view *v, canvas c);
void panel_draw_phone_addr_region(const panel_view *v, canvas c);
void panel_draw_downloads_dest_region(const panel_view *v, canvas c);
void panel_draw_downloads_status_region(const panel_view *v, canvas c);
void panel_draw_downloads_body_region(const panel_view *v, canvas c);
