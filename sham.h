#ifndef SHAM_H_
#define SHAM_H_

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define SYN 0x1
#define ACK 0x2
#define FIN 0x4

#define MAX_PAYLOAD 1024
#define MAX_WINDOW_PACKETS 10
#define RTO_MS 500

typedef struct {
    uint32_t seq_num;
    uint32_t ack_num;
    uint16_t flags;
    uint16_t window_size;
} sham_header;

typedef struct {
    sham_header header;
    char payload[MAX_PAYLOAD];
    size_t payload_size;
} sham_packet;

static inline bool is_syn(const sham_packet* pkt) { return (pkt->header.flags & SYN) != 0; }
static inline bool is_ack(const sham_packet* pkt) { return (pkt->header.flags & ACK) != 0; }
static inline bool is_fin(const sham_packet* pkt) { return (pkt->header.flags & FIN) != 0; }

#endif // SHAM_H_
