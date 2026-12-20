/* LVGL draw hooks for the gauge. Copying an opaque RGB565 image into an RGB565_SWAPPED buffer takes LVGL a
 * memcpy and then a second pass over the row; here the bytes are swapped while they are copied, so each source
 * and destination line is touched once (the D-cache allocates on a write miss in PSRAM, so passes are costly). */
#include <stdint.h>

#include <lvgl.h>
#include <lvgl_private.h>

#define SWAP32(v) ((((v) & 0xff00ff00u) >> 8) | (((v) & 0x00ff00ffu) << 8))
#define SWAP16(v) ((uint16_t)((((v) & 0xff00u) >> 8) | (((v) & 0x00ffu) << 8)))

/* Both pointers are 2-byte aligned and equal modulo 4. */
static void copy_swap_row(uint16_t* d16, const uint16_t* s16, int32_t n) {
    if(((uintptr_t)d16 & 2) && n > 0) {
        *d16++ = SWAP16(*s16);
        s16++;
        n--;
    }

    uint32_t* d32 = (uint32_t*)d16;
    const uint32_t* s32 = (const uint32_t*)s16;
    int32_t words = n / 2;

    while(words >= 8) {
        uint32_t a = s32[0];
        uint32_t b = s32[1];
        uint32_t c = s32[2];
        uint32_t e = s32[3];
        uint32_t f = s32[4];
        uint32_t g = s32[5];
        uint32_t h = s32[6];
        uint32_t i = s32[7];

        d32[0] = SWAP32(a);
        d32[1] = SWAP32(b);
        d32[2] = SWAP32(c);
        d32[3] = SWAP32(e);
        d32[4] = SWAP32(f);
        d32[5] = SWAP32(g);
        d32[6] = SWAP32(h);
        d32[7] = SWAP32(i);
        d32 += 8;
        s32 += 8;
        words -= 8;
    }
    while(words-- > 0) {
        *d32++ = SWAP32(*s32);
        s32++;
    }
    if(n & 1) {
        *(uint16_t*)d32 = SWAP16(*(const uint16_t*)s32);
    }
}

#ifdef CONFIG_GAUGE_ROUND_PANEL_CLIP
/* Doubled coordinates: include a pixel even if the circle only touches the nearest edge of its row.
 * The half chord k changes by only a few pixels per row, so a frame costs O(diameter) without square roots. */
static int32_t half_chord(int32_t y, int32_t h, int32_t diameter, int32_t k) {
    int32_t a = 2 * y + 1 - h;
    if(a < 0)
        a = -a;
    const int32_t e = a > 1 ? a - 1 : 0;
    const int32_t v = diameter * diameter - e * e;
    if(v <= 0)
        return 0;

    while((2 * k) * (2 * k) < v)
        k++;
    while(k > 0 && (2 * (k - 1)) * (2 * (k - 1)) >= v)
        k--;
    return k;
}

/* True for a blit that fills the display's whole active frame buffer, the only one whose corners are not
 * on screen: a layer of the same size (a transform layer, a snapshot) is shown later, scaled or moved. */
static int is_full_frame_blit(const lv_draw_sw_blend_image_dsc_t* dsc) {
    lv_display_t* disp = lv_refr_get_disp_refreshing();

    return disp != NULL
        && disp->buf_act != NULL
        && dsc->dest_buf == disp->buf_act->data
        && dsc->relative_area.x1 == 0
        && dsc->relative_area.y1 == 0
        && dsc->dest_w == disp->hor_res
        && dsc->dest_h == disp->ver_res
        && lv_display_get_rotation(disp) == LV_DISPLAY_ROTATION_0;
}
#endif

int gauge_blend_rgb565_to_rgb565_swapped(struct _lv_draw_sw_blend_image_dsc_t* dsc) {
    uint8_t* d = dsc->dest_buf;
    const uint8_t* s = dsc->src_buf;
    const int32_t w = dsc->dest_w;

#ifdef CONFIG_GAUGE_ROUND_PANEL_CLIP
    /* With both sides at most 32767, every product below stays under 2^31 (32769^2 = 1,073,807,361 < 2^31). */
    const int clip = dsc->dest_w > 0
        && dsc->dest_h > 0
        && dsc->dest_w <= 32767
        && dsc->dest_h <= 32767
        && is_full_frame_blit(dsc);
    const int32_t h = dsc->dest_h;
    const int32_t diameter = w < h ? w : h;
    int32_t k = 0;
#endif

    for(int32_t y = 0; y < dsc->dest_h; y++) {
        int32_t from = 0;
        int32_t n = w;

#ifdef CONFIG_GAUGE_ROUND_PANEL_CLIP
        if(clip) {
            k = half_chord(y, h, diameter, k);
            from = (w - 2 * (k + CONFIG_GAUGE_ROUND_PANEL_CLIP_MARGIN_PX)) / 2;
            if(from < 0)
                from = 0;
            n = w - 2 * from;
        }
#endif

        uint8_t* dr = d + (size_t)from * 2;
        const uint8_t* sr = s + (size_t)from * 2;
        const uintptr_t da = (uintptr_t)dr;
        const uintptr_t sa = (uintptr_t)sr;

        if(((da | sa) & 1) == 0 && ((da ^ sa) & 2) == 0) {
            copy_swap_row((uint16_t*)dr, (const uint16_t*)sr, n);
        } else {
            /* An odd address (images load with alignment 1) or different 2-byte phases: no
			 * 16-bit or 32-bit access is safe, so LVGL's own two passes do this row. */
            lv_memcpy(dr, sr, (size_t)n * 2);
            lv_draw_rgb565_swap(dr, (uint32_t)n);
        }
        d += dsc->dest_stride;
        s += dsc->src_stride;
    }
    return LV_RESULT_OK;
}

