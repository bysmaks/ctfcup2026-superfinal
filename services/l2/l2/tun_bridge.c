#define _DEFAULT_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>
#include "host_time.h"
#include "ip_packet.h"
#include "modem_client.h"
#include "modem_debug.h"
#include "tun.h"
#include "tun_bridge.h"

static volatile sig_atomic_t running = 1;
static struct modem_client modem = { .fd = -1 };
static bool ready;
static int tun = -1;
static unsigned int in_flight;
static uint64_t ok_packets, ok_bytes, ok_udp_bytes, ok_frames, failed, bad_frames, oversized;
static uint64_t rx_packets, rx_bytes, tun_drop;
static uint32_t radio_rx_frames, radio_incomplete, radio_invalid, uart_rx_drops, turn_timeouts;
static struct modem_debug radio_debug;
static bool have_debug;

struct pending_packet {
    bool used;
    uint16_t sequence, length, udp_length;
    int64_t sent_at;
};
static struct pending_packet pending[LINK_WINDOW];

static void stop(int signal_number)
{
    (void)signal_number;
    running = 0;
}


static bool handle_message(uint8_t type, uint16_t sequence, const uint8_t *data, uint16_t length)
{
    if (type == LINK_HELLO) {
        if (!modem_client_hello_valid(data, length))
            return false;
        ready = true;
    } else if (type == LINK_RX_PACKET) {
        if (!radio_ip_valid(data, length)) {
            ++bad_frames;
        } else if (tun >= 0 && write(tun, data, length) == length) {
            ++rx_packets;
            rx_bytes += length;
        } else {
            ++tun_drop;
        }
    } else if (type == LINK_STATS && length == 20) {
        radio_rx_frames = link_u32(data);
        radio_incomplete = link_u32(data + 4);
        radio_invalid = link_u32(data + 8);
        uart_rx_drops = link_u32(data + 12);
        turn_timeouts = link_u32(data + 16);
    } else if (type == LINK_RADIO_DEBUG) {
        if (modem_debug_decode(&radio_debug, data, length))
            have_debug = true;
        else
            ++bad_frames;
    } else if (type == LINK_RESULT && length == 3) {
        for (unsigned int i = 0; i < LINK_WINDOW; ++i) {
            if (!pending[i].used || pending[i].sequence != sequence)
                continue;
            if (data[0] == LINK_TX_OK) {
                if (link_u16(data + 1) !=
                    (pending[i].length + RADIO_DATA_SIZE - 1) / RADIO_DATA_SIZE) {
                    fputs("ESP32 returned an invalid fragment count\n", stderr);
                    return false;
                }
                ++ok_packets;
                ok_bytes += pending[i].length;
                ok_udp_bytes += pending[i].udp_length;
                ok_frames += link_u16(data + 1);
            } else {
                ++failed;
                fprintf(stderr, "Radio TX failed: id=%u status=%u completed-frames=%u\n",
                        sequence, data[0], link_u16(data + 1));
            }
            pending[i].used = false;
            --in_flight;
            break;
        }
    }
    return true;
}


