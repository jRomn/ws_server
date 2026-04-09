idf_component_register(
    SRCS "ws_server.c"
    INCLUDE_DIRS "include"
    REQUIRES 
        adc
        esp_http_server 
        log 
        cjson 
        freertos 
        esp_event 
        esp_netif 
        esp_wifi
        
)
