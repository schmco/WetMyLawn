#include "pwm_led.h"
#include "hal/ledc_hal.h"
#include "hal/ledc_ll.h"
#include "hal/ledc_periph.h"
#include "esp_private/periph_ctrl.h"
#include "esp_private/gpio.h"
#include "esp_clk_tree.h"

#define PWM_LED_DIV_NUM_MAX     (0x3FFFF)
#define PWM_LED_FRACTIONAL_BITS 8
#define PWM_LED_NUM_TMR         4
#define PWM_LED_NUM_MODE        2
#define PWM_LED_NUM_CHNL        8
#define DUTY_AT_CFG_TM          0 /*Duty at config time. Always Zero*/
#define PWM_LED_IO_OWNER        IO_OWNER_PWM_LED

typedef struct {
    gpio_num_t pin;       // GPIO_NUM_NC = channel not configured
    pwm_tmr_nmbr_e timer; // valid only if pin != GPIO_NUM_NC
} pwm_led_chnl_state_s;

static bool s_initialized = false;
static bool s_low_speed_clk_sel_initialized = false;
static ledc_hal_context_t s_ledc_hal;
static uint8_t s_tmr_res[PWM_LED_NUM_MODE][PWM_LED_NUM_TMR];
static portMUX_TYPE s_pwm_led_lock = portMUX_INITIALIZER_UNLOCKED;

static pwm_led_chnl_state_s s_chnl_state[PWM_LED_NUM_MODE][PWM_LED_NUM_CHNL];

static uint32_t pwm_led_calc_div(uint32_t src_hz, uint32_t freq_hz, uint32_t duty_res)
{
    if (freq_hz == 0 || duty_res > PWM_DUTY_RES_MAX_BIT || duty_res < PWM_DUTY_RES_1_BIT) {
        return 0;
    }
    uint64_t div = ((uint64_t)src_hz << PWM_LED_FRACTIONAL_BITS) / ((uint64_t)freq_hz * (1u << duty_res));
    if (div < 256 || div > PWM_LED_DIV_NUM_MAX) {
        return 0; // freq/resolution combo not possible
    }

    return (uint32_t)div;
}

esp_err_t pwm_led_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }
    /* Turn on clock and pulse reset to start from default values.
    Run this only once, otherwise channels loose their settings. */
    PERIPH_RCC_ATOMIC()
    {
        ledc_ll_enable_bus_clock(0, true);
        ledc_ll_reset_register(0);
    }

    ledc_hal_init(&s_ledc_hal, 0);

    for (int md = 0; md < PWM_LED_NUM_MODE; md++) {
        for (int chnl = 0; chnl < PWM_LED_NUM_CHNL; chnl++) {
            s_chnl_state[md][chnl].pin = GPIO_NUM_NC;
        }
    }

    s_initialized = true;
    return ESP_OK;
}

