

    /* --- General --- */
    #include "freertos/FreeRTOS.h"
    #include "freertos/task.h"
    #include "esp_log.h"
    #include "esp_err.h"
    #include <string.h>
    #include <stdlib.h>
    #include <stdio.h>              /* snprintf */

    /* --- ADC --- */
    #include "adc.h"

    /* --- Decoupling Queue --- */
    #include "freertos/queue.h"

    /* --- FreeRTOS Semaphore --- */
    #include "freertos/semphr.h"

    /* --- HTTP Server: WebSocket --- */
    #include "esp_http_server.h"
    #include "ws_server.h"

// =============================
// File-scope Application Log Tag
// ============================= 

    static const char *TAG = "WS_SERVER";

// =============================
// Private (File-scope) Globals 
// =============================

    #define MAX_WS_CLIENTS 4    /* Maximum number of concurrent WebSocket clients */
    int client_fds[MAX_WS_CLIENTS];

// =============================
// WebSockets Server Globals Handles Definition (for Module Ownership)
// =============================

    static httpd_handle_t server_handler = NULL;  // WebSocket Driver Handle
    static QueueHandle_t adc_ws_decoupleQueueHandle = NULL;          // Queue received from ADC module


// =============================
// Internal Types
// =============================
/* -------------------------------------------------------------------------
 * Async Send Context
 * Heap-allocated per-client per-broadcast. Carries everything httpd_queue_work
 * needs to execute the actual frame send inside the HTTP server task.
 * ------------------------------------------------------------------------- */
    typedef struct {
        httpd_handle_t hd;
        int fd;
        uint8_t *payload;
        size_t len;
    } ws_async_ctx_t;

// =============================
// Internal Functions
// =============================

    /* Internal Async Delivery Callback Function */
    /** 
    * @brief This function handles the "Deliver" stage. It takes a heap-allocated context, 
    * transmits the packet to a specific client, and critically, frees the payload 
    * and context memory after the attempt. 
    * @param arg Pointer to a ws_async_ctx_t structure containing the server handle, FD, and payload.
    * @note This is the thread-safe point of delivery; it owns and destroys the 'arg' memory.
    */
    static void ws_deliver_frame_cb(void *arg) {

        ws_async_ctx_t *ctx = (ws_async_ctx_t *)arg;

        httpd_ws_frame_t ws_pkt = {
            .payload = ctx->payload,
            .len     = ctx->len,
            .type    = HTTPD_WS_TYPE_TEXT,
        };

        esp_err_t ret = httpd_ws_send_frame_async(ctx->hd, ctx->fd, &ws_pkt);

        if (ret != ESP_OK) {
            /* Client likely disconnected — not fatal, just log at debug level. */
            ESP_LOGD(TAG, "Send failed for fd=%d: %s", ctx->fd, esp_err_to_name(ret));
        }

        free(ctx->payload);
        free(ctx);

    }

    /* --- Internal Broadcast Dispatcher --- */
    /** * @brief Scans active sockets and dispatches a payload to all verified WebSocket clients.
    * * This function orchestrates the "Deliver" stage. It retrieves the current list of 
    * open file descriptors (FDs) from the server engine, filters for those that have 
    * successfully completed the WebSocket handshake, and queues an async delivery for each.
    * * @param buffer The string payload (JSON) to be sent to clients.
    * @param len    The length of the buffer.
    */
    static void ws_dispatch_to_all(const char* buffer, size_t len) {

        if (!server_handler) return;

        size_t clients = MAX_WS_CLIENTS;
        int fds[MAX_WS_CLIENTS];

        // Get list of all open sockets
        if (httpd_get_client_list(server_handler, &clients, fds) == ESP_OK) {
            for (size_t i = 0; i < clients; i++) {
                // Only send to sockets that have completed the WebSocket handshake
                if (httpd_ws_get_fd_info(server_handler, fds[i]) == HTTPD_WS_CLIENT_WEBSOCKET) {
                    
                    ws_async_ctx_t *ctx = malloc(sizeof(ws_async_ctx_t));

                    if (ctx) {
                        ctx->hd = server_handler;
                        ctx->fd = fds[i];
                        ctx->payload = (uint8_t *)strdup(buffer);
                        ctx->len = len;

                        // Queue the work to the HTTP server thread
                        if (httpd_queue_work(server_handler, ws_deliver_frame_cb, ctx) != ESP_OK) {
                            free(ctx->payload);
                            free(ctx);
                        }
                    }
                }
            }
        }
    }


    /* --- Internal WebSocket URI Handler --- */
    /**
    * @brief Handles incoming WebSocket events, including the initial handshake and data frames.
    *
    * This function is the gateway for the "/" URI. It serves two primary roles:
    * 1. **Handshake**: When a client first connects via HTTP GET, it validates the 
    * upgrade to a WebSocket connection.
    * 2. **Maintenance**: For an established tunnel, it receives and "drains" any 
    * incoming frames from the client (such as browser keep-alives or pings). 
    * This ensures the server's internal buffers do not overflow, as this 
    * application is designed for one-way (ESP-to-Browser) streaming.
    *
    * @param req Pointer to the HTTP request structure.
    * @return 
    * - ESP_OK: Handshake or frame processing successful.
    * - ESP_FAIL/Error: Connection should be closed.
    */
    static esp_err_t ws_handler(httpd_req_t *req) {

        if (req->method == HTTP_GET) {
            ESP_LOGI(TAG, "WebSocket client connected, fd=%d",
                        httpd_req_to_sockfd(req));
            return ESP_OK;
        }

        // This handles any incoming data from the browser (e.g. pings/keepalives)
        httpd_ws_frame_t ws_pkt = {0};
        esp_err_t ret = httpd_ws_recv_frame(req, &ws_pkt, 0);
        if (ret != ESP_OK) {
            return ret;
        }

        // We simply consume the frame to keep the buffer clean
        if (ws_pkt.len > 0) {
            uint8_t *buf = malloc(ws_pkt.len + 1);
            ws_pkt.payload = buf;
            httpd_ws_recv_frame(req, &ws_pkt, ws_pkt.len);
            free(buf);
        }
        return ESP_OK;

    }



