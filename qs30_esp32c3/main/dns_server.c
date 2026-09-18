#include "dns_server.h"

#include <errno.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

#define DNS_PORT 53
#define DNS_BUFFER_SIZE 512

static const char *TAG = "dns";
static TaskHandle_t s_task;

static int make_reply(const uint8_t *request, int request_len, uint8_t *reply, size_t reply_size)
{
    if (request_len < 12 || request_len > (int)reply_size) {
        return -1;
    }
    memcpy(reply, request, request_len);
    uint16_t questions = ((uint16_t)request[4] << 8) | request[5];
    if (questions == 0) {
        return -1;
    }

    int offset = 12;
    for (uint16_t q = 0; q < questions; ++q) {
        int labels = 0;
        while (offset < request_len && request[offset] != 0 && labels++ < 128) {
            uint8_t label_len = request[offset];
            if ((label_len & 0xc0) != 0 || label_len > 63 || offset + label_len + 1 >= request_len) {
                return -1;
            }
            offset += label_len + 1;
        }
        if (offset + 5 > request_len || request[offset] != 0) {
            return -1;
        }
        offset += 1 + 4; /* zero terminator, QTYPE and QCLASS */
    }

    /* Answer all A questions with 192.168.4.1. */
    uint16_t answer_count = 0;
    int question_offset = 12;
    for (uint16_t q = 0; q < questions; ++q) {
        int cursor = question_offset;
        while (cursor < request_len && request[cursor] != 0) {
            cursor += request[cursor] + 1;
        }
        if (cursor + 5 > request_len) {
            return -1;
        }
        uint16_t type = ((uint16_t)request[cursor + 1] << 8) | request[cursor + 2];
        uint16_t class_code = ((uint16_t)request[cursor + 3] << 8) | request[cursor + 4];
        if (type == 1 && class_code == 1) {
            answer_count++;
        }
        question_offset = cursor + 5;
    }

    int reply_len = offset;
    for (uint16_t q = 0; q < questions; ++q) {
        int cursor = 12;
        for (uint16_t prior = 0; prior < q; ++prior) {
            while (cursor < request_len && request[cursor] != 0) {
                cursor += request[cursor] + 1;
            }
            cursor += 5;
        }
        while (cursor < request_len && request[cursor] != 0) {
            cursor += request[cursor] + 1;
        }
        if (cursor + 5 > request_len) {
            return -1;
        }
        uint16_t type = ((uint16_t)request[cursor + 1] << 8) | request[cursor + 2];
        uint16_t class_code = ((uint16_t)request[cursor + 3] << 8) | request[cursor + 4];
        if (type == 1 && class_code == 1) {
            if (reply_len + 16 > (int)reply_size) {
                return -1;
            }
            reply[reply_len++] = 0xc0;
            reply[reply_len++] = 0x0c;
            reply[reply_len++] = 0;
            reply[reply_len++] = 1; /* A */
            reply[reply_len++] = 0;
            reply[reply_len++] = 1; /* IN */
            reply[reply_len++] = 0;
            reply[reply_len++] = 0;
            reply[reply_len++] = 0;
            reply[reply_len++] = 30; /* TTL */
            reply[reply_len++] = 0;
            reply[reply_len++] = 4;
            reply[reply_len++] = 192;
            reply[reply_len++] = 168;
            reply[reply_len++] = 4;
            reply[reply_len++] = 1;
        }
    }

    reply[2] |= 0x80; /* response */
    reply[3] = (reply[3] & 0x0f) | 0x80; /* recursion available, preserve RD */
    reply[6] = (uint8_t)(answer_count >> 8);
    reply[7] = (uint8_t)answer_count;
    reply[8] = reply[9] = reply[10] = reply[11] = 0;
    return reply_len;
}

static void dns_task(void *argument)
{
    (void)argument;
    int socket_fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (socket_fd < 0) {
        ESP_LOGE(TAG, "socket failed: errno=%d", errno);
        vTaskDelete(NULL);
        return;
    }
    struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_port = htons(DNS_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(socket_fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        ESP_LOGE(TAG, "bind failed: errno=%d", errno);
        close(socket_fd);
        vTaskDelete(NULL);
        return;
    }

    while (true) {
        uint8_t request[DNS_BUFFER_SIZE];
        uint8_t reply[DNS_BUFFER_SIZE];
        struct sockaddr_storage source;
        socklen_t source_len = sizeof(source);
        int length = recvfrom(socket_fd, request, sizeof(request), 0,
                              (struct sockaddr *)&source, &source_len);
        if (length <= 0) {
            continue;
        }
        int reply_length = make_reply(request, length, reply, sizeof(reply));
        if (reply_length > 0) {
            sendto(socket_fd, reply, reply_length, 0,
                   (struct sockaddr *)&source, source_len);
        }
    }
}

esp_err_t dns_server_start(void)
{
    if (xTaskCreate(dns_task, "dns", 3072, NULL, 4, &s_task) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
