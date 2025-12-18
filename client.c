// ############## LLM Generated Code Begins ##############

#include <stdio.h>
#include <sys/time.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/select.h>
#include <errno.h>
#include <stdarg.h>

#include "sham.h"

static FILE *log_file = NULL;
static bool logging_active = false;

void log_event(const char *format, ...) {
    if (!logging_active || !log_file) {
        return;
    }

    char time_buffer[30];
    struct timeval tv;
    time_t curtime;

    gettimeofday(&tv, NULL);
    curtime = tv.tv_sec;
    strftime(time_buffer, 30, "%Y-%m-%d %H:%M:%S", localtime(&curtime));

    fprintf(log_file, "[%s.%06ld] [LOG] ", time_buffer, tv.tv_usec);

    va_list args;
    va_start(args, format);
    vfprintf(log_file, format, args);
    va_end(args);

    fprintf(log_file, "\n");
    fflush(log_file);
}

typedef enum {
    FILE_MODE,
    CHAT_MODE
} OpMode;

typedef struct {
    char *server_ip;
    uint16_t port;
    OpMode mode;
    char *input_file;
    char *output_file;
    float loss_rate;
} CliArgs;

#define DEFAULT_SERVER_WINDOW 8192

void die(const char *s);
void parse_cli_client(int argc, char* argv[], CliArgs *args);
void setup_client_socket(int *client_sockfd, struct sockaddr_in *server_addr, const char *ip, uint16_t port);
bool client_open_connection(int sockfd, struct sockaddr_in *addr, uint32_t *seq_num, uint32_t *ack_num);
void client_send_file(int sockfd, struct sockaddr_in *addr, const char *filename, uint32_t *seq_num, uint32_t *ack_num, float loss_rate);
void client_chat_loop(int sockfd, struct sockaddr_in *addr, uint32_t *seq_num, uint32_t *ack_num, float loss_rate, bool *connection_closed_by_peer);
bool client_close_connection(int sockfd, struct sockaddr_in *addr, uint32_t *seq_num, uint32_t *ack_num);
bool client_passive_close_connection(int sockfd, struct sockaddr_in *addr, sham_packet *fin_pkt, uint32_t *seq_num, uint32_t *ack_num);


bool should_drop_packet(float loss_rate, const sham_packet *pkt) {
    if (loss_rate <= 0.0f) {
        return false;
    }

    if (pkt->payload_size > 0) {
        float r = (float)rand() / (float)RAND_MAX;
        return r < loss_rate;
    }
    return false;
}

int main(int argc, char *argv[]) {
    srand(time(NULL));
    CliArgs args;
    parse_cli_client(argc, argv, &args);

    if (getenv("RUDP_LOG") != NULL && strcmp(getenv("RUDP_LOG"), "1") == 0) {
        logging_active = true;
        log_file = fopen("client_log.txt", "w");
        if (!log_file) {
            fprintf(stderr, "Warning: Failed to open log file. Logging will be disabled.\n");
            logging_active = false;
        }
    }

    int client_sockfd;
    struct sockaddr_in server_addr;
    setup_client_socket(&client_sockfd, &server_addr, args.server_ip, args.port);

    uint32_t client_seq = rand() % 10000;
    uint32_t server_ack;
    if (!client_open_connection(client_sockfd, &server_addr, &client_seq, &server_ack)) {
        die("Connection failed");
    }

    bool connection_closed_by_peer = false;
    if (args.mode == FILE_MODE) {
        client_send_file(client_sockfd, &server_addr, args.input_file, &client_seq, &server_ack, args.loss_rate);
    } else {
        client_chat_loop(client_sockfd, &server_addr, &client_seq, &server_ack, args.loss_rate, &connection_closed_by_peer);
    }

    if (!connection_closed_by_peer) {
        if (!client_close_connection(client_sockfd, &server_addr, &client_seq, &server_ack)) {
            die("Connection closure failed");
        }
    }

    if (logging_active && log_file) {
        fclose(log_file);
    }

    close(client_sockfd);
    return 0;
}

void die(const char *s) {
    perror(s);
    exit(EXIT_FAILURE);
}

void setup_client_socket(int *client_sockfd, struct sockaddr_in *server_addr, const char *ip, uint16_t port) {
    if ((*client_sockfd = socket(AF_INET, SOCK_DGRAM, 0)) < 0) {
        die("Socket creation failed");
    }

    memset(server_addr, 0, sizeof(*server_addr));
    server_addr->sin_family = AF_INET;
    server_addr->sin_port = htons(port);
    if (inet_pton(AF_INET, ip, &server_addr->sin_addr) <= 0) {
        die("Invalid server IP address");
    }
}

