// ############## LLM Generated Code Begins ##############

#include <stdio.h>
#include <sys/time.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <openssl/evp.h>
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
    uint16_t port;
    OpMode mode;
    float loss_rate;
} CliArgs;

#define MAX_BUFFERED_PACKETS 50
#define SERVER_BUFFER_SIZE 8192

void die(const char *s);
void parse_cli_server(int argc, char *argv[], CliArgs *args);
void setup_server_socket(int *server_sockfd, uint16_t port);
bool server_open_connection(int sockfd, struct sockaddr_in *client_addr, uint32_t *seq_num, uint32_t *ack_num);
void server_receive_file(int sockfd, struct sockaddr_in *client_addr, uint32_t *seq_num, uint32_t *ack_num, float loss_rate);
void server_chat_loop(int sockfd, struct sockaddr_in *client_addr, uint32_t *seq_num, uint32_t *ack_num, float loss_rate);
void server_close_connection(int sockfd, struct sockaddr_in *client_addr, sham_packet *fin_pkt, uint32_t *seq_num, uint32_t *ack_num);
bool server_initiate_close_connection(int sockfd, struct sockaddr_in *client_addr, uint32_t *seq_num, uint32_t *ack_num);
void send_ack(int sockfd, struct sockaddr_in *client_addr, uint32_t server_seq, uint32_t next_expected_seq, uint16_t window_size);
void calculate_and_print_md5(const char* filename);

bool should_drop_packet(float loss_rate, const sham_packet *pkt) {
    if (loss_rate <= 0.0f) {
        return false;
    }
    
    if (pkt->payload_size > 0 && !(is_syn(pkt) || is_ack(pkt) || is_fin(pkt))) {
        float r = (float)rand() / (float)RAND_MAX;
        return r < loss_rate;
    }
    return false;
}

int main(int argc, char *argv[]) {
    srand(time(NULL));
    CliArgs args;
    parse_cli_server(argc, argv, &args);

    if (getenv("RUDP_LOG") != NULL && strcmp(getenv("RUDP_LOG"), "1") == 0) {
        logging_active = true;
        log_file = fopen("server_log.txt", "w");
        if (!log_file) {
            fprintf(stderr, "Warning: Failed to open log file. Logging will be disabled.\n");
            logging_active = false;
        }
    }
    
    int server_sockfd;
    setup_server_socket(&server_sockfd, args.port);
    printf("Server listening on port %u...\n", args.port);
    
    while(1) {
        struct sockaddr_in client_addr;
        uint32_t server_seq = rand() % 50000;
        uint32_t client_ack;

        if (!server_open_connection(server_sockfd, &client_addr, &server_seq, &client_ack)) {
            fprintf(stderr, "Server connection establishment failed. Waiting for new client.\n");
            continue;
        }
        printf("Client connected from %s:%d.\n", inet_ntoa(client_addr.sin_addr), ntohs(client_addr.sin_port));


        if (args.mode == FILE_MODE) {
            printf("File mode: Awaiting file from client...\n");
            server_receive_file(server_sockfd, &client_addr, &server_seq, &client_ack, args.loss_rate);
            printf("File transfer complete. Waiting for new client.\n");
        } else {
            server_chat_loop(server_sockfd, &client_addr, &server_seq, &client_ack, args.loss_rate);
        }
    }

    if (logging_active && log_file) {
        fclose(log_file);
    }
    
    close(server_sockfd);
    return 0;
}

void parse_cli_server(int argc, char *argv[], CliArgs *args) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <port> [--chat] [loss_rate]\n", argv[0]);
        exit(EXIT_FAILURE);
    }

    args->port = atoi(argv[1]);
    args->mode = FILE_MODE;
    args->loss_rate = 0.0f;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--chat") == 0) {
            args->mode = CHAT_MODE;
        } else {
            args->loss_rate = strtof(argv[i], NULL);
        }
    }
}

void die(const char *s) {
    perror(s);
    exit(EXIT_FAILURE);
}

