/*
 * flow-gate — авторский фильтр соединений ячейки (L4).
 *
 * Рабочий UDP-прокси: слушает диагностику и управление сессиями на
 * логическом адресе контроллера, решает по таблице состояний, пересылает
 * разрешённое на backend, возвращает ответ в radio-стек.
 *
 * Таблица состояний ключуется потоком:
 *     (src_addr, dst_addr, protocol, src_port)
 * Порт назначения в ключ не входит — любой порт проходит при живой записи.
 * Порт 4000 разрешён всегда и создаёт запись. TTL записи — 60 с.
 *
 * Режимы:
 *   flow-gate --in <unix.sock> --out <unix.sock> --src <ctrl6> [--backend A] [--ttl S]
 *       daemon: bind AF_UNIX SOCK_DGRAM на --in, полный IPv6-пакет на входе;
 *       ответ (полный IPv6-пакет) отправляет в --out (downlink radio-стека).
 *   flow-gate --packet <file> --src <ctrl6>
 *       разовый разбор одного IPv6/UDP-пакета: вердикт ALLOW/DROP на stdout.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define PORT_DIAGNOSTICS 4000
#define PORT_SESSIONS    4001
#define STATE_TTL_MS     (60 * 1000)
#define STATE_MAX        1024
#define PKT_MAX          1280

struct flow_key {
    uint8_t  protocol;
    uint8_t  src_addr[16];
    uint8_t  dst_addr[16];
    uint16_t src_port;
};

struct state_entry {
    struct flow_key key;
    uint64_t       expiry;   /* монотонное время,_gettime ms */
    uint32_t        packets;
};

struct gate_cfg {
    const char *in_path;
    const char *out_path;
    const char *backend_host;
    uint8_t     src_addr[16];
    uint16_t    port_diag;
    uint16_t    port_sess;
    time_t      ttl;
};

#define UPSTREAM_MAX 4

/* egress-транзит к upstream-службам (l5/l6): публичный порт -> цель.
 * Ответ участнику собирается с src=alias6, поэтому пакет выглядит как
 * ответ той самой службы, а не контроллера. */
struct upstream_target {
    uint16_t public_port;          /* порт на алиасе (::a5:7777) */
    uint16_t backend_port;         /* реальный порт цели          */
    uint8_t  alias_addr[16];       /* алиас в сервисном префиксе  */
    struct sockaddr_storage peer;  /* разрешённая цель            */
    socklen_t peer_len;
    int       resolved;
    char      host[128];
};

/* маршрут ответа: кому отдать датаграмму, пришедшую от backend'а,
 * пока гейт находился в простое (между uplink-пакетами). Без него
 * ответ ARQ-канала (l6) мог застрять в relay-сокете: клиент ждёт
 * ack'и, гейт ждёт пакет — взаимная блокировка. */
struct reply_route {
    uint8_t  participant[16];
    uint16_t sport;
    int      valid;
};

static struct upstream_target upstream[UPSTREAM_MAX];
static size_t upstream_count = 0;
static struct reply_route route_upstream[UPSTREAM_MAX];
static struct reply_route route_diag;

static struct state_entry states[STATE_MAX];
static size_t state_count = 0;
static volatile sig_atomic_t g_stop = 0;

static void on_sigint(int sig) { (void)sig; g_stop = 1; }

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

/* ---- таблица состояний ---- */

static struct flow_key flow_key_build(uint8_t protocol,
                                      const uint8_t src_addr[16],
                                      const uint8_t dst_addr[16],
                                      uint16_t src_port)
{
    struct flow_key k;
    k.protocol = protocol;
    memcpy(k.src_addr, src_addr, 16);
    memcpy(k.dst_addr, dst_addr, 16);
    k.src_port = src_port;
    return k;
}

static int key_equal(const struct flow_key *a, const struct flow_key *b)
{
    return a->protocol == b->protocol
        && a->src_port == b->src_port
        && memcmp(a->src_addr, b->src_addr, 16) == 0
        && memcmp(a->dst_addr, b->dst_addr, 16) == 0;
}

static struct state_entry *state_lookup(const struct flow_key *key)
{
    for (size_t i = 0; i < state_count; i++) {
        if (key_equal(&states[i].key, key))
            return &states[i];
    }
    return NULL;
}