bool client_open_connection(int sockfd, struct sockaddr_in *addr, uint32_t *seq_num, uint32_t *ack_num) {
    socklen_t addr_len = sizeof(*addr);

    sham_packet syn_pkt = {0};
    syn_pkt.header.seq_num = *seq_num;
    syn_pkt.header.flags = SYN;
    syn_pkt.header.window_size = DEFAULT_SERVER_WINDOW;
    log_event("SND SYN SEQ=%u", *seq_num);
    if (sendto(sockfd, &syn_pkt.header, sizeof(sham_header), 0, (struct sockaddr *)addr, addr_len) < 0) {
        perror("sendto (SYN) failed"); return false;
    }

    sham_packet syn_ack_pkt = {0};
    if (recvfrom(sockfd, &syn_ack_pkt.header, sizeof(sham_header), 0, (struct sockaddr *)addr, &addr_len) < 0) {
        perror("recvfrom (SYN-ACK) failed"); return false;
    }

    log_event("RCV SYN-ACK SEQ=%u ACK=%u", syn_ack_pkt.header.seq_num, syn_ack_pkt.header.ack_num);

    if (!is_syn(&syn_ack_pkt) || !is_ack(&syn_ack_pkt) || syn_ack_pkt.header.ack_num != *seq_num + 1) {
        fprintf(stderr, "Error: Invalid SYN-ACK received.\n"); return false;
    }

    *ack_num = syn_ack_pkt.header.seq_num + 1;
    *seq_num = *seq_num + 1;

    sham_packet ack_pkt = {0};
    ack_pkt.header.seq_num = *seq_num;
    ack_pkt.header.ack_num = *ack_num;
    ack_pkt.header.flags = ACK;
    ack_pkt.header.window_size = DEFAULT_SERVER_WINDOW;
    log_event("SND ACK FOR SYN");
    if (sendto(sockfd, &ack_pkt.header, sizeof(sham_header), 0, (struct sockaddr *)addr, addr_len) < 0) {
        perror("sendto (final ACK) failed"); return false;
    }

    return true;
}

