idf_component_register(SRCS main.cpp INCLUDE_DIRS . PRIV_REQUIRES NaWServer esp_timer)
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_17)
