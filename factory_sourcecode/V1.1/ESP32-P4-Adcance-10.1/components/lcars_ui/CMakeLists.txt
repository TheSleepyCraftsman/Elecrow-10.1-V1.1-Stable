# LCARS console UI component (ESP-IDF). The same lcars_ui.c + fonts are
# compiled by simulator/CMakeLists.txt for the desktop simulator.
file(GLOB LCARS_FONTS ${CMAKE_CURRENT_LIST_DIR}/fonts/*.c)

idf_component_register(
    SRCS "lcars_ui.c" "port/lcars_hal_esp.c" ${LCARS_FONTS}
    INCLUDE_DIRS "include"
    REQUIRES lvgl
    PRIV_REQUIRES esp_timer heap)
