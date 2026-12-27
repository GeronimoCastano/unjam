/* Linux hides the network calls from strict C11 without this. */
#if !defined(_GNU_SOURCE) && defined(__linux__)
#define _GNU_SOURCE 1
#endif
#include "wire.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET Wire;
#define NONE INVALID_SOCKET
#define close closesocket
#define poll WSAPoll
#define WAITS (WSAGetLastError() == WSAEWOULDBLOCK)
#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
typedef int Wire;
#define NONE (-1)
#define WAITS (errno == EINPROGRESS || errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
#endif

#if defined(__APPLE__) && !defined(WIRE_OWN_SEARCH)
#include <dns_sd.h>
#else
#define OWN_SEARCH
#ifndef _WIN32
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#endif
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

/* A device that is off gives no answer, and one that warms its lamp takes its time. */
#define CONNECT_MS 6000
#define SILENCE_MS 90000
#define SLICE_MS 100
#define MOST_BYTES (512u * 1024 * 1024)

static atomic_int stops;

void wire_stop(void) { atomic_fetch_add(&stops, 1); }

static int64_t now_ms(void) {
#ifdef _WIN32
    return (int64_t)GetTickCount64();
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
#endif
}

static int ready(void) {
#ifdef _WIN32
    static atomic_int started;
    WSADATA data;
    if (!atomic_load(&started)) {
        if (WSAStartup(MAKEWORD(2, 2), &data)) return 0;
        atomic_store(&started, 1);
    }
#endif
    return 1;
}

static void prepare(Wire s) {
#ifdef _WIN32
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
#else
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
    fcntl(s, F_SETFD, FD_CLOEXEC);
#endif
#ifdef SO_NOSIGPIPE
    int quiet = 1;
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &quiet, sizeof quiet);
#endif
}

/* Waits in short slices, so a stop takes effect at once. 0 is ready. */
static int wait_for(Wire s, short what, int ms, int turn) {
    int64_t end = now_ms() + ms;
    for (;;) {
        if (atomic_load(&stops) != turn) return 5;
        struct pollfd one = {.fd = s, .events = what};
        int64_t left = end - now_ms();
        if (left <= 0) return 3;
        int n = poll(&one, 1, left < SLICE_MS ? (int)left : SLICE_MS);
        if (n > 0) return 0;
    }
}

static int reach(const char *host, int port, int turn, Wire *out) {
    struct addrinfo wish = {.ai_socktype = SOCK_STREAM}, *all = NULL;
    char service[8];
    if (port < 1 || port > 65535) return 1;
    snprintf(service, sizeof service, "%d", port);
    if (getaddrinfo(host, service, &wish, &all)) return 1;
    int result = 2;
    for (struct addrinfo *a = all; a && result != 5; a = a->ai_next) {
        Wire s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == NONE) continue;
        prepare(s);
        int failed = connect(s, a->ai_addr, (int)a->ai_addrlen) != 0;
        if (failed && WAITS) {
            int problem = 0;
            socklen_t size = sizeof problem;
            result = wait_for(s, POLLOUT, CONNECT_MS, turn);
            if (!result) failed = getsockopt(s, SOL_SOCKET, SO_ERROR, (void *)&problem, &size) || problem;
        }
        if (!failed) { *out = s; result = 0; break; }
        if (result != 5) result = 2;
        close(s);
    }
    freeaddrinfo(all);
    return result;
}

int wire_ask(const char *host, int port, const char *question, const char *answer) {
    char part[16384];
    int turn = atomic_load(&stops), result;
    Wire s = NONE;
    if (!ready()) return 2;
    FILE *from = fopen(question, "rb");
    if (!from) return 4;
    result = reach(host, port, turn, &s);
    if (result) { fclose(from); return result; }
    size_t size;
    while (!result && (size = fread(part, 1, sizeof part, from)) > 0) {
        for (size_t at = 0; !result && at < size;) {
            long n = send(s, part + at, (int)(size - at), MSG_NOSIGNAL);
            if (n > 0) at += (size_t)n;
            else if (n < 0 && WAITS) result = wait_for(s, POLLOUT, SILENCE_MS, turn);
            else result = 2;
        }
    }
    fclose(from);
    FILE *to = result ? NULL : fopen(answer, "wb");
    if (!result && !to) result = 4;
    for (size_t all = 0; !result;) {
        long n = recv(s, part, sizeof part, 0);
        if (n == 0) break;
        if (n > 0) {
            all += (size_t)n;
            if (all > MOST_BYTES || fwrite(part, 1, (size_t)n, to) != (size_t)n) result = 4;
        } else if (WAITS) {
            result = wait_for(s, POLLIN, SILENCE_MS, turn);
        } else {
            /* A printer that resets a connection it has finished has still answered. */
            if (!all) result = 2;
            break;
        }
    }
    if (to && fclose(to) && !result) result = 4;
    close(s);
    return result;
}

/* Printers */

#define MOST 32
#define NAME 256

typedef struct {
    char name[NAME], host[NAME];
    int port, scan;
} Found;

typedef struct {
    Found all[MOST];
    int count;
} List;