void client_send_file(int sockfd, struct sockaddr_in *addr, const char *filename, uint32_t *seq_num, uint32_t *ack_num, float loss_rate) {
    (void)ack_num;
    FILE *fp = fopen(filename, "rb");
    if (!fp) die("fopen");

    sham_packet *window[MAX_WINDOW_PACKETS] = {0};
    struct timeval send_times[MAX_WINDOW_PACKETS] = {0};
    uint32_t receiver_window_size = DEFAULT_SERVER_WINDOW;
    uint32_t bytes_in_flight = 0;
    uint32_t window_base = *seq_num;
    uint32_t next_seq_num_to_send = *seq_num;
    int packets_in_flight = 0;
    bool file_read_complete = false;

    while (!file_read_complete || packets_in_flight > 0) {
        while (packets_in_flight < MAX_WINDOW_PACKETS && bytes_in_flight < receiver_window_size && !file_read_complete) {
            char buffer[MAX_PAYLOAD];
            size_t bytes_read = fread(buffer, 1, MAX_PAYLOAD, fp);

            if (bytes_read <= 0) {
                file_read_complete = true;
                break;
            }

            int window_idx = -1;
            for (int i = 0; i < MAX_WINDOW_PACKETS; ++i) if (window[i] == NULL) { window_idx = i; break; }
            if (window_idx == -1) break;

            sham_packet *pkt = malloc(sizeof(sham_packet));
            if (!pkt) die("malloc");
            memset(pkt, 0, sizeof(sham_packet));
            pkt->header.seq_num = next_seq_num_to_send;
            pkt->payload_size = bytes_read;
            memcpy(pkt->payload, buffer, bytes_read);

            window[window_idx] = pkt;
            gettimeofday(&send_times[window_idx], NULL);

            ssize_t packet_size = sizeof(sham_header) + bytes_read;
            log_event("SND DATA SEQ=%u LEN=%zu", pkt->header.seq_num, pkt->payload_size);
            sendto(sockfd, pkt, packet_size, 0, (struct sockaddr*)addr, sizeof(*addr));
            
            bytes_in_flight += bytes_read;
            next_seq_num_to_send += bytes_read;
            packets_in_flight++;
        }

        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(sockfd, &read_fds);
        struct timeval timeout = {.tv_sec = 0, .tv_usec = RTO_MS * 1000};
        
        int activity = select(sockfd + 1, &read_fds, NULL, NULL, &timeout);

        if (activity > 0) {
            sham_packet ack_pkt = {0};
            socklen_t addr_len = sizeof(*addr);
            ssize_t bytes_recvd = recvfrom(sockfd, &ack_pkt, sizeof(sham_packet), 0, (struct sockaddr*)addr, &addr_len);
            
            if (bytes_recvd < (ssize_t)sizeof(sham_header)) continue;
            ack_pkt.payload_size = bytes_recvd - sizeof(sham_header);

            if (should_drop_packet(loss_rate, &ack_pkt)) {
                printf("Packet with ACK=%u dropped by client.\n", ack_pkt.header.ack_num);
                log_event("DROP DATA SEQ=%u", ack_pkt.header.seq_num);
                continue;
            }

            if (is_ack(&ack_pkt)) {
                log_event("RCV ACK=%u", ack_pkt.header.ack_num);
                receiver_window_size = ack_pkt.header.window_size;
                log_event("FLOW WIN UPDATE=%u", receiver_window_size);
                window_base = ack_pkt.header.ack_num;
                uint32_t bytes_freed = 0;
                for (int i = 0; i < MAX_WINDOW_PACKETS; ++i) {
                    if (window[i] && window[i]->header.seq_num < window_base) {
                        bytes_freed += window[i]->payload_size;
                        free(window[i]);
                        window[i] = NULL;
                        packets_in_flight--;
                    }
                }
                bytes_in_flight -= bytes_freed;
            }
        }

        struct timeval now;
        gettimeofday(&now, NULL);
        for (int i = 0; i < MAX_WINDOW_PACKETS; i++) {
            if (window[i] != NULL) {
                long elapsed_ms = (now.tv_sec - send_times[i].tv_sec) * 1000 + (now.tv_usec - send_times[i].tv_usec) / 1000;
                if (elapsed_ms > RTO_MS) {
                    log_event("TIMEOUT SEQ=%u", window[i]->header.seq_num);
                    log_event("RETX DATA SEQ=%u LEN=%zu", window[i]->header.seq_num, window[i]->payload_size); 
                    ssize_t packet_size = sizeof(sham_header) + window[i]->payload_size;
                    sendto(sockfd, window[i], packet_size, 0, (struct sockaddr*)addr, sizeof(*addr));
                    gettimeofday(&send_times[i], NULL);
                }
            }
        }
    }
    *seq_num = next_seq_num_to_send;
    fclose(fp);
}

