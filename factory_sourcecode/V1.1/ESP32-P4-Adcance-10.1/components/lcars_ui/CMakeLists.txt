# LCARS console UI component (ESP-IDF). The same lcars_ui.c, lcars_ha_model.c
# and fonts are compiled by simulator/CMakeLists.txt for the desktop simulator.
file(GLOB LCARS_FONTS ${CMAKE_CURRENT_LIST_DIR}/fonts/*.c)

idf_component_register(
    SRCS "lcars_ui.c" "lcars_ha_model.c" "port/lcars_hal_esp.c" "port/lcars_ha_esp.c" ${LCARS_FONTS}
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "port"
    REQUIRES lvgl
    PRIV_REQUIRES esp_timer heap esp_wifi esp_netif esp_event tcp_transport json)