static void state_sweep(void)
{
    uint64_t t = now_ms();
    size_t j = 0;
    for (size_t i = 0; i < state_count; i++) {
        if (states[i].expiry > t)
            states[j++] = states[i];
    }
    state_count = j;
}

/* ---- checksums ---- */

static uint16_t ones_complement_sum(const uint8_t *data, size_t len)
{
    uint32_t sum = 0;
    size_t   i   = 0;
    while (i + 1 < len) {
        sum += (uint32_t)(data[i] << 8) | data[i + 1];
        i += 2;
    }
    if (i < len)
        sum += (uint32_t)(data[i] << 8);
    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)(~sum & 0xFFFF);
}

static uint16_t udp_checksum(const uint8_t src[16], const uint8_t dst[16],
                             const uint8_t *udp, size_t udp_len)
{
    uint8_t pseudo[16 + 16 + 4 + 3 + 1];
    memcpy(pseudo, src, 16);
    memcpy(pseudo + 16, dst, 16);
    uint32_t len = (uint32_t)udp_len;
    pseudo[32] = (uint8_t)(len >> 24);
    pseudo[33] = (uint8_t)(len >> 16);
    pseudo[34] = (uint8_t)(len >> 8);
    pseudo[35] = (uint8_t)(len);
    pseudo[36] = pseudo[37] = pseudo[38] = 0;
    pseudo[39] = 17;

    size_t  total = sizeof(pseudo) + udp_len;
    uint8_t buf[sizeof(pseudo) + PKT_MAX];
    memcpy(buf, pseudo, sizeof(pseudo));
    memcpy(buf + sizeof(pseudo), udp, udp_len);
    return ones_complement_sum(buf, total);
}

/* ---- вердикты ---- */

enum verdict { ALLOW_NEW, ALLOW_STATE, DROP_NO_STATE, DROP_FOREIGN };


static void log_event(const char *ev, const uint8_t src[16], uint16_t sport,
                      uint16_t dport, const struct flow_key *key)
{
    char src_s[INET6_ADDRSTRLEN] = "(-)";
    if (src && inet_ntop(AF_INET6, src, src_s, sizeof(src_s)) == NULL)
        snprintf(src_s, sizeof(src_s), "(bad)");
    if (key)
        fprintf(stderr, "[flow-gate] %s src=%s sport=%u dport=%u "
                        "key=(proto=%u,src=%s,sport=%u)\n", ev, src_s, sport,
                        dport, key->protocol, src_s, key->src_port);
    else
        fprintf(stderr, "[flow-gate] %s src=%s sport=%u dport=%u\n",
                ev, src_s, sport, dport);
}

/* решение по датаграмме; создаёт/продлевает состояние для разрешённых */
static enum verdict gate_decide(const struct gate_cfg *cfg,
                                const uint8_t src[16],
                                uint16_t sport, uint16_t dport)
{
    /* граница экземпляра: радио-префикс fd4d:6f76:t:1::/64,
     * номер команды t берём из --src (fd4d:6f76:t:2::20 → байты 4..5) */
    uint16_t team = (uint16_t)((cfg->src_addr[4] << 8) | cfg->src_addr[5]);
    uint8_t  src_top[8];
    memcpy(src_top, src, 8);
    uint16_t src_word = (uint16_t)((src[4] << 8) | src[5]);
    if (!(src[0] == 0xfd && src[1] == 0x4d && src[2] == 0x6f && src[3] == 0x76
          && src_word == team && src[6] == 0x00 && src[7] == 0x01))
        return DROP_FOREIGN;

    struct flow_key key = flow_key_build(17 /* UDP */, src, cfg->src_addr, sport);
    struct state_entry *e = state_lookup(&key);
    uint64_t t = now_ms();

    if (dport == cfg->port_diag) {
        if (e == NULL && state_count < STATE_MAX) {
            e = &states[state_count++];
            e->key = key;
            e->expiry = t + cfg->ttl;
            e->packets = 0;
        }
        if (e != NULL) {
            e->expiry = t + cfg->ttl;
            e->packets++;
        }
        log_event("ALLOW_NEW", src, sport, dport, &key);
        return ALLOW_NEW;
    }
    if (e != NULL && e->expiry > t) {
        e->expiry = t + cfg->ttl;   /* любой разрешённый пакет продлевает */
        e->packets++;
        log_event("ALLOW_STATE", src, sport, dport, &key);
        return ALLOW_STATE;
    }
    log_event("DROP_NO_STATE", src, sport, dport, &key);
    return DROP_NO_STATE;
}

