// SPDX-License-Identifier: MIT
// A trial for issue 321: can one process open the card's driver, make the calls for another and share the card's memory with it?
// share_test opens the driver and starts itself again as the client. The card has to be started (windfall-mac start) and idle.
// clang -O2 -Wall -I../../../include share_test.c -framework IOKit -framework CoreFoundation -o share_test
#include <IOKit/IOKitLib.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/mach_vm.h>
#include <servers/bootstrap.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "windfall_service.h"

extern char **environ;
enum { CALL = 100, MEMORY, VERIFY, CONNECTION, BYE };
typedef struct { mach_msg_header_t h; uint64_t v[8]; } Plain;
typedef struct { mach_msg_header_t h; mach_msg_body_t body; mach_msg_port_descriptor_t port; uint64_t v[8]; } Ported;
typedef union { Plain p; Ported q; uint8_t room[512]; } Buffer;

static double us(uint64_t t) {
    static mach_timebase_info_data_t b;
    if (!b.denom) mach_timebase_info(&b);
    return (double)t * b.numer / b.denom / 1000;
}
static double gbs(uint64_t bytes, uint64_t t) { return bytes / us(t) / 1000; }
static void check(const char *what, kern_return_t r) {
    printf("%s: %s (0x%x)\n", what, r ? "FAILED" : "ok", r);
    fflush(stdout);
}
static uint32_t pattern(uint32_t seed, uint64_t i) { return (uint32_t)(i * 2654435761u) ^ seed; }
static void speed(const char *who, const char *where, volatile uint32_t *at, uint64_t bytes, uint32_t seed) {
    uint32_t *plain = malloc(bytes);
    for (uint64_t i = 0; i < bytes / 4; i++) plain[i] = pattern(seed, i);
    uint64_t best = ~0ull, back = ~0ull;
    for (int k = 0; k < 5; k++) {
        uint64_t t = mach_absolute_time();
        memcpy((void *)at, plain, bytes);
        __sync_synchronize();
        t = mach_absolute_time() - t;
        if (t < best) best = t;
    }
    const uint64_t some = bytes < (1u << 20) ? bytes : 1u << 20; // reads over PCIe are slow
    uint64_t t = mach_absolute_time();
    memcpy(plain, (void *)at, some);
    back = mach_absolute_time() - t;
    printf("%s, %s: writes %.2f GB/s, reads %.3f GB/s\n", who, where, gbs(bytes, best), gbs(some, back));
    fflush(stdout);
    free(plain);
}
static uint64_t wrong(volatile uint32_t *at, uint64_t bytes, uint32_t seed) {
    uint64_t bad = 0;
    for (uint64_t i = 0; i < bytes / 4; i += 61) bad += at[i] != pattern(seed, i);
    return bad;
}

static int client(const char *name) {
    mach_port_t server = 0, reply = 0;
    check("client: finds the helper", bootstrap_look_up(bootstrap_port, name, &server));
    if (!server) return 1;
    mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &reply);
    Buffer b;
