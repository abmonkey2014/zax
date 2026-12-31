#ifndef ZAX_GUI_H
#define ZAX_GUI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZAX_GUI_MAX_WINDOWS 16

typedef struct {
    int64_t (*win_create)(int64_t w, int64_t h, const char *title, int64_t title_len);
    void    (*win_close)(int64_t id);
    int64_t (*win_poll)(void);
    int64_t (*win_is_open)(int64_t id);
    int64_t (*win_key)(int64_t id);
    int64_t (*win_mx)(int64_t id);
    int64_t (*win_my)(int64_t id);
    int64_t (*win_mb)(int64_t id);
    void    (*win_cls)(int64_t id, int64_t rgb);
    void    (*win_pix)(int64_t id, int64_t x, int64_t y, int64_t rgb);
    void    (*win_rect)(int64_t id, int64_t x, int64_t y, int64_t w, int64_t h, int64_t rgb);
    void    (*win_line)(int64_t id, int64_t x0, int64_t y0, int64_t x1, int64_t y1, int64_t rgb);
    void    (*win_text)(int64_t id, int64_t x, int64_t y, int64_t rgb, const char *str, int64_t len);
    void    (*win_flip)(int64_t id);
} ZaxGuiVTable;

const ZaxGuiVTable *zax_gui_get_vtable(void);

#ifdef __cplusplus
}
#endif

#endif /* ZAX_GUI_H */