void client_chat_loop(int sockfd, struct sockaddr_in *addr, uint32_t *seq_num, uint32_t *ack_num, float loss_rate, bool *connection_closed_by_peer) {
    printf("Chat mode started. Type '/quit' to exit.\n> ");
    fflush(stdout);

    sham_packet *window[MAX_WINDOW_PACKETS] = {0};
    struct timeval send_times[MAX_WINDOW_PACKETS] = {0};

    fd_set read_fds;
    int max_fd = (STDIN_FILENO > sockfd) ? STDIN_FILENO : sockfd;
    bool should_quit = false;

    while (!should_quit) {
        FD_ZERO(&read_fds);
        FD_SET(STDIN_FILENO, &read_fds);
        FD_SET(sockfd, &read_fds);

        struct timeval timeout = {.tv_sec = 0, .tv_usec = RTO_MS * 1000};
        int activity = select(max_fd + 1, &read_fds, NULL, NULL, &timeout);

        if (activity < 0) die("select");

        if (FD_ISSET(STDIN_FILENO, &read_fds)) {
            char user_input[MAX_PAYLOAD];
            if (fgets(user_input, sizeof(user_input), stdin)) {
                if (strncmp(user_input, "/quit", 5) == 0) {
                    should_quit = true;
                } else {
                    int window_idx = -1;
                    for (int i = 0; i < MAX_WINDOW_PACKETS; ++i) if (!window[i]) { window_idx = i; break; }

                    if (window_idx != -1) {
                        sham_packet *pkt = malloc(sizeof(sham_packet));
                        if (!pkt) die("malloc");
                        memset(pkt, 0, sizeof(sham_packet));
                        
                        pkt->header.seq_num = *seq_num;
                        pkt->payload_size = strlen(user_input);
                        memcpy(pkt->payload, user_input, pkt->payload_size);

                        window[window_idx] = pkt;
                        gettimeofday(&send_times[window_idx], NULL);
                        
                        ssize_t packet_size = sizeof(sham_header) + pkt->payload_size;
                        log_event("SND DATA SEQ=%u LEN=%zu", pkt->header.seq_num, pkt->payload_size);
                        sendto(sockfd, pkt, packet_size, 0, (struct sockaddr*)addr, sizeof(*addr));
                        *seq_num += pkt->payload_size;
                    } else {
                        printf("Window is full, please wait.\n");
                    }
                }
                if (!should_quit) {
                    printf("> ");
                    fflush(stdout);
                }
            }
        }

        if (FD_ISSET(sockfd, &read_fds)) {
            sham_packet rcv_pkt = {0};
            socklen_t addr_len = sizeof(*addr);
            ssize_t bytes_recvd = recvfrom(sockfd, &rcv_pkt, sizeof(sham_packet), 0, (struct sockaddr*)addr, &addr_len);
            
            if (bytes_recvd > 0) {
                rcv_pkt.payload_size = bytes_recvd - sizeof(sham_header);

                if (should_drop_packet(loss_rate, &rcv_pkt)) {
                    printf("Received chat packet dropped by client.\n");
                    log_event("DROP DATA SEQ=%u", rcv_pkt.header.seq_num);
                    continue;
                }

                if (is_fin(&rcv_pkt)) {
                    client_passive_close_connection(sockfd, addr, &rcv_pkt, seq_num, ack_num);
                    *connection_closed_by_peer = true;
                    should_quit = true;
                    printf("\nServer has closed the connection. Exiting.\n");
                } else if (is_ack(&rcv_pkt)) {
                    uint32_t acked_seq = rcv_pkt.header.ack_num;
                    log_event("RCV ACK=%u", rcv_pkt.header.ack_num);
                    for (int i = 0; i < MAX_WINDOW_PACKETS; ++i) {
                        if (window[i] && (window[i]->header.seq_num < acked_seq)) {
                            free(window[i]);
                            window[i] = NULL;
                        }
                    }
                } else {
                    rcv_pkt.payload_size = bytes_recvd - sizeof(sham_header);
                    log_event("RCV DATA SEQ=%u LEN=%zu", rcv_pkt.header.seq_num, rcv_pkt.payload_size);
                    printf("\nReceived: %.*s> ", (int)rcv_pkt.payload_size, rcv_pkt.payload);
                    fflush(stdout);
                    *ack_num = rcv_pkt.header.seq_num + rcv_pkt.payload_size;
                    sham_packet ack_pkt = {0};
                    ack_pkt.header.flags = ACK;
                    ack_pkt.header.ack_num = *ack_num;
                    log_event("SND ACK=%u WIN=%u", ack_pkt.header.ack_num, ack_pkt.header.window_size);
                    sendto(sockfd, &ack_pkt.header, sizeof(sham_header), 0, (struct sockaddr*)addr, sizeof(*addr));
                }
            }
        }

        struct timeval now;
        gettimeofday(&now, NULL);
        for (int i = 0; i < MAX_WINDOW_PACKETS; i++) {
            if (window[i]) {
                long elapsed_ms = (now.tv_sec - send_times[i].tv_sec) * 1000 + (now.tv_usec - send_times[i].tv_usec) / 1000;
                if (elapsed_ms > RTO_MS) {
                    log_event("TIMEOUT SEQ=%u", window[i]->header.seq_num);
                    log_event("RETX DATA SEQ=%u LEN=%zu", window[i]->header.seq_num, window[i]->payload_size);
                    ssize_t pkt_size = sizeof(sham_header) + window[i]->payload_size;
                    sendto(sockfd, window[i], pkt_size, 0, (struct sockaddr*)addr, sizeof(*addr));
                    gettimeofday(&send_times[i], NULL);
                }
            }
        }
    }
}

