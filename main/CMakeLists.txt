set(uac2 "${CMAKE_CURRENT_LIST_DIR}/../vendor/usb_host_uac2")
idf_component_register(SRCS "main.c" "gate.c" "network.c" "config.c" "session.c" "uplink.c" "beacon.c"
                       "route.c" "modem.c" "gateway.c" "profile.c" "station.c" "kiss.c" "kiss_tcp.c" "radio.c" "admin.c" "panel_cert.c"
                       "${uac2}/uac2_desc.c" "${uac2}/uac2_host.c"
                       EMBED_TXTFILES "index.html"
                       EMBED_FILES "leaflet.js.gz" "leaflet.css.gz"
                       INCLUDE_DIRS "." "${uac2}/include"
                       PRIV_REQUIRES usb esp_timer esp_ringbuf esp_wifi esp_event
                                     esp_netif nvs_flash esp_driver_uart esp_driver_rmt esp_driver_tsens lwip
                                     esp_https_server app_update mbedtls)
target_compile_definitions(${COMPONENT_LIB} PRIVATE CONFIG_UAC2_CTRL_XFER_TIMEOUT_MS=250)
