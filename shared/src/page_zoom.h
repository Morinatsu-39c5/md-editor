#ifndef MD_PAGE_ZOOM_H
#define MD_PAGE_ZOOM_H

enum { PAGE_ZOOM_MIN = 25, PAGE_ZOOM_DEFAULT = 100, PAGE_ZOOM_MAX = 500 };

extern const int page_zoom_levels[];
extern const int page_zoom_level_count;

int page_zoom_clamp(long zoom);
int page_zoom_next(int zoom, int direction);
int page_zoom_increment(int zoom, int direction);
double page_zoom_slider_position(int zoom);
int page_zoom_from_slider(double position);

#endif
