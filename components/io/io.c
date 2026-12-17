#include "io.h"
#include "esp_private/esp_gpio_reserve.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "soc/gpio_struct.h"
#include "esp_log.h"
#include "esp_check.h"

static const char *TAG = "io";
static QueueHandle_t io_evt_queues[SOC_GPIO_PIN_COUNT] = {NULL};
static gpio_isr_handle_t io_isr_handl = NULL;
static bool io_isr_registered = false;
static uint8_t s_pin_owner[SOC_GPIO_PIN_COUNT];
static portMUX_TYPE s_io_lock = portMUX_INITIALIZER_UNLOCKED;

esp_err_t io_init(void)
{
    esp_err_t err = ESP_OK;
    for (int pin = 0; pin < GPIO_NUM_MAX; pin++) {
        if (!GPIO_IS_VALID_GPIO(pin) || ((1ULL << pin) & IO_INIT_RESERVED_MASK)) {
            continue; // Only reset pins, which are available and can be reset safely
        }
        if (esp_gpio_is_reserved(1ULL << pin)) {
            // Pin is claimed by another IDF component (or already by io). gpio_reset_pin would revoke that claim.
            continue;
        }

        err = gpio_reset_pin((gpio_num_t)pin);
        ESP_RETURN_ON_ERROR(err, TAG, "Reset of pin %d failed", (gpio_num_t)pin);
    }

    return ESP_OK;
}

/*
TODO: Implement alternate use modes for pins (ADC, INTR, RTC)
*/
esp_err_t io_cfg(const io_config_s *config)
{
    esp_err_t err = ESP_OK;
    esp_err_t ret = ESP_OK; /*Necessary for ESP_GOTO_ON_ERROR*/
    ESP_RETURN_ON_FALSE(config != NULL, ESP_ERR_INVALID_ARG, TAG, "IO config is NULL");
    ESP_RETURN_ON_FALSE(GPIO_IS_VALID_GPIO(config->pin), ESP_ERR_INVALID_ARG, TAG, "Pin %d is not a valid GPIO",
                        config->pin);
    ESP_RETURN_ON_FALSE(!((1ULL << config->pin) & IO_CFG_RESERVED_MASK), ESP_ERR_NOT_SUPPORTED, TAG,
                        "Pin %d is reserved (JTAG, UART, SPI, Strapping)", config->pin);
    ESP_RETURN_ON_FALSE(!(((1ULL << config->pin) & IO_INPUT_ONLY) && (config->mode & GPIO_MODE_DEF_OUTPUT)),
                        ESP_ERR_INVALID_ARG, TAG, "Pin %d is input only but shall be configured as output",
                        config->pin);
    ESP_RETURN_ON_FALSE(
        config->intr_type == GPIO_INTR_DISABLE, ESP_ERR_INVALID_ARG, TAG,
        "io_cfg() should not be called directly, if pin interrupt is enable. Use io_configure_pin_interrupt instead");
    ESP_RETURN_ON_FALSE(io_evt_queues[config->pin] == NULL, ESP_ERR_INVALID_STATE, TAG,
                        "Pin already has an event queue. Deconfigure first before reconfigure the pin.");

    bool fresh_pin_claim = (io_get_pin_owner(config->pin) == IO_OWNER_NONE);
    err = io_claim_pin(config->pin, config->owner);
    ESP_RETURN_ON_ERROR(err, TAG, "Claim of pin %d was not successful with ERROR: %s", config->pin,
                        esp_err_to_name(err));

    err = gpio_reset_pin(config->pin); // reset pin to defined state
    ESP_GOTO_ON_ERROR(err, fail, TAG, "Reset of pin %d to default state not successful during pin configuration",
                      config->pin);

    esp_gpio_reserve(1ULL << config->pin);

    err = gpio_set_direction(config->pin, config->mode); // set the desired direction of the pin
    ESP_GOTO_ON_ERROR(err, fail, TAG, "Set pin mode %d on pin %d not successful", config->mode, config->pin);

    // configure pull up/down resistors
    if (config->pull_up && config->pull_down) {
        err = gpio_set_pull_mode(config->pin, GPIO_PULLUP_PULLDOWN);
    } else if (config->pull_up) {
        err = gpio_set_pull_mode(config->pin, GPIO_PULLUP_ONLY);
    } else if (config->pull_down) {
        err = gpio_set_pull_mode(config->pin, GPIO_PULLDOWN_ONLY);
    } else {
        err = gpio_set_pull_mode(config->pin, GPIO_FLOATING);
    }
    ESP_GOTO_ON_ERROR(err, fail, TAG, "Configure pull up/down mode on pin %d not successful", config->pin);

    return ESP_OK;

fail:
    if (fresh_pin_claim) {
        io_release_pin(config->pin, config->owner); /* resets + clears table */
    } else {
        gpio_reset_pin(config->pin); /* defined state, claim stays with owner */
        esp_gpio_reserve(1ULL << config->pin);
    }
    return ret;
}

