idf_component_register(SRCS "pwm_led.c"
                    INCLUDE_DIRS "include"
                    REQUIRES esp_hal_ledc esp_hw_support io esp_driver_gpio)
