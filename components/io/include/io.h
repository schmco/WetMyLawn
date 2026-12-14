/*
 * Custom io wrapper to configure gpio pins as input, output, or interrupt pin.
 * io_init() must be called once at mcu initialization, before any claim.
 * io holds a table containing claimed pins and their owners
 */

#ifndef _IO_H_
#define _IO_H_

#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "soc/gpio_struct.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ESP32_WROOM

static const uint64_t IO_STRAPPING_MASK = 
    (1ULL << 0) | (1ULL << 2) | (1ULL << 5) | (1ULL << 12) | (1ULL << 15); //Strapping Pins

static const uint64_t IO_UART_MASK = 
    (1ULL << 1) | (1ULL << 3); // UART

#ifdef ESP32_WROOM
static const uint64_t IO_SPIFLASH_MASK = 
    (0x3FULL << 6);  // 6-11 SPI flash
#else
static const uint64_t IO_SPIFLASH_MASK = 
    (0x3FULL << 6) | (0x3ULL << 16);  // 6-11 & 16/17 SPI flash
#endif
static const uint64_t IO_JTAG_MASK = 
    (0xFULL << 12);    // 12-15 JTAG

static const uint64_t IO_INIT_RESERVED_MASK = 
    IO_STRAPPING_MASK | IO_UART_MASK | IO_SPIFLASH_MASK | IO_JTAG_MASK;

static const uint64_t IO_CFG_RESERVED_MASK = 
    IO_UART_MASK | IO_SPIFLASH_MASK | IO_JTAG_MASK;   

static const uint64_t IO_INPUT_ONLY = 
    (0x3FULL << 34);    // 34-39 Input Only


typedef enum{
    IO_SELECT_GPIO,
    IO_SELECT_ADC,
    IO_SELECT_RTC,
    IO_SELECT_INTR,
}io_select_e;

typedef enum {
    IO_OWNER_NONE = 0, /* Free GPIO, no registered User*/
    IO_OWNER_UNKNOWN_USER, /*GPIO is used by unknown module*/
    IO_OWNER_APP, /* GPIO use from main / application */
    IO_OWNER_PWM_LED, 
} io_owner_e;

typedef struct {
    gpio_num_t pin;
    gpio_mode_t mode;
    gpio_pulldown_t pull_down;
    gpio_pullup_t pull_up;
    gpio_int_type_t intr_type;
    io_owner_e owner;
}io_config_s;

/**
 * Resets all usable pins to their default state.
 * Skips pins in IO_INIT_RESERVED_MASK and pins already reserved by an IDF component
 * (gpio_reset_pin would revoke that reservation).
 * Must be called once and before any claims happen.
 *
 * @return ESP_OK on success, otherwise the error of gpio_reset_pin
 */
esp_err_t io_init(void);

/**
 * Owner must be set during pin configuration
 * 
 * @return ESP_ERR_INVALID_ARG, If owner == IO_OWNER_NONE or IO_OWNER_UNKNOWN_USER, config NULL, config contains invalid pin, pin is input only but set to output, function is called directly to configure a interrupt pin. 
 *         ESP_ERR_NOT_SUPPORTED, if the pin is not available (e.g. SPI, JTAG etc. )
 *         ESP_ERR_INVALID_STATE, Pin has an event queue registered. Deconfigure pin first!
 */
esp_err_t io_cfg(const io_config_s *config);

/**
 * Sets the output level of a pin configured with io_cfg().
 *
 * @param gpio_state 0 = low, any other value = high
 * @return ESP_OK on success
 *         ESP_ERR_INVALID_ARG if config NULL, pin is not output capable, mode has no output,
 *                             owner == IO_OWNER_NONE or IO_OWNER_UNKNOWN_USER
 *         ESP_ERR_INVALID_STATE if config->owner does not own the pin (not configured or claimed by someone else)
 */
esp_err_t io_set_level(const io_config_s *config, uint8_t gpio_state);

/**
 * Reads the input level of a pin. The pin mode must have input enabled
 * (GPIO_MODE_INPUT, GPIO_MODE_INPUT_OUTPUT, GPIO_MODE_INPUT_OUTPUT_OD).
 *
 * @return 0 or 1 on success
 *         INT8_MAX if config NULL, pin invalid or mode has no input enabled
 */
int8_t io_get_level(const io_config_s *config);

