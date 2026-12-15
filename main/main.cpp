// #include <cstdio>
#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "io.h"
#include "pwm_led.h"

#define BTN_DBNC_MS 30

// Setting

static io_config_s PIN_LED1 = {
    .pin = GPIO_NUM_23,
    .mode = GPIO_MODE_OUTPUT,
    .pull_down = GPIO_PULLDOWN_DISABLE,
    .pull_up = GPIO_PULLUP_DISABLE,
    .intr_type = GPIO_INTR_DISABLE,
    .owner = IO_OWNER_APP,
};

static io_config_s PIN_INTR = {
    .pin = GPIO_NUM_18,
    .mode = GPIO_MODE_INPUT,
    .pull_down = GPIO_PULLDOWN_DISABLE,
    .pull_up = GPIO_PULLUP_ENABLE,
    .intr_type = GPIO_INTR_POSEDGE,
    .owner = IO_OWNER_APP,
};

static const pwm_led_chnl_s PIN_PWM_LED = {
    .pin = GPIO_NUM_23, .speed_mode = PWM_HIGH_SPEED_MODE, .timer = PWM_TMR_0, .chnl = PWM_CHNL_0, .hpoint = 0};

static io_config_s PIN_RLY1 = {GPIO_NUM_32,         GPIO_MODE_OUTPUT,  GPIO_PULLDOWN_DISABLE,
                               GPIO_PULLUP_DISABLE, GPIO_INTR_DISABLE, IO_OWNER_APP};
static io_config_s PIN_RLY2 = {GPIO_NUM_33,         GPIO_MODE_OUTPUT,  GPIO_PULLDOWN_DISABLE,
                               GPIO_PULLUP_DISABLE, GPIO_INTR_DISABLE, IO_OWNER_APP};
static io_config_s PIN_RLY3 = {GPIO_NUM_25,         GPIO_MODE_OUTPUT,  GPIO_PULLDOWN_DISABLE,
                               GPIO_PULLUP_DISABLE, GPIO_INTR_DISABLE, IO_OWNER_APP};
static io_config_s PIN_RLY4 = {GPIO_NUM_26,         GPIO_MODE_OUTPUT,  GPIO_PULLDOWN_DISABLE,
                               GPIO_PULLUP_DISABLE, GPIO_INTR_DISABLE, IO_OWNER_APP};

static const uint32_t sleep_time_ms = 1000;

/* ---- Temporary io self-test for the flash test. Remove once io is verified. ---- */
static int s_test_fail = 0;
static void check(const char *what, long got, long expected)
{
    const bool ok = (got == expected);
    if (!ok) {
        s_test_fail++;
    }
    printf("[%s] %-55s got %ld, expected %ld\n", ok ? " OK " : "FAIL", what, got, expected);
}

static void check_bool(const char *what, bool got, bool expected)
{
    check(what, got ? 1 : 0, expected ? 1 : 0);
}

