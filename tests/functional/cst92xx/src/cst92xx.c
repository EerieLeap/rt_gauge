/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/drivers/gpio/gpio_emul.h>
#include <zephyr/drivers/i2c_emul.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/ztest.h>

#include "input_cst92xx.h"

#define PANEL DT_NODELABEL(cst92xx)

static uint8_t report[] = { 0, 0x0a, 0x0e, 0x12, 0, 1, 0xab, 0 };
static k_timepoint_t ready;
static unsigned acknowledgements;
static unsigned presses;
static unsigned releases;

static int panel_init(const struct emul* target, const struct device* parent) {
    ARG_UNUSED(target);
    ARG_UNUSED(parent);
    return 0;
}

static int panel_transfer(const struct emul* target, struct i2c_msg* msgs, int count, int addr) {
    ARG_UNUSED(target);
    ARG_UNUSED(addr);
    if(count < 1 || msgs[0].len < 2)
        return -EIO;

    const uint16_t reg = sys_get_be16(msgs[0].buf);
    if(count == 1) {
        if(reg == CST92XX_C_CMD_MODE)
            return 0;
        if(reg != CST92XX_R_COORDINATES || msgs[0].len != 3 || msgs[0].buf[2] != 0xab)
            return -EIO;
        ++acknowledgements;
        return 0;
    }

    if(count != 2 || !(msgs[1].flags & I2C_MSG_READ) || msgs[1].len < 4)
        return -EIO;

    uint8_t* out = msgs[1].buf;
    switch(reg) {
        case CST92XX_R_CHECKCODE:
            sys_put_le32(CST92XX_FW_VER_CHECKCODE, out);
            break;
        case CST92XX_R_CHIP_TYPE:
            sys_put_le16(0x5734, out);
            sys_put_le16(CST9217_CHIP_ID, out + 2);
            break;
        case CST92XX_R_RESOLUTION:
            sys_put_le16(466, out);
            sys_put_le16(466, out + 2);
            break;
        case CST92XX_R_FIRMWARE_VERSION:
            if(msgs[1].len != 8)
                return -EIO;
            sys_put_le64(1, out);
            break;
        case CST92XX_R_COORDINATES:
            if(msgs[1].len < sizeof(report))
                return -EIO;
            for(size_t i = 0; i < msgs[1].len; ++i)
                out[i] = i < sizeof(report) ? report[i] : 0;
            /* On the S3 even a second read ~2 ms after INT could still see the old ACK. */
            if(!sys_timepoint_expired(ready))
                out[0] = 0xab;
            break;
        default:
            return -EIO;
    }
    return 0;
}

static const struct i2c_emul_api PANEL_API = { .transfer = panel_transfer };
EMUL_DT_DEFINE(PANEL, panel_init, NULL, NULL, &PANEL_API, NULL);

static void on_input(struct input_event* event, void* user_data) {
    ARG_UNUSED(user_data);
    static bool pressed;
    if(event->type == INPUT_EV_KEY && event->code == INPUT_BTN_TOUCH)
        pressed = event->value != 0;
    if(event->type == INPUT_EV_SYN) {
        if(pressed)
            ++presses;
        else
            ++releases;
    }
}
INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(PANEL), on_input, NULL);

static void send_report(uint8_t first, uint8_t second) {
    const struct gpio_dt_spec irq = GPIO_DT_SPEC_GET(PANEL, irq_gpios);
    const unsigned before = acknowledgements;
    report[0] = first;
    report[5] = second != 0 ? 2 : 1;
    report[7] = second;
    zassert_ok(gpio_emul_input_set(irq.port, irq.pin, 1));
    ready = sys_timepoint_calc(K_USEC(2500));
    zassert_ok(gpio_emul_input_set(irq.port, irq.pin, 0));
    k_msleep(10);
    zassert_equal(acknowledgements, before + 1);
}

static void before_test(void* fixture) {
    ARG_UNUSED(fixture);
    zassert_true(device_is_ready(DEVICE_DT_GET(PANEL)));
    send_report(0, 0);
    presses = releases = 0;
}

ZTEST_SUITE(cst92xx, NULL, NULL, before_test, NULL, NULL);

ZTEST(cst92xx, test_same_contact_recovers_after_three_stale_samples) {
    send_report(0x06, 0);
    zassert_equal(presses, 1);
    for(int i = 0; i < 3; ++i)
        send_report(0xab, 0);
    send_report(0x06, 0);
    k_msleep(50);
    zassert_equal(presses, 2);
    zassert_equal(releases, 0);
    send_report(0, 0);
    zassert_equal(releases, 1);
}

ZTEST(cst92xx, test_stale_tail_and_silence_release_once) {
    send_report(0x06, 0);
    send_report(0xab, 0);
    zassert_equal(releases, 0);
    k_msleep(50);
    zassert_equal(releases, 1);
    send_report(0xab, 0);
    send_report(0, 0);
    zassert_equal(releases, 1);
}

ZTEST(cst92xx, test_stale_reports_cannot_extend_the_deadline) {
    send_report(0x06, 0);
    for(int i = 0; i < 6; ++i)
        send_report(0xab, 0);
    zassert_equal(releases, 1);
}

ZTEST(cst92xx, test_id_change_releases_immediately_and_timeout_cannot_end_next_contact) {
    send_report(0x06, 0);
    send_report(0xab, 0);
    send_report(0x16, 0);
    zassert_equal(releases, 1);
    send_report(0x16, 0);
    k_msleep(50);
    zassert_equal(presses, 2);
    zassert_equal(releases, 1);
    send_report(0x16, 0x06);
    zassert_equal(releases, 2);
}
