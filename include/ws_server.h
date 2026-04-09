#ifndef WS_SERVER_H
#define WS_SERVER_H

/**
 * @file ws_server.h
 * @brief WebSocket Server Module Header File
 */


// =============================
// Header Files 
// =============================

    /* --- General --- */
    #include "freertos/FreeRTOS.h"
    #include "esp_log.h"
    #include "esp_err.h"
    #include <stddef.h>

    /* --- ADC --- */
    // #include "adc.h"

    /* --- Decoupling Queue --- */
    #include "freertos/queue.h"

    /* --- WS_Server --- */
    #include <stddef.h>

// =============================
// Application Log Tag
// =============================
   
    #define WS_SERVER_TAG "WS_SERVER"   // ESP_LOGI (Info) and ESP_LOGE (Error) log tag for WS Server Module


// =============================
// Main Functions: Public APIs
// =============================


    /* WS Server Application Initialization */
    /** 
    * @brief Function to start the WS Server Application (HTTP/WebSocket) on port 80 -> ws_server.c 
    * @return ESP_OK on success.
    * @return ESP_FAIL if the server could not be started.
    */
    esp_err_t ws_server_start(void);


    /* ADC-to-WebSocket Decoupling Interface (Transition Point) */
    /** 
    * @brief Function to pass the FreeRTOS queue handle from main.c to ws_server.c, 
    * enabling the WS Server to pull eeg_frame_t data from the ADC module through this shared queue 
    * without a direct dependency on the ADC implementation.
    * @return None
    */
    void ws_server_pull_out_queue(QueueHandle_t queue);


    /* FreeRTOS Task: Broadcast */
    /** 
    * @brief Function to broadcast a text frame containing the latest EEG sample data to all connected WebSocket clients.
    * @return None
    */
    void ws_broadcast(void *arg);


    /* Optional: WebSocket Event Handler for incoming messages */
    /**
    * @brief Stop the HTTP/WebSocket server and free all resources.
    *
    * @return ESP_OK on success.
    */
    esp_err_t ws_server_stop(void);


#endif // WS_SERVER_H