static void io_selftest(void)
{
    printf("---- io self-test ----\n");

    /* Ownership: RLY1 is configured by APP in mcu_init() */
    check("owner of RLY1 == APP", io_get_pin_owner(PIN_RLY1.pin), IO_OWNER_APP);
    check("claim RLY1 by PWM_LED -> INVALID_STATE", io_claim_pin(PIN_RLY1.pin, IO_OWNER_PWM_LED),
          ESP_ERR_INVALID_STATE);
    check("release RLY1 by PWM_LED -> INVALID_STATE", io_release_pin(PIN_RLY1.pin, IO_OWNER_PWM_LED),
          ESP_ERR_INVALID_STATE);
    check("claim RLY1 again by APP -> OK", io_claim_pin(PIN_RLY1.pin, IO_OWNER_APP), ESP_OK);
    check("claim with owner NONE -> INVALID_ARG", io_claim_pin(GPIO_NUM_27, IO_OWNER_NONE), ESP_ERR_INVALID_ARG);
    check("claim flash pin 6 -> NOT_SUPPORTED", io_claim_pin(GPIO_NUM_6, IO_OWNER_APP), ESP_ERR_NOT_SUPPORTED);
    check("owner of free pin 27 == NONE", io_get_pin_owner(GPIO_NUM_27), IO_OWNER_NONE);

    /* Claim / release round trip on a free pin */
    check("claim 27 by PWM_LED -> OK", io_claim_pin(GPIO_NUM_27, IO_OWNER_PWM_LED), ESP_OK);
    check("owner of 27 == PWM_LED", io_get_pin_owner(GPIO_NUM_27), IO_OWNER_PWM_LED);
    check("release 27 by PWM_LED -> OK", io_release_pin(GPIO_NUM_27, IO_OWNER_PWM_LED), ESP_OK);
    check("owner of 27 == NONE after release", io_get_pin_owner(GPIO_NUM_27), IO_OWNER_NONE);

    /* io_cfg guards */
    io_config_s cfg_none = PIN_LED1;
    cfg_none.owner = IO_OWNER_NONE;
    check("io_cfg owner NONE -> INVALID_ARG", io_cfg(&cfg_none), ESP_ERR_INVALID_ARG);
    check("io_cfg with intr_type set -> INVALID_ARG", io_cfg(&PIN_INTR), ESP_ERR_INVALID_ARG);
    io_config_s intr_as_plain = PIN_INTR;
    intr_as_plain.intr_type = GPIO_INTR_DISABLE;
    check("io_cfg on pin with event queue -> INVALID_STATE", io_cfg(&intr_as_plain), ESP_ERR_INVALID_STATE);
    check("configure interrupt twice -> INVALID_STATE", io_configure_pin_interrupt(&PIN_INTR, 10),
          ESP_ERR_INVALID_STATE);

    /* Interrupt configure / deconfigure / reconfigure on free input 19 (nobody waits on it) */
    io_config_s pin19 = PIN_INTR;
    pin19.pin = GPIO_NUM_19;
    check("configure intr 19 -> OK", io_configure_pin_interrupt(&pin19, 4), ESP_OK);
    io_config_s pin19_wrong = pin19;
    pin19_wrong.owner = IO_OWNER_PWM_LED;
    check("deconfigure 19 wrong owner -> INVALID_STATE", io_deconfigure_pin_interrupt(&pin19_wrong),
          ESP_ERR_INVALID_STATE);
    check("deconfigure 19 -> OK", io_deconfigure_pin_interrupt(&pin19), ESP_OK);
    check("owner of 19 == NONE after deconfigure", io_get_pin_owner(GPIO_NUM_19), IO_OWNER_NONE);
    check("deconfigure 19 again -> INVALID_ARG", io_deconfigure_pin_interrupt(&pin19), ESP_ERR_INVALID_ARG);
    check("reconfigure intr 19 -> OK", io_configure_pin_interrupt(&pin19, 8), ESP_OK);
    uint32_t evt_pin;
    check_bool("wait on 19 (poll, no event) -> false", io_wait_for_event(GPIO_NUM_19, &evt_pin, 0), false);
    check("deconfigure 19 -> OK", io_deconfigure_pin_interrupt(&pin19), ESP_OK);
    check_bool("wait on 19 after deconfigure -> false", io_wait_for_event(GPIO_NUM_19, &evt_pin, 0), false);

    /* get_level fix */
    check("get_level on output pin -> INT8_MAX", io_get_level(&PIN_LED1), INT8_MAX);
    check("get_level on pulled-up input 18 -> 1", io_get_level(&PIN_INTR), 1);

    /* Relays: each one clicks on and off */
    const io_config_s *const relays[] = {&PIN_RLY1, &PIN_RLY2, &PIN_RLY3, &PIN_RLY4};
    for (int i = 0; i < 4; i++) {
        check("relay on", io_set_level(relays[i], 1), ESP_OK);
        vTaskDelay(pdMS_TO_TICKS(500));
        check("relay off", io_set_level(relays[i], 0), ESP_OK);
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    /*Check set_level*/
    bool led_state = false;
    for (uint8_t cnt = 0; cnt < 6; cnt++) {
        led_state = !led_state;
        const esp_err_t err = io_set_level(&PIN_LED1, led_state ? 1 : 0);
        if (err != ESP_OK) {
            printf("Set level on pin %d with err code %s\n", PIN_LED1.pin, esp_err_to_name(err));
        }

        // Print LED state
        printf("LED state %d\n", led_state ? 1 : 0);

        /*Delay, vTaskDelay expects a number of ticks.
        A tick is a internal counter for the sheduler, so that it knows
        when to run which task.*/
        vTaskDelay(pdMS_TO_TICKS(sleep_time_ms));
    }

    check("Release PIN_LED1 (GPIO23 from OWNER_APP)", io_release_pin(PIN_LED1.pin, IO_OWNER_APP), ESP_OK);

    static const pwm_led_tmr_s TMR_PWM_LED = {PIN_PWM_LED.speed_mode, PIN_PWM_LED.timer, 5000, PWM_DUTY_RES_10_BIT};
    check("PWM timer initialization: ", pwm_led_tmr_config(&TMR_PWM_LED), ESP_OK);
    check("PWM channel initialization: ", pwm_led_chnl_config(&PIN_PWM_LED), ESP_OK);
    static const pwm_led_chnl_s PIN_PWM_INVALID = {
        .pin = GPIO_NUM_32, .speed_mode = PWM_HIGH_SPEED_MODE, .timer = PWM_TMR_0, .chnl = PWM_CHNL_0, .hpoint = 0};
    check("PWM invalid channel initialization: ", pwm_led_chnl_config(&PIN_PWM_INVALID), ESP_ERR_INVALID_STATE);
    static const pwm_led_chnl_s PIN_PWM_SECOND_ON_SAME = {
        .pin = GPIO_NUM_23, .speed_mode = PWM_HIGH_SPEED_MODE, .timer = PWM_TMR_0, .chnl = PWM_CHNL_1, .hpoint = 0};
    check("PWM second channel on same pin: ", pwm_led_chnl_config(&PIN_PWM_SECOND_ON_SAME), ESP_ERR_INVALID_STATE);
    check("PWM duty out of range: ", pwm_led_set_duty(&PIN_PWM_LED, 1025), ESP_ERR_INVALID_ARG);
    check("PWM duty max range: ", pwm_led_set_duty(&PIN_PWM_LED, 1024), ESP_OK);
    static const pwm_led_chnl_s PIN_PWM_INP_ONLY = {
        .pin = GPIO_NUM_35, .speed_mode = PWM_HIGH_SPEED_MODE, .timer = PWM_TMR_0, .chnl = PWM_CHNL_1, .hpoint = 0};
    check("PWM configuration on input only pin: ", pwm_led_chnl_config(&PIN_PWM_INP_ONLY), ESP_ERR_INVALID_ARG);
    static const pwm_led_chnl_s PIN_PWM_UNCONFIG_CHNL = {
        .pin = GPIO_NUM_23, .speed_mode = PWM_HIGH_SPEED_MODE, .timer = PWM_TMR_0, .chnl = PWM_CHNL_3, .hpoint = 0};
    check("PWM duty on unconfigured channel: ", pwm_led_set_duty(&PIN_PWM_UNCONFIG_CHNL, 512), ESP_ERR_INVALID_STATE);

    /*Check timer errors*/
    static const pwm_led_chnl_s PIN_PWM_LED_TMR_CHNG = {.pin = PIN_PWM_LED.pin,
                                                        .speed_mode = PIN_PWM_LED.speed_mode,
                                                        .timer = PWM_TMR_1,
                                                        .chnl = PIN_PWM_LED.chnl,
                                                        .hpoint = PIN_PWM_LED.hpoint};
    check("Configured timer for channel mismatches timer given by caller: ",
          pwm_led_set_duty(&PIN_PWM_LED_TMR_CHNG, 1024), ESP_ERR_INVALID_STATE);
    static const pwm_led_chnl_s PIN_PWM_UNCONFIG_TMR = {
        .pin = GPIO_NUM_27, .speed_mode = PWM_HIGH_SPEED_MODE, .timer = PWM_TMR_2, .chnl = PWM_CHNL_3, .hpoint = 0};
    check("PWM channel config on unconfigured timer: ", pwm_led_chnl_config(&PIN_PWM_UNCONFIG_TMR),
          ESP_ERR_INVALID_STATE);
    static const pwm_led_tmr_s TMR_PWM_LED_1 = {PIN_PWM_LED_TMR_CHNG.speed_mode, PIN_PWM_LED_TMR_CHNG.timer, 5000,
                                                PWM_DUTY_RES_8_BIT};
    check("PWM timer initialization of Timer 1: ", pwm_led_tmr_config(&TMR_PWM_LED_1), ESP_OK);

    check("Reconfigure channel PIN_PWM_LED to use TMR_1: ", pwm_led_chnl_config(&PIN_PWM_LED_TMR_CHNG), ESP_OK);
    check("Check if duty range is correctly checked, duty in range for 8 bit res: ",
          pwm_led_set_duty(&PIN_PWM_LED_TMR_CHNG, 256), ESP_OK);
    check("Check if duty range is correctly checked, duty out of range for 8 bit res: ",
          pwm_led_set_duty(&PIN_PWM_LED_TMR_CHNG, 257), ESP_ERR_INVALID_ARG);
    check("PWM channel PIN_PWM_LED re-initialization channel switch: ", pwm_led_chnl_config(&PIN_PWM_LED), ESP_OK);

    /*deconfigure pwm tests*/
    check("PWM deconfig: ", pwm_led_chnl_deconfig(&PIN_PWM_LED), ESP_OK);
    check("Check pin owner after deconfig: ", io_get_pin_owner(PIN_PWM_LED.pin), IO_OWNER_NONE);
    check("Set duty on deconfigured pin: ", pwm_led_set_duty(&PIN_PWM_LED, 512), ESP_ERR_INVALID_STATE);
    check("PWM deconfig second time: ", pwm_led_chnl_deconfig(&PIN_PWM_LED), ESP_ERR_INVALID_STATE);
    check("PWM deconfig pin with unconfigured channel: ", pwm_led_chnl_deconfig(&PIN_PWM_UNCONFIG_CHNL),
          ESP_ERR_INVALID_STATE);
    check("PWM channel re-initialization after deconfig: ", pwm_led_chnl_config(&PIN_PWM_LED), ESP_OK);

    printf("---- io/pwm self-test done: %d failure(s) ----\n", s_test_fail);
}

static esp_err_t mcu_init(void)
{
    esp_err_t err = ESP_OK;
    // default state for all pins except do not use pins
    err = io_init();
    if (err != ESP_OK) {
        printf("Init configuration unsuccessful with err code %s\n", esp_err_to_name(err));
        return err;
    }
    printf("Configuration successful! Code %s\n", esp_err_to_name(err));

    // Init GPIO Pins
    err = io_configure_pin_interrupt(&PIN_INTR, 10);
    if (err != ESP_OK) {
        printf("Pin configuration unsuccessful with err code %s\n", esp_err_to_name(err));
        return err;
    }

    err = io_cfg(&PIN_LED1);
    if (err != ESP_OK) {
        printf("Pin configuration unsuccessful with err code %s\n", esp_err_to_name(err));
        return err;
    }

    const io_config_s *const relays[] = {&PIN_RLY1, &PIN_RLY2, &PIN_RLY3, &PIN_RLY4};
    for (int i = 0; i < 4; i++) {
        err = io_cfg(relays[i]);
        if (err != ESP_OK) {
            printf("Relay pin %d configuration unsuccessful with err code %s\n", relays[i]->pin, esp_err_to_name(err));
            return err;
        }
    }

    err = pwm_led_init();
    if (err != ESP_OK) {
        printf("PWM initialization unsuccessful with err code %s\n", esp_err_to_name(err));
        return err;
    }

    return ESP_OK;
}

static void gpio_task_example(void *arg)
{
    (void)arg; /* task created with arg NULL */
    bool rly_state = false;
    uint32_t pin;
    for (;;) {
        if (io_wait_for_event(PIN_INTR.pin, &pin, portMAX_DELAY)) {
            vTaskDelay(pdMS_TO_TICKS(BTN_DBNC_MS));
            /* Drain the queue of events that occurred during the debounce period. xQueueReset would do this, but the
               queue handle is not exposed. */
            while (io_wait_for_event(PIN_INTR.pin, &pin, 0)) {
            }
            /* After the debounce, the level should be the desired one for the action */
            if (io_get_level(&PIN_INTR) == 1) {
                rly_state = !rly_state;
                io_set_level(&PIN_RLY1, rly_state ? 1 : 0);
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

// ESP_IDF defines main elsewhere. The application is expected to be named
// app_main
extern "C" void app_main(void)
{
    if (mcu_init() != ESP_OK) {
        printf("mcu_init failed, exit application \n");
        return;
    }
    io_selftest();

    xTaskCreate(gpio_task_example, "gpio_task_example", 2048, NULL, 10, NULL);
    // superloop
    while (1) {
        for (uint32_t d = 0; d <= 1024; d += 16) {
            pwm_led_set_duty(&PIN_PWM_LED, d);
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        for (int32_t d = 1024; d >= 0; d -= 16) {
            pwm_led_set_duty(&PIN_PWM_LED, (uint32_t)d);
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}