esp_err_t io_claim_pin(gpio_num_t pin, io_owner_e owner)
{
    ESP_RETURN_ON_FALSE(GPIO_IS_VALID_GPIO(pin), ESP_ERR_INVALID_ARG, TAG, "Pin %d does not exist", pin);
    ESP_RETURN_ON_FALSE(owner != IO_OWNER_NONE && owner != IO_OWNER_UNKNOWN_USER, ESP_ERR_INVALID_ARG, TAG,
                        "Owner must be set to the correct module");
    ESP_RETURN_ON_FALSE(!((1ULL << pin) & IO_CFG_RESERVED_MASK), ESP_ERR_NOT_SUPPORTED, TAG,
                        "Pin %d is reserved (UART, SPI flash, JTAG, Strapping)", pin);

    esp_err_t err = ESP_OK;
    uint64_t bit_mask = 1ULL << pin;
    /* esp_gpio_reserve() sets the bit and returns the mask as it was BEFORE the call.
    If our bit was already set, someone else owns the pin. Do not revoke in that case,
    otherwise we would release the other owner's claim.
    Use spinlock to prevent other components from changing the configuration while we are
    checking it*/
    portENTER_CRITICAL(&s_io_lock);
    if (s_pin_owner[pin] == owner) {
        err = ESP_OK; /*Reconfigure pin by same owner*/
    } else if (s_pin_owner[pin] != IO_OWNER_NONE) {
        err = ESP_ERR_INVALID_STATE; /*Other io owner*/
    } else if (esp_gpio_reserve(bit_mask) & bit_mask) {
        err = ESP_ERR_INVALID_STATE; /*Unknown IDF claim, do not revoke*/
    } else {
        s_pin_owner[pin] = owner; /*pin is new configured by owner*/
    }
    portEXIT_CRITICAL(&s_io_lock);

    ESP_RETURN_ON_ERROR(
        err, TAG, "Claim of pin %d failed. Possible reasons: Pin is already owned by other module or unknown owner.",
        pin);
    return ESP_OK;
}

