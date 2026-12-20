/* LVGL custom SW-ASM include (CONFIG_LV_DRAW_SW_ASM_CUSTOM_INCLUDE). LVGL includes it from lv_conf_internal.h too,
 * before its own types, so it declares only what it needs. The function lives in lvgl_hooks/gauge_draw_sw.c. */
#ifndef GAUGE_DRAW_SW_H
#define GAUGE_DRAW_SW_H

#include <stdint.h>

struct _lv_draw_sw_blend_image_dsc_t;

#ifdef __cplusplus
extern "C" {
#endif

/* Returns LV_RESULT_OK (1) when it drew, LV_RESULT_INVALID (0) to fall back to LVGL's loop. */
int gauge_blend_rgb565_to_rgb565_swapped(struct _lv_draw_sw_blend_image_dsc_t* dsc);

#ifdef CONFIG_GAUGE_TRANSITION_CACHE
struct _lv_layer_t;
struct _lv_draw_buf_t;
int gauge_draw_transition(
    struct _lv_layer_t* layer,
    const struct _lv_draw_buf_t* background,
    const struct _lv_draw_buf_t* moving,
    int32_t dx,
    int32_t dy,
    uint8_t opacity,
    uint16_t shade
);
#endif

#ifdef __cplusplus
}
#endif

#define LV_DRAW_SW_RGB565_BLEND_NORMAL_TO_RGB565_SWAPPED(dsc) gauge_blend_rgb565_to_rgb565_swapped(dsc)

#endif