void setup_server_socket(int *server_sockfd, uint16_t port) {
    struct sockaddr_in server_addr;

    if ((*server_sockfd = socket(AF_INET, SOCK_DGRAM, 0)) < 0) {
        die("Socket creation failed");
    }

    int opt = 1;
    if (setsockopt(*server_sockfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        die("Setsockopt failed");
    }

    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;
    server_addr.sin_port = htons(port);

    if (bind(*server_sockfd, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        die("Bind failed");
    }
}

bool server_open_connection(int sockfd, struct sockaddr_in *client_addr, uint32_t *seq_num, uint32_t *ack_num) {
    socklen_t addr_len = sizeof(*client_addr);

    sham_packet syn_pkt = {0};
    if (recvfrom(sockfd, &syn_pkt.header, sizeof(sham_header), 0, (struct sockaddr *)client_addr, &addr_len) < 0) {
        perror("recvfrom (SYN) failed"); return false;
    }

    log_event("RCV SYN SEQ=%u", syn_pkt.header.seq_num);
    if (!is_syn(&syn_pkt)) {
        fprintf(stderr, "Error: First packet from client was not SYN.\n"); return false;
    }
    *ack_num = syn_pkt.header.seq_num + 1;

    sham_packet syn_ack_pkt = {0};
    syn_ack_pkt.header.seq_num = *seq_num;
    syn_ack_pkt.header.ack_num = *ack_num;
    syn_ack_pkt.header.flags = SYN | ACK;
    syn_ack_pkt.header.window_size = SERVER_BUFFER_SIZE;
    log_event("SND SYN-ACK SEQ=%u ACK=%u", *seq_num, *ack_num);
    if (sendto(sockfd, &syn_ack_pkt.header, sizeof(sham_header), 0, (struct sockaddr *)client_addr, addr_len) < 0) {
        perror("sendto (SYN-ACK) failed"); return false;
    }

    sham_packet final_ack_pkt = {0};
    if (recvfrom(sockfd, &final_ack_pkt.header, sizeof(sham_header), 0, (struct sockaddr *)client_addr, &addr_len) < 0) {
        perror("recvfrom (final ACK) failed"); return false;
    }

    log_event("RCV ACK FOR SYN");

    if (!is_ack(&final_ack_pkt) || final_ack_pkt.header.ack_num != *seq_num + 1) {
        fprintf(stderr, "Error: Invalid final ACK from client.\n"); return false;
    }
    *seq_num = *seq_num + 1;

    return true;
}

void flush_buffered_packets(FILE *fp, sham_packet *buffer[], int buffer_size, uint32_t *expected_seq) {
    while (true) {
        bool flushed_one = false;
        for (int i = 0; i < buffer_size; i++) {
            if (buffer[i] && buffer[i]->header.seq_num == *expected_seq) {
                fwrite(buffer[i]->payload, 1, buffer[i]->payload_size, fp);
                *expected_seq += buffer[i]->payload_size;
                free(buffer[i]);
                buffer[i] = NULL;
                flushed_one = true;
                break;
            }
        }
        if (!flushed_one) break;
    }
}

void server_receive_file(int sockfd, struct sockaddr_in *client_addr, uint32_t *seq_num, uint32_t *ack_num, float loss_rate) {
    const char *filename = "received_file_from_client.dat";
    FILE *fp = fopen(filename, "wb");
    if (!fp) die("fopen");
    printf("Receiving file to %s\n", filename);

    sham_packet *packet_buffer[MAX_BUFFERED_PACKETS] = {0};
    uint32_t current_buffer_bytes = 0;

    while (true) {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(sockfd, &read_fds);

        struct timeval timeout = {.tv_sec = 10, .tv_usec = 0};
        
        int activity = select(sockfd + 1, &read_fds, NULL, NULL, &timeout);
        if (activity < 0) die("select");
        if (activity == 0) {
            fprintf(stderr, "Server timed out waiting for client.\n");
            break;
        }

        sham_packet received_pkt = {0};
        socklen_t addr_len = sizeof(*client_addr);
        ssize_t bytes_received = recvfrom(sockfd, &received_pkt, sizeof(sham_packet), 0, (struct sockaddr*)client_addr, &addr_len);
        received_pkt.payload_size = bytes_received - sizeof(sham_header);

        if (should_drop_packet(loss_rate, &received_pkt)) {
            printf("Received packet with SEQ=%u dropped by server.\n", received_pkt.header.seq_num);
            log_event("DROP DATA SEQ=%u", received_pkt.header.seq_num);
            continue;
        }

        if (bytes_received < (ssize_t)sizeof(sham_header)) continue;

        if (is_fin(&received_pkt)) {
            log_event("RCV FIN SEQ=%u", received_pkt.header.seq_num);
            flush_buffered_packets(fp, packet_buffer, MAX_BUFFERED_PACKETS, ack_num);
            server_close_connection(sockfd, client_addr, &received_pkt, seq_num, ack_num);
            break;
        }

        received_pkt.payload_size = bytes_received - sizeof(sham_header);

        if (received_pkt.header.seq_num == *ack_num) {
            log_event("RCV DATA SEQ=%u LEN=%zu", received_pkt.header.seq_num, received_pkt.payload_size);
            fwrite(received_pkt.payload, 1, received_pkt.payload_size, fp);
            *ack_num += received_pkt.payload_size;
            
            flush_buffered_packets(fp, packet_buffer, MAX_BUFFERED_PACKETS, ack_num);
            
            uint32_t total_buffered = 0;
            for (int i = 0; i < MAX_BUFFERED_PACKETS; i++) {
                if (packet_buffer[i]) {
                    total_buffered += packet_buffer[i]->payload_size;
                }
            }
            current_buffer_bytes = total_buffered;

        } else if (received_pkt.header.seq_num > *ack_num) {
            log_event("RCV DATA SEQ=%u LEN=%zu", received_pkt.header.seq_num, received_pkt.payload_size);
            bool buffered = false;
            for (int i = 0; i < MAX_BUFFERED_PACKETS; ++i) {
                if (packet_buffer[i] == NULL) {
                    packet_buffer[i] = malloc(sizeof(sham_packet));
                    if (!packet_buffer[i]) die("malloc failed for buffer");
                    memcpy(packet_buffer[i], &received_pkt, sizeof(sham_packet));
                    current_buffer_bytes += received_pkt.payload_size;
                    buffered = true;
                    break;
                }
            }
            if (!buffered) {
                fprintf(stderr, "Warning: Packet buffer full, dropping packet with SEQ=%u\n", received_pkt.header.seq_num);
            }
        }
        
        uint16_t available_window = (current_buffer_bytes < SERVER_BUFFER_SIZE) ? (SERVER_BUFFER_SIZE - current_buffer_bytes) : 0;
        log_event("SND ACK=%u WIN=%u", *ack_num, available_window);
        send_ack(sockfd, client_addr, *seq_num, *ack_num, available_window);
    }

    for (int i = 0; i < MAX_BUFFERED_PACKETS; i++) if (packet_buffer[i]) free(packet_buffer[i]);
    fclose(fp);

    calculate_and_print_md5(filename);
}

void server_chat_loop(int sockfd, struct sockaddr_in *client_addr, uint32_t *seq_num, uint32_t *ack_num, float loss_rate) {
    printf("Chat mode started. Type '/quit' to close connection.\n> ");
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
                    printf("Closing connection...\n");
                    server_initiate_close_connection(sockfd, client_addr, seq_num, ack_num);
                    should_quit = true;
                    printf("Connection closed. Waiting for new client.\n");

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
                        sendto(sockfd, pkt, packet_size, 0, (struct sockaddr*)client_addr, sizeof(*client_addr));
                        *seq_num += pkt->payload_size;
                    } else {
                        printf("Window is full, please wait.\n");
                    }
                    printf("> ");
                    fflush(stdout);
                }
            }
        }

        if (FD_ISSET(sockfd, &read_fds)) {
            sham_packet rcv_pkt = {0};
            socklen_t addr_len = sizeof(*client_addr);
            ssize_t bytes_recvd = recvfrom(sockfd, &rcv_pkt, sizeof(sham_packet), 0, (struct sockaddr*)client_addr, &addr_len);
            
            if (bytes_recvd > 0) {
                rcv_pkt.payload_size = bytes_recvd - sizeof(sham_header);

                if (should_drop_packet(loss_rate, &rcv_pkt)) {
                    printf("Received packet dropped by server.\n");
                    log_event("DROP DATA SEQ=%u", rcv_pkt.header.seq_num);
                    continue;
                }

                if (is_fin(&rcv_pkt)) {
                    log_event("RCV FIN SEQ=%u", rcv_pkt.header.seq_num);
                    server_close_connection(sockfd, client_addr, &rcv_pkt, seq_num, ack_num);
                    should_quit = true;
                    printf("\nClient closed connection. Waiting for new client.\n");
                } else if (is_ack(&rcv_pkt)) {
                    log_event("RCV ACK=%u", rcv_pkt.header.ack_num);
                    uint32_t acked_seq = rcv_pkt.header.ack_num;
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
                    log_event("SND ACK=%u", *ack_num);
                    send_ack(sockfd, client_addr, *seq_num, *ack_num, SERVER_BUFFER_SIZE);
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
                    sendto(sockfd, window[i], pkt_size, 0, (struct sockaddr*)client_addr, sizeof(*client_addr));
                    gettimeofday(&send_times[i], NULL);
                }
            }
        }
    }
}

