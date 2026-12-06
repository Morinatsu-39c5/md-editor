#include "page_zoom.h"

const int page_zoom_levels[] = {25, 33, 50, 67, 75, 80, 90, 100, 110, 125, 150, 175, 200, 250, 300, 400, 500};
const int page_zoom_level_count = (int)(sizeof page_zoom_levels / sizeof *page_zoom_levels);

int page_zoom_clamp(long zoom) {
    return zoom < PAGE_ZOOM_MIN ? PAGE_ZOOM_MIN : zoom > PAGE_ZOOM_MAX ? PAGE_ZOOM_MAX : (int)zoom;
}

int page_zoom_next(int zoom, int direction) {
    if (direction > 0) {
        for (int i = 0; i < page_zoom_level_count; i++)
            if (page_zoom_levels[i] > zoom) return page_zoom_levels[i];
        return PAGE_ZOOM_MAX;
    }
    if (direction < 0) {
        for (int i = page_zoom_level_count - 1; i >= 0; i--)
            if (page_zoom_levels[i] < zoom) return page_zoom_levels[i];
        return PAGE_ZOOM_MIN;
    }
    return PAGE_ZOOM_DEFAULT;
}

int page_zoom_increment(int zoom, int direction) {
    int next = direction < 0 ? (zoom - 1) / 10 * 10 : (zoom / 10 + 1) * 10;
    return page_zoom_clamp(next);
}

double page_zoom_slider_position(int zoom) {
    if (zoom <= PAGE_ZOOM_DEFAULT)
        return 0.5 * (zoom - PAGE_ZOOM_MIN) / (PAGE_ZOOM_DEFAULT - PAGE_ZOOM_MIN);
    return 0.5 + 0.5 * (zoom - PAGE_ZOOM_DEFAULT) / (PAGE_ZOOM_MAX - PAGE_ZOOM_DEFAULT);
}

int page_zoom_from_slider(double position) {
    if (position <= 0) return PAGE_ZOOM_MIN;
    if (position >= 1) return PAGE_ZOOM_MAX;
    double zoom = position <= 0.5 ? PAGE_ZOOM_MIN + 2 * position * (PAGE_ZOOM_DEFAULT - PAGE_ZOOM_MIN)
                                  : PAGE_ZOOM_DEFAULT + 2 * (position - 0.5) * (PAGE_ZOOM_MAX - PAGE_ZOOM_DEFAULT);
    int rounded = (int)(zoom + 0.5);
    return rounded > 96 && rounded < 104 ? PAGE_ZOOM_DEFAULT : rounded;
}