esp_err_t io_release_pin(gpio_num_t pin, io_owner_e owner)
{
    esp_err_t err = ESP_OK;
    io_owner_e stored_owner;
    ESP_RETURN_ON_FALSE(GPIO_IS_VALID_GPIO(pin), ESP_ERR_INVALID_ARG, TAG, "Pin %d does not exist", pin);
    ESP_RETURN_ON_FALSE(owner != IO_OWNER_NONE && owner != IO_OWNER_UNKNOWN_USER, ESP_ERR_INVALID_ARG, TAG,
                        "Owner must be set to the correct module");
    ESP_RETURN_ON_FALSE(!((1ULL << pin) & IO_CFG_RESERVED_MASK), ESP_ERR_NOT_SUPPORTED, TAG,
                        "Pin %d was never claimed by module io, do NOT touch!", pin);

    portENTER_CRITICAL(&s_io_lock);
    stored_owner = s_pin_owner[pin];
    portEXIT_CRITICAL(&s_io_lock);
    ESP_RETURN_ON_FALSE(stored_owner == owner, ESP_ERR_INVALID_STATE, TAG,
                        "Attempt to release pin %d owned by %d through %d", pin, stored_owner, owner);

    err = gpio_reset_pin(pin); /*Also revokes the pin*/
    ESP_RETURN_ON_ERROR(err, TAG, "Reset of pin %d failed with ERROR: %s", pin, esp_err_to_name(err));

    portENTER_CRITICAL(&s_io_lock);
    s_pin_owner[pin] = IO_OWNER_NONE;
    portEXIT_CRITICAL(&s_io_lock);

    return ESP_OK;
}

io_owner_e io_get_pin_owner(gpio_num_t pin)
{
    io_owner_e owner = IO_OWNER_NONE;
    if (!GPIO_IS_VALID_GPIO(pin)) {
        return IO_OWNER_UNKNOWN_USER;
    }
    owner = s_pin_owner[pin];
    if (owner != IO_OWNER_NONE) {
        return owner;
    }
    if (esp_gpio_is_reserved(1ULL << pin)) {
        return IO_OWNER_UNKNOWN_USER; /* Pin was reserved by an unknown component*/
    }

    return IO_OWNER_NONE;
}

esp_err_t io_set_level(const io_config_s *config, uint8_t gpio_state)
{
    ESP_RETURN_ON_FALSE(config != NULL, ESP_ERR_INVALID_ARG, TAG, "IO config is NULL");
    ESP_RETURN_ON_FALSE(GPIO_IS_VALID_OUTPUT_GPIO(config->pin) && (config->mode & GPIO_MODE_DEF_OUTPUT),
                        ESP_ERR_INVALID_ARG, TAG, "Pin %d is not a valid output pin, or not configured as output.",
                        config->pin);
    ESP_RETURN_ON_FALSE(config->owner != IO_OWNER_NONE && config->owner != IO_OWNER_UNKNOWN_USER, ESP_ERR_INVALID_ARG,
                        TAG, "Output level must only be set by the owner of the pin");
    ESP_RETURN_ON_FALSE(s_pin_owner[config->pin] == config->owner, ESP_ERR_INVALID_STATE, TAG,
                        "Module %d attempts to change output level of pin %d owned by module %d", config->owner,
                        config->pin, s_pin_owner[config->pin]);

    return gpio_set_level(config->pin, gpio_state);
}

int8_t io_get_level(const io_config_s *config)
{
    /*
      Note: get level reads the input buffer. On a pin without input enabled it always returns 0.
      Since the return value is either 0 or 1 on a gpio pin (NOT an ADC pin),
      INT8_MAX is used as error value if the pin has no input enabled.
      Check the INPUT bit directly: GPIO_MODE_DEF_DISABLE is 0, so masking with it never matches,
      and INPUT_OUTPUT(_OD) has the output bit set but can still be read.
    */

    if (config == NULL || !GPIO_IS_VALID_GPIO(config->pin) || !(config->mode & GPIO_MODE_DEF_INPUT)) {
        return INT8_MAX;
    }
    return (int8_t)gpio_get_level(config->pin);
}