// =============================
// Main Functions: Public APIs
// =============================


    /* --- STEP 1: Start WebSocket Server (Allocation) --- */
    /**
    * @brief Initializes and starts the HTTP/WebSocket server engine.
    * * This function allocates the server handle, configures the maximum allowable
    * simultaneous sockets, and registers the global URI handler for WebSocket 
    * communication. Once successful, the server background task is spawned.
    * * @return 
    * - ESP_OK: Server started and URI handler registered successfully.
    * - ESP_FAIL: Failed to allocate or start the server engine.
    */
    esp_err_t ws_server_start(void) {

        /* ---> Define the Server Configuration (Blueprint) */
        httpd_config_t config = HTTPD_DEFAULT_CONFIG();
        config.max_open_sockets = MAX_WS_CLIENTS + 1;

        /* ---> Initialize the HTTP Server Driver */
        esp_err_t ret = httpd_start(&server_handler, &config);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Failed to start HTTP server: %s", esp_err_to_name(ret));
            return ESP_FAIL;
        }

        /* ---> Register the WebSocket URI Handler Rule */
        static const httpd_uri_t ws_uri = {
            .uri          = "/",
            .method       = HTTP_GET,
            .handler      = ws_handler,
            .is_websocket = true, // Enables handshake logic
        };

        ESP_ERROR_CHECK(httpd_register_uri_handler(server_handler, &ws_uri));

        ESP_LOGI(TAG, "WebSocket server started on port %d", config.server_port);
        return ESP_OK;

    }

    /* --- Decoupling Queue Registration --- */
    /**
    * @brief Function to Register the Decoupling Queue handle from main.c to the WebSocket module. 
    * * Allows the WS module to "pull" processed EEG frames from the main 
    * system pipeline. This should be called after the queue is created 
    * in main.c but before the broadcast task is started.
    * * @param queue The handle to the pre-initialized EEG frame queue.
    */
    void ws_server_pull_out_queue(QueueHandle_t queue) {

        adc_ws_decoupleQueueHandle = queue;
        ESP_LOGI(TAG, "Decoupling Queue handle registered in the WS Server Module");

    }

    /* --- The Broadcast Task Loop --- */
    /**
    * @brief FreeRTOS Task: The bridge between the ADC Pipeline and the Network.
    * * This task runs in a continuous loop:
    * 1. **Receive**: Waits indefinitely for a new EEG frame from the queue.
    * 2. **Translate**: Serializes the raw struct into a compact JSON string.
    * 3. **Deliver**: Dispatches the string to all connected WebSocket clients.
    * * @param arg Unused task parameters.
    */
    void ws_broadcast(void *arg) {
        
        eeg_frame_t frame;
        char buf[64];           // Temporary buffer for JSON string

        ESP_LOGI(TAG, "WebSocket broadcast task started");

        while (1) {

            if (xQueueReceive(adc_ws_decoupleQueueHandle, &frame, portMAX_DELAY) == pdTRUE) {

                // **Translate**: Convert to compact JSON object
                int len = snprintf(buf, sizeof(buf),
                            "{\"v\":%d,\"b\":%lu,\"s\":%d}",
                            frame.filtered_value,
                            (unsigned long)frame.blink_count,
                            (int)frame.cognitive_state);

                // **Deliver**: Push to all connected clients
                ws_dispatch_to_all(buf, (size_t)len);

            }
        }
    }

    /* --- Cleanup and Shutdown --- */
    /**
    * @brief Gracefully stops the WebSocket server and releases resources.
    * * Stops the background server task and clears the global server handle
    * to prevent accidental use of stale memory.
    * * @return 
    * - ESP_OK: Server stopped successfully.
    * - ESP_ERR_INVALID_STATE: Server was not running.
    */
    esp_err_t ws_server_stop(void){
        if (server_handler == NULL) return ESP_ERR_INVALID_STATE;
        esp_err_t ret = httpd_stop(server_handler);
        server_handler = NULL;
        return ret;
    }