#ifdef CONFIG_GAUGE_TRANSITION_CACHE
static inline uint16_t dim_pixel(uint16_t pixel, uint32_t shade, uint8_t opacity) {
    uint16_t result = 0;
    LV_COLOR_MIX_16_TO_16_PREPARED(result, shade, pixel, opacity);
    return result;
}

static void backdrop_span(uint16_t* dest, const uint16_t* base, int32_t n, uint32_t shade, uint8_t opacity) {
    if(opacity != 0) {
        for(int32_t i = 0; i < n; i++) {
            const uint16_t color = dim_pixel(base[i], shade, opacity);
            dest[i] = SWAP16(color);
        }
    } else if((((uintptr_t)dest ^ (uintptr_t)base) & 2) == 0) {
        copy_swap_row(dest, base, n);
    } else {
        for(int32_t i = 0; i < n; i++)
            dest[i] = SWAP16(base[i]);
    }
}

/* The opaque image is the first draw on the display layer. Blend and swap while both source rows are hot,
 * rather than painting the background and then reading it back to apply a layer and its circular mask. */
int gauge_draw_transition(
    lv_layer_t* layer,
    const lv_draw_buf_t* background,
    const lv_draw_buf_t* moving,
    int32_t dx,
    int32_t dy,
    uint8_t opacity,
    uint16_t shade
) {
    if(layer->parent
        || layer->draw_task_head
        || !layer->draw_buf
        || layer->draw_buf != lv_display_get_buf_active(layer->display)
        || layer->color_format != LV_COLOR_FORMAT_RGB565_SWAPPED)
        return LV_RESULT_INVALID;

    const lv_area_t* clip = &layer->_clip_area;
    const int32_t diameter = (int32_t)background->header.w;
    if(clip->x1 < 0 || clip->y1 < 0 || clip->x2 >= diameter || clip->y2 >= diameter)
        return LV_RESULT_INVALID;

    const int overlay = !moving || moving->header.cf == LV_COLOR_FORMAT_ARGB8888;
    const uint32_t shade_prepared = LV_COLOR_MIX_16_PREPARE(shade);
    const uint8_t dim = overlay ? opacity : 0;
    int32_t panel_k = 0;
    int32_t moving_k = 0;
    for(int32_t y = clip->y1; y <= clip->y2; y++) {
        panel_k = half_chord(y, diameter, diameter, panel_k);
        const int32_t margin = diameter / 2 - panel_k - CONFIG_GAUGE_ROUND_PANEL_CLIP_MARGIN_PX;
        const int32_t left = LV_MAX(clip->x1, margin);
        const int32_t end = LV_MIN(clip->x2 + 1, diameter - margin);
        if(left >= end)
            continue;

        const int32_t src_y = y - dy;
        int32_t first = end;
        int32_t last = end;
        if(moving && src_y >= 0 && src_y < diameter) {
            moving_k = half_chord(src_y, diameter, diameter, moving_k);
            const int32_t center = dx + diameter / 2;
            first = LV_CLAMP(left, center - moving_k, end);
            last = LV_CLAMP(first, center + moving_k, end);
        }

        uint16_t* dest = lv_draw_buf_goto_xy(layer->draw_buf, left - layer->buf_area.x1, y - layer->buf_area.y1);
        const uint16_t* base = lv_draw_buf_goto_xy(background, left, y);
        if(first > left)
            backdrop_span(dest, base, first - left, shade_prepared, dim);
        if(last < end)
            backdrop_span(dest + (last - left), base + (last - left), end - last, shade_prepared, dim);
        if(first == last)
            continue;

        dest += first - left;
        base += first - left;
        if(overlay) {
            const lv_color32_t* src = lv_draw_buf_goto_xy(moving, first - dx, src_y);
            for(int32_t i = 0; i < last - first; i++) {
                uint16_t mixed = dim_pixel(base[i], shade_prepared, opacity);
                if(src[i].alpha != 0)
                    mixed = lv_color_16_16_mix_inlined(LV_COLOR_24_TO_16((const uint8_t*)&src[i]), mixed, src[i].alpha);
                dest[i] = SWAP16(mixed);
            }
        } else {
            const uint16_t* src = lv_draw_buf_goto_xy(moving, first - dx, src_y);
            for(int32_t i = 0; i < last - first; i++) {
                const uint16_t mixed = lv_color_16_16_mix_inlined(src[i], base[i], opacity);
                dest[i] = SWAP16(mixed);
            }
        }
    }
    return LV_RESULT_OK;
}
#endif
