#include "io.h"

/* Pin Configurations for test purposes*/
static io_config_s PIN_LED1 = {GPIO_NUM_23,         GPIO_MODE_OUTPUT,  GPIO_PULLDOWN_DISABLE,
                               GPIO_PULLUP_DISABLE, GPIO_INTR_DISABLE, IO_OWNER_APP};

static io_config_s PIN_INTR = {GPIO_NUM_18,        GPIO_MODE_INPUT,   GPIO_PULLDOWN_DISABLE,
                               GPIO_PULLUP_ENABLE, GPIO_INTR_POSEDGE, IO_OWNER_APP};

static io_config_s PIN_RLY1 = {GPIO_NUM_32,         GPIO_MODE_OUTPUT,  GPIO_PULLDOWN_DISABLE,
                               GPIO_PULLUP_DISABLE, GPIO_INTR_DISABLE, IO_OWNER_APP};
static io_config_s PIN_RLY2 = {GPIO_NUM_33,         GPIO_MODE_OUTPUT,  GPIO_PULLDOWN_DISABLE,
                               GPIO_PULLUP_DISABLE, GPIO_INTR_DISABLE, IO_OWNER_APP};
static io_config_s PIN_RLY3 = {GPIO_NUM_25,         GPIO_MODE_OUTPUT,  GPIO_PULLDOWN_DISABLE,
                               GPIO_PULLUP_DISABLE, GPIO_INTR_DISABLE, IO_OWNER_APP};
static io_config_s PIN_RLY4 = {GPIO_NUM_26,         GPIO_MODE_OUTPUT,  GPIO_PULLDOWN_DISABLE,
                               GPIO_PULLUP_DISABLE, GPIO_INTR_DISABLE, IO_OWNER_APP};

/*TODO: Check and Check bool should be implementet as utility functions imported with a header file from test_app*/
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

esp_err_t io_test_start_cfg()
{

}

esp_err_t io_test_cleanup()
{
    
}

esp_err_t io_test_ownership()
{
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
}

esp_err_t io_test_arguments()
{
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
}

esp_err_t io_test_interrupt_cfg()
{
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
}

esp_err_t io_test_pin_level()
{
    /* get_level fix */
    check("get_level on output pin -> INT8_MAX", io_get_level(&PIN_LED1), INT8_MAX);
    check("get_level on pulled-up input 18 -> 1", io_get_level(&PIN_INTR), 1);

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
}

esp_err_t io_test_relay_outputs()
{
    /* Relays: each one clicks on and off */
    const io_config_s *const relays[] = {&PIN_RLY1, &PIN_RLY2, &PIN_RLY3, &PIN_RLY4};
    for (int i = 0; i < 4; i++) {
        check("relay on", io_set_level(relays[i], 1), ESP_OK);
        vTaskDelay(pdMS_TO_TICKS(500));
        check("relay off", io_set_level(relays[i], 0), ESP_OK);
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

esp_err_t io_test_all()
{

}

static int s_test_fail = 0;


static void io_selftest(void)
{
    printf("---- io self-test ----\n");





    check("Release PIN_LED1 (GPIO23 from OWNER_APP)", io_release_pin(PIN_LED1.pin, IO_OWNER_APP), ESP_OK);
}