/**
 * Claim a pin for exclusive use by one owner (e.g. a peripheral driver
 * that routes its signal through the GPIO matrix).
 * Uses the IDF-wide GPIO reservation, so claims made by IDF drivers are seen too.
 * Does not configure the pin; the owner does that.
 *
 * @return ESP_OK on success,
 *         ESP_ERR_INVALID_ARG if the pin does not exist, owner == IO_OWNER_NONE or IO_OWNER_UNKNOWN_USER,
 *         ESP_ERR_NOT_SUPPORTED if the pin is in IO_CFG_RESERVED_MASK,
 *         ESP_ERR_INVALID_STATE if the pin is claimed by another owner, claiming it again by the same owner -> ESP_OK,
 */
esp_err_t io_claim_pin(gpio_num_t pin, io_owner_e owner);

/**
 * Release a pin claimed with io_claim_pin().
 * Only the owner of the claim may call this. Does change the pin configuration since release resets the pin.
 * 
 * @return ESP_OK on success
 *         ESP_ERR_INVALID_ARG if the pin does not exist, owner == IO_OWNER_NONE or IO_OWNER_UNKNOWN_USER,
 *         ESP_ERR_INVALID_STATE if owner does not equal the stored owner
 *         ESP_ERR_NOT_SUPPORTED if the pin is in IO_CFG_RESERVED_MASK    
 */
esp_err_t io_release_pin(gpio_num_t pin, io_owner_e owner);

/**
 * @return IO_OWNER_UNKNOWN_USER if the pin is not valid or claimed by a foreign IDF component.
 *         IO_OWNER_NONE if no owner has claimed the pin
 *         IO_OWNER_<owner> for a valid non foreign owner
 */
io_owner_e io_get_pin_owner(gpio_num_t pin);

/**
 * Configures a pin with interrupt and creates its event queue. Registers the global ISR on the first call.
 *
 * NOTE: To reconfigure, first deconfigure with io_deconfigure_pin_interrupt.
 *       If interrupt configuration fails, the pin stays configured as an input without interrupt, holding the claim.
 *       The global ISR stays registered for the lifetime of the program, even after all pins are deconfigured.
 *       The first call must not run concurrently with another call (ISR registration is not protected).
 *       Calling it from one task during init is safe.
 *
 * @return ESP_OK on success
 *         ESP_ERR_INVALID_ARG if config NULL, config contains invalid pin, pin is not set as input, intr_type is set to GPIO_INTR_DISABLE,
 *                             owner == IO_OWNER_NONE or IO_OWNER_UNKNOWN_USER
 *         ESP_ERR_NO_MEM if there is not enough memory for the requested queue length
 *         ESP_ERR_INVALID_STATE if an event queue already exists or another user owns the pin
 *         ESP_ERR_NOT_SUPPORTED if the pin is reserved
 *         ESP_ERR_NOT_FOUND if the ISR registration failed
 */
esp_err_t io_configure_pin_interrupt(const io_config_s *config, uint32_t io_evt_queue_length);

/**
 * Deconfigures a pin with interrupt: releases the pin (resets it, disables the interrupt) and deletes its event queue.
 *
 * NOTE: Deleting the queue while ANY task is blocked in io_wait_for_event() on this pin is undefined behaviour,
 *       regardless of its timeout. The caller must ensure no task waits on this pin.
 *
 * @return ESP_OK on success
 *         ESP_ERR_INVALID_ARG if config NULL, config contains invalid pin, no event queue is registered for this pin,
 *                             owner == IO_OWNER_NONE or IO_OWNER_UNKNOWN_USER
 *         ESP_ERR_INVALID_STATE if config->owner does not own the pin
 */
esp_err_t io_deconfigure_pin_interrupt(const io_config_s *config);

/**
 * Waits for an interrupt event on a pin configured with io_configure_pin_interrupt().
 * Each event carries the pin number.
 *
 * @param pin          pin to wait on
 * @param p_pin_buffer receives the pin number of the event
 * @param wait_ticks   max time to block (0 = poll, portMAX_DELAY = wait forever)
 * @return true if an event was received
 *         false on timeout, invalid pin, or no interrupt configured for this pin
 * NOTE: Must not be used while another task deconfigures this pin (see io_deconfigure_pin_interrupt).
 */
bool io_wait_for_event(gpio_num_t pin, uint32_t *p_pin_buffer, TickType_t wait_ticks);

#ifdef __cplusplus
}
#endif

#endif /* _IO_H_ */