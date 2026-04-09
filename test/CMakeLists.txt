idf_component_register(
    SRCS "test_ws_server.c" "test_adc.c"
    SRC_DIRS "."
    INCLUDE_DIRS "."
    REQUIRES unity adc
)