void send_ack(int sockfd, struct sockaddr_in *client_addr, uint32_t server_seq, uint32_t next_expected_seq, uint16_t window_size) {
    sham_packet ack_pkt = {0};
    ack_pkt.header.seq_num = server_seq;
    ack_pkt.header.ack_num = next_expected_seq;
    ack_pkt.header.flags = ACK;
    ack_pkt.header.window_size = window_size;
    
    if (sendto(sockfd, &ack_pkt.header, sizeof(sham_header), 0, (struct sockaddr*)client_addr, sizeof(*client_addr)) < 0) {
        perror("sendto (ACK)");
    }
}

void server_close_connection(int sockfd, struct sockaddr_in *client_addr, sham_packet *fin_pkt, uint32_t *seq_num, uint32_t *ack_num) {
    socklen_t addr_len = sizeof(*client_addr);

    *ack_num = fin_pkt->header.seq_num + 1;
    log_event("SND ACK FOR FIN");
    send_ack(sockfd, client_addr, *seq_num, *ack_num, SERVER_BUFFER_SIZE);

    sham_packet server_fin_pkt = {0};
    server_fin_pkt.header.seq_num = *seq_num;
    server_fin_pkt.header.flags = FIN;
    log_event("SND FIN SEQ=%u", *seq_num);
    if (sendto(sockfd, &server_fin_pkt.header, sizeof(sham_header), 0, (struct sockaddr *)client_addr, addr_len) < 0) {
        perror("sendto (FIN) failed"); return;
    }

    sham_packet final_ack_pkt = {0};
    if (recvfrom(sockfd, &final_ack_pkt.header, sizeof(sham_header), 0, (struct sockaddr *)client_addr, &addr_len) < 0) {
        perror("recvfrom (final ACK) failed"); return;
    }

    log_event("RCV ACK FOR FIN");
    if (!is_ack(&final_ack_pkt) || final_ack_pkt.header.ack_num != *seq_num + 1) {
        fprintf(stderr, "Error: Invalid final ACK received for server's FIN.\n");
    }
}