static int write_list(const List *list, const char *path) {
    FILE *to = fopen(path, "wb");
    if (!to) return 4;
    for (int i = 0; i < list->count; i++) {
        const Found *f = &list->all[i];
        if (!f->host[0] || !f->port) continue;
        fprintf(to, "%s\t", f->scan ? "scan" : "print");
        for (const char *p = f->name; *p; p++) fputc((unsigned char)*p < 32 ? ' ' : *p, to);
        fprintf(to, "\t%s\t%d\n", f->host, f->port);
    }
    return fclose(to) ? 4 : 0;
}

static const char *const SERVICES[2] = {"_ipp._tcp", "_uscan._tcp"};

static Found *entry(List *list, const char *name, int scan) {
    for (int i = 0; i < list->count; i++)
        if (list->all[i].scan == scan && !strcmp(list->all[i].name, name)) return &list->all[i];
    if (list->count == MOST) return NULL;
    Found *f = &list->all[list->count++];
    memset(f, 0, sizeof *f);
    snprintf(f->name, sizeof f->name, "%s", name);
    f->scan = scan;
    return f;
}

#ifndef OWN_SEARCH

typedef struct {
    List *list;
    DNSServiceRef shared, resolving[MOST];
} Search;

static void DNSSD_API resolved(DNSServiceRef ref, DNSServiceFlags flags, uint32_t interface, DNSServiceErrorType error,
                               const char *full, const char *host, uint16_t port, uint16_t size, const unsigned char *text,
                               void *context) {
    (void)ref, (void)flags, (void)interface, (void)full, (void)size, (void)text;
    Found *f = context;
    if (error) return;
    snprintf(f->host, sizeof f->host, "%s", host);
    size_t n = strlen(f->host);
    if (n && f->host[n - 1] == '.') f->host[n - 1] = 0;
    f->port = ntohs(port);
}

static void DNSSD_API browsed(DNSServiceRef ref, DNSServiceFlags flags, uint32_t interface, DNSServiceErrorType error,
                              const char *name, const char *type, const char *domain, void *context) {
    (void)ref;
    Search *search = context;
    if (error || !(flags & kDNSServiceFlagsAdd)) return;
    int before = search->list->count;
    Found *f = entry(search->list, name, strstr(type, "_uscan") != NULL);
    if (!f || search->list->count == before) return;
    DNSServiceRef one = search->shared;
    if (!DNSServiceResolve(&one, kDNSServiceFlagsShareConnection, interface, name, type, domain, resolved, f))
        search->resolving[before] = one;
}

int wire_look(int ms, const char *answer) {
    List *list = calloc(1, sizeof *list);
    Search search = {.list = list};
    int turn = atomic_load(&stops), result = 0;
    if (!list || DNSServiceCreateConnection(&search.shared)) { free(list); return 6; }
    DNSServiceRef browse[2] = {search.shared, search.shared};
    for (int i = 0; i < 2 && !result; i++)
        if (DNSServiceBrowse(&browse[i], kDNSServiceFlagsShareConnection, 0, SERVICES[i], "local.", browsed, &search)) result = 6;
    int64_t end = now_ms() + ms;
    while (!result && now_ms() < end) {
        int waited = wait_for(DNSServiceRefSockFD(search.shared), POLLIN, (int)(end - now_ms()), turn);
        if (waited == 5) result = 5;
        else if (!waited && DNSServiceProcessResult(search.shared)) result = 6;
    }
    /* This ends every search that shares the connection. */
    DNSServiceRefDeallocate(search.shared);
    if (!result) result = write_list(list, answer);
    free(list);
    return result;
}

#else

typedef struct {
    char name[NAME];
    unsigned char ip[4];
} Address;

typedef struct {
    List *list;
    char target[MOST][NAME];
    Address hosts[MOST];
    int host_count;
} Search;

/* Reads the name at `at` as text and returns where it ends, or 0 for a broken one. The first label may
   hold dots, so its length comes back too. */
static int read_name(const unsigned char *data, int size, int at, char *out, int *first) {
    int end = 0, used = 0, hops = 0;
    if (first) *first = 0;
    for (;;) {
        if (at < 0 || at >= size) return 0;
        int n = data[at];
        if ((n & 0xC0) == 0xC0) {
            if (at + 1 >= size || ++hops > 16) return 0;
            if (!end) end = at + 2;
            at = (n & 0x3F) << 8 | data[at + 1];
            continue;
        }
        if (n > 63) return 0;
        if (!n) { out[used] = 0; return end ? end : at + 1; }
        if (at + 1 + n > size || used + n + 2 > NAME) return 0;
        if (used) out[used++] = '.';
        for (int i = 0; i < n; i++) out[used++] = data[at + 1 + i] ? (char)data[at + 1 + i] : ' ';
        if (first && !*first) *first = used;
        at += n + 1;
    }
}

static int same(const char *a, const char *b) {
    for (;; a++, b++) {
        int x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (x != y) return 0;
        if (!x) return 1;
    }
}

/* The service that a full name ends in, or -1. `first` is the length of its own part. */
static int service_of(const char *name, int first) {
    char tail[64];
    for (int i = 0; i < 2; i++) {
        snprintf(tail, sizeof tail, ".%s.local", SERVICES[i]);
        if (same(name + first, tail)) return i;
    }
    return -1;
}

