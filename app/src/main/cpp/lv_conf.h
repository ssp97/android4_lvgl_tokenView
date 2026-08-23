#ifndef LV_CONF_H
#define LV_CONF_H

/* Android's locked RGB565 surface has the same native-endian layout as LVGL. */
#define LV_COLOR_DEPTH 16
#define LV_COLOR_16_SWAP 0

/* Static UI objects stay inside a bounded heap on memory-constrained KitKat devices. */
#define LV_MEM_CUSTOM 0
#define LV_MEM_SIZE (1024U * 1024U)

/* 16 ms targets the 60 Hz display instead of LVGL's 30 ms (~33 FPS) default. */
#define LV_DISP_DEF_REFR_PERIOD 16
#define LV_INDEV_DEF_READ_PERIOD 16

#define LV_USE_LOG 1
#define LV_LOG_LEVEL LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF 1

#define LV_USE_PERF_MONITOR 0
#define LV_USE_MEM_MONITOR 0

#define LV_FONT_MONTSERRAT_12 1
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_MONTSERRAT_32 1
#define LV_FONT_MONTSERRAT_48 1
#define LV_FONT_DEFAULT &lv_font_montserrat_14

/* The 112 px quota font is RLE-compressed by lv_font_conv. */
#define LV_USE_FONT_COMPRESSED 1

#define LV_USE_DEMO_WIDGETS 0

#endif /* LV_CONF_H */
