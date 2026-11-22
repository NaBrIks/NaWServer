idf_component_register(SRCS main.cpp
    INCLUDE_DIRS .
    PRIV_REQUIRES NaWServer nawfstore esp_event esp_netif esp_wifi nvs_flash esp_timer heap)
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_20)
include("${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/NaWServerJson.cmake")
nawserver_attach_json(${COMPONENT_LIB} bounded)