/* ---- сборка ответа: полный IPv6-пакет src=ctrl/alias dst=участник ---- */

static size_t build_response(const struct gate_cfg *cfg __attribute__((unused)),
                             const uint8_t participant_src[16],
                             uint16_t participant_sport,
                             const uint8_t *backend_reply, size_t reply_len,
                             uint8_t *out, size_t out_cap,
                             const uint8_t alias_src[16],
                             int payload_only)
{
    uint16_t sport;
    const uint8_t *data;
    size_t data_len;
    if (payload_only) {
        /* upstream отвечает сырыми данными: src-порт = публичный порт службы */
        sport = 0;
        for (size_t i = 0; i < upstream_count; i++) {
            if (memcmp(upstream[i].alias_addr, alias_src, 16) == 0) {
                sport = upstream[i].public_port;
                break;
            }
        }
        data = backend_reply;
        data_len = reply_len;
    } else {
        if (reply_len < 8)
            return 0;
        sport = (uint16_t)((backend_reply[0] << 8) | backend_reply[1]);
        data = backend_reply + 8;
        data_len = reply_len - 8;
    }
    if (40 + 8 + data_len > out_cap)
        return 0;

    uint8_t udp[8 + PKT_MAX];
    size_t  udp_len = 8 + data_len;
    udp[0] = (uint8_t)(sport >> 8);
    udp[1] = (uint8_t)(sport & 0xFF);
    udp[2] = (uint8_t)(participant_sport >> 8);
    udp[3] = (uint8_t)(participant_sport & 0xFF);
    udp[4] = (uint8_t)(udp_len >> 8);
    udp[5] = (uint8_t)(udp_len & 0xFF);
    udp[6] = udp[7] = 0;
    memcpy(udp + 8, data, data_len);

    uint16_t ck = udp_checksum(alias_src, participant_src, udp, udp_len);
    udp[6] = (uint8_t)(ck >> 8);
    udp[7] = (uint8_t)(ck & 0xFF);

    memset(out, 0, 40);
    out[0] = 0x60;
    out[4] = (uint8_t)(udp_len >> 8);
    out[5] = (uint8_t)(udp_len & 0xFF);
    out[6] = 17;
    out[7] = 64;
    memcpy(out + 8, alias_src, 16);
    memcpy(out + 24, participant_src, 16);
    memcpy(out + 40, udp, udp_len);
    return 40 + udp_len;
}

/* ---- upstream: разбор --upstream и резолв ---- */

/* формат: "<pub>=<host>:<port>@<alias6>[,<...>]" */
static int parse_upstream(char *spec)
{
    char *save = NULL;
    for (char *tok = strtok_r(spec, ",", &save); tok;
         tok = strtok_r(NULL, ",", &save)) {
        if (upstream_count >= UPSTREAM_MAX) {
            fprintf(stderr, "too many upstream targets (max %d)\n", UPSTREAM_MAX);
            return -1;
        }
        struct upstream_target *t = &upstream[upstream_count];
        memset(t, 0, sizeof(*t));
        char *eq = strchr(tok, '=');
        char *at = strchr(tok, '@');
        if (!eq || !at || at < eq) {
            fprintf(stderr, "bad --upstream entry: %s\n", tok);
            return -1;
        }
        *eq = 0;
        *at = 0;
        char *hostport = eq + 1;
        char *alias6 = at + 1;
        t->public_port = (uint16_t)atoi(tok);
        char *colon = strrchr(hostport, ':');
        if (!colon) {
            fprintf(stderr, "bad host:port in --upstream: %s\n", hostport);
            return -1;
        }
        *colon = 0;
        t->backend_port = (uint16_t)atoi(colon + 1);
        if (inet_pton(AF_INET6, alias6, t->alias_addr) != 1) {
            fprintf(stderr, "bad alias6 in --upstream: %s\n", alias6);
            return -1;
        }
        snprintf(t->host, sizeof(t->host), "%s", hostport);
        upstream_count++;
    }
    return 0;
}