static void IRAM_ATTR io_global_isr(void *arg)
{
    (void)arg; /* registered with arg NULL, not needed */
    /*
      uint32_t status         GPIO0~31 interrupt status
      uint32_t status_w1ts;   GPIO0~31 interrupt status write 1 to set
      uint32_t status_w1tc;   GPIO0~31 interrupt status write 1 to clear
    */

    uint32_t st0 = GPIO.status;          /* Statusregister for GPIO 0 .. 31 */
    uint32_t st1 = GPIO.status1.intr_st; /* Statusregister for GPIO 32 .. 39 */

    GPIO.status_w1tc =
        st0; /* clear the interrupt. NOTE: If the interrupt is of type level, it must be cleared after the isr: TODO*/
    GPIO.status1_w1tc.intr_st = st1;

    /* Flag for an immediate context switch, if a higher priority task than the current one gets unblocked during the
       interrupt. */
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    while (st0) {
        uint32_t pin = __builtin_ctz(st0);
        if (pin < SOC_GPIO_PIN_COUNT && io_evt_queues[pin] != NULL) {
            /* Send the pin number to the end of the pin's queue. Items are copied by value, so they should be small.
               &xHigherPriorityTaskWoken is set to pdTRUE if this unblocks a higher priority task. */
            xQueueSendFromISR(io_evt_queues[pin], &pin, &xHigherPriorityTaskWoken);
        }
        /* Clears the rightmost set bit in every iteration (Brian Kernighan). Only #set-bits iterations needed. */
        st0 &= st0 - 1;
    }

    while (st1) {
        uint32_t pin = 32 + __builtin_ctz(st1);
        if (pin < SOC_GPIO_PIN_COUNT && io_evt_queues[pin] != NULL) {
            /* Send the pin number to the end of the pin's queue. Items are copied by value, so they should be small.
               &xHigherPriorityTaskWoken is set to pdTRUE if this unblocks a higher priority task. */
            xQueueSendFromISR(io_evt_queues[pin], &pin, &xHigherPriorityTaskWoken);
        }
        /* Clears the rightmost set bit in every iteration (Brian Kernighan). Only #set-bits iterations needed. */
        st1 &= st1 - 1;
    }

    if (xHigherPriorityTaskWoken) {
        /* Request the yield, if xHigherPriorityTaskWoken became pdTRUE during this interrupt. */
        portYIELD_FROM_ISR();
    }
}

esp_err_t io_configure_pin_interrupt(const io_config_s *config, uint32_t io_evt_queue_length)
{
    ESP_RETURN_ON_FALSE(config != NULL, ESP_ERR_INVALID_ARG, TAG, "IO config is NULL");
    ESP_RETURN_ON_FALSE(GPIO_IS_VALID_GPIO(config->pin), ESP_ERR_INVALID_ARG, TAG, "Pin %d is not a valid GPIO.",
                        config->pin);
    ESP_RETURN_ON_FALSE(config->intr_type != GPIO_INTR_DISABLE, ESP_ERR_INVALID_ARG, TAG,
                        "Pin config for pin %d does not contain a valid interrupt type.", config->pin);
    ESP_RETURN_ON_FALSE(config->mode & GPIO_MODE_DEF_INPUT, ESP_ERR_INVALID_ARG, TAG,
                        "Pin %d must be defined as input for interrupt configuration", config->pin);

    esp_err_t err = ESP_OK;
    esp_err_t ret = ESP_OK; /*Necessary for ESP_GOTO_ON_ERROR*/
    bool queue_created = false;
    io_config_s base_config = *config;
    base_config.intr_type = GPIO_INTR_DISABLE;

    /* Configure the pin. */
    err = io_cfg(&base_config);
    ESP_RETURN_ON_ERROR(err, TAG, "io configuration of interrupt pin %d failed with ERROR: %s", config->pin,
                        esp_err_to_name(err));

    /* Register ISR if not already done */
    if (!io_isr_registered) {
        err = gpio_isr_register(io_global_isr, NULL, ESP_INTR_FLAG_IRAM, &io_isr_handl);
        ESP_GOTO_ON_ERROR(err, fail, TAG, "Registration of isr for pin %d failed with ERROR: %s", config->pin,
                          esp_err_to_name(err));
        io_isr_registered = true;
    }

    /* Instantiate queue for this pin interrupt. */
    if (io_evt_queues[config->pin] ==
        NULL) { /* NOTE: after a successful io_cfg(), io_evt_queue is always NULL. Defensive check only*/
        io_evt_queues[config->pin] = xQueueCreate(io_evt_queue_length, sizeof(uint32_t));
        if (io_evt_queues[config->pin] == NULL) {
            err = ESP_ERR_NO_MEM;
            ESP_GOTO_ON_ERROR(err, fail, TAG,
                              "Creation of event queue for pin interrupt of pin %d failed with ERROR: %s", config->pin,
                              esp_err_to_name(err));
        }
        queue_created = true;
    }

    // configure interrupts
    err = gpio_set_intr_type(config->pin, config->intr_type);
    ESP_GOTO_ON_ERROR(err, fail, TAG,
                      "Configuration of pin interrupt for pin %d failed while setting interrupt type with ERROR: %s",
                      config->pin, esp_err_to_name(err));
    err = gpio_intr_enable(config->pin);
    ESP_GOTO_ON_ERROR(err, fail, TAG, "Enable pin interrupt for pin %d failed with ERROR: %s", config->pin,
                      esp_err_to_name(err));

    return ESP_OK;

fail:
    if (queue_created) {
        vQueueDelete(io_evt_queues[config->pin]);
        /* Delete the event queue if the pin configuration failed and the queue was created in this call. */
        io_evt_queues[config->pin] = NULL;
    }
    gpio_set_intr_type(config->pin, GPIO_INTR_DISABLE);
    gpio_intr_disable(config->pin);
    return ret;
}

