#ifndef PWM_LED_H
#define PWM_LED_H

#include <stdint.h>

#include "io.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PWM_HIGH_SPEED_MODE = 0,
    PWM_LOW_SPEED_MODE,
} pwm_spd_md_e;

typedef enum {
    PWM_TMR_0 = 0,
    PWM_TMR_1,
    PWM_TMR_2,
    PWM_TMR_3,
} pwm_tmr_nmbr_e;

typedef enum {
    PWM_CHNL_0 = 0,
    PWM_CHNL_1,
    PWM_CHNL_2,
    PWM_CHNL_3,
    PWM_CHNL_4,
    PWM_CHNL_5,
    PWM_CHNL_6,
    PWM_CHNL_7,
} pwm_chnl_nmbr_e;

typedef enum {
    PWM_DUTY_RES_1_BIT = 1,
    PWM_DUTY_RES_2_BIT,
    PWM_DUTY_RES_3_BIT,
    PWM_DUTY_RES_4_BIT,
    PWM_DUTY_RES_5_BIT,
    PWM_DUTY_RES_6_BIT,
    PWM_DUTY_RES_7_BIT,
    PWM_DUTY_RES_8_BIT,
    PWM_DUTY_RES_9_BIT,
    PWM_DUTY_RES_10_BIT,
    PWM_DUTY_RES_11_BIT,
    PWM_DUTY_RES_12_BIT,
    PWM_DUTY_RES_13_BIT,
    PWM_DUTY_RES_14_BIT,
    PWM_DUTY_RES_15_BIT,
    PWM_DUTY_RES_16_BIT,
    PWM_DUTY_RES_17_BIT,
    PWM_DUTY_RES_18_BIT,
    PWM_DUTY_RES_19_BIT,
    PWM_DUTY_RES_MAX_BIT,
} pwm_duty_res_e;

typedef struct {
    pwm_spd_md_e speed_mode;
    pwm_tmr_nmbr_e timer;
    uint32_t pwm_freq_hz;
    pwm_duty_res_e duty_res;
} pwm_led_tmr_s;

typedef struct {
    gpio_num_t pin;
    pwm_spd_md_e speed_mode;
    pwm_tmr_nmbr_e timer;
    pwm_chnl_nmbr_e chnl;
    /**
     * Each channel compares counter == hpoint: the output goes high.
     * counter == hpoint + duty: the output goes low again.
     * hpoint allows for a phase shift between several channels on the same timer, so the current peak is spread out.
     */
    uint32_t hpoint;
} pwm_led_chnl_s;

esp_err_t pwm_led_init(void);
esp_err_t pwm_led_tmr_config(const pwm_led_tmr_s *pwm_tmr_cfg);

/**
 * Configure a pwm_channel and route its output to pwm_chnl_cfg->pin.
 * The pin is claimed for module IO_OWNER_PWM_LED. On reconfiguration to another pin, the old pin is released.
 *
 * @return ESP_OK                 on success
 *         ESP_ERR_INVALID_ARG    NULL config, for a pin that is not an output, an invalid timer, an invalid speed mode,
 *                                an invalid channel, hpoint too big
 *         ESP_ERR_INVALID_STATE  for a pin used by another channel or another owner, timer not configured
 *         ESP_ERR_NOT_SUPPORTED  for a reserved pin (UART; JTAG; SPI flash)
 */
esp_err_t pwm_led_chnl_config(const pwm_led_chnl_s *pwm_chnl_cfg);

/**
 * Sets the duty cycle on a pwm_led configured pin.
 * Duty in [0, 2^duty_res], 2^duty_res = 100 %
 *
 * @return ESP_OK                 on success
 *         ESP_ERR_INVALID_ARG    NULL config, an invalid timer, an invalid speed mode, an invalid channel,
 *                                duty out of range
 *         ESP_ERR_INVALID_STATE  timer not configured, channel not configured, no pin or timer binding.
 *                                timer does not match the configured channel
 */
esp_err_t pwm_led_set_duty(const pwm_led_chnl_s *pwm_chnl_cfg, uint32_t duty);

/**
 * Deconfigures a pwm channel: Stops the channel (output LOW) and releases its pin. The timer keeps running.
 *
 * @return ESP_OK                 on success
 *         ESP_ERR_INVALID_ARG    NULL config, invalid mode, invalid channel
 *         ESP_ERR_INVALID_STATE  channel not configured, configured pin does not match
 *                                timer does not match the configured channel
 *         ESP_ERR_<io_release_pin()> Return values of io_release_pin()
 */
esp_err_t pwm_led_chnl_deconfig(const pwm_led_chnl_s *pwm_chnl_cfg);

#ifdef __cplusplus
}
#endif

#endif /* PWM_LED_H */