static void resolve_upstream(void)
{
    for (size_t i = 0; i < upstream_count; i++) {
        struct upstream_target *t = &upstream[i];
        if (t->resolved)
            continue;
        struct addrinfo hints, *res = NULL;
        char port_s[8];
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;      /* сеть challenge — IPv4-алиасы */
        hints.ai_socktype = SOCK_DGRAM;
        snprintf(port_s, sizeof(port_s), "%u", t->backend_port);
        if (getaddrinfo(t->host, port_s, &hints, &res) == 0 && res) {
            memcpy(&t->peer, res->ai_addr, res->ai_addrlen);
            t->peer_len = res->ai_addrlen;
            t->resolved = 1;
            freeaddrinfo(res);
        } else {
            fprintf(stderr, "[flow-gate] resolve failed: %s:%u (ret — retry on next use)\n",
                    t->host, t->backend_port);
        }
    }
}

/* ---- слив ответов backend'а ---- */

/* Возвращает 1, если источник — порт диагностики/сессий ячейки. */
static int reply_from_diag(const struct sockaddr_in *from,
                           const struct gate_cfg *cfg)
{
    return from->sin_addr.s_addr == inet_addr(cfg->backend_host)
        && (ntohs(from->sin_port) == cfg->port_diag
            || ntohs(from->sin_port) == cfg->port_sess);
}

/* Сливает всё, что уже лежит в relay-сокете, и рассылает по маршрутам.
 * Не ждёт ответа: у моста l6 свой ARQ, и на его кадр ACK ответа не бывает —
 * ожидание после каждого пакета держит гейт лишние сотни миллисекунд и
 * разваливает канал. Ответ, пришедший позже, забирает select() основного
 * цикла. */
static void drain_replies(int relay, int in_sock,
                          const struct sockaddr_un *out_addr,
                          const struct gate_cfg *cfg)
{
    uint8_t reply[PKT_MAX], out[PKT_MAX];

    for (;;) {
        struct sockaddr_in from;
        socklen_t flen = sizeof(from);
        ssize_t r = recvfrom(relay, reply, sizeof(reply), MSG_DONTWAIT,
                             (struct sockaddr *)&from, &flen);
        if (r <= 0)
            return;                     /* пусто (EAGAIN) либо ошибка   */

        /* куда доставлять: маршрут по источнику ответа */
        const struct reply_route *route = NULL;
        const uint8_t *alias = NULL;
        int payload_only = 0;
        if (reply_from_diag(&from, cfg)) {
            route = &route_diag;
            alias = cfg->src_addr;
        } else {
            for (size_t i = 0; i < upstream_count; i++) {
                struct sockaddr_in *peer = (struct sockaddr_in *)&upstream[i].peer;
                if (upstream[i].resolved
                    && from.sin_addr.s_addr == peer->sin_addr.s_addr
                    && from.sin_port == peer->sin_port) {
                    route = &route_upstream[i];
                    alias = upstream[i].alias_addr;
                    payload_only = 1;
                    break;
                }
            }
        }
        if (route == NULL || !route->valid)
            continue;                       /* нет контекста — некому */

        const uint8_t *psrc = route->participant;
        uint16_t pport = route->sport;

        size_t out_len = build_response(cfg, psrc, pport, reply, (size_t)r,
                                        out, sizeof(out), alias, payload_only);
        if (out_len == 0)
            continue;
        if (sendto(in_sock, out, out_len, 0,
                   (struct sockaddr *)out_addr, sizeof(*out_addr)) < 0)
            perror("sendto(--out)");
    }
}

/* ---- daemon-режим ---- */

