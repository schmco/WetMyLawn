idf_component_register(SRCS "test_pwm_led.c"
                       PRIV_REQUIRES unity pwm_led io test_board
                       WHOLE_ARCHIVE)