esp_err_t io_deconfigure_pin_interrupt(const io_config_s *config)
{
    ESP_RETURN_ON_FALSE(config != NULL, ESP_ERR_INVALID_ARG, TAG, "IO config is NULL");
    ESP_RETURN_ON_FALSE(GPIO_IS_VALID_GPIO(config->pin), ESP_ERR_INVALID_ARG, TAG, "Pin %d is not a valid GPIO",
                        config->pin);
    ESP_RETURN_ON_FALSE(io_evt_queues[config->pin] != NULL, ESP_ERR_INVALID_ARG, TAG,
                        "No interrupt configured for pin %d", config->pin);

    esp_err_t err = ESP_OK;
    QueueHandle_t queue_handle = NULL;

    err = io_release_pin(config->pin, config->owner);
    ESP_RETURN_ON_ERROR(err, TAG, "Release of pin %d failed with ERROR: %s", config->pin, esp_err_to_name(err));

    /* TODO: Deleting the queue while a task blocks in io_wait_for_event() on it is UB.
       Possible solution: send a sentinel value (e.g. UINT32_MAX) so waiters can exit
       before the queue is deleted. Needs a way to know that all waiters are gone. */
    queue_handle = io_evt_queues[config->pin];
    io_evt_queues[config->pin] = NULL;
    vQueueDelete(queue_handle);

    /*If interrupt slots scarce, ISR could be deregistered, if no pin interrupt is registered anymore. Needs a mutex at
    configuartion and deconfiguration. Mutex should be created in io_init()
    // check if there are any event queues left. If not, deregister ISR.

    //bool io_evt_queue_reg = pdFALSE;
    for( int i = 0; i < SOC_GPIO_PIN_COUNT; ++ i ) {
      if( io_evt_queues[i] != NULL ) {
        io_evt_queue_reg = pdTRUE;
        break;
      }
    }

    if (!io_evt_queue_reg)
    {
      err = esp_intr_free(io_isr_handl);
      if (err != ESP_OK) return err;
      io_isr_handl = NULL;
      io_isr_registered = false;
    }
    */

    return ESP_OK;
}

bool io_wait_for_event(gpio_num_t pin, uint32_t *p_pin_buffer, TickType_t wait_ticks)
{
    if (!GPIO_IS_VALID_GPIO(pin) || io_evt_queues[pin] == NULL) {
        /* check if queue is registered and a valid pin provided */
        return false;
    }

    return (xQueueReceive(io_evt_queues[pin], p_pin_buffer, wait_ticks) == pdTRUE);
}