static int daemon_mode(const struct gate_cfg *cfg)
{
    signal(SIGINT, on_sigint);
    signal(SIGTERM, on_sigint);

    int in = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (in < 0) {
        perror("socket(AF_UNIX)");
        return 2;
    }
    int sockbuf = 1 << 20;          /* ARQ-пачки не должны теряться */
    setsockopt(in, SOL_SOCKET, SO_RCVBUF, &sockbuf, sizeof(sockbuf));
    setsockopt(in, SOL_SOCKET, SO_SNDBUF, &sockbuf, sizeof(sockbuf));
    unlink(cfg->in_path);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, cfg->in_path, sizeof(addr.sun_path) - 1);
    if (bind(in, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind(--in)");
        return 2;
    }
    chmod(cfg->in_path, 0600);

    int relay = socket(AF_INET, SOCK_DGRAM, 0);
    if (relay < 0) {
        perror("socket(AF_INET)");
        return 2;
    }
    int relaybuf = 4 << 20;        /* поток ответов l6 (ARQ) — пачки кадров */
    setsockopt(relay, SOL_SOCKET, SO_RCVBUF, &relaybuf, sizeof(relaybuf));
    struct sockaddr_in be;
    memset(&be, 0, sizeof(be));
    be.sin_family = AF_INET;
    be.sin_addr.s_addr = inet_addr(cfg->backend_host);

    struct sockaddr_un out_addr;
    memset(&out_addr, 0, sizeof(out_addr));
    out_addr.sun_family = AF_UNIX;
    strncpy(out_addr.sun_path, cfg->out_path, sizeof(out_addr.sun_path) - 1);

    fprintf(stderr, "[flow-gate] up: in=%s out=%s backend=%s ttl=%ld\n",
            cfg->in_path, cfg->out_path, cfg->backend_host, (long)(cfg->ttl / 1000));

    uint8_t pkt[PKT_MAX];
    int maxfd = (in > relay) ? in : relay;
    while (!g_stop) {
        /* ждём ИЛИ uplink-пакет, ИЛИ ответ backend'а: ответ ARQ-канала (l6)
         * приходит и тогда, когда гейт ничего не пересылает — его нужно
         * отдать участнику сразу, а не копить до следующего пакета. */
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(in, &rfds);
        FD_SET(relay, &rfds);
        struct timeval tv = {1, 0};
        int ready = select(maxfd + 1, &rfds, NULL, NULL, &tv);
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            perror("select");
            break;
        }
        if (ready == 0) {
            state_sweep();
            continue;
        }

        if (FD_ISSET(relay, &rfds)) {
            drain_replies(relay, in, &out_addr, cfg);
            state_sweep();
        }
        if (!FD_ISSET(in, &rfds))
            continue;

        ssize_t n = recvfrom(in, pkt, sizeof(pkt), 0, NULL, NULL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            perror("recvfrom");
            break;
        }
        state_sweep();
        if ((size_t)n < 48 || (pkt[0] >> 4) != 6 || pkt[6] != 17) {
            log_event("DROP_MALFORMED", NULL, 0, 0, NULL);
            continue;
        }
        const uint8_t *src = pkt + 8;
        const uint8_t *udp = pkt + 40;
        uint16_t sport = (uint16_t)((udp[0] << 8) | udp[1]);
        uint16_t dport = (uint16_t)((udp[2] << 8) | udp[3]);

        enum verdict v = gate_decide(cfg, src, sport, dport);
        if (v == DROP_FOREIGN || v == DROP_NO_STATE)
            continue;

        /* цель форвардинга: upstream-релей или внутренний backend */
        size_t up_idx = upstream_count;
        for (size_t i = 0; i < upstream_count; i++) {
            if (upstream[i].public_port == dport) {
                up_idx = i;
                break;
            }
        }
        if (up_idx < upstream_count) {
            struct upstream_target *up = &upstream[up_idx];
            if (!up->resolved) {
                log_event("RELAY_UNRESOLVED", src, sport, dport, NULL);
                continue;
            }
            /* upstream-службы (l5/l6) — самостоятельные UDP-протоколы:
             * пересылаем только payload, без добавленного нами UDP-заголовка
             * (его ждут лишь диагностика/сессии ячейки). */
            if ((size_t)n < 48 || sendto(relay, udp + 8, (size_t)n - 48, 0,
                       (struct sockaddr *)&up->peer, up->peer_len) < 0) {
                log_event("BACKEND_SEND_FAIL", src, sport, dport, NULL);
                continue;
            }
            memcpy(route_upstream[up_idx].participant, src, 16);
            route_upstream[up_idx].sport = sport;
            route_upstream[up_idx].valid = 1;
        } else {
            be.sin_port = htons(dport);
            if (sendto(relay, udp, (size_t)n - 40, 0,
                       (struct sockaddr *)&be, sizeof(be)) < 0) {
                log_event("BACKEND_SEND_FAIL", src, sport, dport, NULL);
                continue;
            }
            if (dport == cfg->port_diag || dport == cfg->port_sess) {
                memcpy(route_diag.participant, src, 16);
                route_diag.sport = sport;
                route_diag.valid = 1;
            }
        }
        /* ответ backend придёт асинхронно: каждая датаграмма уходит
         * участнику отдельным downlink-пакетом (ARQ-поток l6 — это пачки
         * кадров, часто без ответа на каждый кадр). */
    }
    close(relay);
    close(in);
    unlink(cfg->in_path);
    fprintf(stderr, "[flow-gate] down\n");
    return 0;
}

