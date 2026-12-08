idf_component_register(SRCS main.cpp INCLUDE_DIRS . ../../minimal/main
    PRIV_REQUIRES NaWServer nawfstore esp_wifi esp_event esp_netif nvs_flash)

target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_20)