esp_err_t pwm_led_tmr_config(const pwm_led_tmr_s *pwm_tmr_cfg)
{
    if (pwm_tmr_cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (pwm_tmr_cfg->speed_mode >= PWM_LED_NUM_MODE || pwm_tmr_cfg->timer >= PWM_LED_NUM_TMR) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t src_hz = 0;

    esp_err_t err = esp_clk_tree_src_get_freq_hz(SOC_MOD_CLK_APB, ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED, &src_hz);
    if (err != ESP_OK) {
        return err;
    }

    uint32_t div = pwm_led_calc_div(src_hz, pwm_tmr_cfg->pwm_freq_hz, pwm_tmr_cfg->duty_res);
    if (div == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    if (pwm_tmr_cfg->speed_mode == PWM_LOW_SPEED_MODE && !s_low_speed_clk_sel_initialized) {
        /*Only necessary if low speed mode is used
        Keep in mind: Only one clock source can be used for low speed timers.
        APB frequency is read at config time -> timer drifts if DFS changes APB later.
        If APB is used and dynamic frequency scaling or powermanagement is enabled
        the APB Frequency can drop. Consider avoiding it by locking PM or use REF_TICKS*/
        ledc_hal_set_slow_clk_sel(&s_ledc_hal, LEDC_SLOW_CLK_APB);
        s_low_speed_clk_sel_initialized = true;
    }

    ledc_hal_set_clock_divider(&s_ledc_hal, pwm_tmr_cfg->speed_mode, pwm_tmr_cfg->timer, div);
    ledc_hal_set_clock_source(&s_ledc_hal, pwm_tmr_cfg->speed_mode, pwm_tmr_cfg->timer,
                              LEDC_APB_CLK); // or LEDC_REF_TICK (1 MHz) for very low frequencies
    ledc_hal_set_duty_resolution(&s_ledc_hal, pwm_tmr_cfg->speed_mode, pwm_tmr_cfg->timer, pwm_tmr_cfg->duty_res);
    if (pwm_tmr_cfg->speed_mode == PWM_LOW_SPEED_MODE) {
        ledc_hal_ls_timer_update(&s_ledc_hal, pwm_tmr_cfg->speed_mode, pwm_tmr_cfg->timer); // latch the new values
    }
    ledc_hal_timer_rst(&s_ledc_hal, pwm_tmr_cfg->speed_mode, pwm_tmr_cfg->timer);
    ledc_hal_timer_resume(&s_ledc_hal, pwm_tmr_cfg->speed_mode, pwm_tmr_cfg->timer);

    s_tmr_res[pwm_tmr_cfg->speed_mode][pwm_tmr_cfg->timer] = pwm_tmr_cfg->duty_res;
    return ESP_OK;
}

esp_err_t pwm_led_chnl_config(const pwm_led_chnl_s *pwm_chnl_cfg)
{
    if (pwm_chnl_cfg == NULL || !GPIO_IS_VALID_OUTPUT_GPIO(pwm_chnl_cfg->pin)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (pwm_chnl_cfg->speed_mode >= PWM_LED_NUM_MODE || pwm_chnl_cfg->timer >= PWM_LED_NUM_TMR ||
        pwm_chnl_cfg->chnl >= PWM_LED_NUM_CHNL) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = ESP_OK;

    uint8_t res = s_tmr_res[pwm_chnl_cfg->speed_mode][pwm_chnl_cfg->timer];
    if (res == 0) {
        return ESP_ERR_INVALID_STATE; /*No Check for s_initialized, since res implies a succesful initialization*/
    }
    if (pwm_chnl_cfg->hpoint >= (1u << res)) {
        return ESP_ERR_INVALID_ARG;
    }

    /*Check if another chanel already has the pin*/
    for (uint8_t md = 0; md < PWM_LED_NUM_MODE; md++) {
        for (uint8_t chnl = 0; chnl < PWM_LED_NUM_CHNL; chnl++) {
            if (chnl == pwm_chnl_cfg->chnl && md == pwm_chnl_cfg->speed_mode) {
                continue;
            }
            if (s_chnl_state[md][chnl].pin == pwm_chnl_cfg->pin) {
                return ESP_ERR_INVALID_STATE;
            }
        }
    }

    /*Check if claim is fresh and claim the pin*/
    bool fresh_pin_claim = (io_get_pin_owner(pwm_chnl_cfg->pin) != PWM_LED_IO_OWNER);
    err = io_claim_pin(pwm_chnl_cfg->pin, PWM_LED_IO_OWNER);
    if (err != ESP_OK) {
        return err;
    }

    portENTER_CRITICAL(&s_pwm_led_lock);
    ledc_hal_set_hpoint(&s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl, pwm_chnl_cfg->hpoint);
    ledc_hal_set_duty_int_part(&s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl, DUTY_AT_CFG_TM);
    ledc_hal_set_fade_param(
        &s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl, 0, 1, 1, 0,
        1); /*range=0, dir=up, cycle=1, scale=0, step=1. That means "no fade": jump straight to the new duty.*/
    ledc_hal_set_sig_out_en(&s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl, true);
    ledc_hal_set_duty_start(&s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl);
    ledc_hal_bind_channel_timer(&s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl, pwm_chnl_cfg->timer);
    ledc_hal_set_idle_level(&s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl, 0);
    if (pwm_chnl_cfg->speed_mode == PWM_LOW_SPEED_MODE) {
        ledc_hal_ls_channel_update(&s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl);
    }
    portEXIT_CRITICAL(&s_pwm_led_lock);

    err = gpio_matrix_output(pwm_chnl_cfg->pin,
                             ledc_periph_signal[0].speed_mode[pwm_chnl_cfg->speed_mode].sig_out_idx[pwm_chnl_cfg->chnl],
                             false, false);
    if (err != ESP_OK) {
        goto fail;
    }

    gpio_num_t old_pin = s_chnl_state[pwm_chnl_cfg->speed_mode][pwm_chnl_cfg->chnl].pin;
    if (old_pin != GPIO_NUM_NC && old_pin != pwm_chnl_cfg->pin) {
        io_release_pin(old_pin, PWM_LED_IO_OWNER);
    }

    s_chnl_state[pwm_chnl_cfg->speed_mode][pwm_chnl_cfg->chnl].pin = pwm_chnl_cfg->pin;
    s_chnl_state[pwm_chnl_cfg->speed_mode][pwm_chnl_cfg->chnl].timer = pwm_chnl_cfg->timer;

    return ESP_OK;

fail:
    if (fresh_pin_claim) {
        io_release_pin(pwm_chnl_cfg->pin, PWM_LED_IO_OWNER);
    }
    return err;
}

esp_err_t pwm_led_set_duty(const pwm_led_chnl_s *pwm_chnl_cfg, uint32_t duty)
{
    if (pwm_chnl_cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (pwm_chnl_cfg->speed_mode >= PWM_LED_NUM_MODE || pwm_chnl_cfg->timer >= PWM_LED_NUM_TMR ||
        pwm_chnl_cfg->chnl >= PWM_LED_NUM_CHNL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (pwm_chnl_cfg->pin == GPIO_NUM_NC ||
        s_chnl_state[pwm_chnl_cfg->speed_mode][pwm_chnl_cfg->chnl].pin != pwm_chnl_cfg->pin) {
        return ESP_ERR_INVALID_STATE;
    }

    if (s_chnl_state[pwm_chnl_cfg->speed_mode][pwm_chnl_cfg->chnl].timer != pwm_chnl_cfg->timer) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t res = s_tmr_res[pwm_chnl_cfg->speed_mode][s_chnl_state[pwm_chnl_cfg->speed_mode][pwm_chnl_cfg->chnl].timer];
    if (res == 0) {
        /*
         * res = 0 not possible, since a configured channel requires a configured timer. kept as defensive check.
         * No check for s_initialized, since res implies a successful initialization
         */
        return ESP_ERR_INVALID_STATE;
    }
    if (duty > (1u << res)) {
        return ESP_ERR_INVALID_ARG; /*2^res allowed -> 100% duty*/
    }

    portENTER_CRITICAL(&s_pwm_led_lock);
    ledc_hal_set_duty_int_part(&s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl, duty);
    ledc_hal_set_fade_param(&s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl, 0, 1, 1, 0,
                            1); // dir=up, cycle=1, scale=0, num=1 -> "no fade"
    ledc_hal_set_sig_out_en(&s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl, true);
    ledc_hal_set_duty_start(&s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl);
    // low speed only:
    if (pwm_chnl_cfg->speed_mode == PWM_LOW_SPEED_MODE) {
        ledc_hal_ls_channel_update(&s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl);
    }
    portEXIT_CRITICAL(&s_pwm_led_lock);

    return ESP_OK;
}

esp_err_t pwm_led_chnl_deconfig(const pwm_led_chnl_s *pwm_chnl_cfg)
{
    esp_err_t err = ESP_OK;
    if (pwm_chnl_cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (pwm_chnl_cfg->speed_mode >= PWM_LED_NUM_MODE || pwm_chnl_cfg->chnl >= PWM_LED_NUM_CHNL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (pwm_chnl_cfg->pin == GPIO_NUM_NC ||
        s_chnl_state[pwm_chnl_cfg->speed_mode][pwm_chnl_cfg->chnl].pin != pwm_chnl_cfg->pin) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_chnl_state[pwm_chnl_cfg->speed_mode][pwm_chnl_cfg->chnl].timer != pwm_chnl_cfg->timer) {
        return ESP_ERR_INVALID_STATE;
    }

    portENTER_CRITICAL(&s_pwm_led_lock);
    ledc_hal_set_idle_level(&s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl, 0);
    ledc_hal_set_sig_out_en(&s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl, false);
    if (pwm_chnl_cfg->speed_mode == PWM_LOW_SPEED_MODE) {
        ledc_hal_ls_channel_update(&s_ledc_hal, pwm_chnl_cfg->speed_mode, pwm_chnl_cfg->chnl);
    }
    portEXIT_CRITICAL(&s_pwm_led_lock);

    err = io_release_pin(pwm_chnl_cfg->pin, PWM_LED_IO_OWNER);
    if (err != ESP_OK) {
        return err;
    }

    s_chnl_state[pwm_chnl_cfg->speed_mode][pwm_chnl_cfg->chnl].pin = GPIO_NUM_NC;

    return ESP_OK;
}