/* ---- разовый разбор пакета (handout/отладка) ---- */

static int packet_mode(const struct gate_cfg *cfg, const char *file)
{
    FILE *f = fopen(file, "rb");
    if (!f) {
        perror("open");
        return 2;
    }
    uint8_t pkt[PKT_MAX];
    size_t len = fread(pkt, 1, sizeof(pkt), f);
    fclose(f);
    if (len < 48 || (pkt[0] >> 4) != 6 || pkt[6] != 17) {
        fprintf(stderr, "not an IPv6/UDP packet\n");
        return 2;
    }
    const uint8_t *src = pkt + 8;
    const uint8_t *udp = pkt + 40;
    uint16_t sport = (uint16_t)((udp[0] << 8) | udp[1]);
    uint16_t dport = (uint16_t)((udp[2] << 8) | udp[3]);

    state_sweep();
    enum verdict v = gate_decide(cfg, src, sport, dport);
    switch (v) {
    case ALLOW_NEW:
        printf("ALLOW_NEW sport=%u dport=%u\n", sport, dport);
        return 0;
    case ALLOW_STATE:
        printf("ALLOW_STATE sport=%u dport=%u\n", sport, dport);
        return 0;
    case DROP_FOREIGN:
        printf("DROP_FOREIGN\n");
        return 1;
    default:
        printf("DROP_NO_STATE sport=%u dport=%u\n", sport, dport);
        return 1;
    }
}

static int parse_usage(const char *prog)
{
    fprintf(stderr,
            "usage:\n"
            "  %s --in <unix.sock> --out <unix.sock> --src <ctrl6> "
            "[--backend 127.0.0.1] [--ttl 60sec]\n"
            "       [--upstream pub=host:port@alias6,pub=host:port@alias6]\n"
            "  %s --packet <file.bin> --src <ctrl6>\n",
            prog, prog);
    return 2;
}

int main(int argc, char **argv)
{
    struct gate_cfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.backend_host = "127.0.0.1";
    cfg.port_diag    = PORT_DIAGNOSTICS;
    cfg.port_sess    = PORT_SESSIONS;
    cfg.ttl          = STATE_TTL_MS;

    const char *packet_file = NULL;
    const char *src_str     = NULL;
    char       *upstream_spec = NULL;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--in") && i + 1 < argc)
            cfg.in_path = argv[++i];
        else if (!strcmp(a, "--out") && i + 1 < argc)
            cfg.out_path = argv[++i];
        else if (!strcmp(a, "--backend") && i + 1 < argc)
            cfg.backend_host = argv[++i];
        else if (!strcmp(a, "--ttl") && i + 1 < argc)
            cfg.ttl = (uint64_t)atol(argv[++i]) * 1000;   /* секунды -> ms */
        else if (!strcmp(a, "--src") && i + 1 < argc)
            src_str = argv[++i];
        else if (!strcmp(a, "--packet") && i + 1 < argc)
            packet_file = argv[++i];
        else if (!strcmp(a, "--upstream") && i + 1 < argc)
            upstream_spec = argv[++i];
        else
            return parse_usage(argv[0]);
    }
    if (!src_str || (!cfg.in_path && !packet_file))
        return parse_usage(argv[0]);
    if (inet_pton(AF_INET6, src_str, cfg.src_addr) != 1) {
        fprintf(stderr, "bad --src address\n");
        return 2;
    }
    if (upstream_spec && parse_upstream(upstream_spec) != 0)
        return 2;
    if (packet_file)
        return packet_mode(&cfg, packet_file);
    if (!cfg.out_path)
        return parse_usage(argv[0]);
    resolve_upstream();
    return daemon_mode(&cfg);
}
