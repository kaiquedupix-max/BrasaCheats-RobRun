#ifndef RTCIO_ABI_H
#define RTCIO_ABI_H

#include <ntifs.h>

#define RTCIO_BUILD_ID 4089u
#define RTCIO_CMD_MAX 4096u
#define RTCIO_MAX_MOVES 64u
#define RTCIO_RING_SIZE 65536u

#define RTCIO_IOCTL(Function) \
    CTL_CODE(FILE_DEVICE_UNKNOWN, (Function), METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_RTCIO_PING             RTCIO_IOCTL(0x840)
#define IOCTL_RTCIO_READ             RTCIO_IOCTL(0x841)
#define IOCTL_RTCIO_BASE             RTCIO_IOCTL(0x842)
#define IOCTL_RTCIO_MODULES          RTCIO_IOCTL(0x843)
#define IOCTL_RTCIO_REGISTER_PID     RTCIO_IOCTL(0x844)
#define IOCTL_RTCIO_GET_VERSION      RTCIO_IOCTL(0x845)
#define IOCTL_RTCIO_HASH_MODULE_TEXT RTCIO_IOCTL(0x846)
#define IOCTL_RTCIO_INJECT            RTCIO_IOCTL(0x847)
#define IOCTL_RTCIO_RING_DUMP         RTCIO_IOCTL(0x848)
#define IOCTL_RTCIO_TRACE             RTCIO_IOCTL(0x849)
#define IOCTL_RTCIO_QUEUE_CAPACITY    RTCIO_IOCTL(0x84A)
#define IOCTL_RTCIO_INJECT_BUFFERED   RTCIO_IOCTL(0x84B)
#define IOCTL_RTCIO_INJECT_EX         RTCIO_IOCTL(0x84C)
/* Drop the cached MouClass class-device/file references and re-resolve them on
 * the next injection. The driver does this by itself when a written entry is
 * never consumed, but the client can force it too. No input buffer. */
#define IOCTL_RTCIO_RESELECT          RTCIO_IOCTL(0x84D)

#define RTCIO_IF_OBJECTS         0x0001u
#define RTCIO_IF_HPOLY           0x0002u
#define RTCIO_IF_CHECK_HITPOINTS 0x0004u
#define RTCIO_IF_POLYLINE        0x0008u
#define RTCIO_IF_IGNORE_NONSOLID 0x0010u
#define RTCIO_IF_MODELS          0x0020u
#define RTCIO_IF_WORLD           0x0040u
#define RTCIO_IF_DEFAULT \
    (RTCIO_IF_OBJECTS | RTCIO_IF_HPOLY | RTCIO_IF_CHECK_HITPOINTS)

#pragma pack(push, 1)
typedef struct _RTCIO_MOD_ENTRY {
    ULONGLONG base;
    ULONG size;
    CHAR name[64];
} RTCIO_MOD_ENTRY;

typedef struct _RTCIO_CMD {
    ULONG op;
    ULONG pid;
    ULONGLONG src;
    ULONGLONG dst;
    ULONGLONG size;
    LONG status;
    ULONGLONG base;
    ULONGLONG image_size;
    ULONG status2;
    UCHAR reserved[RTCIO_CMD_MAX - 56];
} RTCIO_CMD;

typedef struct _RTCIO_VERSION_INFO {
    ULONG struct_size;
    ULONG build_id;
    CHAR text_sha256[65];
} RTCIO_VERSION_INFO;

typedef struct _RTCIO_MOVE {
    INT32 dx;
    INT32 dy;
    ULONG reserved;
} RTCIO_MOVE;

/* Input requested_count; output consumed and free_capacity. */
typedef struct _RTCIO_INJECT {
    ULONG requested_count;
    ULONG consumed;
    ULONG free_capacity;
    RTCIO_MOVE moves[RTCIO_MAX_MOVES];
} RTCIO_INJECT;

/* Diagnostic variant of RTCIO_INJECT: extra is written to ExtraInformation
   verbatim instead of the value learned from real packets. flags must be 0. */
typedef struct _RTCIO_INJECT_EX {
    ULONG requested_count;
    ULONG consumed;
    ULONG free_capacity;
    ULONG flags;
    ULONG extra;
    RTCIO_MOVE moves[RTCIO_MAX_MOVES];
} RTCIO_INJECT_EX;

typedef struct _RTCIO_QUEUE_CAPACITY {
    ULONG free_capacity;
    ULONG total_capacity;
} RTCIO_QUEUE_CAPACITY;

typedef struct _RTCIO_RING_DUMP {
    ULONG valid_bytes;
    ULONG reserved;
    UCHAR data[1];
} RTCIO_RING_DUMP;

typedef struct _RTCIO_TRACE_PKT {
    ULONG pid;
    float from[3];
    float to[3];
    ULONG flags;
    ULONGLONG fn_va;
    ULONGLONG iface_va;
    UCHAR result;
    UCHAR err;
    USHORT pad1;
    ULONG latency_us;
    UCHAR info[0x2C];
} RTCIO_TRACE_PKT;
#pragma pack(pop)

static_assert(sizeof(RTCIO_MOD_ENTRY) == 76, "RTCIO module ABI mismatch");
static_assert(sizeof(RTCIO_CMD) == RTCIO_CMD_MAX, "RTCIO command ABI mismatch");
static_assert(sizeof(RTCIO_VERSION_INFO) == 73, "RTCIO version ABI mismatch");
static_assert(sizeof(RTCIO_MOVE) == 12, "RTCIO move ABI mismatch");
static_assert(sizeof(RTCIO_INJECT) == 780, "RTCIO inject ABI mismatch");
static_assert(sizeof(RTCIO_INJECT_EX) == 788, "RTCIO inject-ex ABI mismatch");
static_assert(sizeof(RTCIO_QUEUE_CAPACITY) == 8, "RTCIO capacity ABI mismatch");
static_assert(sizeof(RTCIO_TRACE_PKT) == 100, "RTCIO trace ABI mismatch");

static_assert(IOCTL_RTCIO_PING == 0x222100, "RTCIO ping IOCTL mismatch");
static_assert(IOCTL_RTCIO_READ == 0x222104, "RTCIO read IOCTL mismatch");
static_assert(IOCTL_RTCIO_BASE == 0x222108, "RTCIO base IOCTL mismatch");
static_assert(IOCTL_RTCIO_MODULES == 0x22210C, "RTCIO modules IOCTL mismatch");
static_assert(IOCTL_RTCIO_REGISTER_PID == 0x222110, "RTCIO register IOCTL mismatch");
static_assert(IOCTL_RTCIO_GET_VERSION == 0x222114, "RTCIO version IOCTL mismatch");
static_assert(IOCTL_RTCIO_HASH_MODULE_TEXT == 0x222118, "RTCIO hash IOCTL mismatch");
static_assert(IOCTL_RTCIO_INJECT == 0x22211C, "RTCIO inject IOCTL mismatch");
static_assert(IOCTL_RTCIO_RING_DUMP == 0x222120, "RTCIO ring IOCTL mismatch");
static_assert(IOCTL_RTCIO_TRACE == 0x222124, "RTCIO trace IOCTL mismatch");
static_assert(IOCTL_RTCIO_QUEUE_CAPACITY == 0x222128, "RTCIO capacity IOCTL mismatch");
static_assert(IOCTL_RTCIO_INJECT_BUFFERED == 0x22212C, "RTCIO buffered IOCTL mismatch");
static_assert(IOCTL_RTCIO_INJECT_EX == 0x222130, "RTCIO inject-ex IOCTL mismatch");

#endif