static void read_reply(Search *search, const unsigned char *data, int size) {
    char name[NAME], other[NAME];
    int first;
    if (size < 12 || !(data[2] & 0x80)) return;
    int questions = data[4] << 8 | data[5], at = 12;
    int records = (data[6] << 8 | data[7]) + (data[8] << 8 | data[9]) + (data[10] << 8 | data[11]);
    while (questions-- > 0) {
        at = read_name(data, size, at, name, NULL);
        if (!at) return;
        at += 4;
    }
    while (records-- > 0) {
        at = read_name(data, size, at, name, &first);
        if (!at || at + 10 > size) return;
        int type = data[at] << 8 | data[at + 1], length = data[at + 8] << 8 | data[at + 9];
        int body = at + 10;
        at = body + length;
        if (at > size) return;
        if (type == 12 && read_name(data, size, body, other, &first)) {
            int service = service_of(other, first);
            if (service >= 0) { other[first] = 0; entry(search->list, other, service); }
        } else if (type == 33 && length > 6 && read_name(data, size, body + 6, other, NULL)) {
            int service = service_of(name, first);
            if (service < 0) continue;
            name[first] = 0;
            Found *f = entry(search->list, name, service);
            if (!f) continue;
            f->port = data[body + 4] << 8 | data[body + 5];
            snprintf(search->target[f - search->list->all], NAME, "%s", other);
        } else if (type == 1 && length == 4 && search->host_count < MOST) {
            Address *a = &search->hosts[search->host_count++];
            snprintf(a->name, sizeof a->name, "%s", name);
            memcpy(a->ip, data + body, 4);
        }
    }
}

static int question(unsigned char *out) {
    int at = 12;
    memset(out, 0, 12);
    out[5] = 2;
    for (int i = 0; i < 2; i++) {
        char name[64];
        snprintf(name, sizeof name, "%s.local", SERVICES[i]);
        for (char *part = name; part;) {
            char *dot = strchr(part, '.');
            size_t n = dot ? (size_t)(dot - part) : strlen(part);
            out[at++] = (unsigned char)n;
            memcpy(out + at, part, n);
            at += (int)n;
            part = dot ? dot + 1 : NULL;
        }
        out[at++] = 0;
        out[at++] = 0; out[at++] = 12;
        /* The top bit asks for an answer to this socket alone, so the app needs no permission to listen. */
        out[at++] = 0x80; out[at++] = 1;
    }
    return at;
}

static void ask_everyone(Wire s, const unsigned char *data, int size) {
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(5353)};
    to.sin_addr.s_addr = htonl(0xE00000FBu);
#ifndef _WIN32
    /* The system would ask on one network only, and that may be a VPN. */
    struct ifaddrs *all = NULL;
    if (!getifaddrs(&all)) {
        for (struct ifaddrs *a = all; a; a = a->ifa_next) {
            if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
            if (!(a->ifa_flags & IFF_UP) || !(a->ifa_flags & IFF_MULTICAST) || (a->ifa_flags & IFF_LOOPBACK)) continue;
            struct in_addr own = ((struct sockaddr_in *)(void *)a->ifa_addr)->sin_addr;
            if (!setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, &own, sizeof own))
                sendto(s, data, (size_t)size, MSG_NOSIGNAL, (struct sockaddr *)&to, sizeof to);
        }
        freeifaddrs(all);
        return;
    }
#endif
    sendto(s, (const char *)data, size, MSG_NOSIGNAL, (struct sockaddr *)&to, sizeof to);
}

int wire_look(int ms, const char *answer) {
    unsigned char data[9000], wish[128];
    int turn = atomic_load(&stops), result = 0, size = question(wish);
    if (!ready()) return 6;
    Wire s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == NONE) return 6;
    List *list = calloc(1, sizeof *list);
    Search *search = calloc(1, sizeof *search);
    if (!list || !search) { close(s); free(list); free(search); return 6; }
    search->list = list;
    prepare(s);
    int64_t start = now_ms(), asked = 0;
    while (!result && now_ms() - start < ms) {
        /* A question can get lost, so it goes out again each second. */
        if (!asked || now_ms() - asked >= 1000) { ask_everyone(s, wish, size); asked = now_ms(); }
        int waited = wait_for(s, POLLIN, 200, turn);
        if (waited == 5) result = 5;
        if (waited) continue;
        long n = recv(s, (char *)data, sizeof data, 0);
        if (n > 0) read_reply(search, data, (int)n);
    }
    close(s);
    for (int i = 0; i < list->count; i++) {
        for (int j = 0; j < search->host_count; j++) {
            const Address *a = &search->hosts[j];
            if (!search->target[i][0] || !same(a->name, search->target[i])) continue;
            snprintf(list->all[i].host, NAME, "%d.%d.%d.%d", a->ip[0], a->ip[1], a->ip[2], a->ip[3]);
            break;
        }
    }
    if (!result) result = write_list(list, answer);
    free(search);
    free(list);
    return result;
}

#endif
