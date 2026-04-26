#include "udp_sender.h"
#include "config.h"

#include <stdio.h>
#include <string.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

static int sockfd = -1;
static struct sockaddr_in servaddr;

int udp_sender_init(void)
{
    sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd < 0) {
        perror("[UDP] socket");
        return -1;
    }

    memset(&servaddr, 0, sizeof(servaddr));
    servaddr.sin_family      = AF_INET;
    servaddr.sin_port        = htons(UDP_PORT);
    servaddr.sin_addr.s_addr = inet_addr(UDP_IP);

    printf("[UDP] Sender ready -> %s:%d\n", UDP_IP, UDP_PORT);
    return 0;
}

void udp_sender_send(const UDPPacket *pkt)
{
    if (sockfd < 0) return;
    sendto(sockfd, pkt, sizeof(UDPPacket), 0,
           (const struct sockaddr *)&servaddr, sizeof(servaddr));
}

void udp_sender_close(void)
{
    if (sockfd >= 0) {
        close(sockfd);
        sockfd = -1;
    }
}