bool server_initiate_close_connection(int sockfd, struct sockaddr_in *client_addr, uint32_t *seq_num, uint32_t *ack_num) {
    socklen_t addr_len = sizeof(*client_addr);

    sham_packet fin_pkt = {0};
    fin_pkt.header.seq_num = *seq_num;
    fin_pkt.header.flags = FIN;
    log_event("SND FIN SEQ=%u", *seq_num);
    if (sendto(sockfd, &fin_pkt.header, sizeof(sham_header), 0, (struct sockaddr*)client_addr, addr_len) < 0) {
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

    sham_packet client_fin_pkt = {0};
    if (recvfrom(sockfd, &client_fin_pkt.header, sizeof(sham_header), 0, NULL, NULL) < 0) {
        perror("recvfrom (FIN from client) failed"); return false;
    }
    log_event("RCV FIN SEQ=%u", client_fin_pkt.header.seq_num);
    if (!is_fin(&client_fin_pkt)) {
        fprintf(stderr, "Error: Expected FIN from client.\n"); return false;
    }

    *seq_num = ack_pkt.header.ack_num;
    *ack_num = client_fin_pkt.header.seq_num + 1;
    
    sham_packet final_ack_pkt = {0};
    final_ack_pkt.header.seq_num = *seq_num;
    final_ack_pkt.header.ack_num = *ack_num;
    final_ack_pkt.header.flags = ACK;
    log_event("SND ACK FOR FIN");
    if (sendto(sockfd, &final_ack_pkt.header, sizeof(sham_header), 0, (struct sockaddr*)client_addr, addr_len) < 0) {
        perror("sendto (final ACK) failed"); return false;
    }

    return true;
}


void calculate_and_print_md5(const char* filename) {
    unsigned char c[EVP_MAX_MD_SIZE];
    unsigned int md_len;
    int i;
    FILE *inFile = fopen(filename, "rb");
    EVP_MD_CTX *mdContext;
    const EVP_MD *md = EVP_md5();
    int bytes;
    unsigned char data[1024];

    if (inFile == NULL) {
        printf("%s can't be opened.\n", filename);
        return;
    }

    mdContext = EVP_MD_CTX_new();
    EVP_DigestInit_ex(mdContext, md, NULL);

    while ((bytes = fread(data, 1, 1024, inFile)) != 0) {
        EVP_DigestUpdate(mdContext, data, bytes);
    }
    
    EVP_DigestFinal_ex(mdContext, c, &md_len);
    EVP_MD_CTX_free(mdContext);
    
    printf("MD5: ");
    for (i = 0; i < (int)md_len; i++) {
        printf("%02x", c[i]);
    }
    printf("\n");
    
    fclose(inFile);
}

// ############## LLM Generated Code Ends ##############