int tun_bridge_run(const char *serial_path, const char *name, bool verbose, bool debug)
{
    struct sigaction action = { .sa_handler = stop };
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    setvbuf(stdout, NULL, _IOLBF, 0);

    if (!modem_client_open(&modem, serial_path))
        return 1;
    int result = 0;
    int64_t start = now_ms(), last_probe = start - 500, last_stats = start;
    uint64_t previous_bytes = 0, previous_udp = 0, previous_rx = 0;
    uint16_t sequence = 0;
    printf("Waiting for ESP32 at %d baud. Close Serial Monitor; press EN if needed.\n", LINK_BAUD);

    while (running) {
        int64_t now = now_ms();
        if (!ready && now - last_probe >= 500) {
            if (!modem_client_send(&modem, LINK_PING, 0, NULL, 0, &running)) {
                result = running ? 1 : 0;
                break;
            }
            last_probe = now;
        }
        if (!ready && now - start > 10000) {
            fputs("No modem handshake: check firmware, port and LINK_BAUD\n", stderr);
            result = 1;
            break;
        }
        if (ready && tun < 0) {
            tun = tun_open(name);
            if (tun < 0) {
                result = 1;
                break;
            }
            int flags = fcntl(tun, F_GETFL);
            if (flags < 0 || fcntl(tun, F_SETFL, flags | O_NONBLOCK) < 0) {
                perror("TUN nonblocking mode");
                result = 1;
                break;
            }
            printf("ESP32 ready: RF=%d Mbit/s channel=%d address=L1UDP; MTU=%d window=%d\n"
                   "Configure in another terminal:\n"
                   "  sudo ip addr add 10.77.0.2/30 dev %s\n"
                   "  sudo ip link set dev %s mtu %d up\n"
                   "Bidirectional IP; hardware ACK + 5 retries; ESP32 grants reply turns.\n",
                   RADIO_RATE_MBPS, RADIO_CHANNEL, LINK_MTU, LINK_WINDOW, name, name, LINK_MTU);
            last_stats = now;
        }
        bool timed_out = false;
        for (unsigned int i = 0; i < LINK_WINDOW; ++i)
            if (pending[i].used && now - pending[i].sent_at > 10000)
                timed_out = true;
        if (timed_out) {
            fputs("ESP32 result timeout; modem reset, UART corruption or wrong firmware\n", stderr);
            result = 1;
            break;
        }
        if (ready && now - last_stats >= 1000) {
            double elapsed = (now - last_stats) / 1000.0;
            printf("local TX: packets=%llu frames=%llu IP=%.3f Mbit/s UDP-data=%.3f Mbit/s "
                   "failed=%llu serial-bad=%llu oversized=%llu pending=%u "
                   "RX-packets=%llu RX=%.3f Mbit/s tun-drop=%llu radio-frames=%u "
                   "incomplete=%u invalid=%u uart-drop=%u turn-timeout=%u\n",
                   (unsigned long long)ok_packets, (unsigned long long)ok_frames,
                   (ok_bytes - previous_bytes) * 8.0 / elapsed / 1000000.0,
                   (ok_udp_bytes - previous_udp) * 8.0 / elapsed / 1000000.0,
                   (unsigned long long)failed, (unsigned long long)(bad_frames + modem.bad_frames),
                   (unsigned long long)oversized, in_flight,
                   (unsigned long long)rx_packets,
                   (rx_bytes - previous_rx) * 8.0 / elapsed / 1000000.0,
                   (unsigned long long)tun_drop, radio_rx_frames, radio_incomplete,
                   radio_invalid, uart_rx_drops, turn_timeouts);
            if (debug && have_debug) {
                printf("ESP debug: turn=%u waiting=%u grants=%u grant-failed=%u "
                       "END=%u ignored-END=%u last-END=%u max-rt=%u tx-timeout=%u tx-other=%u "
                       "last-STATUS=0x%02X CONFIG=0x%02X FEATURE=0x%02X DYNPD=0x%02X "
                       "last-grant-us=%u max-grant-us=%u rx-full=%u\n",
                       radio_debug.turn, (unsigned int)radio_debug.waiting,
                       radio_debug.grants, radio_debug.grant_failed, radio_debug.ends,
                       radio_debug.ignored_ends, radio_debug.last_end,
                       radio_debug.max_rt, radio_debug.tx_timeout, radio_debug.tx_other,
                       radio_debug.status, radio_debug.config, radio_debug.feature, radio_debug.dynpd,
                       radio_debug.last_grant_us, radio_debug.max_grant_us, radio_debug.rx_full);
            }
            previous_bytes = ok_bytes;
            previous_udp = ok_udp_bytes;
            previous_rx = rx_bytes;
            last_stats = now;
        }
        struct pollfd fds[2] = {
            { .fd = modem.fd, .events = POLLIN },
            { .fd = in_flight < LINK_WINDOW ? tun : -1, .events = POLLIN },
        };
        int events = poll(fds, 2, 100);
        if (events < 0) {
            if (errno == EINTR)
                continue;
            perror("poll");
            result = 1;
            break;
        }
        if ((fds[0].revents | fds[1].revents) & (POLLERR | POLLHUP | POLLNVAL)) {
            fputs("Serial or TUN disconnected\n", stderr);
            result = 1;
            break;
        }
        if ((fds[0].revents & POLLIN) && !modem_client_receive(&modem, handle_message)) {
            result = 1;
            break;
        }
        if (fds[1].revents & POLLIN) {
            uint8_t packet[65576];
            ssize_t length = read(tun, packet, sizeof(packet));
            if (length < 0) {
                if (errno == EINTR)
                    continue;
                perror("TUN read");
                result = 1;
                break;
            }
            if (!length)
                break;
            if (length > LINK_MTU) {
                ++oversized;
                continue;
            }
            if (verbose)
                print_packet(packet, (size_t)length);
            unsigned int slot = 0;
            while (slot < LINK_WINDOW && pending[slot].used)
                ++slot;
            if (slot == LINK_WINDOW) {
                result = 1;
                break;
            }
            if (!modem_client_send(&modem, LINK_PACKET, sequence, packet, (size_t)length, &running)) {
                result = running ? 1 : 0;
                break;
            }
            pending[slot] = (struct pending_packet) {
                .used = true, .sequence = sequence++, .length = (uint16_t)length,
                .udp_length = ip_udp_payload_length(packet, (size_t)length), .sent_at = now_ms(),
            };
            ++in_flight;
        }
    }

    printf("Stopped: local-TX=%llu packets, %llu bytes; failed=%llu; pending=%u\n",
           (unsigned long long)ok_packets, (unsigned long long)ok_bytes,
           (unsigned long long)failed, in_flight);
    if (tun >= 0)
        close(tun);
    modem_client_close(&modem);
    return result;
}