#define ASK(op, a0, a1) ({ memset(&b, 0, sizeof b); b.p.h.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE); \
    b.p.h.msgh_remote_port = server; b.p.h.msgh_local_port = reply; b.p.h.msgh_id = op; b.p.v[0] = a0; b.p.v[1] = a1; \
    mach_msg(&b.p.h, MACH_SEND_MSG | MACH_RCV_MSG | MACH_RCV_TIMEOUT, sizeof(Plain), sizeof b, reply, 10000, 0); })
    ASK(CALL, 0, 0); // warm
    const int kCalls = 20000;
    uint64_t t = mach_absolute_time();
    for (int i = 0; i < kCalls; i++) ASK(CALL, 0, 0);
    printf("client: INFO through the helper takes %.2f us\n", us(mach_absolute_time() - t) / kCalls);
    for (int host = 0; host < 2; host++) {
        const char *where = host ? "host window" : "VRAM";
        kern_return_t r = ASK(MEMORY, host, 0);
        if (r || !b.q.port.name || !(b.q.h.msgh_bits & MACH_MSGH_BITS_COMPLEX)) { printf("client: no %s from the helper (0x%x)\n", where, r); continue; }
        const uint64_t size = b.q.v[0], at = b.q.v[1], bytes = b.q.v[2];
        mach_vm_address_t address = 0;
        r = mach_vm_map(mach_task_self(), &address, size, 0, VM_FLAGS_ANYWHERE, b.q.port.name, 0, FALSE, VM_PROT_READ | VM_PROT_WRITE, VM_PROT_READ | VM_PROT_WRITE, VM_INHERIT_NONE);
        printf("client: %llu MiB of %s, a block of %llu KiB at 0x%llx: ", size >> 20, where, bytes >> 10, at);
        check("maps it", r);
        if (r) continue;
        volatile uint32_t *p = (volatile uint32_t *)(address + at);
        printf("client, %s: %llu wrong of what the helper wrote\n", where, wrong(p, bytes, 1)), fflush(stdout);
        speed("client", where, p, bytes, 2);
        ASK(VERIFY, host, 2);
        printf("helper, %s: %llu wrong of what the client wrote\n", where, b.p.v[0]), fflush(stdout);
    }
    const kern_return_t r = ASK(CONNECTION, 0, 0);
    printf("client: the connection itself: 0x%x, port %u\n", r, r ? 0 : b.q.port.name), fflush(stdout);
    ASK(BYE, 0, 0);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "client")) return client(argv[2]);
    const io_service_t service = wf_find_accelerator();
    io_connect_t conn = 0;
    check("helper: opens the driver", service ? IOServiceOpen(service, mach_task_self(), 0, &conn) : kIOReturnNoDevice);
    if (!conn) return 1;
    uint64_t info[10] = {0};
    uint32_t n = 10;
    check("helper: INFO", IOConnectCallScalarMethod(conn, WF_SEL_INFO, NULL, 0, info, &n));
    const int kCalls = 20000;
    uint64_t t = mach_absolute_time();
    for (int i = 0; i < kCalls; i++) n = 10, IOConnectCallScalarMethod(conn, WF_SEL_INFO, NULL, 0, info, &n);
    printf("helper: INFO directly takes %.2f us\n", us(mach_absolute_time() - t) / kCalls);

    mach_vm_address_t base[2] = {0, 0};
    mach_vm_size_t size[2] = {0, 0};
    uint64_t block[2] = {0, 0}, at[2] = {0, 0}, bytes = 8u << 20;
    mach_port_t entry[2] = {0, 0};
    for (int host = 0; host < 2; host++) {
        const char *where = host ? "host window" : "VRAM";
        kern_return_t r = IOConnectMapMemory64(conn, host ? WF_MAP_HOST_WINDOW : WF_MAP_VRAM, mach_task_self(), &base[host], &size[host], kIOMapAnywhere);
        printf("%s, %llu MiB. ", where, size[host] >> 20);
        check("helper: maps it", r);
        if (r) continue;
        const uint64_t want[2] = {bytes, host ? WF_ALLOC_HOST : 0};
        n = 1;
        r = IOConnectCallScalarMethod(conn, WF_SEL_ALLOC, want, 2, &block[host], &n);
        check("helper: takes a block of it", r);
        at[host] = block[host] - (host ? WF_HOST_OFFSET : 0);
        if (r || at[host] + bytes > size[host]) { printf("the block at 0x%llx isn't in the CPU's reach\n", at[host]); continue; }
        volatile uint32_t *p = (volatile uint32_t *)(base[host] + at[host]);
        speed("helper", where, p, bytes, 1);
        memory_object_size_t all = size[host];
        r = mach_make_memory_entry_64(mach_task_self(), &all, base[host], VM_PROT_READ | VM_PROT_WRITE | MAP_MEM_VM_SHARE, &entry[host], MACH_PORT_NULL);
        printf("%s, %llu of %llu MiB. ", where, (uint64_t)all >> 20, size[host] >> 20);
        check("helper: makes it shareable", r);
    }

    char name[64];
    snprintf(name, sizeof name, "org.windfall.share-test.%d", getpid());
    mach_port_t port = 0;
    check("helper: has a name", bootstrap_check_in(bootstrap_port, name, &port));
    if (!port) return 1;
    pid_t pid = 0;
    char *args[] = {argv[0], "client", name, NULL};
    if (posix_spawn(&pid, argv[0], NULL, NULL, args, environ)) return 1;
    for (;;) {
        Buffer b;
        memset(&b, 0, sizeof b);
        kern_return_t r = mach_msg(&b.p.h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof b, port, 60000, 0);
        if (r) { check("helper: hears from the client", r); break; }
        const int op = b.p.h.msgh_id;
        const uint64_t a0 = b.p.v[0], a1 = b.p.v[1];
        const mach_port_t reply = b.p.h.msgh_remote_port;
        memset(&b, 0, sizeof b);
        const int host = a0 != 0;
        mach_port_t send = op == MEMORY ? entry[host] : op == CONNECTION ? conn : 0;
        b.p.h.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0) | (send ? MACH_MSGH_BITS_COMPLEX : 0);
        b.p.h.msgh_remote_port = reply;
        b.p.h.msgh_id = op;
        if (send) {
            b.q.body.msgh_descriptor_count = 1;
            b.q.port.name = send;
            b.q.port.disposition = MACH_MSG_TYPE_COPY_SEND;
            b.q.port.type = MACH_MSG_PORT_DESCRIPTOR;
            b.q.v[0] = size[host], b.q.v[1] = at[host], b.q.v[2] = bytes;
        } else if (op == CALL) {
            n = 8;
            IOConnectCallScalarMethod(conn, WF_SEL_INFO, NULL, 0, b.p.v, &n);
        } else if (op == VERIFY) {
            b.p.v[0] = wrong((volatile uint32_t *)(base[host] + at[host]), bytes, (uint32_t)a1);
        }
        if (op == CONNECTION) printf("helper: tries to send its connection; if this is the last line, macOS ended it for that\n"), fflush(stdout);
        r = mach_msg(&b.p.h, MACH_SEND_MSG, send ? sizeof(Ported) : sizeof(Plain), 0, 0, 0, 0);
        if (r) {
            check("helper: answers", r);
            if (op == CONNECTION) break;
        }
        if (op == BYE) break;
    }
    int status = 0;
    if (waitpid(pid, &status, WNOHANG) == 0) sleep(11), waitpid(pid, &status, WNOHANG); // its last question may have no answer
    for (int host = 0; host < 2; host++) if (block[host]) IOConnectCallScalarMethod(conn, WF_SEL_FREE, &block[host], 1, NULL, NULL);
    IOServiceClose(conn);
    printf("done\n");
    return 0;
}
