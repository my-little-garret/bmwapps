// SPDX-License-Identifier: GPL-3.0-or-later
// rgtap: MyTube's read-only tap of CarPlay route guidance inside the head unit's carplay process.
//
// Stage 2 of MyTube's route guidance card (driveview-d rg.js). NOT installed or armed by driveview-d 0.1.11: that
// release only probes the car (rg.probe) for the exported Cinemo symbol this library takes. A later release arms it
// (an LD_PRELOAD for carplay.service beside Maps on cluster's, with a crash guard) once a probe of a real iDrive 7 says
// the symbol is there and imported across objects, so the loader's interposition reaches it.
//
// What it does: carplay (Cinemo) decodes every iAP2 control message the phone sends through
// NmeIAP2Message::Decode(const unsigned char*, int); BMW's own carplay already asks the phone for route guidance (its
// cluster turn box). This library defines that symbol, passes each call on unchanged, and copies the message to
// driveview-d as one UDP datagram on 127.0.0.1 (rg.js MAGIC: "MTRG" | 1 | kind | pid | message). It changes no message,
// sends nothing to the phone and holds no lock.
//
// Why it cannot crash carplay on a wrong guess:
//  - The hook forwards all six integer argument registers and returns RAX:RDX as they came back, so the call is the
//    same whatever the real return type or a hidden struct-return pointer (the mangled name fixes the parameters:
//    const unsigned char*, int; no float or stack arguments).
//  - It never reads the message itself: the kernel copies it into the datagram (sendmsg), and a pointer that is not one
//    (a static member, a struct return shifting the arguments) fails with EFAULT, no signal. The receiver parses.
//  - Non-blocking, no allocation, no lock; built with unwind tables so a C++ exception from Decode passes through.
//  - Only in a process named carplay (MYTUBE_RG_COMM): any child that inherits LD_PRELOAD runs untouched.
// The approach (hook Decode, parse 0x52xx elsewhere) is the one nivanikov/EntryNav2-CarPlay-Cluster (BMW EntryNav2) and
// luka-dev/mib2q-carplay-rgi (Audi MIB2) use on their Cinemo builds; no code of theirs is in this file.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

// the car's glibc is older than the one this may be built against: dlsym's first version (it moved into libc in 2.34)
#if defined(__x86_64__)
__asm__(".symver dlsym,dlsym@GLIBC_2.2.5");
#endif

#define DECODE "_ZN14NmeIAP2Message6DecodeEPKhi"   // NmeIAP2Message::Decode(const unsigned char*, int)
#define PORT_DEFAULT 42160
#define CAP 8192                                    // a route guidance message is well under 2 kB

typedef struct { long a, b; } ret2;
typedef ret2 (*fn6)(long, long, long, long, long, long);

static fn6 real_decode;
static int sock_fd = -1;
static struct sockaddr_in dst;
static unsigned char head[10];                     // MTRG | 1 | kind | pid
static volatile int active;

static void put32(unsigned char *p, unsigned v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

// one datagram: the header, then len bytes at ptr; 0 when the kernel could read them (a pointer that is none: EFAULT)
static int send_copy(unsigned char kind, const void *ptr, size_t len) {
    unsigned char h[10];
    memcpy(h, head, sizeof h);
    h[5] = kind;
    struct iovec iov[2] = { { h, sizeof h }, { (void *)ptr, len } };
    struct msghdr m;
    memset(&m, 0, sizeof m);
    m.msg_name = &dst;
    m.msg_namelen = sizeof dst;
    m.msg_iov = iov;
    m.msg_iovlen = len ? 2 : 1;
    return sendmsg(sock_fd, &m, MSG_DONTWAIT | MSG_NOSIGNAL) < 0 ? -1 : 0;
}

// the message: (data, len) as a member function gets them (this, data, len); else as a static one (data, len); else
// after a struct-return pointer (ret, this, data, len). The first pair the kernel can read is sent.
static void forward(long a1, long a2, long a3, long a4) {
    const long pairs[3][2] = { { a2, a3 }, { a1, a2 }, { a3, a4 } };
    for (int i = 0; i < 3; i++) {
        const long p = pairs[i][0], n = (int)pairs[i][1];
        if ((unsigned long)p < 4096 || n < 6 || n > 65535) continue;
        if (send_copy(1, (const void *)p, n > CAP ? CAP : (size_t)n) == 0) return;
        if (errno != EFAULT) return;              // the socket's own trouble (a full buffer): this one is dropped
    }
}

ret2 rgtap_decode(long a1, long a2, long a3, long a4, long a5, long a6) __asm__(DECODE);
ret2 rgtap_decode(long a1, long a2, long a3, long a4, long a5, long a6) {
    fn6 real = real_decode;
    if (!real) real = real_decode = (fn6)dlsym(RTLD_NEXT, DECODE);
    if (!real) { ret2 none = { 0, 0 }; return none; }   // (unreachable: a caller of Decode links the real one)
    ret2 r = real(a1, a2, a3, a4, a5, a6);
    if (active) forward(a1, a2, a3, a4);
    return r;
}

static int is_target(void) {
    const char *want = getenv("MYTUBE_RG_COMM");
    char comm[32];
    int fd = open("/proc/self/comm", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t n = read(fd, comm, sizeof comm - 1);
    close(fd);
    if (n <= 0) return 0;
    comm[n] = 0;
    if (comm[n - 1] == '\n') comm[n - 1] = 0;
    return strcmp(comm, want && *want ? want : "carplay") == 0;
}

__attribute__((constructor)) static void rgtap_init(void) {
    real_decode = (fn6)dlsym(RTLD_NEXT, DECODE);
    if (!is_target()) return;
    const char *port = getenv("MYTUBE_RG_PORT");
    long p = port && *port ? strtol(port, 0, 10) : PORT_DEFAULT;
    if (p <= 0 || p > 65535) return;
    sock_fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (sock_fd < 0) return;
    memset(&dst, 0, sizeof dst);
    dst.sin_family = AF_INET;
    dst.sin_port = htons((unsigned short)p);
    dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    memcpy(head, "MTRG", 4);
    head[4] = 1;
    put32(head + 6, (unsigned)getpid());
    static const char hello[] = "rgtap 1 decode=" DECODE;
    static const char nodec[] = "rgtap 1 decode=none";
    if (real_decode) send_copy(2, hello, sizeof hello - 1); else send_copy(2, nodec, sizeof nodec - 1);
    active = 1;
}
