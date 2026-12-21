#pragma once

#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/input/input_touch.h>

#define CST9220_CHIP_ID             (0x9220)
#define CST9217_CHIP_ID             (0x9217)

#define CST92XX_FW_VER_BLANK        (0xA5A5A5A5)
#define CST92XX_FW_VER_CHECKCODE    (0xCACA0000)
#define CST92XX_MAX_TOUCH_POINTS    (2)

#define CST92XX_STATUS_PRESSED      (0x06)

#define CST92XX_C_CMD_MODE          (0xD101)

#define CST92XX_R_CHECKCODE         (0xD1FC)
#define CST92XX_R_RESOLUTION        (0xD1F8)
#define CST92XX_R_CHIP_TYPE         (0xD204)
#define CST92XX_R_FIRMWARE_VERSION  (0xD208)
#define CST92XX_R_COORDINATES       (0xD000)

#define CST92XX_W_ACK               (0xAB)

#define CST92XX_TOUCH_IND_MASK		(0x7F)

#define CST92XX_RESET_DELAY_MS 		(10)
#define CST92XX_WAIT_DELAY_MS 		(50)
#define CST92XX_CMD_MODE_DELAY_MS 	(10)

struct cst92xx_config {
	struct i2c_dt_spec i2c;
	const struct gpio_dt_spec rst_gpio;
#ifdef CONFIG_INPUT_CST92XX_INTERRUPT
	const struct gpio_dt_spec int_gpio;
#endif
};

/** cst92xx data. */
struct cst92xx_data {
	struct input_common_data common;
	/** Device pointer. */
	const struct device *dev;
	struct k_work_delayable read_work;
	struct k_work_delayable release_work;
	/** Last contact state reported to the input subsystem. */
	bool pressed;
	/** Hardware contact id the current press is following. */
	uint8_t tracked_id;
	struct input_touchscreen_common_config touchscreen;
#ifdef CONFIG_INPUT_CST92XX_INTERRUPT
	/** Interrupt GPIO callback. */
	struct gpio_callback int_gpio_cb;
#else
	/** Timer (polling mode). */
	struct k_timer timer;
#endif
};

struct cst92xx_touch_point {
	uint16_t x;
	uint16_t y;
	uint8_t id;
	uint8_t status;
};