bool client_close_connection(int sockfd, struct sockaddr_in *addr, uint32_t *seq_num, uint32_t *ack_num) {
    socklen_t addr_len = sizeof(*addr);

    sham_packet fin_pkt = {0};
    fin_pkt.header.seq_num = *seq_num;
    fin_pkt.header.flags = FIN;
    log_event("SND FIN SEQ=%u", *seq_num);
    if (sendto(sockfd, &fin_pkt.header, sizeof(sham_header), 0, (struct sockaddr*)addr, addr_len) < 0) {
        perror("sendto (FIN) failed"); return false;
    }

    sham_packet ack_pkt = {0};
    if (recvfrom(sockfd, &ack_pkt.header, sizeof(sham_header), 0, NULL, NULL) < 0) {
        perror("recvfrom (ACK for FIN) failed"); return false;
    }
    log_event("RCV ACK FOR FIN");
    if (!is_ack(&ack_pkt) || ack_pkt.header.ack_num != *seq_num + 1) {
        fprintf(stderr, "Error: Invalid ACK for FIN received.\n"); return false;
    }

    sham_packet server_fin_pkt = {0};
    if (recvfrom(sockfd, &server_fin_pkt.header, sizeof(sham_header), 0, NULL, NULL) < 0) {
        perror("recvfrom (FIN from server) failed"); return false;
    }
    log_event("RCV FIN SEQ=%u", server_fin_pkt.header.seq_num);
    if (!is_fin(&server_fin_pkt)) {
        fprintf(stderr, "Error: Expected FIN from server.\n"); return false;
    }

    *seq_num = ack_pkt.header.ack_num;
    *ack_num = server_fin_pkt.header.seq_num + 1;
    
    sham_packet final_ack_pkt = {0};
    final_ack_pkt.header.seq_num = *seq_num;
    final_ack_pkt.header.ack_num = *ack_num;
    final_ack_pkt.header.flags = ACK;
    log_event("SND ACK FOR FIN");
    if (sendto(sockfd, &final_ack_pkt.header, sizeof(sham_header), 0, (struct sockaddr*)addr, addr_len) < 0) {
        perror("sendto (final ACK) failed"); return false;
    }

    return true;
}

bool client_passive_close_connection(int sockfd, struct sockaddr_in *addr, sham_packet *fin_pkt, uint32_t *seq_num, uint32_t *ack_num) {
    socklen_t addr_len = sizeof(*addr);

    log_event("RCV FIN SEQ=%u", fin_pkt->header.seq_num);
    *ack_num = fin_pkt->header.seq_num + 1;
    
    sham_packet ack_pkt = {0};
    ack_pkt.header.flags = ACK;
    ack_pkt.header.ack_num = *ack_num;
    ack_pkt.header.seq_num = *seq_num;
    log_event("SND ACK FOR FIN");
    if (sendto(sockfd, &ack_pkt.header, sizeof(sham_header), 0, (struct sockaddr*)addr, addr_len) < 0) {
        perror("sendto (ACK for FIN) failed"); return false;
    }

    sham_packet our_fin_pkt = {0};
    our_fin_pkt.header.seq_num = *seq_num;
    our_fin_pkt.header.flags = FIN;
    log_event("SND FIN SEQ=%u", *seq_num);
    if (sendto(sockfd, &our_fin_pkt.header, sizeof(sham_header), 0, (struct sockaddr*)addr, addr_len) < 0) {
        perror("sendto (FIN) failed"); return false;
    }

    sham_packet final_ack_pkt = {0};
    if (recvfrom(sockfd, &final_ack_pkt.header, sizeof(sham_header), 0, NULL, NULL) < 0) {
        perror("recvfrom (final ACK) failed"); return false;
    }
    log_event("RCV ACK FOR FIN");
    if (!is_ack(&final_ack_pkt) || final_ack_pkt.header.ack_num != *seq_num + 1) {
        fprintf(stderr, "Error: Invalid final ACK received for client's FIN.\n");
        return false;
    }
    
    return true;
}


void parse_cli_client(int argc, char* argv[], CliArgs *args) {
    args->mode = FILE_MODE;
    args->loss_rate = 0.0f;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--chat") == 0) {
            args->mode = CHAT_MODE;
            break;
        }
    }

    int pos_arg_idx = 0;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--chat") == 0) {
            continue;
        }

        if (args->mode == FILE_MODE) {
            switch (pos_arg_idx) {
                case 0: args->server_ip = argv[i]; break;
                case 1: args->port = atoi(argv[i]); break;
                case 2: args->input_file = argv[i]; break;
                case 3: args->output_file = argv[i]; break;
                case 4: args->loss_rate = strtof(argv[i], NULL); break;
            }
        } else {
            switch (pos_arg_idx) {
                case 0: args->server_ip = argv[i]; break;
                case 1: args->port = atoi(argv[i]); break;
                case 2: args->loss_rate = strtof(argv[i], NULL); break;
            }
        }
        pos_arg_idx++;
    }

    if (args->mode == FILE_MODE) {
        if (pos_arg_idx < 4) {
            fprintf(stderr, "Usage: %s <server_ip> <port> <input_file> <output_file> [loss_rate]\n", argv[0]);
            exit(EXIT_FAILURE);
        }
    } else {
        if (pos_arg_idx < 2) {
            fprintf(stderr, "Usage: %s <server_ip> <port> --chat [loss_rate]\n", argv[0]);
            exit(EXIT_FAILURE);
        }
    }
}

// ############## LLM Generated Code Ends ##############