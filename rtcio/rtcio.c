/*
 * RTCIO MouClass driver.
 * Device: \Device\NvvHci   DOS alias: \\.\NvvHci
 */

#include <ntdef.h>
#include <ntifs.h>
#include <ntddkbd.h>
#include <ntddmou.h>
#include <ntimage.h>
#include <bcrypt.h>
#include <wdmsec.h>
#include <stddef.h>
#include "rtcio_abi.h"

/* Kernel-mode builds do not link the user-mode floating-point runtime. */
int _fltused = 0;

static_assert(sizeof(MOUSE_INPUT_DATA) == 0x18, "x64 mouse input ABI mismatch");

PVOID PsGetProcessSectionBaseAddress(_In_ PEPROCESS Process);
PVOID PsGetProcessPeb(_In_ PEPROCESS Process);

extern POBJECT_TYPE *IoDriverObjectType;

NTSYSAPI NTSTATUS NTAPI ObReferenceObjectByName(
    _In_     PUNICODE_STRING ObjectName,
    _In_     ULONG           Attributes,
    _In_opt_ PACCESS_STATE   AccessState,
    _In_opt_ ACCESS_MASK     DesiredAccess,
    _In_opt_ POBJECT_TYPE    ObjectType,
    _In_     KPROCESSOR_MODE AccessMode,
    _In_opt_ PVOID           ParseContext,
    _Out_    PVOID           *Object
);

typedef struct {
    unsigned char Reserved1[2];
    unsigned char BeingDebugged;
    unsigned char Reserved2[1];
    PVOID Reserved3[2];
    PVOID Ldr;
    PVOID ProcessParameters;
} K_PEB;

typedef struct {
    ULONG Length;
    BOOLEAN Initialized;
    PVOID SsHandle;
    LIST_ENTRY InLoadOrderModuleList;
    LIST_ENTRY InMemoryOrderModuleList;
    LIST_ENTRY InInitOrderModuleList;
} K_PEB_LDR_DATA;

typedef struct {
    LIST_ENTRY InLoadOrderLinks;
    LIST_ENTRY InMemoryOrderLinks;
    LIST_ENTRY InInitOrderLinks;
    PVOID DllBase;
    PVOID EntryPoint;
    ULONG SizeOfImage;
    UNICODE_STRING FullDllName;
    UNICODE_STRING BaseDllName;
} K_LDR_DATA_TABLE_ENTRY;

/* -------------------------------------------------------------------------
 * Globals shared with the base driver pattern (identical roles)
 * ---------------------------------------------------------------------- */
PDRIVER_OBJECT g_DriverObject = NULL;
PVOID g_DriverBase = NULL;
SIZE_T g_DriverSize = 0;
static PDEVICE_OBJECT g_RtcioDeviceObject = NULL;
static CHAR g_DriverTextSha256[65] = {};
static PVOID g_MappedBase = NULL;
static ULONG g_MappedSize = 0;
static volatile LONG g_pool_live_allocations;

/* -------------------------------------------------------------------------
 * Pool helpers (identical to base)
 * ---------------------------------------------------------------------- */
#define RTCIO_POOL_TAG 'NvvH'

static PVOID RtcioAllocatePool(SIZE_T size, ULONG tag)
{
    PVOID p = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, tag);
    if (p) InterlockedIncrement(&g_pool_live_allocations);
    return p;
}

static VOID RtcioFreePool(PVOID p, ULONG tag)
{
    if (!p) return;
    ExFreePoolWithTag(p, tag);
    InterlockedDecrement(&g_pool_live_allocations);
}

/* -------------------------------------------------------------------------
 * Image helpers (identical to base)
 * ---------------------------------------------------------------------- */
static NTSTATUS RtcioGetImageSize(PVOID imageBase, PULONG imageSize)
{
    if (!imageBase || !imageSize) return STATUS_INVALID_PARAMETER;
    __try {
        PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)imageBase;
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < sizeof(*dos) ||
            dos->e_lfanew > 0x100000) return STATUS_INVALID_IMAGE_FORMAT;
        PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)((PUCHAR)imageBase + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE ||
            nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
            nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
            nt->OptionalHeader.SizeOfImage < 0x1000 ||
            nt->OptionalHeader.SizeOfImage > 0x40000000)
            return STATUS_INVALID_IMAGE_FORMAT;
        *imageSize = nt->OptionalHeader.SizeOfImage;
        return STATUS_SUCCESS;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return GetExceptionCode(); }
}

static NTSTATUS RtcioHashImageText(PVOID imageBase, ULONG imageSize, PCHAR hashOut)
{
    BCRYPT_ALG_HANDLE algorithm = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    PUCHAR hashObject = NULL;
    NTSTATUS status = STATUS_INVALID_IMAGE_FORMAT;
    ULONG objectLength = 0, propertyLength = 0;
    UCHAR digest[32] = {};
    PIMAGE_DOS_HEADER dos;
    PIMAGE_NT_HEADERS64 nt;
    PIMAGE_SECTION_HEADER section;
    ULONG textRva = 0, textSize = 0;
    static const CHAR hex[] = "0123456789abcdef";

    if (!imageBase || !imageSize || !hashOut) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(hashOut, 65);
    __try {
        dos = (PIMAGE_DOS_HEADER)imageBase;
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < sizeof(*dos) ||
            dos->e_lfanew > imageSize - sizeof(IMAGE_NT_HEADERS64)) goto Exit;
        nt = (PIMAGE_NT_HEADERS64)((PUCHAR)imageBase + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE ||
            nt->OptionalHeader.SizeOfImage != imageSize ||
            nt->FileHeader.NumberOfSections == 0 ||
            nt->FileHeader.NumberOfSections > 96) goto Exit;
        section = IMAGE_FIRST_SECTION(nt);
        for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
            if (RtlCompareMemory(section[i].Name, ".text", 5) != 5) continue;
            textRva = section[i].VirtualAddress;
            textSize = section[i].Misc.VirtualSize;
            if (!textSize || textRva > imageSize || textSize > imageSize - textRva) goto Exit;
            break;
        }
        if (!textSize) goto Exit;
        status = STATUS_SUCCESS;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { status = GetExceptionCode(); goto Exit; }

    status = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, NULL, 0);
    if (!NT_SUCCESS(status)) goto Exit;
    status = BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
        (PUCHAR)&objectLength, sizeof(objectLength), &propertyLength, 0);
    if (!NT_SUCCESS(status) || !objectLength) goto Exit;
    hashObject = (PUCHAR)RtcioAllocatePool(objectLength, RTCIO_POOL_TAG);
    if (!hashObject) { status = STATUS_INSUFFICIENT_RESOURCES; goto Exit; }
    status = BCryptCreateHash(algorithm, &hash, hashObject, objectLength, NULL, 0, 0);
    if (!NT_SUCCESS(status)) goto Exit;
    status = BCryptHashData(hash, (PUCHAR)imageBase + textRva, textSize, 0);
    if (!NT_SUCCESS(status)) goto Exit;
    status = BCryptFinishHash(hash, digest, sizeof(digest), 0);
    if (!NT_SUCCESS(status)) goto Exit;
    for (ULONG i = 0; i < sizeof(digest); ++i) {
        hashOut[i * 2]     = hex[digest[i] >> 4];
        hashOut[i * 2 + 1] = hex[digest[i] & 0x0f];
    }
    hashOut[64] = '\0';

Exit:
    if (hash)       BCryptDestroyHash(hash);
    if (hashObject) RtcioFreePool(hashObject, RTCIO_POOL_TAG);
    if (algorithm)  BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!NT_SUCCESS(status)) RtlZeroMemory(hashOut, 65);
    return status;
}

/* -------------------------------------------------------------------------
 * PID allowlist (identical to base)
 * ---------------------------------------------------------------------- */
#define RTCIO_PID_ALLOWLIST_CAP 16
typedef struct _RTCIO_PID_ENTRY {
    ULONG Pid;
    PEPROCESS Process;
} RTCIO_PID_ENTRY;

static KSPIN_LOCK g_pid_lock;
static RTCIO_PID_ENTRY g_pid_allowlist[RTCIO_PID_ALLOWLIST_CAP];
static ULONG g_pid_count = 0;

static BOOLEAN IsPidAllowed(ULONG pid)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_pid_lock, &irql);
    BOOLEAN found = FALSE;
    for (ULONG i = 0; i < g_pid_count; i++)
        if (g_pid_allowlist[i].Pid == pid) { found = TRUE; break; }
    KeReleaseSpinLock(&g_pid_lock, irql);
    return found;
}

static NTSTATUS RegisterPid(ULONG pid)
{
    PEPROCESS process = NULL;
    NTSTATUS status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &process);
    if (!NT_SUCCESS(status)) return status;

    KIRQL irql;
    PEPROCESS replaced = NULL;
    BOOLEAN duplicate = FALSE;
    ULONG count;
    KeAcquireSpinLock(&g_pid_lock, &irql);
    for (ULONG i = 0; i < g_pid_count; i++)
        if (g_pid_allowlist[i].Pid == pid) {
            replaced = g_pid_allowlist[i].Process;
            g_pid_allowlist[i].Process = process;
            duplicate = TRUE;
            break;
        }
    if (!duplicate) {
        if (g_pid_count < RTCIO_PID_ALLOWLIST_CAP) {
            g_pid_allowlist[g_pid_count].Pid = pid;
            g_pid_allowlist[g_pid_count].Process = process;
            g_pid_count++;
        } else {
            status = STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    count = g_pid_count;
    KeReleaseSpinLock(&g_pid_lock, irql);
    if (!NT_SUCCESS(status)) ObDereferenceObject(process);
    if (replaced) ObDereferenceObject(replaced);
    if (NT_SUCCESS(status))
        ((void)0);
    else
        ((void)0);
    return status;
}

/* =========================================================================
 * MouClass injection subsystem
 * ======================================================================= */

typedef VOID (NTAPI *PSERVICE_CALLBACK_ROUTINE)(
    PDEVICE_OBJECT DeviceObject,
    PMOUSE_INPUT_DATA InputDataStart,
    PMOUSE_INPUT_DATA InputDataEnd,
    PULONG InputDataConsumed
);

static PDEVICE_OBJECT             g_mc_device   = NULL; /* ClassDeviceObject — referenced */
static PDEVICE_OBJECT             g_mc_port_dev = NULL; /* port device (holds CONNECT_DATA) — referenced */
static PSERVICE_CALLBACK_ROUTINE  g_mc_service  = NULL; /* MouseClassServiceCallback */
static USHORT                     g_mc_unit_id  = 0;    /* UnitId from CONNECT_DATA extended layout */
static FAST_MUTEX                 g_mc_init_mtx;
static volatile LONG              g_mc_init_done = 0;
static volatile LONG64            g_mc_init_defer_until_ms = 0;

/* ABI-v3: shared/exclusive guard covering both caches, resolution, and generation
 * increment. Shared for MOVE hot-path; exclusive for PROBE/INVALIDATE/re-resolve.
 * Initialized in RealInit; torn down in DriverUnloadDummy. */
static ERESOURCE                  g_mc_resource;
static BOOLEAN                    g_mc_resource_init = FALSE;

/* Generation token: PROBE increments, MOVE validates before injecting. */
static volatile LONG              g_mc_generation = 0;

/* Performance counter frequency cached at RealInit time. */
static LARGE_INTEGER              g_perf_freq;

/* Versioned ABI stats counters (all InterlockedIncrement/Exchange). */
static volatile LONG              g_stat_attempts      = 0;
static volatile LONG              g_stat_delivered     = 0;
static volatile LONG              g_stat_dropped       = 0;
static volatile LONG              g_stat_overruns      = 0;
static volatile LONG              g_stat_probe_count   = 0;
static volatile LONG              g_stat_probe_fail    = 0;
static volatile LONG              g_stat_last_status   = 0;
static volatile LONG              g_stat_last_latency  = 0;

static VOID RtcioRecordMoveStats(NTSTATUS status, ULONG requested,
    ULONG consumed, ULONG latencyUs)
{
    if (requested)
        InterlockedExchangeAdd(&g_stat_attempts, (LONG)requested);
    if (consumed)
        InterlockedExchangeAdd(&g_stat_delivered, (LONG)consumed);
    if (requested > consumed)
        InterlockedExchangeAdd(&g_stat_dropped, (LONG)(requested - consumed));
    if (status == STATUS_INSUFFICIENT_RESOURCES)
        InterlockedIncrement(&g_stat_overruns);
    InterlockedExchange(&g_stat_last_status, (LONG)status);
    InterlockedExchange(&g_stat_last_latency, (LONG)latencyUs);
}

static ULONG RtcioQpcElapsedUs(LARGE_INTEGER start, LARGE_INTEGER end)
{
    if (g_perf_freq.QuadPart <= 0 || end.QuadPart <= start.QuadPart)
        return 0;
    const ULONGLONG ticks = (ULONGLONG)(end.QuadPart - start.QuadPart);
    return (ULONG)((ticks * 1000000ULL) /
        (ULONGLONG)g_perf_freq.QuadPart);
}

/* 64 KB diagnostics ring buffer — 32-byte fixed entries */
#define MC_RING_ENTRY_SIZE 32
#define MC_RING_MAX_ENTRIES (RTCIO_RING_SIZE / MC_RING_ENTRY_SIZE)
#define MC_LOG_INIT   0
#define MC_LOG_INJECT 1
#define MC_LOG_ERROR  2
#define MC_LOG_SCAN   3  /* diagnostic: scan progress; x=count/index, y=extra */
#define MC_LOG_REJECT 4  /* diagnostic: direct-path queue snapshot failure; x=consumed */
#define MC_LOG_LEARN  5  /* ExtraInformation learned from a real entry; x=low32, y=high32 */
#define MC_LOG_LOCK   6  /* MouClass remove-lock usage count changed; x=count */
#define MC_LOG_RESELECT 7 /* MouClass device cache dropped on a stalled queue;
                              x=unread_ms, y=automatic reselect count            */
#define MC_LOG_SCAN_REJECT 8 /* aligned candidate slots rejected; six packed offsets */
#define MC_LOG_SCAN_NAME   9 /* lower-device name chunk; status=depth, x=char offset */
/* Queue-snapshot diagnostics (build 4103+). Every rejected snapshot records the
 * raw extension fields and the exact validation branch that failed, so a live
 * outage can be explained without rebuilding:
 *   MC_LOG_QUEUE     status=reason x=Base.lo y=Base.hi p0=QueueSize p1=InputCount
 *   MC_LOG_QUEUE_PTR status=reason x=Write.lo y=Write.hi p0=Read.lo p1=Read.hi
 *   MC_LOG_QUEUE_EX  status=reason x=exception y=stage p0=Ext.lo p1=Ext.hi
 * MC_LOG_SCAN_SUMMARY is one entry per depth per scan: status=depth, x=unknown
 * pointer slots, y=known-device matches, p0=callback rejections, p1=slots
 * scanned. MC_LOG_SCAN_DEV pins the enumerated class/lower device identity:
 * status=(1|2)<<8|index-or-depth (1=MouClass list, 2=lower stack), x/y=device
 * pointer, p0/p1=DeviceExtension pointer. MC_LOG_SCAN_HIT records a slot that
 * matched a known device: status=depth<<8|stage (0 accepted, 1 callback page
 * invalid, 2 callback read fault, 3 callback out of image or misaligned),
 * x=slot offset, y/p0=callback pointer low/high, p1=matched device low32.
 * MC_LOG_PROVISIONAL marks a direct cache accepted without a readable queue so
 * the next injection can resume as soon as it heals. */
#define MC_LOG_QUEUE        10
#define MC_LOG_QUEUE_PTR    11
#define MC_LOG_QUEUE_EX     12
#define MC_LOG_SCAN_SUMMARY 13
#define MC_LOG_SCAN_DEV     14
#define MC_LOG_SCAN_HIT     15
#define MC_LOG_PROVISIONAL  16

#pragma pack(push, 1)
typedef struct {
    ULONGLONG ts_ms;
    ULONG     type;
    LONG      status;
    INT32     x, y;
    ULONG     _pad[2];
} MC_RING_ENTRY;
#pragma pack(pop)
static_assert(sizeof(MC_RING_ENTRY) == MC_RING_ENTRY_SIZE, "ring entry size");

static UCHAR       g_ring_buf[RTCIO_RING_SIZE];
static volatile LONG g_ring_next = 0;
static KSPIN_LOCK  g_ring_lock;
/* Rate limit raw queue-state diagnostics to two per second so the 64 KB ring
   keeps several minutes of outage history instead of one probe flood. */
static volatile LONG64 g_ring_queue_diag_next_ms = 0;
/* Full scan slot/name dumps are captured for one probe per second; summary
   counts and known-device hits are always logged. */
static volatile LONG64 g_mc_scan_detail_next_ms = 0;
static volatile LONG  g_mc_scan_detail_enabled = 0;

static LONG64 RtcioInterruptNowMs(void)
{
    ULONGLONG qpc = 0;
    return (LONG64)(KeQueryInterruptTimePrecise(&qpc) / 10000ULL);
}

static VOID RtcioRingLogEx(ULONG type, NTSTATUS st, INT32 x, INT32 y,
    ULONG pad0, ULONG pad1)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_ring_lock, &irql);
    ULONG idx = (ULONG)(ULONG_PTR)g_ring_next % MC_RING_MAX_ENTRIES;
    InterlockedIncrement(&g_ring_next);
    KeReleaseSpinLock(&g_ring_lock, irql);

    MC_RING_ENTRY *e = (MC_RING_ENTRY *)(g_ring_buf + idx * MC_RING_ENTRY_SIZE);
    ULONGLONG qpc = 0;
    e->ts_ms  = KeQueryInterruptTimePrecise(&qpc) / 10000ULL;
    e->type   = type;
    e->status = st;
    e->x       = x;
    e->y       = y;
    e->_pad[0] = pad0;
    e->_pad[1] = pad1;
}

static VOID RtcioRingLog(ULONG type, NTSTATUS st, INT32 x, INT32 y)
{
    RtcioRingLogEx(type, st, x, y, 0, 0);
}

static VOID RtcioRingLogRejectedOffsets(ULONG depth,
    const USHORT offsets[6], ULONG count)
{
    if (!InterlockedCompareExchange(&g_mc_scan_detail_enabled, 0, 0)) return;
    ULONG packed[3] = {};
    if (count > RTL_NUMBER_OF(packed) * 2) count = RTL_NUMBER_OF(packed) * 2;
    RtlCopyMemory(packed, offsets, count * sizeof(offsets[0]));
    RtcioRingLogEx(MC_LOG_SCAN_REJECT, (NTSTATUS)depth, (INT32)count,
        (INT32)packed[0], (INT32)packed[1], packed[2]);
}

static VOID RtcioRingLogScanHit(ULONG depth, ULONG offset, ULONG stage,
    ULONG_PTR value, ULONG_PTR callback)
{
    /* status high byte = depth, low byte = 0 accepted / 1 callback page
       invalid / 2 callback read fault / 3 callback out of image or misaligned */
    const NTSTATUS tag = (NTSTATUS)(((depth & 0xFFu) << 8) | (stage & 0xFFu));
    RtcioRingLogEx(MC_LOG_SCAN_HIT, tag, (INT32)offset,
        (INT32)(ULONG)callback, (ULONG)(callback >> 32), (ULONG)value);
}

static VOID RtcioRingLogLowerName(PDEVICE_OBJECT lower, ULONG depth)
{
    if (!InterlockedCompareExchange(&g_mc_scan_detail_enabled, 0, 0)) return;
    PDEVICE_OBJECT base = IoGetDeviceAttachmentBaseRef(lower);
    if (!base) {
        RtcioRingLogEx(MC_LOG_SCAN_NAME, STATUS_NOT_FOUND, (INT32)depth,
            -1, 0, 0);
        return;
    }

    ULONG64 storage[64] = {};
    ULONG returned = 0;
    POBJECT_NAME_INFORMATION nameInfo = (POBJECT_NAME_INFORMATION)storage;
    NTSTATUS status = ObQueryNameString(base, nameInfo, sizeof(storage), &returned);
    if (NT_SUCCESS(status) && nameInfo->Name.Buffer) {
        const ULONG chars = min(nameInfo->Name.Length / sizeof(WCHAR), 96u);
        for (ULONG offset = 0; offset < chars; offset += 6) {
            ULONG packed[3] = {};
            ULONG chunkChars = min(chars - offset, 6u);
            RtlCopyMemory(packed, nameInfo->Name.Buffer + offset,
                chunkChars * sizeof(WCHAR));
            RtcioRingLogEx(MC_LOG_SCAN_NAME, (NTSTATUS)depth, (INT32)offset,
                (INT32)packed[0], (INT32)packed[1], packed[2]);
        }
        if (!chars)
            RtcioRingLogEx(MC_LOG_SCAN_NAME, (NTSTATUS)depth, 0, 0, 0, 0);
    } else {
        RtcioRingLogEx(MC_LOG_SCAN_NAME, status, (INT32)depth, -1, 0, 0);
    }
    ObDereferenceObject(base);
}

static BOOLEAN RtcioRememberKnownDevice(PDEVICE_OBJECT knownDevs[32],
    ULONG *knownCount, PDEVICE_OBJECT device)
{
    for (ULONG i = 0; i < *knownCount; i++) {
        if (knownDevs[i] == device) {
            ObDereferenceObject(device);
            return TRUE;
        }
    }
    if (*knownCount >= 32) {
        ObDereferenceObject(device);
        return FALSE;
    }
    knownDevs[(*knownCount)++] = device;
    return TRUE;
}

/*
 * RtcioFindService — locate MouseClassServiceCallback via CONNECT_DATA.
 *
 * Strategy (device-stack walk):
 *  1. ObReferenceObjectByName(\Driver\MouClass) — kept alive during entire scan
 *  2. Keep referenced, known device objects from enumeration and the lower-stack walk.
 *  3. Scan at most 0x2000 extension bytes for adjacent CONNECT_DATA pointer slots;
 *     only exact known-device identities may be accepted as ClassDeviceObject.
 *  4. Accept ClassService only inside the MouClass image and on a 16-byte boundary.
 *  5. On success: take cache references; on failure, log device name/depth/offsets.
 */
static NTSTATUS RtcioFindService(void)
{
    NTSTATUS result = STATUS_NOT_FOUND;

    /* Verbose slot-offset and device-name dumps are captured for at most one
       scan per second; summaries and known-device hits are always logged. */
    const LONG64 detailNow = RtcioInterruptNowMs();
    const LONG64 detailNext = InterlockedCompareExchange64(
        &g_mc_scan_detail_next_ms, 0, 0);
    if (detailNow >= detailNext) {
        InterlockedExchange64(&g_mc_scan_detail_next_ms, detailNow + 1000);
        InterlockedExchange(&g_mc_scan_detail_enabled, 1);
    } else {
        InterlockedExchange(&g_mc_scan_detail_enabled, 0);
    }

    /* Keep MouClass referenced while using its image range for callback checks. */
    UNICODE_STRING mouclassName = RTL_CONSTANT_STRING(L"\\Driver\\MouClass");
    PDRIVER_OBJECT mouDrv = NULL;
    NTSTATUS st = ObReferenceObjectByName(&mouclassName, OBJ_CASE_INSENSITIVE, NULL, 0,
        *IoDriverObjectType, KernelMode, NULL, (PVOID *)&mouDrv);
    if (!NT_SUCCESS(st)) {
        RtcioRingLog(MC_LOG_INIT, st, 0, 0);
        return st;
    }

    PVOID mcBase = mouDrv->DriverStart;
    ULONG mcSize = mouDrv->DriverSize;

    /* Enumeration and the lower-stack walk share one bounded reference set. */
    PDEVICE_OBJECT knownDevs[32] = {};
    ULONG mcDevCount = 0;
    ULONG knownCount = 0;
    st = IoEnumerateDeviceObjectList(mouDrv, knownDevs, sizeof(knownDevs),
        &mcDevCount);
    BOOLEAN listValid = NT_SUCCESS(st);
    if (!listValid) {
        /* A too-small output array can still contain referenced objects. */
        for (ULONG i = 0; i < RTL_NUMBER_OF(knownDevs); i++) {
            if (knownDevs[i]) {
                ObDereferenceObject(knownDevs[i]);
                knownDevs[i] = NULL;
            }
        }
        ObDereferenceObject(mouDrv);
        RtcioRingLog(MC_LOG_INIT, STATUS_NOT_FOUND, 0, 0);
        return STATUS_NOT_FOUND;
    }
    if (mcDevCount > RTL_NUMBER_OF(knownDevs))
        mcDevCount = RTL_NUMBER_OF(knownDevs);
    knownCount = mcDevCount;

    for (ULONG i = 0; i < mcDevCount; i++) {
        PDEVICE_OBJECT dev = knownDevs[i];
        PVOID devExt = dev ? dev->DeviceExtension : NULL;
        RtcioRingLogEx(MC_LOG_SCAN_DEV,
            (NTSTATUS)((1u << 8) | (i & 0xFFu)),
            (INT32)(ULONG)(ULONG_PTR)dev,
            (INT32)(ULONG)((ULONG_PTR)dev >> 32),
            (ULONG)(ULONG_PTR)devExt,
            (ULONG)((ULONG_PTR)devExt >> 32));
    }

    /* SCAN[0]: x=0x1000|count, y=mcBase_low32 */
    RtcioRingLog(MC_LOG_SCAN, 0x1000 | (LONG)(mcDevCount & 0xFF),
        (INT32)(ULONG_PTR)mcBase, (INT32)mcSize);

    if (mcDevCount == 0) {
        for (ULONG i = 0; i < knownCount; i++)
            ObDereferenceObject(knownDevs[i]);
        ObDereferenceObject(mouDrv);
        RtcioRingLog(MC_LOG_INIT, STATUS_NOT_FOUND, 0, 0);
        return STATUS_NOT_FOUND;
    }

    for (ULONG m = 0; m < mcDevCount && m < 32 && result != STATUS_SUCCESS; m++) {
        PDEVICE_OBJECT mcDev = knownDevs[m];
        if (!mcDev) continue;

        PDEVICE_OBJECT lower = IoGetLowerDeviceObject(mcDev);
        if (lower && !RtcioRememberKnownDevice(knownDevs, &knownCount, lower))
            lower = NULL;
        for (ULONG depth = 0; lower && depth < 4 && result != STATUS_SUCCESS; depth++) {
            PVOID ext = lower->DeviceExtension;
            BOOLEAN found = FALSE;
            USHORT rejectedOffsets[6] = {};
            ULONG rejectedCount = 0;
            ULONG slotsScanned = 0;
            ULONG unknownSlots = 0;
            ULONG knownMatches = 0;
            ULONG callbackRejects = 0;

            RtcioRingLogEx(MC_LOG_SCAN_DEV,
                (NTSTATUS)((2u << 8) | (depth & 0xFFu)),
                (INT32)(ULONG)(ULONG_PTR)lower,
                (INT32)(ULONG)((ULONG_PTR)lower >> 32),
                (ULONG)(ULONG_PTR)ext,
                (ULONG)((ULONG_PTR)ext >> 32));

            if (ext) {
                const ULONG_PTR extAddress = (ULONG_PTR)ext;
                const ULONG_PTR pageMask = PAGE_SIZE - 1;
                ULONG_PTR currentPage = extAddress & ~pageMask;
                for (ULONG off = 0;
                     off + 2 * sizeof(ULONG_PTR) <= 0x2000;
                     off += sizeof(ULONG_PTR)) {
                    slotsScanned++;
                    const ULONG_PTR slotAddress = extAddress + off;
                    const ULONG_PTR slotLastPage =
                        (slotAddress + sizeof(ULONG_PTR) - 1) & ~pageMask;
                    if (slotLastPage != currentPage) {
                        /* Continue only if the next page's first byte is valid.
                           This is a page-bound check, not object validation. */
                        if (!MmIsAddressValid((PVOID)slotLastPage)) break;
                        currentPage = slotLastPage;
                    }

                    ULONG_PTR value = 0;
                    /* This SEH protects the slot read only; it does not make a
                       dereference of an arbitrary kernel virtual address safe. */
                    __try {
                        value = *(ULONG_PTR *)slotAddress;
                    } __except (EXCEPTION_EXECUTE_HANDLER) {
                        continue;
                    }
                    if (!value || (value & 7)) continue;

                    BOOLEAN known = FALSE;
                    for (ULONG i = 0; i < knownCount; i++) {
                        if (knownDevs[i] == (PDEVICE_OBJECT)value) {
                            known = TRUE;
                            break;
                        }
                    }
                    if (!known) {
                        unknownSlots++;
                        rejectedOffsets[rejectedCount++] = (USHORT)off;
                        if (rejectedCount == RTL_NUMBER_OF(rejectedOffsets)) {
                            RtcioRingLogRejectedOffsets(depth, rejectedOffsets,
                                rejectedCount);
                            rejectedCount = 0;
                            RtlZeroMemory(rejectedOffsets, sizeof(rejectedOffsets));
                        }
                        continue;
                    }
                    knownMatches++;

                    const ULONG_PTR callbackAddress = slotAddress + sizeof(ULONG_PTR);
                    const ULONG_PTR callbackLastPage =
                        (callbackAddress + sizeof(ULONG_PTR) - 1) & ~pageMask;
                    if (callbackLastPage != currentPage) {
                        if (!MmIsAddressValid((PVOID)callbackLastPage)) {
                            callbackRejects++;
                            RtcioRingLogScanHit(depth, off, 1u, value, 0);
                            rejectedOffsets[rejectedCount++] = (USHORT)off;
                            if (rejectedCount == RTL_NUMBER_OF(rejectedOffsets)) {
                                RtcioRingLogRejectedOffsets(depth, rejectedOffsets,
                                    rejectedCount);
                                rejectedCount = 0;
                                RtlZeroMemory(rejectedOffsets, sizeof(rejectedOffsets));
                            }
                            break;
                        }
                        currentPage = callbackLastPage;
                    }

                    ULONG_PTR callback = 0;
                    __try {
                        callback = *(ULONG_PTR *)callbackAddress;
                    } __except (EXCEPTION_EXECUTE_HANDLER) {
                        callbackRejects++;
                        RtcioRingLogScanHit(depth, off, 2u, value, 0);
                        rejectedOffsets[rejectedCount++] = (USHORT)off;
                        if (rejectedCount == RTL_NUMBER_OF(rejectedOffsets)) {
                            RtcioRingLogRejectedOffsets(depth, rejectedOffsets,
                                rejectedCount);
                            rejectedCount = 0;
                            RtlZeroMemory(rejectedOffsets, sizeof(rejectedOffsets));
                        }
                        continue;
                    }
                    if (!mcBase || !mcSize ||
                        callback <= (ULONG_PTR)mcBase ||
                        callback >= (ULONG_PTR)mcBase + mcSize ||
                        (callback & 0xF)) {
                        callbackRejects++;
                        RtcioRingLogScanHit(depth, off, 3u, value, callback);
                        rejectedOffsets[rejectedCount++] = (USHORT)off;
                        if (rejectedCount == RTL_NUMBER_OF(rejectedOffsets)) {
                            RtcioRingLogRejectedOffsets(depth, rejectedOffsets,
                                rejectedCount);
                            rejectedCount = 0;
                            RtlZeroMemory(rejectedOffsets, sizeof(rejectedOffsets));
                        }
                        continue;
                    }

                    RtcioRingLogScanHit(depth, off, 0u, value, callback);
                    PDEVICE_OBJECT classDevice = (PDEVICE_OBJECT)value;
                    ObReferenceObject(classDevice);
                    ObReferenceObject(lower);
                    g_mc_device   = classDevice;
                    g_mc_port_dev = lower;
                    g_mc_service  = (PSERVICE_CALLBACK_ROUTINE)callback;
                    g_mc_unit_id  = 0;
                    result = STATUS_SUCCESS;
                    found = TRUE;
                    RtcioRingLog(MC_LOG_SCAN,
                        0x4000 | (LONG)(min(off, 0x3FFFu)),
                        (INT32)off, (INT32)(off + sizeof(ULONG_PTR)));
                    break;
                }
            }

            if (rejectedCount)
                RtcioRingLogRejectedOffsets(depth, rejectedOffsets, rejectedCount);
            if (!found) RtcioRingLogLowerName(lower, depth);

            /* SCAN_SUMMARY: status=depth, x=unknown slots, y=known matches,
               p0=callback rejects, p1=slots scanned */
            RtcioRingLogEx(MC_LOG_SCAN_SUMMARY, (NTSTATUS)depth,
                (INT32)unknownSlots, (INT32)knownMatches,
                callbackRejects, slotsScanned);

            /* SCAN_HOP: status=depth, x=found, y=rejected-offset count */
            RtcioRingLog(MC_LOG_SCAN, 0x2000 | (LONG)(depth & 0xFF),
                found ? 1 : 0, (INT32)rejectedCount);
            if (found) break;

            /* SCAN_MISS: status=depth, x=stack depth marker, y=0 */
            RtcioRingLog(MC_LOG_ERROR, STATUS_NOT_FOUND, (INT32)depth, 0);

            PDEVICE_OBJECT next = IoGetLowerDeviceObject(lower);
            if (depth + 1 >= 4) break;
            if (!next) break;
            if (!RtcioRememberKnownDevice(knownDevs, &knownCount, next)) break;
            lower = next;
        }
    }

    for (ULONG i = 0; i < knownCount; i++)
        ObDereferenceObject(knownDevs[i]);
    ObDereferenceObject(mouDrv);

    RtcioRingLog(MC_LOG_INIT, result, 0, 0);
    return result;
}

/* Lazy init wrapper — retries on failure so hot-plug/late-load is handled naturally. */
static VOID RtcioEnsureInit(void)
{
    if (g_mc_init_done) return;
    ULONG64 interruptTime = 0;
    const LONG64 now = (LONG64)(KeQueryInterruptTimePrecise(&interruptTime) / 10000ULL);
    if (now < InterlockedCompareExchange64(
            (volatile LONG64 *)&g_mc_init_defer_until_ms, 0, 0)) return;
    ExAcquireFastMutex(&g_mc_init_mtx);
    if (!g_mc_init_done) {
        NTSTATUS st = RtcioFindService();
        if (NT_SUCCESS(st)) {
            g_mc_init_done = 1;
            InterlockedExchange64((volatile LONG64 *)&g_mc_init_defer_until_ms, 0);
        } else {
            /* A failed scan walks every MouClass device and extension slot, so
               it must not run once per injected mouse step. Back off. */
            /* shortcut: 50ms between scan retries — fast enough for reconnect,
               cheap enough to not spam the device-stack walk at 60fps */
            InterlockedExchange64((volatile LONG64 *)&g_mc_init_defer_until_ms,
                now + 50);
        }
    }
    ExReleaseFastMutex(&g_mc_init_mtx);
}

/* =========================================================================
 * Direct MouClass injection — resolution A-D
 * Bypasses MouseClassServiceCallback by writing directly to the class
 * device's internal ring buffer.  Callback path (INJECT) kept for CF.
 * ======================================================================= */

/* Verified x64 MouClass extension layout. Queue size is measured in bytes. */
#define MC_OFF_REMOVE_LOCK   0x20
#define MC_OFF_INPUT_COUNT   0x54
#define MC_OFF_QUEUE_BASE    0x68
#define MC_OFF_WRITE_PTR     0x70
#define MC_OFF_READ_PTR      0x78
#define MC_OFF_QUEUE_SIZE    0x88
#define MC_OFF_SPINLOCK      0x90
#define MC_OFF_PENDING_IRP   0x98

typedef struct _RTCIO_QUEUE_STATE {
    PMOUSE_INPUT_DATA Base;
    PMOUSE_INPUT_DATA Write;
    PMOUSE_INPUT_DATA Read;
    ULONG QueueSize;
    ULONG InputCount;
    ULONG MaxEntries;
    ULONG Used;
    ULONG Free;
} RTCIO_QUEUE_STATE;

/* Why a queue snapshot was rejected. Values are stable ring diagnostics. */
#define MC_QF_NONE         0u
#define MC_QF_SEH          1u  /* extension read faulted; Stage/Exception set */
#define MC_QF_BASE_NULL    2u
#define MC_QF_QSIZE_SMALL  3u
#define MC_QF_QSIZE_LARGE  4u
#define MC_QF_QSIZE_ALIGN  5u
#define MC_QF_BASE_BAD     6u  /* not a kernel pointer or base+size overflow  */
#define MC_QF_END_INVALID  7u  /* MmIsAddressValid(end - 1) is false         */
#define MC_QF_WRITE_RANGE  8u
#define MC_QF_READ_RANGE   9u
#define MC_QF_WRITE_ALIGN  10u
#define MC_QF_READ_ALIGN   11u
#define MC_QF_USED_ALIGN   12u
#define MC_QF_MAX_SMALL    13u
#define MC_QF_FULL         14u

typedef struct _RTCIO_QUEUE_DIAG {
    ULONG     Reason;
    ULONG     Stage;      /* 1=Base 2=Write 3=Read 4=QueueSize 5=InputCount */
    NTSTATUS  Exception;
    ULONG_PTR Ext;
    ULONG_PTR Base;
    ULONG_PTR Write;
    ULONG_PTR Read;
    ULONG     QueueSize;
    ULONG     InputCount;
} RTCIO_QUEUE_DIAG;

static VOID RtcioRingLogQueueDiag(const RTCIO_QUEUE_DIAG *diag)
{
    if (!diag || diag->Reason == MC_QF_NONE) return;
    ULONGLONG qpc = 0;
    const LONG64 now = (LONG64)(KeQueryInterruptTimePrecise(&qpc) / 10000ULL);
    const LONG64 next = InterlockedCompareExchange64(&g_ring_queue_diag_next_ms, 0, 0);
    if (now < next) return;
    if (InterlockedCompareExchange64(&g_ring_queue_diag_next_ms,
            now + 500, next) != next)
        return;

    RtcioRingLogEx(MC_LOG_QUEUE, (NTSTATUS)diag->Reason,
        (INT32)(ULONG)diag->Base, (INT32)(ULONG)(diag->Base >> 32),
        diag->QueueSize, diag->InputCount);
    RtcioRingLogEx(MC_LOG_QUEUE_PTR, (NTSTATUS)diag->Reason,
        (INT32)(ULONG)diag->Write, (INT32)(ULONG)(diag->Write >> 32),
        (ULONG)diag->Read, (ULONG)(diag->Read >> 32));
    if (diag->Reason == MC_QF_SEH)
        RtcioRingLogEx(MC_LOG_QUEUE_EX, (NTSTATUS)diag->Reason,
            (INT32)diag->Exception, (INT32)diag->Stage,
            (ULONG)diag->Ext, (ULONG)(diag->Ext >> 32));
}

static PDEVICE_OBJECT g_mc_direct_dev = NULL;
static PFILE_OBJECT g_mc_direct_file = NULL;
static CHAR g_mc_direct_name[32] = {};
static volatile LONG g_mc_direct_ok = 0;
/* 1 while the cached direct device was accepted even though its queue state
   could not be read. Injections keep trying that device so aim resumes the
   moment the queue becomes readable again; RtcioGetDirectReferences re-resolves
   periodically in case a different healthy PointerClass device appears. */
static volatile LONG g_mc_direct_provisional = 0;
static volatile LONG64 g_mc_provisional_at_ms = 0;
#define MC_PROVISIONAL_RETRY_MS 1000u
static volatile LONG g_mc_reselect_pending = 0;
static volatile LONG g_logged_count_mismatch = 0;
static volatile LONG g_mc_resolve_failure_logged = 0;
static volatile LONG64 g_mc_resolve_retry_after_ms = 0;
#define MC_RESOLVE_RETRY_MS 250u
#define MC_MAX_POINTER_CLASS_INDEX 256u
static volatile LONG g_mc_callback_service_reset_pending = 0;
static volatile LONG64 g_last_not_consumed_log_ms = 0;
static FAST_MUTEX g_mc_direct_mtx;
static PVOID g_mouse_interface_notify = NULL;
/* Set before the notification is unregistered so an in-flight callback returns
   immediately instead of racing the teardown. */
static volatile LONG g_mouse_unloading = 0;

static BOOLEAN RtcioIsKernelPointer(ULONG_PTR value)
{
    return value >= 0xFFFF800000000000ULL && (value & (sizeof(PVOID) - 1)) == 0;
}

/* ---- Real-packet template ---------------------------------------------
 * Raw-input filters in protected games drop device-sourced mouse packets
 * whose ExtraInformation is 0; real HID packets never are. The driver
 * learns the value from the queue entries the raw input thread consumes
 * between two snapshots and stamps its own entries with it.
 *
 * Everything except g_mc_real_extra / g_mc_real_extra_valid is touched only
 * under the MouClass queue spinlock. */
#define MC_MAX_TRACKED_SLOTS 512u

static PMOUSE_INPUT_DATA g_mc_sample_read = NULL;
static ULONG_PTR g_mc_real_extra = 0;
static volatile LONG g_mc_real_extra_valid = 0;
static UCHAR g_mc_injected_slot[MC_MAX_TRACKED_SLOTS] = {0};

static VOID RtcioResetLearningLocked(PUCHAR ext)
{
    KIRQL irql;
    KeAcquireSpinLock((PKSPIN_LOCK)(ext + MC_OFF_SPINLOCK), &irql);
    g_mc_sample_read = NULL;
    RtlZeroMemory(g_mc_injected_slot, sizeof(g_mc_injected_slot));
    g_mc_real_extra = 0;
    InterlockedExchange(&g_mc_real_extra_valid, 0);
    KeReleaseSpinLock((PKSPIN_LOCK)(ext + MC_OFF_SPINLOCK), irql);
}

/* MouClass can leave the read pointer at Base + QueueSize after consuming the
 * last ring slot. That position is equivalent to Base for the circular queue,
 * so normalize it before pointer comparisons. */
static ULONG_PTR RtcioNormalizeQueueRead(const RTCIO_QUEUE_STATE *state)
{
    const ULONG_PTR base = (ULONG_PTR)state->Base;
    const ULONG_PTR end = base + state->QueueSize;
    const ULONG_PTR read = (ULONG_PTR)state->Read;
    return read == end ? base : read;
}

static VOID RtcioLearnRealExtraLocked(const RTCIO_QUEUE_STATE *state)
{
    const ULONG entrySize = sizeof(MOUSE_INPUT_DATA);
    const ULONG_PTR base = (ULONG_PTR)state->Base;
    const ULONG_PTR end = base + state->QueueSize;
    const ULONG_PTR readPtr = RtcioNormalizeQueueRead(state);
    ULONG_PTR cursor = (ULONG_PTR)g_mc_sample_read;
    if (cursor == end) cursor = base;

    if (!cursor && state->MaxEntries <= MC_MAX_TRACKED_SLOTS) {
        /* First snapshot of this device: the ring still holds the last real
           entries the port driver wrote, so the newest one gives the stamp
           without waiting for the next physical movement. Only the port
           driver and this driver ever write to the ring. */
        ULONG_PTR back = (ULONG_PTR)state->Write;
        __try {
            for (ULONG i = 0; i < state->MaxEntries - 1; i++) {
                back = back == base ? end - entrySize : back - entrySize;
                const MOUSE_INPUT_DATA *entry = (const MOUSE_INPUT_DATA *)back;
                if (entry->ExtraInformation != 0) {
                    g_mc_real_extra = entry->ExtraInformation;
                    InterlockedExchange(&g_mc_real_extra_valid, 1);
                    RtcioRingLog(MC_LOG_LEARN, STATUS_SUCCESS,
                        (INT32)(ULONG)g_mc_real_extra,
                        (INT32)(ULONG)(g_mc_real_extra >> 32));
                    break;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    /* Slots between the previous and the current read pointer were consumed
       since the last snapshot. The write pointer can never pass the read
       pointer, so they still hold what was written for them. */
    if (cursor && cursor != readPtr &&
        cursor >= base && cursor < end && (cursor - base) % entrySize == 0 &&
        state->MaxEntries <= MC_MAX_TRACKED_SLOTS) {
        const ULONG count = readPtr >= cursor
            ? (ULONG)((readPtr - cursor) / entrySize)
            : (ULONG)((end - cursor + readPtr - base) / entrySize);
        if (count < state->MaxEntries - 1) {
            __try {
                for (ULONG i = 0; i < count; i++) {
                    const ULONG slot = (ULONG)((cursor - base) / entrySize);
                    const MOUSE_INPUT_DATA *entry = (const MOUSE_INPUT_DATA *)cursor;
                    if (!g_mc_injected_slot[slot] && entry->ExtraInformation != 0 &&
                        entry->ExtraInformation != g_mc_real_extra) {
                        g_mc_real_extra = entry->ExtraInformation;
                        InterlockedExchange(&g_mc_real_extra_valid, 1);
                        RtcioRingLog(MC_LOG_LEARN, STATUS_SUCCESS,
                            (INT32)(ULONG)g_mc_real_extra,
                            (INT32)(ULONG)(g_mc_real_extra >> 32));
                    }
                    g_mc_injected_slot[slot] = 0;
                    cursor += entrySize;
                    if (cursor >= end) cursor = base;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
    g_mc_sample_read = (PMOUSE_INPUT_DATA)readPtr;
}

/* Caller holds the MouClass queue spinlock. Pointer distance is authoritative.
 * On rejection the raw extension fields and the exact failing branch are
 * recorded in *diag (when provided) for the ring. */
static BOOLEAN RtcioReadQueueStateLocked(PUCHAR ext, RTCIO_QUEUE_STATE *state,
    RTCIO_QUEUE_DIAG *diag)
{
    if (diag) {
        RtlZeroMemory(diag, sizeof(*diag));
        diag->Ext = (ULONG_PTR)ext;
    }

    ULONG stage = 0;
    __try {
        stage = 1;
        state->Base = *(PMOUSE_INPUT_DATA *)(ext + MC_OFF_QUEUE_BASE);
        if (diag) diag->Base = (ULONG_PTR)state->Base;
        stage = 2;
        state->Write = *(PMOUSE_INPUT_DATA *)(ext + MC_OFF_WRITE_PTR);
        if (diag) diag->Write = (ULONG_PTR)state->Write;
        stage = 3;
        state->Read = *(PMOUSE_INPUT_DATA *)(ext + MC_OFF_READ_PTR);
        if (diag) diag->Read = (ULONG_PTR)state->Read;
        stage = 4;
        state->QueueSize = *(ULONG *)(ext + MC_OFF_QUEUE_SIZE);
        if (diag) diag->QueueSize = state->QueueSize;
        stage = 5;
        state->InputCount = *(ULONG *)(ext + MC_OFF_INPUT_COUNT);
        if (diag) diag->InputCount = state->InputCount;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        if (diag) {
            diag->Reason = MC_QF_SEH;
            diag->Stage = stage;
            diag->Exception = GetExceptionCode();
        }
        return FALSE;
    }

    const ULONG entrySize = sizeof(MOUSE_INPUT_DATA);
    if (!state->Base) {
        if (diag) diag->Reason = MC_QF_BASE_NULL;
        return FALSE;
    }
    if (state->QueueSize < 2 * entrySize) {
        if (diag) diag->Reason = MC_QF_QSIZE_SMALL;
        return FALSE;
    }
    if (state->QueueSize > 0x100000) {
        if (diag) diag->Reason = MC_QF_QSIZE_LARGE;
        return FALSE;
    }
    if (state->QueueSize % entrySize) {
        if (diag) diag->Reason = MC_QF_QSIZE_ALIGN;
        return FALSE;
    }

    const ULONG_PTR base = (ULONG_PTR)state->Base;
    if (!RtcioIsKernelPointer(base) || base > MAXULONG_PTR - state->QueueSize) {
        if (diag) diag->Reason = MC_QF_BASE_BAD;
        return FALSE;
    }
    const ULONG_PTR end = base + state->QueueSize;
    if (!MmIsAddressValid((PVOID)(end - 1))) {
        if (diag) diag->Reason = MC_QF_END_INVALID;
        return FALSE;
    }
    const ULONG_PTR write = (ULONG_PTR)state->Write;
    const ULONG_PTR read = (ULONG_PTR)state->Read;
    if (write < base || write >= end) {
        if (diag) diag->Reason = MC_QF_WRITE_RANGE;
        return FALSE;
    }
    if (read < base || read > end) {
        if (diag) diag->Reason = MC_QF_READ_RANGE;
        return FALSE;
    }
    if ((write - base) % entrySize) {
        if (diag) diag->Reason = MC_QF_WRITE_ALIGN;
        return FALSE;
    }
    if ((read - base) % entrySize) {
        if (diag) diag->Reason = MC_QF_READ_ALIGN;
        return FALSE;
    }

    const SIZE_T usedBytes = write >= read
        ? (SIZE_T)(write - read)
        : (SIZE_T)state->QueueSize - (SIZE_T)(read - write);
    if (usedBytes % entrySize) {
        if (diag) diag->Reason = MC_QF_USED_ALIGN;
        return FALSE;
    }

    state->MaxEntries = state->QueueSize / entrySize;
    state->Used = (ULONG)(usedBytes / entrySize);
    if (state->MaxEntries < 2) {
        if (diag) diag->Reason = MC_QF_MAX_SMALL;
        return FALSE;
    }
    if (state->Used >= state->MaxEntries) {
        if (diag) diag->Reason = MC_QF_FULL;
        return FALSE;
    }

    if (state->InputCount > state->Used
            ? state->InputCount - state->Used > 2
            : state->Used - state->InputCount > 2) {
        if (InterlockedCompareExchange(&g_logged_count_mismatch, 1, 0) == 0)
            ((void)0);
    }

    state->Free = state->MaxEntries - state->Used - 1;
    if (state->Free > state->MaxEntries - 1)
        state->Free = state->MaxEntries - 1;

    RtcioLearnRealExtraLocked(state);
    return TRUE;
}

static BOOLEAN RtcioSnapshotQueue(PDEVICE_OBJECT device, RTCIO_QUEUE_STATE *state)
{
    if (!device || !device->DeviceExtension || !state) return FALSE;
    PUCHAR ext = (PUCHAR)device->DeviceExtension;
    RTCIO_QUEUE_DIAG diag = {};
    KIRQL irql;
    KeAcquireSpinLock((PKSPIN_LOCK)(ext + MC_OFF_SPINLOCK), &irql);
    BOOLEAN valid = RtcioReadQueueStateLocked(ext, state, &diag);
    KeReleaseSpinLock((PKSPIN_LOCK)(ext + MC_OFF_SPINLOCK), irql);
    if (!valid) RtcioRingLogQueueDiag(&diag);
    return valid;
}

static BOOLEAN RtcioValidateExtension(PDEVICE_OBJECT device)
{
    PUCHAR ext = device ? (PUCHAR)device->DeviceExtension : NULL;
    if (!ext || !MmIsAddressValid(ext + MC_OFF_INPUT_COUNT) ||
        !MmIsAddressValid(ext + MC_OFF_QUEUE_BASE) ||
        !MmIsAddressValid(ext + MC_OFF_WRITE_PTR) ||
        !MmIsAddressValid(ext + MC_OFF_READ_PTR) ||
        !MmIsAddressValid(ext + MC_OFF_QUEUE_SIZE) ||
        !MmIsAddressValid(ext + MC_OFF_SPINLOCK) ||
        !MmIsAddressValid(ext + MC_OFF_PENDING_IRP))
        return FALSE;

    __try {
        LIST_ENTRY *pending = (LIST_ENTRY *)(ext + MC_OFF_PENDING_IRP);
        return RtcioIsKernelPointer((ULONG_PTR)pending->Flink) &&
               RtcioIsKernelPointer((ULONG_PTR)pending->Blink);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return FALSE; }
}

static VOID RtcioSetDirectName(ULONG index)
{
    static const CHAR deviceStem[] = "PointerClass";
    RtlCopyMemory(g_mc_direct_name, deviceStem, sizeof(deviceStem) - 1);
    ULONG namePosition = sizeof(deviceStem) - 1;
    if (index >= 100) {
        g_mc_direct_name[namePosition++] = '0' + (CHAR)(index / 100);
        g_mc_direct_name[namePosition++] = '0' + (CHAR)((index / 10) % 10);
    } else if (index >= 10) {
        g_mc_direct_name[namePosition++] = '0' + (CHAR)(index / 10);
    }
    g_mc_direct_name[namePosition++] = '0' + (CHAR)(index % 10);
    g_mc_direct_name[namePosition] = '\0';
}

static NTSTATUS RtcioResolveDirectLocked(void)
{
    UNICODE_STRING mcName = RTL_CONSTANT_STRING(L"\\Driver\\MouClass");
    PDRIVER_OBJECT mouDrv = NULL;
    NTSTATUS status = ObReferenceObjectByName(&mcName, OBJ_CASE_INSENSITIVE, NULL,
        0, *IoDriverObjectType, KernelMode, NULL, (PVOID *)&mouDrv);
    if (!NT_SUCCESS(status)) return status;

    /* Extension-valid but queue-unreadable candidate kept while the scan
       continues for a healthy PointerClass device. If none is found, this
       provisional cache lets injections retry the same device until its queue
       becomes readable again. */
    PDEVICE_OBJECT provisionalDev = NULL;
    PFILE_OBJECT provisionalFile = NULL;
    ULONG provisionalIndex = 0;

    NTSTATUS result = STATUS_NOT_FOUND;
    static const WCHAR prefix[] = L"\\Device\\PointerClass";
    WCHAR nameBuffer[40];
    for (ULONG index = 0;
         index < MC_MAX_POINTER_CLASS_INDEX && !NT_SUCCESS(result);
         index++) {
        RtlCopyMemory(nameBuffer, prefix, sizeof(prefix));
        ULONG position = RTL_NUMBER_OF(prefix) - 1;

        /* MouClass assigns monotonically increasing PointerClass indices as
         * mouse interfaces are created. Disconnected/stale devices can leave
         * the active interface well beyond the first 16 names; keep two-digit
         * formatting for existing names and extend the bounded scan through
         * three-digit indices so a re-enumerated mouse remains discoverable. */
        if (index >= 100) {
            nameBuffer[position++] = L'0' + (WCHAR)(index / 100);
            nameBuffer[position++] = L'0' + (WCHAR)((index / 10) % 10);
        } else if (index >= 10) {
            nameBuffer[position++] = L'0' + (WCHAR)(index / 10);
        }
        nameBuffer[position++] = L'0' + (WCHAR)(index % 10);
        nameBuffer[position] = L'\0';

        UNICODE_STRING name;
        RtlInitUnicodeString(&name, nameBuffer);
        PFILE_OBJECT fileObject = NULL;
        PDEVICE_OBJECT topDevice = NULL;
        status = IoGetDeviceObjectPointer(&name, FILE_READ_ATTRIBUTES,
            &fileObject, &topDevice);
        if (!NT_SUCCESS(status)) continue;

        PDEVICE_OBJECT current = topDevice;
        ObReferenceObject(current);
        PDEVICE_OBJECT classDevice = NULL;
        ULONG depth = 0;
        while (current) {
            if (current->DriverObject == mouDrv && current->DeviceExtension &&
                RtcioValidateExtension(current)) {
                classDevice = current;
                break;
            }
            PDEVICE_OBJECT lower = IoGetLowerDeviceObject(current);
            ObDereferenceObject(current);
            current = lower;
            depth++;
        }

        if (!classDevice) {
            ((void)0);
            ObDereferenceObject(fileObject);
            continue;
        }

        /* The learned template must belong to the device being cached, so it
           is cleared before the first snapshot of this candidate. */
        RtcioResetLearningLocked((PUCHAR)classDevice->DeviceExtension);

        RTCIO_QUEUE_STATE snap = {};
        if (!RtcioSnapshotQueue(classDevice, &snap)) {
            /* Extension pointers alone are not enough to identify a usable
               MouClass queue. Remember the first extension-valid candidate as
               provisional and keep scanning for a healthy device; a healthy
               match is always preferred. */
            RtcioRingLog(MC_LOG_INIT, STATUS_DATA_ERROR,
                (INT32)index, 0);
            if (!provisionalDev) {
                provisionalDev = classDevice;
                provisionalFile = fileObject;
                provisionalIndex = index;
            } else {
                ObDereferenceObject(classDevice);
                ObDereferenceObject(fileObject);
            }
            continue;
        }

        if (provisionalDev) {
            ObDereferenceObject(provisionalDev);
            ObDereferenceObject(provisionalFile);
            provisionalDev = NULL;
            provisionalFile = NULL;
        }

        g_mc_direct_dev = classDevice;
        g_mc_direct_file = fileObject;
        RtcioSetDirectName(index);
        g_mc_direct_ok = 1;
        InterlockedExchange(&g_mc_direct_provisional, 0);
        InterlockedExchange64(&g_mc_provisional_at_ms, 0);
        result = STATUS_SUCCESS;
        RtcioRingLog(MC_LOG_INIT, STATUS_SUCCESS, (INT32)index,
            (INT32)snap.MaxEntries);
    }

    if (!NT_SUCCESS(result) && provisionalDev) {
        g_mc_direct_dev = provisionalDev;
        g_mc_direct_file = provisionalFile;
        RtcioSetDirectName(provisionalIndex);
        g_mc_direct_ok = 1;
        InterlockedExchange(&g_mc_direct_provisional, 1);
        InterlockedExchange64(&g_mc_provisional_at_ms, RtcioInterruptNowMs());
        provisionalDev = NULL;
        provisionalFile = NULL;
        result = STATUS_SUCCESS;
        RtcioRingLog(MC_LOG_PROVISIONAL, STATUS_DATA_ERROR,
            (INT32)provisionalIndex, 0);
    }

    if (!NT_SUCCESS(result)) {
        RtcioRingLog(MC_LOG_ERROR, result,
            (INT32)MC_MAX_POINTER_CLASS_INDEX, 0);
    }

    ObDereferenceObject(mouDrv);
    return result;
}

static VOID RtcioClearDirectLocked(void)
{
    PDEVICE_OBJECT device = g_mc_direct_dev;
    PFILE_OBJECT file = g_mc_direct_file;
    g_mc_direct_dev = NULL;
    g_mc_direct_file = NULL;
    g_mc_direct_name[0] = '\0';
    g_mc_direct_ok = 0;
    InterlockedExchange(&g_mc_direct_provisional, 0);
    InterlockedExchange64(&g_mc_provisional_at_ms, 0);
    if (device) {
        if (device->DeviceExtension)
            RtcioResetLearningLocked((PUCHAR)device->DeviceExtension);
        ObDereferenceObject(device);
    }
    if (file) ObDereferenceObject(file);
}

static BOOLEAN RtcioGetDirectReferences(
    PDEVICE_OBJECT *device, PFILE_OBJECT *file, CHAR *name)
{
    *device = NULL;
    *file = NULL;
    ExAcquireFastMutex(&g_mc_direct_mtx);
    if (InterlockedExchange(&g_mc_reselect_pending, 0))
        RtcioClearDirectLocked();
    const LONG64 now = RtcioInterruptNowMs();
    const BOOLEAN cacheOk = g_mc_direct_ok && g_mc_direct_dev && g_mc_direct_file;
    if (!cacheOk) {
        if (now < InterlockedCompareExchange64(
                &g_mc_resolve_retry_after_ms, 0, 0)) {
            ExReleaseFastMutex(&g_mc_direct_mtx);
            return FALSE;
        }
        const NTSTATUS resolveStatus = RtcioResolveDirectLocked();
        if (!NT_SUCCESS(resolveStatus)) {
            InterlockedExchange64(&g_mc_resolve_retry_after_ms,
                now + MC_RESOLVE_RETRY_MS);
            if (InterlockedExchange(&g_mc_resolve_failure_logged, 1) == 0) {
                RtcioRingLog(MC_LOG_ERROR, resolveStatus, 0, 0);
            }
            ExReleaseFastMutex(&g_mc_direct_mtx);
            return FALSE;
        }
        if (InterlockedExchange(&g_mc_resolve_failure_logged, 0) &&
            g_mc_direct_name[0]) {
            ((void)0);
        }
        InterlockedExchange64(&g_mc_resolve_retry_after_ms, 0);
    } else if (InterlockedCompareExchange(&g_mc_direct_provisional, 0, 0)) {
        const LONG64 provisionalAt = InterlockedCompareExchange64(
            &g_mc_provisional_at_ms, 0, 0);
        if (now - provisionalAt >= (LONG64)MC_PROVISIONAL_RETRY_MS &&
            now >= InterlockedCompareExchange64(
                &g_mc_resolve_retry_after_ms, 0, 0)) {
            /* The cached device was accepted without a readable queue. Try
               to upgrade to a healthy candidate, but on failure restore the
               provisional cache untouched so the same device resumes the
               instant its queue heals. */
            PDEVICE_OBJECT oldDev = g_mc_direct_dev;
            PFILE_OBJECT oldFile = g_mc_direct_file;
            CHAR oldName[32] = {};
            RtlCopyMemory(oldName, g_mc_direct_name, sizeof(oldName));
            g_mc_direct_dev = NULL;
            g_mc_direct_file = NULL;
            g_mc_direct_name[0] = '\0';
            g_mc_direct_ok = 0;
            InterlockedExchange(&g_mc_direct_provisional, 0);
            InterlockedExchange64(&g_mc_provisional_at_ms, 0);
            const NTSTATUS upgradeStatus = RtcioResolveDirectLocked();
            if (!NT_SUCCESS(upgradeStatus)) {
                g_mc_direct_dev = oldDev;
                g_mc_direct_file = oldFile;
                RtlCopyMemory(g_mc_direct_name, oldName, sizeof(g_mc_direct_name));
                g_mc_direct_ok = 1;
                InterlockedExchange(&g_mc_direct_provisional, 1);
                InterlockedExchange64(&g_mc_provisional_at_ms, provisionalAt);
                InterlockedExchange64(&g_mc_resolve_retry_after_ms,
                    now + MC_PROVISIONAL_RETRY_MS);
            } else {
                if (oldDev) {
                    if (oldDev->DeviceExtension)
                        RtcioResetLearningLocked((PUCHAR)oldDev->DeviceExtension);
                    ObDereferenceObject(oldDev);
                }
                if (oldFile) ObDereferenceObject(oldFile);
                InterlockedExchange64(&g_mc_resolve_retry_after_ms, 0);
            }
        }
    }
    ObReferenceObject(g_mc_direct_dev);
    ObReferenceObject(g_mc_direct_file);
    *device = g_mc_direct_dev;
    *file = g_mc_direct_file;
    if (name) RtlCopyMemory(name, g_mc_direct_name, sizeof(g_mc_direct_name));
    ExReleaseFastMutex(&g_mc_direct_mtx);
    return TRUE;
}

static BOOLEAN RtcioReadPendingEntry(PIRP irp, const MOUSE_INPUT_DATA *entry,
    NTSTATUS *completionStatus)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    if (!stack || stack->Parameters.Read.Length < sizeof(*entry)) {
        *completionStatus = STATUS_BUFFER_TOO_SMALL;
        return FALSE;
    }

    PVOID destination = NULL;
    if (irp->MdlAddress) {
        if (MmGetMdlByteCount(irp->MdlAddress) >= sizeof(*entry))
            destination = MmGetSystemAddressForMdlSafe(
                irp->MdlAddress, NormalPagePriority);
    } else {
        destination = irp->AssociatedIrp.SystemBuffer;
    }
    if (!destination) {
        *completionStatus = STATUS_INSUFFICIENT_RESOURCES;
        return FALSE;
    }
    RtlCopyMemory(destination, entry, sizeof(*entry));
    *completionStatus = STATUS_SUCCESS;
    return TRUE;
}

static volatile LONG   g_mc_irp_deliveries = 0;
static volatile LONG   g_mc_ring_deliveries = 0;
static volatile LONG   g_mc_cancel_races = 0;
/* Read pointer seen when the last ring entry was written, and when. 0 = no
   ring entry is waiting to be confirmed consumed. */
static PMOUSE_INPUT_DATA g_mc_ring_read_at_write = NULL;
static volatile LONG64 g_mc_ring_pending_since_ms = 0;

/* Stall self-heal. A ring write only proves the entry reached the queue, not
   that anything is still draining it: when the mouse stack is torn down and
   re-created the cached class device keeps pointing at the abandoned queue,
   which stays readable forever. Every inject then returns success while the
   game sees nothing. Detect it by watching the read pointer of our own entry
   and re-resolve the device, with backoff so a game that simply stops polling
   (minimised, paused, loading) cannot spin the resolution. */
#define MC_STALL_CONFIRM_MS     150u
#define MC_RESELECT_COOLDOWN_MS 2000u
#define MC_RESELECT_MAX_SHIFT   4u   /* 2s, 4s, 8s, 16s, 32s */
static volatile LONG   g_mc_stall_strikes = 0;
static volatile LONG64 g_mc_last_auto_reselect_ms = 0;
static volatile LONG   g_mc_auto_reselects = 0;
static volatile LONG   g_mc_consumed_entries = 0;

/* Non-blocking replacement for the old 20 ms poll. The raw input thread
   consumes the ring on its own schedule; this reports an entry that has gone
   unread and, once the stall is confirmed, drops the device cache so the next
   injection binds to the queue the game is reading now. */
static VOID RtcioCheckRingConsumption(PDEVICE_OBJECT device, const CHAR *deviceName)
{
    const LONG64 since = InterlockedCompareExchange64(
        &g_mc_ring_pending_since_ms, 0, 0);
    if (!since) return;

    ULONGLONG qpc = 0;
    const LONG64 now = (LONG64)(KeQueryInterruptTimePrecise(&qpc) / 10000ULL);
    if (now < since || now - since < 100) return;

    RTCIO_QUEUE_STATE state = {};
    if (!RtcioSnapshotQueue(device, &state)) return;
    if (RtcioNormalizeQueueRead(&state) != (ULONG_PTR)g_mc_ring_read_at_write) {
        InterlockedExchange64(&g_mc_ring_pending_since_ms, 0);
        InterlockedExchange(&g_mc_stall_strikes, 0);
        InterlockedIncrement(&g_mc_consumed_entries);
        return;
    }

    LONG64 previous = InterlockedCompareExchange64(
        &g_last_not_consumed_log_ms, 0, 0);
    if ((!previous || now - previous >= 1000) &&
        InterlockedCompareExchange64(&g_last_not_consumed_log_ms,
            now, previous) == previous) {
        ((void)0);
        RtcioRingLog(MC_LOG_REJECT, STATUS_IO_TIMEOUT,
            (INT32)state.Used, (INT32)state.Free);
    }

    if (now - since < (LONG64)MC_STALL_CONFIRM_MS) return;

    const LONG strikes = InterlockedCompareExchange(&g_mc_stall_strikes, 0, 0);
    const ULONG shift = strikes > (LONG)MC_RESELECT_MAX_SHIFT
        ? MC_RESELECT_MAX_SHIFT : (ULONG)strikes;
    const LONG64 cooldown = (LONG64)MC_RESELECT_COOLDOWN_MS << shift;
    const LONG64 last = InterlockedCompareExchange64(
        &g_mc_last_auto_reselect_ms, 0, 0);
    if (last && now - last < cooldown) return;
    if (InterlockedCompareExchange64(&g_mc_last_auto_reselect_ms,
            now, last) != last) return;

    /* Clearing the pending stamp lets the next write arm a fresh check against
       the queue resolved after the reselect. */
    InterlockedExchange64(&g_mc_ring_pending_since_ms, 0);
    InterlockedExchange(&g_mc_reselect_pending, 1);
    const LONG attempt = InterlockedIncrement(&g_mc_auto_reselects);
    ((void)0);
    RtcioRingLog(MC_LOG_RESELECT, STATUS_SUCCESS,
        (INT32)(now - since), (INT32)attempt);
}


static NTSTATUS RtcioInjectDirectBatch(PDEVICE_OBJECT device, const CHAR *deviceName,
    const MOUSE_INPUT_DATA *entries, ULONG requested, ULONG *consumed,
    ULONG *freeCapacity)
{
    *consumed = 0;
    *freeCapacity = 0;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_DEVICE_STATE;
    if (!device || !entries || requested == 0) return STATUS_INVALID_PARAMETER;

    RtcioCheckRingConsumption(device, deviceName);

    RTCIO_QUEUE_STATE initial = {};
    if (!RtcioSnapshotQueue(device, &initial)) return STATUS_DATA_ERROR;
    *freeCapacity = initial.Free;
    if (initial.Free == 0) return STATUS_INSUFFICIENT_RESOURCES;
    const ULONG budget = min(requested, initial.Free);
    ULONG ringWritten = 0;
    BOOLEAN pendingChecked = FALSE;
    PUCHAR ext = (PUCHAR)device->DeviceExtension;

    for (ULONG index = 0; index < budget;) {
        PIRP completeIrp = NULL;
        NTSTATUS completionStatus = STATUS_SUCCESS;
        BOOLEAN deliveredToIrp = FALSE;
        BOOLEAN wroteRing = FALSE;
        RTCIO_QUEUE_DIAG readDiag = {};
        BOOLEAN readFailed = FALSE;
        KIRQL irql;
        PKSPIN_LOCK queueLock = (PKSPIN_LOCK)(ext + MC_OFF_SPINLOCK);
        /* Spin limit (item 1): if the MouClass spinlock is contended, back off
         * immediately as BUSY rather than spinning indefinitely.  The user side
         * treats BUSY as a temporary refuse and accumulates the delta as carry.
         * ~1 ms budget: 1000 iterations × KeStallExecutionProcessor(1 µs). */
        {
            ULONG spin_tries = 1000;
            while (!KeTestSpinLock(queueLock)) {
                if (--spin_tries == 0) {
                    if (*consumed == 0) *freeCapacity = 0;
                    return *consumed > 0 ? STATUS_SUCCESS : STATUS_DEVICE_BUSY;
                }
                KeStallExecutionProcessor(1);
            }
        }
        KeAcquireSpinLock(queueLock, &irql);
        __try {
            RTCIO_QUEUE_STATE state = {};
            if (!RtcioReadQueueStateLocked(ext, &state, &readDiag)) {
                completionStatus = STATUS_DATA_ERROR;
                readFailed = TRUE;
            } else {
                LIST_ENTRY *pending = (LIST_ENTRY *)(ext + MC_OFF_PENDING_IRP);
                if (!pendingChecked && !IsListEmpty(pending)) {
                    pendingChecked = TRUE;
                    PLIST_ENTRY link = pending->Flink;
                    PIRP irp = CONTAINING_RECORD(link, IRP, Tail.Overlay.ListEntry);
                    /* Guard before ANY IRP field access. We are at DISPATCH_LEVEL
                     * (spinlock held) so __try/__except does NOT catch page faults:
                     * an invalid irp pointer causes BSOD 0x50. MmIsAddressValid is
                     * safe at any IRQL; paging is inhibited at DISPATCH_LEVEL so
                     * the result is stable for the rest of this critical section.
                     * Check both ends because IRP (~200 B) can span a page boundary. */
                    if (!MmIsAddressValid(irp) ||
                        !MmIsAddressValid((PUCHAR)irp + sizeof(IRP) - 1)) {
                        /* Stale / corrupt LIST_ENTRY — treat as no pending IRP. */
                    } else
                    /* Clear the cancel routine BEFORE unlinking. A NULL return
                       with Irp->Cancel set means the cancel routine has already
                       been started and owns the IRP: it completes the IRP and
                       unlinks it itself. Unlinking it here first made that
                       cancel routine remove the wrong list entry, which could
                       strand the raw input thread's read IRP and silently stop
                       all mouse input on this device until it was re-created. */
                    if (IoSetCancelRoutine(irp, NULL) != NULL ||
                        !irp->Cancel) {
                        RemoveEntryList(link);
                        completeIrp = irp;
                        deliveredToIrp = RtcioReadPendingEntry(
                            irp, &entries[index], &completionStatus);
                    } else {
                        InterlockedIncrement(&g_mc_cancel_races);
                    }
                }

                if (!deliveredToIrp && state.Free != 0) {
                    const ULONG_PTR base = (ULONG_PTR)state.Base;
                    const ULONG_PTR write = (ULONG_PTR)state.Write;
                    const ULONG_PTR end = base + state.QueueSize;
                    ULONG_PTR next = write + sizeof(MOUSE_INPUT_DATA);
                    if (next >= end) next = base;
                    if (next != RtcioNormalizeQueueRead(&state)) {
                        RtlCopyMemory((PVOID)write, &entries[index],
                            sizeof(MOUSE_INPUT_DATA));
                        *(PMOUSE_INPUT_DATA *)(ext + MC_OFF_WRITE_PTR) =
                            (PMOUSE_INPUT_DATA)next;
                        *(ULONG *)(ext + MC_OFF_INPUT_COUNT) = state.Used + 1;
                        if (state.MaxEntries <= MC_MAX_TRACKED_SLOTS)
                            g_mc_injected_slot[(write - base) / sizeof(MOUSE_INPUT_DATA)] = 1;
                        if (!ringWritten) g_mc_ring_read_at_write =
                            (PMOUSE_INPUT_DATA)RtcioNormalizeQueueRead(&state);
                        ringWritten++;
                        wroteRing = TRUE;
                    }
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            completionStatus = GetExceptionCode();
        }
        KeReleaseSpinLock(queueLock, irql);
        if (readFailed) RtcioRingLogQueueDiag(&readDiag);

        if (completeIrp) {
            completeIrp->IoStatus.Status = completionStatus;
            completeIrp->IoStatus.Information =
                NT_SUCCESS(completionStatus) && deliveredToIrp
                    ? sizeof(MOUSE_INPUT_DATA) : 0;
            IoCompleteRequest(completeIrp, IO_MOUSE_INCREMENT);
        }

        if (!deliveredToIrp && !wroteRing) {
            if (*consumed == 0 && completionStatus == STATUS_SUCCESS)
                completionStatus = STATUS_INSUFFICIENT_RESOURCES;
            *freeCapacity = 0;
            return *consumed ? STATUS_SUCCESS : completionStatus;
        }
        if (deliveredToIrp) InterlockedIncrement(&g_mc_irp_deliveries);
        else InterlockedIncrement(&g_mc_ring_deliveries);
        (*consumed)++;
        index++;
    }

    RTCIO_QUEUE_STATE finalState = {};
    if (RtcioSnapshotQueue(device, &finalState))
        *freeCapacity = finalState.Free;

    if (ringWritten) {
        ULONGLONG qpc = 0;
        const LONG64 now = (LONG64)(KeQueryInterruptTimePrecise(&qpc) / 10000ULL);
        InterlockedCompareExchange64(&g_mc_ring_pending_since_ms, now, 0);
    }
    /* A ring write is not a failure: MouClass picks the entry up on the raw
       input thread's next read. Never invalidate the device cache here — the
       former reselect invalidated a working reference and caused random
       injection stalls. Re-selection is driven by evidence instead: a failed
       queue snapshot (STATUS_DATA_ERROR), a confirmed unconsumed entry in
       RtcioCheckRingConsumption, or an explicit IOCTL_RTCIO_RESELECT. */
    return STATUS_SUCCESS;
}

static NTSTATUS RtcioPnpNotify(PVOID notification, PVOID context)
{
    UNREFERENCED_PARAMETER(notification);
    UNREFERENCED_PARAMETER(context);
    if (InterlockedCompareExchange(&g_mouse_unloading, 0, 0) != 0)
        return STATUS_SUCCESS;
    if (!g_mc_resource_init)
        return STATUS_SUCCESS;

    /* Exclusive: prevents an in-flight MOVE from using the stale device
     * object after the hardware has been removed. (B3/7) */
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&g_mc_resource, TRUE);

    ExAcquireFastMutex(&g_mc_direct_mtx);
    RtcioClearDirectLocked();
    ExReleaseFastMutex(&g_mc_direct_mtx);

    ExAcquireFastMutex(&g_mc_init_mtx);
    PDEVICE_OBJECT port = g_mc_port_dev;
    PDEVICE_OBJECT classDevice = g_mc_device;
    g_mc_port_dev = NULL;
    g_mc_device = NULL;
    g_mc_service = NULL;
    g_mc_unit_id = 0;
    g_mc_init_done = 0;
    ExReleaseFastMutex(&g_mc_init_mtx);

    InterlockedIncrement(&g_mc_generation);

    ExReleaseResourceLite(&g_mc_resource);
    KeLeaveCriticalRegion();

    if (port) ObDereferenceObject(port);
    if (classDevice) ObDereferenceObject(classDevice);
    return STATUS_SUCCESS;
}

/* =========================================================================
 * Device / symlink helpers
 * ======================================================================= */

static BOOLEAN RtcioAliasTargetsDevice(PCWSTR aliasPath, PDEVICE_OBJECT expected)
{
    UNICODE_STRING alias;
    PFILE_OBJECT fileObject = NULL;
    PDEVICE_OBJECT target = NULL;
    RtlInitUnicodeString(&alias, aliasPath);
    NTSTATUS status = IoGetDeviceObjectPointer(&alias, FILE_READ_ATTRIBUTES,
        &fileObject, &target);
    if (!NT_SUCCESS(status)) return FALSE;
    BOOLEAN matches = target == expected;
    ObDereferenceObject(fileObject);
    return matches;
}

static VOID RtcioDeleteAliasIfOwned(PCWSTR aliasPath, PDEVICE_OBJECT expected)
{
    if (!expected || !RtcioAliasTargetsDevice(aliasPath, expected)) return;
    UNICODE_STRING alias;
    RtlInitUnicodeString(&alias, aliasPath);
    NTSTATUS status = IoDeleteSymbolicLink(&alias);
    ((void)0);
}

/* =========================================================================
 * DriverEntry / RealInit
 * ======================================================================= */

NTSTATUS DriverDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp);
VOID DriverUnloadDummy(PDRIVER_OBJECT DriverObject);
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath);
static NTSTATUS RealInit(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath);
static NTSTATUS RtcioFindMappedBase(PVOID *pBase, PULONG pSize);

static NTSTATUS RealInit(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    NTSTATUS status;
    PDEVICE_OBJECT deviceObject = NULL;

    PVOID imageBase = g_MappedBase ? g_MappedBase : DriverObject->DriverStart;
    ULONG imageSize = g_MappedBase ? g_MappedSize : 0;
    if (!imageBase) {
        ((void)0);
        return STATUS_INVALID_IMAGE_FORMAT;
    }
    if (!imageSize && !NT_SUCCESS(RtcioGetImageSize(imageBase, &imageSize))) {
        ((void)0);
        return STATUS_INVALID_IMAGE_FORMAT;
    }
    status = RtcioHashImageText(imageBase, imageSize, g_DriverTextSha256);
    if (!NT_SUCCESS(status)) {
        ((void)0);
        return status;
    }

    static const WCHAR kDeviceName[] = L"\\Device\\NvvHci";
    static const WCHAR kSymLink[]    = L"\\DosDevices\\NvvHci";
    static const WCHAR kDeviceSddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";
    static const GUID kDeviceClassGuid =
        { 0x3cf6f4e1, 0xd00d, 0x4fb2, { 0x91, 0x28, 0x52, 0x54, 0x43, 0x49, 0x4f, 0x31 } };
    static const GUID kMouseInterfaceGuid =
        { 0x378de44c, 0x56ef, 0x11d1, { 0xbc, 0x8c, 0x00, 0xa0, 0xc9, 0x14, 0x05, 0xdd } };

    UNICODE_STRING deviceName, symLink, deviceSddl;
    RtlInitUnicodeString(&deviceName, kDeviceName);
    RtlInitUnicodeString(&deviceSddl, kDeviceSddl);

    status = IoCreateDeviceSecure(DriverObject, 0, &deviceName,
        FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE,
        &deviceSddl, &kDeviceClassGuid, &deviceObject);
    if (status == STATUS_OBJECT_NAME_COLLISION) {
        ((void)0);
        return STATUS_DEVICE_BUSY;
    }
    if (!NT_SUCCESS(status)) {
        ((void)0);
        return status;
    }
    ((void)0);

    DriverObject->MajorFunction[IRP_MJ_CREATE]         = DriverDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]          = DriverDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = DriverDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER]          = DriverDispatch;
    DriverObject->DriverUnload                         = DriverUnloadDummy;
    DriverObject->Flags |= DO_BUFFERED_IO;
    g_DriverObject     = DriverObject;
    g_RtcioDeviceObject = deviceObject;
    g_DriverBase       = imageBase;
    g_DriverSize       = imageSize;
    KeInitializeSpinLock(&g_pid_lock);
    KeInitializeSpinLock(&g_ring_lock);
    ExInitializeFastMutex(&g_mc_init_mtx);
    ExInitializeFastMutex(&g_mc_direct_mtx);
    ExInitializeResourceLite(&g_mc_resource);
    g_mc_resource_init = TRUE;
    {
        LARGE_INTEGER dummy = KeQueryPerformanceCounter(&g_perf_freq);
        UNREFERENCED_PARAMETER(dummy);
    }
    InterlockedExchange(&g_mouse_unloading, 0);

    RtlInitUnicodeString(&symLink, kSymLink);
    status = IoCreateSymbolicLink(&symLink, &deviceName);
    if (status == STATUS_OBJECT_NAME_COLLISION) {
        /* Stale symlink from a previous run whose Unload didn't clean up.
           Delete it and retry once. */
        ((void)0);
        IoDeleteSymbolicLink(&symLink);
        status = IoCreateSymbolicLink(&symLink, &deviceName);
    }
    if (!NT_SUCCESS(status)) {
        ((void)0);
        IoDeleteDevice(deviceObject);
        g_RtcioDeviceObject = NULL;
        return status;
    }

    status = IoRegisterPlugPlayNotification(
        EventCategoryDeviceInterfaceChange,
        PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_INTERFACES,
        (PVOID)&kMouseInterfaceGuid,
        DriverObject,
        RtcioPnpNotify,
        NULL,
        &g_mouse_interface_notify);
    if (!NT_SUCCESS(status)) {
        IoDeleteSymbolicLink(&symLink);
        IoDeleteDevice(deviceObject);
        g_RtcioDeviceObject = NULL;
        g_DriverObject = NULL;
        if (g_mc_resource_init) {
            g_mc_resource_init = FALSE;
            ExDeleteResourceLite(&g_mc_resource);
        }
        return status;
    }

    deviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    ((void)0);
    return STATUS_SUCCESS;
}

static NTSTATUS RtcioFindMappedBase(PVOID *pBase, PULONG pSize)
{
    ULONG_PTR addr = (ULONG_PTR)DriverEntry & ~(ULONG_PTR)0xFFF;
    ULONG i;
    for (i = 0; i <= 0x40; i++, addr -= 0x1000) {
        if (!MmIsAddressValid((PVOID)addr)) continue;
        __try {
            PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)addr;
            if (dos->e_magic != IMAGE_DOS_SIGNATURE) continue;
            if (dos->e_lfanew < (LONG)sizeof(IMAGE_DOS_HEADER) || dos->e_lfanew > 0x400) continue;
            PVOID ntAddr = (PVOID)(addr + (ULONG_PTR)dos->e_lfanew);
            if (!MmIsAddressValid(ntAddr)) continue;
            PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)ntAddr;
            if (nt->Signature != IMAGE_NT_SIGNATURE ||
                nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) continue;
            ULONG imageSize = nt->OptionalHeader.SizeOfImage;
            if (imageSize < 0x1000 || imageSize > 0x40000000) continue;
            if ((ULONG_PTR)DriverEntry - addr >= imageSize) continue;
            *pBase = (PVOID)addr;
            *pSize = imageSize;
            return STATUS_SUCCESS;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    ((void)0);
    return STATUS_INVALID_IMAGE_FORMAT;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    /* PassAllocationPtr — arg1 is page-aligned and starts with MZ */
    if (DriverObject != NULL &&
        ((ULONG_PTR)DriverObject & 0xFFF) == 0 &&
        MmIsAddressValid(DriverObject) &&
        ((PIMAGE_DOS_HEADER)DriverObject)->e_magic == IMAGE_DOS_SIGNATURE)
    {
        PVOID base = (PVOID)DriverObject;
        PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)base;
        if (dos->e_lfanew < (LONG)sizeof(IMAGE_DOS_HEADER) || dos->e_lfanew > 0x400)
            return STATUS_INVALID_IMAGE_FORMAT;
        PVOID ntAddr = (PVOID)((PUCHAR)base + dos->e_lfanew);
        if (!MmIsAddressValid(ntAddr)) return STATUS_INVALID_IMAGE_FORMAT;
        PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)ntAddr;
        if (nt->Signature != IMAGE_NT_SIGNATURE ||
            nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
            return STATUS_INVALID_IMAGE_FORMAT;
        ULONG imageSize = nt->OptionalHeader.SizeOfImage;
        if (imageSize < 0x1000 || imageSize > 0x40000000) return STATUS_INVALID_IMAGE_FORMAT;
        g_MappedBase = base;
        g_MappedSize = imageSize;
        ((void)0);
        UNICODE_STRING driverName;
        RtlInitUnicodeString(&driverName, L"\\Driver\\NvvHci");
        return IoCreateDriver(&driverName, RealInit);
    }

    /* NULL arg — default kdmapper path */
    if (DriverObject == NULL || RegistryPath == NULL) {
        NTSTATUS st = RtcioFindMappedBase(&g_MappedBase, &g_MappedSize);
        if (!NT_SUCCESS(st)) {
            ((void)0);
            return st;
        }
        ((void)0);
        UNICODE_STRING driverName;
        RtlInitUnicodeString(&driverName, L"\\Driver\\NvvHci");
        return IoCreateDriver(&driverName, RealInit);
    }

    return RealInit(DriverObject, RegistryPath);
}

/* =========================================================================
 * IOCTL dispatch
 * ======================================================================= */

/* override = FALSE: stamp with the ExtraInformation learned from real
   packets (0 until one has been seen). override = TRUE: use extra verbatim
   (diagnostic path). */
static VOID RtcioBuildBatch(MOUSE_INPUT_DATA *batch, const RTCIO_MOVE *moves,
    ULONG requested, BOOLEAN override, ULONG extra)
{
    const ULONG_PTR stamp = override ? (ULONG_PTR)extra
        : (g_mc_real_extra_valid ? g_mc_real_extra : 0);
    for (ULONG i = 0; i < requested; i++) {
        RtlZeroMemory(&batch[i], sizeof(MOUSE_INPUT_DATA));
        batch[i].UnitId          = 0;
        batch[i].Flags           = MOUSE_MOVE_RELATIVE;
        batch[i].LastX           = moves[i].dx;
        batch[i].LastY           = moves[i].dy;
        batch[i].ButtonFlags     = 0;
        batch[i].ButtonData      = 0;
        batch[i].ExtraInformation = stamp;
    }
}

/* Caller holds the shared ERESOURCE while taking this snapshot. The device
 * reference remains valid after the shared lock is released and PROBE clears
 * the global callback cache. */
static BOOLEAN RtcioGetServiceReferences(
    PSERVICE_CALLBACK_ROUTINE *service,
    PDEVICE_OBJECT *device,
    USHORT *unitId)
{
    *service = NULL;
    *device = NULL;
    if (unitId) *unitId = 0;

    ExAcquireFastMutex(&g_mc_init_mtx);
    if (g_mc_service && g_mc_device) {
        *service = g_mc_service;
        *device = g_mc_device;
        if (unitId) *unitId = g_mc_unit_id;
        ObReferenceObject(*device);
    }
    ExReleaseFastMutex(&g_mc_init_mtx);
    return *service != NULL && *device != NULL;
}

static NTSTATUS RtcioInjectServiceMoves(PSERVICE_CALLBACK_ROUTINE service,
    PDEVICE_OBJECT device, USHORT unitId, const RTCIO_MOVE *moves,
    ULONG requested, ULONG *consumed)
{
    *consumed = 0;
    if (!service || !device || !moves || requested == 0 ||
        requested > RTCIO_MAX_MOVES)
        return STATUS_INVALID_PARAMETER;

    RTCIO_QUEUE_STATE queueState = {};
    if (RtcioSnapshotQueue(device, &queueState) && queueState.Free == 0)
        return STATUS_INSUFFICIENT_RESOURCES;

    for (ULONG i = 0; i < requested; ++i) {
        MOUSE_INPUT_DATA data = {};
        data.UnitId = unitId;
        data.Flags = MOUSE_MOVE_RELATIVE;
        data.LastX = moves[i].dx;
        data.LastY = moves[i].dy;
        ULONG itemConsumed = 0;
        __try {
            service(device, &data, &data + 1, &itemConsumed);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            const NTSTATUS exceptionStatus = GetExceptionCode();
            InterlockedExchange(&g_mc_callback_service_reset_pending, 1);
            RtcioRingLog(MC_LOG_ERROR, exceptionStatus, 0x11, (INT32)i);
            return exceptionStatus;
        }
        if (itemConsumed != 1) {
            RtlZeroMemory(&queueState, sizeof(queueState));
            if (RtcioSnapshotQueue(device, &queueState) &&
                queueState.Free == 0)
                return STATUS_INSUFFICIENT_RESOURCES;
            InterlockedExchange(&g_mc_callback_service_reset_pending, 1);
            return STATUS_NOT_FOUND;
        }
        ++*consumed;
        RtcioRingLog(MC_LOG_INJECT, STATUS_SUCCESS,
            moves[i].dx, moves[i].dy);
    }
    return STATUS_SUCCESS;
}

static volatile LONG g_mc_logged_remove_count = -1;

static NTSTATUS RtcioInjectMoves(const RTCIO_MOVE *moves, ULONG requested,
    BOOLEAN override, ULONG extra, ULONG *consumed, ULONG *freeCapacity)
{
    *consumed = 0;
    *freeCapacity = 0;
    if (requested == 0 || requested > RTCIO_MAX_MOVES)
        return STATUS_INVALID_PARAMETER;

    PDEVICE_OBJECT device = NULL;
    PFILE_OBJECT file = NULL;
    CHAR selectedName[32] = {};
    if (!RtcioGetDirectReferences(&device, &file, selectedName))
        return STATUS_NOT_FOUND;

    MOUSE_INPUT_DATA batch[RTCIO_MAX_MOVES];
    RtcioBuildBatch(batch, moves, requested, override, extra);

    NTSTATUS st = RtcioInjectDirectBatch(device, selectedName, batch,
        requested, consumed, freeCapacity);

    if (st == STATUS_DATA_ERROR) {
        if (InterlockedCompareExchange(&g_mc_direct_provisional, 0, 0)) {
            /* Provisional cache: the class device's extension is valid but
               its queue is momentarily unreadable. Keep the cache and report
               DATA_ERROR; the next injection retries the same device, so aim
               resumes the moment the queue heals. RtcioGetDirectReferences
               still re-resolves periodically for a healthy replacement. */
            RtcioRingLog(MC_LOG_REJECT, STATUS_DATA_ERROR, (INT32)*consumed, 1);
        } else {
        /* The cached class device no longer exposes a readable MouClass
           queue, i.e. the device object was torn down or re-created
           underneath us (HID re-enumeration, wireless dongle power cycle,
           virtual mouse churn). The reselect flag used to be set only by
           an unconsumed ring write, which can never happen when the
           snapshot read itself fails, so the stale reference used to
           survive until the next mouse PnP notification. Drop the cache
           and retry the same batch once. */
        RtcioRingLog(MC_LOG_REJECT, STATUS_DATA_ERROR, (INT32)*consumed, 0);
        ObDereferenceObject(device);
        ObDereferenceObject(file);
        device = NULL;
        file = NULL;
        InterlockedExchange(&g_mc_reselect_pending, 1);
        if (RtcioGetDirectReferences(&device, &file, selectedName)) {
            /* Re-resolving resets the learned template, so the batch is
               rebuilt for the new device. */
            RtcioBuildBatch(batch, moves, requested, override, extra);
            st = RtcioInjectDirectBatch(device, selectedName, batch,
                requested, consumed, freeCapacity);
        } else {
            st = STATUS_NOT_FOUND;
        }
        }
    }

    if (*consumed) {
        const ULONG stamp = (ULONG)batch[0].ExtraInformation;
        for (ULONG i = 0; i < *consumed; i++)
            RtcioRingLogEx(MC_LOG_INJECT, STATUS_SUCCESS, moves[i].dx,
                moves[i].dy, stamp, 0);

        /* The class driver holds one remove-lock reference per pending read
           IRP. Log the count whenever it moves so a leak in the
           out-of-band completion path is visible in the ring. */
        __try {
            const LONG count = *(volatile LONG *)(
                (PUCHAR)device->DeviceExtension + MC_OFF_REMOVE_LOCK);
            if (count != InterlockedCompareExchange(&g_mc_logged_remove_count,
                    count, count))
                RtcioRingLog(MC_LOG_LOCK, STATUS_SUCCESS, count, 0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    /* The stale-device retry may fail after both original references
       were released, leaving these pointers NULL. */
    if (device) ObDereferenceObject(device);
    if (file) ObDereferenceObject(file);
    return st;
}

/* Core PROBE work shared by IOCTL_RTCIO_PROBE and IOCTL_RTCIO_RESELECT.
 * Acquires/releases exclusive ERESOURCE internally — caller must NOT hold it.
 * On success: fills *out (if non-NULL), sets *information, increments generation.
 * The previous direct cache is retained across a failed re-resolution and is
 * not discarded when only the optional callback self-test fails. A full
 * MouClass queue returns STATUS_INSUFFICIENT_RESOURCES without clearing the
 * cache or changing generation. A confirmed dead context returns
 * STATUS_NOT_FOUND, clears the cache and leaves generation unchanged. */
static NTSTATUS RtcioDoProbeWork(RTCIO_PROBE_OUT *out, ULONG_PTR *information)
{
    InterlockedIncrement(&g_stat_probe_count);

    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&g_mc_resource, TRUE);

    /* Detach the direct cache without dereferencing it yet. If the bounded
     * re-resolution fails, the previously working direct route is restored
     * instead of being discarded because the optional callback route failed. */
    PDEVICE_OBJECT oldDirectDev = NULL;
    PFILE_OBJECT   oldDirectFile = NULL;
    CHAR           oldDirectName[32] = {};
    BOOLEAN        oldDirectUsable = FALSE;
    LONG           oldDirectProvisional = 0;
    LONG64         oldDirectProvisionalAt = 0;
    ExAcquireFastMutex(&g_mc_direct_mtx);
    oldDirectDev  = g_mc_direct_dev;
    oldDirectFile = g_mc_direct_file;
    oldDirectUsable = (g_mc_direct_ok != 0 && oldDirectDev != NULL &&
                       oldDirectFile != NULL);
    oldDirectProvisional = InterlockedCompareExchange(
        &g_mc_direct_provisional, 0, 0);
    oldDirectProvisionalAt = InterlockedCompareExchange64(
        &g_mc_provisional_at_ms, 0, 0);
    if (oldDirectUsable)
        RtlCopyMemory(oldDirectName, g_mc_direct_name, sizeof(oldDirectName));
    g_mc_direct_dev  = NULL;
    g_mc_direct_file = NULL;
    g_mc_direct_name[0] = '\0';
    g_mc_direct_ok = 0;
    InterlockedExchange(&g_mc_direct_provisional, 0);
    InterlockedExchange64(&g_mc_provisional_at_ms, 0);
    ExReleaseFastMutex(&g_mc_direct_mtx);

    /* Flush callback cache */
    ExAcquireFastMutex(&g_mc_init_mtx);
    PDEVICE_OBJECT stalePort  = g_mc_port_dev;
    PDEVICE_OBJECT staleClass = g_mc_device;
    g_mc_port_dev    = NULL;
    g_mc_device      = NULL;
    g_mc_service     = NULL;
    g_mc_init_done   = 0;
    InterlockedExchange64((volatile LONG64 *)&g_mc_init_defer_until_ms, 0);
    ExReleaseFastMutex(&g_mc_init_mtx);
    if (stalePort)  ObDereferenceObject(stalePort);
    if (staleClass) ObDereferenceObject(staleClass);

    /* Re-resolve both paths. Another injector thread may have resolved a
     * fresh direct cache while we were clearing the callback path; keep that
     * newer cache instead of overwriting it with a second resolution. */
    NTSTATUS resolveStatus;
    BOOLEAN directUsable = FALSE;
    ExAcquireFastMutex(&g_mc_direct_mtx);
    if (g_mc_direct_ok && g_mc_direct_dev && g_mc_direct_file) {
        resolveStatus = STATUS_SUCCESS;
        directUsable = TRUE;
        InterlockedExchange64((volatile LONG64 *)&g_mc_resolve_retry_after_ms, 0);
    } else {
        resolveStatus = RtcioResolveDirectLocked();
    }
    if (directUsable) {
        /* Keep the cache another thread resolved after the detach. */
    } else if (NT_SUCCESS(resolveStatus)) {
        directUsable = TRUE;
        InterlockedExchange64((volatile LONG64 *)&g_mc_resolve_retry_after_ms, 0);
    } else if (oldDirectUsable) {
        g_mc_direct_dev  = oldDirectDev;
        g_mc_direct_file = oldDirectFile;
        RtlCopyMemory(g_mc_direct_name, oldDirectName, sizeof(g_mc_direct_name));
        g_mc_direct_ok = 1;
        InterlockedExchange(&g_mc_direct_provisional, oldDirectProvisional);
        InterlockedExchange64(&g_mc_provisional_at_ms, oldDirectProvisionalAt);
        oldDirectDev = NULL;
        oldDirectFile = NULL;
        directUsable = TRUE;
        resolveStatus = STATUS_SUCCESS;
        InterlockedExchange64((volatile LONG64 *)&g_mc_resolve_retry_after_ms, 0);
    }
    ExReleaseFastMutex(&g_mc_direct_mtx);
    if (oldDirectDev) {
        if (oldDirectDev->DeviceExtension)
            RtcioResetLearningLocked((PUCHAR)oldDirectDev->DeviceExtension);
        ObDereferenceObject(oldDirectDev);
    }
    if (oldDirectFile) ObDereferenceObject(oldDirectFile);

    ExAcquireFastMutex(&g_mc_init_mtx);
    NTSTATUS cbStatus = RtcioFindService();
    if (NT_SUCCESS(cbStatus)) {
        g_mc_init_done = 1;
        InterlockedExchange64((volatile LONG64 *)&g_mc_init_defer_until_ms, 0);
    }
    /* Snapshot + extra ref for self-test: taken while holding mutex so the
     * pointers cannot be cleared between snapshot and ObRef. */
    PSERVICE_CALLBACK_ROUTINE svcSnap = g_mc_service;
    PDEVICE_OBJECT             devSnap = g_mc_device;
    if (devSnap) ObReferenceObject(devSnap);
    ExReleaseFastMutex(&g_mc_init_mtx);

    /* Self-test: zero-delta inject via ClassService confirms the CONNECT_DATA
     * pointer is live.  dx=0, dy=0 produces no visible cursor movement.
     * Called at PASSIVE_LEVEL with critical region entered (kernel APCs off)
     * while exclusive ERESOURCE is held — ClassService uses an internal
     * spinlock (independent domain), so no deadlock is possible. */
    BOOLEAN selfTestOk = FALSE;
    NTSTATUS selfTestStatus = STATUS_NOT_FOUND;
    if (svcSnap && devSnap) {
        RTCIO_QUEUE_STATE queueState = {};
        BOOLEAN queueKnown = RtcioSnapshotQueue(devSnap, &queueState);
        if (queueKnown && queueState.Free == 0) {
            selfTestStatus = STATUS_INSUFFICIENT_RESOURCES;
        } else {
            MOUSE_INPUT_DATA pkt;
            RtlZeroMemory(&pkt, sizeof(pkt));
            pkt.Flags = MOUSE_MOVE_RELATIVE;
            ULONG consumed = 0;
            __try {
                svcSnap(devSnap, &pkt, &pkt + 1, &consumed);
                selfTestOk = (consumed == 1);
                selfTestStatus = selfTestOk ? STATUS_SUCCESS : STATUS_NOT_FOUND;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                const NTSTATUS exCode = GetExceptionCode();
                InterlockedExchange(&g_mc_callback_service_reset_pending, 1);
                RtcioRingLog(MC_LOG_ERROR, exCode, 0x10, 0);
                ((void)0);
                selfTestStatus = STATUS_NOT_FOUND;
            }
            if (!selfTestOk) {
                queueKnown = RtcioSnapshotQueue(devSnap, &queueState);
                if (queueKnown && queueState.Free == 0)
                    selfTestStatus = STATUS_INSUFFICIENT_RESOURCES;
            }
        }
    }

    if (!selfTestOk && selfTestStatus == STATUS_INSUFFICIENT_RESOURCES) {
        InterlockedIncrement(&g_stat_probe_fail);
        if (devSnap) ObDereferenceObject(devSnap);
        ExReleaseResourceLite(&g_mc_resource);
        KeLeaveCriticalRegion();
        ((void)0);
        if (out) RtlZeroMemory(out, sizeof(*out));
        if (information) *information = out ? sizeof(*out) : 0;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (!selfTestOk && directUsable) {
        /* The callback route is unhealthy, but the direct MouClass queue
         * resolved (or the previous direct cache remains valid). Keep the
         * direct cache, drop only the callback cache, bump the generation so
         * clients refresh their tokens, and report the route as live. */
        InterlockedIncrement(&g_stat_probe_fail);
        if (devSnap) ObDereferenceObject(devSnap);

        ExAcquireFastMutex(&g_mc_init_mtx);
        PDEVICE_OBJECT deadPort  = g_mc_port_dev;
        PDEVICE_OBJECT deadClass = g_mc_device;
        g_mc_port_dev  = NULL;
        g_mc_device    = NULL;
        g_mc_service   = NULL;
        g_mc_init_done = 0;
        ExReleaseFastMutex(&g_mc_init_mtx);
        if (deadPort)  ObDereferenceObject(deadPort);
        if (deadClass) ObDereferenceObject(deadClass);

        const LONG newGen = InterlockedIncrement(&g_mc_generation);
        if (out) {
            out->generation   = (ULONG)newGen;
            out->abi_version  = RTCIO_ABI_VERSION;
            out->build_id     = RTCIO_BUILD_ID;
            out->unit_id      = g_mc_unit_id;
            out->device_flags = RTCIO_DEV_MOVE;
            out->refcount     = (ULONG)InterlockedCompareExchange(&g_stat_probe_count, 0, 0);
        }
        if (information) *information = out ? sizeof(*out) : 0;

        ExReleaseResourceLite(&g_mc_resource);
        KeLeaveCriticalRegion();

        ((void)0);
        return STATUS_SUCCESS;
    }

    if (!selfTestOk) {
        /* Context is dead: clear what we just resolved.
         * Generation is NOT incremented — stale MOVE tokens will get
         * NOT_FOUND from the inject path; the client invalidates and probes. */
        InterlockedIncrement(&g_stat_probe_fail);

        ExAcquireFastMutex(&g_mc_direct_mtx);
        RtcioClearDirectLocked();
        ExReleaseFastMutex(&g_mc_direct_mtx);

        ExAcquireFastMutex(&g_mc_init_mtx);
        PDEVICE_OBJECT deadPort  = g_mc_port_dev;
        PDEVICE_OBJECT deadClass = g_mc_device;
        g_mc_port_dev  = NULL;
        g_mc_device    = NULL;
        g_mc_service   = NULL;
        g_mc_init_done = 0;
        ExReleaseFastMutex(&g_mc_init_mtx);
        if (deadPort)  ObDereferenceObject(deadPort);
        if (deadClass) ObDereferenceObject(deadClass);
        /* devSnap is the extra snapshot reference. Release it after clearing
         * and dereferencing the cache's independent reference. */
        if (devSnap) ObDereferenceObject(devSnap);

        ExReleaseResourceLite(&g_mc_resource);
        KeLeaveCriticalRegion();

        ((void)0);

        if (out) RtlZeroMemory(out, sizeof(*out));
        if (information) *information = out ? sizeof(*out) : 0;
        return STATUS_NOT_FOUND;
    }

    /* The cache retains its own reference; release only the self-test snapshot. */
    if (devSnap) ObDereferenceObject(devSnap);

    /* Self-test passed: increment generation and report live context. */
    const LONG newGen = InterlockedIncrement(&g_mc_generation);

    if (out) {
        out->generation   = (ULONG)newGen;
        out->abi_version  = RTCIO_ABI_VERSION;
        out->build_id     = RTCIO_BUILD_ID;
        out->unit_id      = g_mc_unit_id;
        out->device_flags = RTCIO_DEV_MOVE;
        out->refcount     = (ULONG)InterlockedCompareExchange(&g_stat_probe_count, 0, 0);
    }
    if (information) *information = out ? sizeof(*out) : 0;

    ExReleaseResourceLite(&g_mc_resource);
    KeLeaveCriticalRegion();

    ((void)0);
    return STATUS_SUCCESS;
}

static NTSTATUS HandleIoctl(PIO_STACK_LOCATION stack, PIRP Irp, ULONG_PTR *information)
{
    NTSTATUS status = STATUS_SUCCESS;
    PVOID inputBuffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG inputSize  = stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG outputSize = stack->Parameters.DeviceIoControl.OutputBufferLength;
    ULONG ioctl      = stack->Parameters.DeviceIoControl.IoControlCode;

    /* ---- PROBE: re-resolve caches, self-test, increment generation ---- */
    if (ioctl == IOCTL_RTCIO_PROBE) {
        if (outputSize < sizeof(RTCIO_PROBE_OUT)) return STATUS_BUFFER_TOO_SMALL;
        RTCIO_PROBE_OUT *out = (RTCIO_PROBE_OUT *)Irp->AssociatedIrp.SystemBuffer;
        if (!out) return STATUS_INVALID_PARAMETER;
        /* PROBE is in/out for versioned callers: non-zero ABI/build fields are
         * the caller's expectations, with no layout or IOCTL-number change. */
        if (inputSize >= sizeof(RTCIO_PROBE_OUT) &&
            ((out->abi_version != 0 &&
              out->abi_version != RTCIO_ABI_VERSION) ||
             (out->build_id != 0 && out->build_id != RTCIO_BUILD_ID)))
            return STATUS_REVISION_MISMATCH;
        RtlZeroMemory(out, sizeof(*out));
        return RtcioDoProbeWork(out, information);
    }

    /* ---- MOVE: validate magic/abi/generation then inject ---- */
    if (ioctl == IOCTL_RTCIO_MOVE) {
        if (inputSize < sizeof(RTCIO_MOVE_IN) || outputSize < sizeof(RTCIO_MOVE_OUT))
            return STATUS_BUFFER_TOO_SMALL;
        RTCIO_MOVE_IN  *in  = (RTCIO_MOVE_IN  *)Irp->AssociatedIrp.SystemBuffer;
        RTCIO_MOVE_OUT *out = (RTCIO_MOVE_OUT *)Irp->AssociatedIrp.SystemBuffer;
        if (!in) return STATUS_INVALID_PARAMETER;

        /* Check build identity before any cache lock or reference lookup. */
        if (in->build_id != RTCIO_BUILD_ID) {
            *information = 0;
            return STATUS_REVISION_MISMATCH;
        }
        /* Validate ABI magic and version before touching the cache. */
        if (in->magic != RTCIO_MOVE_MAGIC || in->abi_version != RTCIO_ABI_VERSION) {
            *information = 0;
            return STATUS_REVISION_MISMATCH;
        }
        const ULONG callerGen = in->generation;
        const ULONG dx = (ULONG)in->dx, dy = (ULONG)in->dy;
        const ULONG seq = in->seq;
        UNREFERENCED_PARAMETER(seq);

        /* Fast generation check without lock (TOCTOU is acceptable; PROBE recovers). */
        const LONG curGen = InterlockedCompareExchange(&g_mc_generation, 0, 0);
        if (callerGen != (ULONG)curGen) {
            *information = 0;
            return STATUS_REVISION_MISMATCH;
        }

        /* Snapshot the callback and a referenced class device before releasing
         * shared. The callback runs outside the ERESOURCE, so PROBE cannot
         * deadlock waiting for a MOVE that is inside MouClass. */
        KeEnterCriticalRegion();
        ExAcquireResourceSharedLite(&g_mc_resource, TRUE);

        /* Re-check generation under lock to catch a concurrent PROBE. */
        const LONG curGen2 = InterlockedCompareExchange(&g_mc_generation, 0, 0);
        if (callerGen != (ULONG)curGen2) {
            ExReleaseResourceLite(&g_mc_resource);
            KeLeaveCriticalRegion();
            *information = 0;
            return STATUS_REVISION_MISMATCH;
        }

        PSERVICE_CALLBACK_ROUTINE service = NULL;
        PDEVICE_OBJECT classDevice = NULL;
        USHORT unitId = 0;
        const BOOLEAN haveService = RtcioGetServiceReferences(
            &service, &classDevice, &unitId);
        ExReleaseResourceLite(&g_mc_resource);
        KeLeaveCriticalRegion();

        LARGE_INTEGER t0 = KeQueryPerformanceCounter(NULL);

        RTCIO_MOVE mv = { (LONG)dx, (LONG)dy, 0 };
        ULONG consumed = 0;
        NTSTATUS injectStatus = haveService
            ? RtcioInjectServiceMoves(service, classDevice, unitId,
                &mv, 1, &consumed)
            : STATUS_NOT_FOUND;

        LARGE_INTEGER t1 = KeQueryPerformanceCounter(NULL);
        const ULONG latency_us = RtcioQpcElapsedUs(t0, t1);

        if (classDevice) ObDereferenceObject(classDevice);
        RtcioRecordMoveStats(injectStatus, 1, consumed, latency_us);

        NTSTATUS retStatus = injectStatus;

        RtlZeroMemory(out, sizeof(*out));
        out->consumed    = consumed;
        out->ntstatus    = (ULONG)injectStatus;
        out->latency_us  = latency_us;
        out->queue_depth = 0;
        *information = sizeof(*out);
        return retStatus;
    }

    /* ---- INVALIDATE: tear down caches, bump generation (no re-resolve) ---- */
    if (ioctl == IOCTL_RTCIO_INVALIDATE) {
        KeEnterCriticalRegion();
        ExAcquireResourceExclusiveLite(&g_mc_resource, TRUE);

        ExAcquireFastMutex(&g_mc_direct_mtx);
        RtcioClearDirectLocked();
        ExReleaseFastMutex(&g_mc_direct_mtx);

        ExAcquireFastMutex(&g_mc_init_mtx);
        PDEVICE_OBJECT iPort  = g_mc_port_dev;
        PDEVICE_OBJECT iClass = g_mc_device;
        g_mc_port_dev  = NULL;
        g_mc_device    = NULL;
        g_mc_service   = NULL;
        g_mc_init_done = 0;
        ExReleaseFastMutex(&g_mc_init_mtx);
        if (iPort)  ObDereferenceObject(iPort);
        if (iClass) ObDereferenceObject(iClass);

        InterlockedIncrement(&g_mc_generation);

        ExReleaseResourceLite(&g_mc_resource);
        KeLeaveCriticalRegion();

        *information = 0;
        return STATUS_SUCCESS;
    }

    /* ---- STATS: return lifetime counters (lock-free snapshot) ---- */
    if (ioctl == IOCTL_RTCIO_STATS) {
        if (outputSize < sizeof(RTCIO_STATS)) return STATUS_BUFFER_TOO_SMALL;
        RTCIO_STATS *st = (RTCIO_STATS *)Irp->AssociatedIrp.SystemBuffer;
        if (!st) return STATUS_INVALID_PARAMETER;
        st->attempts      = (ULONG)InterlockedCompareExchange(&g_stat_attempts,     0, 0);
        st->delivered     = (ULONG)InterlockedCompareExchange(&g_stat_delivered,    0, 0);
        st->dropped       = (ULONG)InterlockedCompareExchange(&g_stat_dropped,      0, 0);
        st->overruns      = (ULONG)InterlockedCompareExchange(&g_stat_overruns,     0, 0);
        st->probe_count   = (ULONG)InterlockedCompareExchange(&g_stat_probe_count,  0, 0);
        st->probe_fail    = (ULONG)InterlockedCompareExchange(&g_stat_probe_fail,   0, 0);
        st->last_status   = (ULONG)InterlockedCompareExchange(&g_stat_last_status,  0, 0);
        st->last_latency_us = (ULONG)InterlockedCompareExchange(&g_stat_last_latency, 0, 0);
        *information = sizeof(*st);
        return STATUS_SUCCESS;
    }

    /* ---- QUEUE_CAPACITY (output-only, may have NULL inputBuffer with inputSize=0) ---- */
    if (ioctl == IOCTL_RTCIO_QUEUE_CAPACITY) {
        if (outputSize < sizeof(RTCIO_QUEUE_CAPACITY)) return STATUS_BUFFER_TOO_SMALL;
        RTCIO_QUEUE_CAPACITY *capacity =
            (RTCIO_QUEUE_CAPACITY *)Irp->AssociatedIrp.SystemBuffer;
        if (!capacity) return STATUS_INVALID_PARAMETER;
        RtlZeroMemory(capacity, sizeof(*capacity));
        *information = sizeof(*capacity);

        PDEVICE_OBJECT device = NULL;
        PFILE_OBJECT file = NULL;
        if (!RtcioGetDirectReferences(&device, &file, NULL))
            return STATUS_NOT_FOUND;

        RTCIO_QUEUE_STATE state = {};
        const BOOLEAN valid = RtcioSnapshotQueue(device, &state);
        if (valid) {
            capacity->free_capacity = state.Free;
            capacity->total_capacity = state.MaxEntries - 1;
        }
        ObDereferenceObject(device);
        ObDereferenceObject(file);
        return valid ? STATUS_SUCCESS : STATUS_DATA_ERROR;
    }

    /* ---- RESELECT: alias of PROBE (re-resolve + self-test + gen increment) ---- */
    if (ioctl == IOCTL_RTCIO_RESELECT) {
        /* Reset stall accounting for the queue being abandoned. */
        InterlockedExchange64((volatile LONG64 *)&g_mc_ring_pending_since_ms, 0);
        InterlockedExchange(&g_mc_stall_strikes, 0);
        InterlockedExchange64((volatile LONG64 *)&g_mc_last_auto_reselect_ms, 0);
        RtcioRingLog(MC_LOG_RESELECT, STATUS_SUCCESS, -1, 0);
        ((void)0);
        /* Write PROBE_OUT if the caller provided enough output space. */
        RTCIO_PROBE_OUT *pout = NULL;
        if (outputSize >= sizeof(RTCIO_PROBE_OUT))
            pout = (RTCIO_PROBE_OUT *)Irp->AssociatedIrp.SystemBuffer;
        return RtcioDoProbeWork(pout, information);
    }

    if (inputBuffer == NULL) return STATUS_INVALID_PARAMETER;

    /* ---- GET_VERSION (own buffer layout, not RTCIO_CMD) ---- */
    if (ioctl == IOCTL_RTCIO_GET_VERSION) {
        if (inputSize  < sizeof(RTCIO_VERSION_INFO) ||
            outputSize < sizeof(RTCIO_VERSION_INFO)) return STATUS_BUFFER_TOO_SMALL;
        RTCIO_VERSION_INFO *version = (RTCIO_VERSION_INFO *)inputBuffer;
        RtlZeroMemory(version, sizeof(*version));
        version->struct_size = sizeof(*version);
        version->build_id    = RTCIO_BUILD_ID;
        RtlCopyMemory(version->text_sha256, g_DriverTextSha256, sizeof(version->text_sha256));
        *information = sizeof(*version);
        ((void)0);
        return STATUS_SUCCESS;
    }

    /* ---- RING_DUMP (variable output, not RTCIO_CMD) ---- */
    if (ioctl == IOCTL_RTCIO_RING_DUMP) {
        ULONG hdrSize    = offsetof(RTCIO_RING_DUMP, data);
        if (outputSize < hdrSize) return STATUS_BUFFER_TOO_SMALL;

        ULONG totalEntries = (ULONG)min(
            (ULONG)(ULONG_PTR)abs((LONG)g_ring_next),
            (ULONG)MC_RING_MAX_ENTRIES);
        ULONG ringBytes  = totalEntries * MC_RING_ENTRY_SIZE;
        ULONG dataFit    = outputSize > hdrSize ? outputSize - hdrSize : 0;
        ULONG copyBytes  = min(dataFit, ringBytes);

        RTCIO_RING_DUMP *out = (RTCIO_RING_DUMP *)inputBuffer;
        out->valid_bytes = ringBytes;
        out->reserved     = 0;
        if (copyBytes > 0)
            RtlCopyMemory(out->data, g_ring_buf, copyBytes);
        *information = hdrSize + copyBytes;
        return STATUS_SUCCESS;
    }

    /* ---- RESELECT (no buffer): drop the cached MouClass references ---- */
    if (ioctl == IOCTL_RTCIO_RESELECT) {
        /* Unreachable: handled before the buffer gate above. Kept so the case
           list stays complete for anyone reading the dispatch. */
        *information = 0;
        return STATUS_SUCCESS;
    }

    /* ---- INJECT (own buffer layout, not RTCIO_CMD) ---- */
    if (ioctl == IOCTL_RTCIO_INJECT) {
        if (inputSize  < sizeof(RTCIO_INJECT) ||
            outputSize < sizeof(RTCIO_INJECT))
            return STATUS_BUFFER_TOO_SMALL;

        RTCIO_INJECT *inj = (RTCIO_INJECT *)inputBuffer;
        *information = sizeof(RTCIO_INJECT);
        inj->consumed = 0;
        inj->free_capacity = 0;
        if (inj->requested_count == 0 || inj->requested_count > RTCIO_MAX_MOVES)
            return STATUS_INVALID_PARAMETER;

        /* Validate and snapshot under shared, then release before ClassService. */
        KeEnterCriticalRegion();
        ExAcquireResourceSharedLite(&g_mc_resource, TRUE);

        if (InterlockedExchange(&g_mc_callback_service_reset_pending, 0)) {
            ExAcquireFastMutex(&g_mc_init_mtx);
            PDEVICE_OBJECT staleDevice = g_mc_device;
            g_mc_device = NULL;
            g_mc_service = NULL;
            g_mc_unit_id = 0;
            g_mc_init_done = 0;
            InterlockedExchange64((volatile LONG64 *)&g_mc_init_defer_until_ms, 0);
            ExReleaseFastMutex(&g_mc_init_mtx);
            if (staleDevice) ObDereferenceObject(staleDevice);
        }
        RtcioEnsureInit();
        PSERVICE_CALLBACK_ROUTINE service = NULL;
        PDEVICE_OBJECT classDevice = NULL;
        USHORT unitId = 0;
        const BOOLEAN haveService = RtcioGetServiceReferences(
            &service, &classDevice, &unitId);
        ExReleaseResourceLite(&g_mc_resource);
        KeLeaveCriticalRegion();
        LARGE_INTEGER t0 = KeQueryPerformanceCounter(NULL);
        if (!haveService) {
            RtcioRecordMoveStats(STATUS_NOT_FOUND, inj->requested_count, 0, 0);
            RtcioRingLog(MC_LOG_ERROR, STATUS_NOT_FOUND, 0, 0);
            return STATUS_NOT_FOUND;
        }

        NTSTATUS injectStatus = RtcioInjectServiceMoves(service, classDevice,
            unitId, inj->moves, inj->requested_count, &inj->consumed);
        LARGE_INTEGER t1 = KeQueryPerformanceCounter(NULL);
        ObDereferenceObject(classDevice);
        RtcioRecordMoveStats(injectStatus, inj->requested_count,
            inj->consumed, RtcioQpcElapsedUs(t0, t1));
        return injectStatus;
    }

    /* ---- INJECT_BUFFERED (direct ring path) ---- */
    if (ioctl == IOCTL_RTCIO_INJECT_BUFFERED) {
        if (inputSize  < sizeof(RTCIO_INJECT) ||
            outputSize < sizeof(RTCIO_INJECT))
            return STATUS_BUFFER_TOO_SMALL;

        RTCIO_INJECT *inj = (RTCIO_INJECT *)inputBuffer;
        *information = sizeof(RTCIO_INJECT);
        if (inj->requested_count == 0 || inj->requested_count > RTCIO_MAX_MOVES)
            return STATUS_INVALID_PARAMETER;
        KeEnterCriticalRegion();
        ExAcquireResourceSharedLite(&g_mc_resource, TRUE);
        ExReleaseResourceLite(&g_mc_resource);
        KeLeaveCriticalRegion();
        LARGE_INTEGER t0 = KeQueryPerformanceCounter(NULL);
        NTSTATUS injectStatus = RtcioInjectMoves(inj->moves,
            inj->requested_count, FALSE, 0,
            &inj->consumed, &inj->free_capacity);
        LARGE_INTEGER t1 = KeQueryPerformanceCounter(NULL);
        RtcioRecordMoveStats(injectStatus, inj->requested_count,
            inj->consumed, RtcioQpcElapsedUs(t0, t1));
        return injectStatus;
    }

    /* ---- INJECT_EX (diagnostic: explicit ExtraInformation) ---- */
    if (ioctl == IOCTL_RTCIO_INJECT_EX) {
        if (inputSize  < sizeof(RTCIO_INJECT_EX) ||
            outputSize < sizeof(RTCIO_INJECT_EX)) return STATUS_BUFFER_TOO_SMALL;

        RTCIO_INJECT_EX *inj = (RTCIO_INJECT_EX *)inputBuffer;
        *information = sizeof(RTCIO_INJECT_EX);
        if (inj->flags != 0) return STATUS_INVALID_PARAMETER;
        if (inj->requested_count == 0 || inj->requested_count > RTCIO_MAX_MOVES)
            return STATUS_INVALID_PARAMETER;
        KeEnterCriticalRegion();
        ExAcquireResourceSharedLite(&g_mc_resource, TRUE);
        ExReleaseResourceLite(&g_mc_resource);
        KeLeaveCriticalRegion();
        LARGE_INTEGER t0 = KeQueryPerformanceCounter(NULL);
        NTSTATUS injectStatus = RtcioInjectMoves(inj->moves,
            inj->requested_count, TRUE,
            inj->extra, &inj->consumed, &inj->free_capacity);
        LARGE_INTEGER t1 = KeQueryPerformanceCounter(NULL);
        RtcioRecordMoveStats(injectStatus, inj->requested_count,
            inj->consumed, RtcioQpcElapsedUs(t0, t1));
        return injectStatus;
    }

    /* ---- All other IOCTLs use RTCIO_CMD ---- */
    if (inputSize  < sizeof(RTCIO_CMD) ||
        outputSize < sizeof(RTCIO_CMD))
        return STATUS_BUFFER_TOO_SMALL;

    RTCIO_CMD *cmd = (RTCIO_CMD *)inputBuffer;
    *information  = sizeof(RTCIO_CMD);

    switch (ioctl) {

    case IOCTL_RTCIO_PING:
        cmd->base       = (ULONGLONG)g_DriverBase;
        cmd->image_size = g_DriverSize;
        cmd->status     = STATUS_SUCCESS;
        break;

    case IOCTL_RTCIO_READ: {
        ((void)0);
        if (cmd->pid == 0) { cmd->status = STATUS_INVALID_PARAMETER; break; }
        if (!IsPidAllowed(cmd->pid)) { cmd->status = STATUS_ACCESS_DENIED; break; }
        if (cmd->size == 0 || cmd->size > sizeof(cmd->reserved)) {
            cmd->status = STATUS_INVALID_BUFFER_SIZE; break; }
        if (cmd->src == 0 || cmd->src >= 0x7FFFFFFF0000ULL ||
            cmd->size > MAXULONG_PTR ||
            cmd->src > MAXULONG_PTR - (SIZE_T)cmd->size) {
            cmd->status = STATUS_INVALID_ADDRESS; break; }

        PEPROCESS targetProcess = NULL;
        status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)cmd->pid, &targetProcess);
        if (!NT_SUCCESS(status)) { cmd->status = STATUS_NOT_FOUND; break; }

        PVOID kernelBuffer = RtcioAllocatePool((SIZE_T)cmd->size, RTCIO_POOL_TAG);
        if (!kernelBuffer) {
            ObDereferenceObject(targetProcess);
            cmd->status = STATUS_INSUFFICIENT_RESOURCES; break;
        }

        {
            SIZE_T copied = 0;
            status = MmCopyVirtualMemory(targetProcess,
                (PVOID)(ULONG_PTR)cmd->src,
                PsGetCurrentProcess(), kernelBuffer,
                (SIZE_T)cmd->size, KernelMode, &copied);
            if (copied > 0) {
                RtlCopyMemory(cmd->reserved, kernelBuffer, copied);
                if (NT_SUCCESS(status) && copied != (SIZE_T)cmd->size)
                    status = STATUS_PARTIAL_COPY;
            }
        }

        RtcioFreePool(kernelBuffer, RTCIO_POOL_TAG);
        ObDereferenceObject(targetProcess);
        cmd->status = status;
        break;
    }

    case IOCTL_RTCIO_REGISTER_PID:
        if (cmd->pid == 0) { cmd->status = STATUS_INVALID_PARAMETER; break; }
        cmd->status = RegisterPid(cmd->pid);
        break;

    case IOCTL_RTCIO_BASE: {
        if (cmd->pid == 0) { cmd->status = STATUS_INVALID_PARAMETER; break; }
        PEPROCESS targetProcess = NULL;
        status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)cmd->pid, &targetProcess);
        if (!NT_SUCCESS(status)) { cmd->status = STATUS_NOT_FOUND; break; }
        cmd->base = (ULONGLONG)(ULONG_PTR)PsGetProcessSectionBaseAddress(targetProcess);
        ObDereferenceObject(targetProcess);
        cmd->status = cmd->base ? STATUS_SUCCESS : STATUS_INVALID_ADDRESS;
        break;
    }

    case IOCTL_RTCIO_MODULES: {
        if (cmd->pid == 0) { cmd->status = STATUS_INVALID_PARAMETER; break; }
        PEPROCESS targetProcess = NULL;
        status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)cmd->pid, &targetProcess);
        if (!NT_SUCCESS(status)) { cmd->status = STATUS_NOT_FOUND; break; }

        RTCIO_MOD_ENTRY *out = (RTCIO_MOD_ENTRY *)cmd->reserved;
        ULONG max_entries = (sizeof(RTCIO_CMD) - offsetof(RTCIO_CMD, reserved)) /
            sizeof(RTCIO_MOD_ENTRY);
        /* cmd->base is the index of the first module to return (0 for every
           existing caller). A page holds max_entries modules; the caller
           pages until a page comes back short. */
        const ULONG start = (ULONG)cmd->base;
        ULONG n = 0;
        ULONG index = 0;
        {
            KAPC_STATE apc;
            KeStackAttachProcess(targetProcess, &apc);
            __try {
                K_PEB *peb = (K_PEB *)PsGetProcessPeb(targetProcess);
                if (peb && peb->Ldr) {
                    K_PEB_LDR_DATA *ldr = (K_PEB_LDR_DATA *)peb->Ldr;
                    LIST_ENTRY *head = &ldr->InMemoryOrderModuleList;
                    for (LIST_ENTRY *e = head->Flink; e != head && n < max_entries;
                         e = e->Flink, index++) {
                        K_LDR_DATA_TABLE_ENTRY *ent = CONTAINING_RECORD(
                            e, K_LDR_DATA_TABLE_ENTRY, InMemoryOrderLinks);
                        if (index < start) continue;
                        if (!ent->DllBase || ent->DllBase < (PVOID)0x10000 ||
                            ent->SizeOfImage == 0) continue;
                        if (!ent->BaseDllName.Buffer ||
                            ent->BaseDllName.Length == 0 ||
                            ent->BaseDllName.Length > 0x200) continue;
                        out[n].base = (ULONGLONG)(ULONG_PTR)ent->DllBase;
                        out[n].size = ent->SizeOfImage;
                        RtlZeroMemory(out[n].name, 64);
                        ULONG len = (ent->BaseDllName.Length < 128)
                            ? ent->BaseDllName.Length / sizeof(WCHAR) : 63;
                        for (ULONG i = 0; i < len; i++)
                            out[n].name[i] = (CHAR)ent->BaseDllName.Buffer[i];
                        n++;
                    }
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER) { status = GetExceptionCode(); }
            KeUnstackDetachProcess(&apc);
        }
        ObDereferenceObject(targetProcess);
        cmd->status  = status;
        cmd->status2 = n;
        /* List index to pass back as cmd->base for the next page. */
        cmd->dst     = index;
        break;
    }

    case IOCTL_RTCIO_HASH_MODULE_TEXT: {
        if (cmd->pid == 0 || cmd->src == 0 || cmd->src >= 0x7FFFFFFF0000ULL ||
            cmd->size == 0 || cmd->size > 0x20000000 ||
            cmd->src > MAXULONG_PTR - (SIZE_T)cmd->size) {
            cmd->status = STATUS_INVALID_PARAMETER; break;
        }
        PEPROCESS targetProcess = NULL;
        status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)cmd->pid, &targetProcess);
        if (!NT_SUCCESS(status)) { cmd->status = STATUS_NOT_FOUND; break; }
        PVOID kernelBuffer = RtcioAllocatePool((SIZE_T)cmd->size, RTCIO_POOL_TAG);
        if (!kernelBuffer) {
            ObDereferenceObject(targetProcess);
            cmd->status = STATUS_INSUFFICIENT_RESOURCES; break;
        }
        SIZE_T copied = 0;
        status = MmCopyVirtualMemory(targetProcess,
            (PVOID)(ULONG_PTR)cmd->src,
            PsGetCurrentProcess(), kernelBuffer,
            (SIZE_T)cmd->size, KernelMode, &copied);
        if (NT_SUCCESS(status) && copied != (SIZE_T)cmd->size)
            status = STATUS_PARTIAL_COPY;
        if (NT_SUCCESS(status)) {
            CHAR hashBuf[65] = {};
            status = RtcioHashImageText(kernelBuffer, (ULONG)cmd->size, hashBuf);
            if (NT_SUCCESS(status)) RtlCopyMemory(cmd->reserved, hashBuf, 65);
        }
        RtcioFreePool(kernelBuffer, RTCIO_POOL_TAG);
        ObDereferenceObject(targetProcess);
        cmd->status = status;
        break;
    }

    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    return status;
}

/* IRP_MJ_POWER handler: on SET_POWER, the hardware may be going to sleep and
 * the MouClass device object may be torn down on wake. Invalidate cached
 * pointers now so the next PROBE re-resolves cleanly. (B3/8) */
static NTSTATUS HandlePower(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);

    if (stack->MinorFunction == IRP_MN_SET_POWER &&
        g_mc_resource_init &&
        InterlockedCompareExchange(&g_mouse_unloading, 0, 0) == 0) {

        KeEnterCriticalRegion();
        ExAcquireResourceExclusiveLite(&g_mc_resource, TRUE);

        ExAcquireFastMutex(&g_mc_direct_mtx);
        RtcioClearDirectLocked();
        ExReleaseFastMutex(&g_mc_direct_mtx);

        ExAcquireFastMutex(&g_mc_init_mtx);
        PDEVICE_OBJECT iPort  = g_mc_port_dev;
        PDEVICE_OBJECT iClass = g_mc_device;
        g_mc_port_dev  = NULL;
        g_mc_device    = NULL;
        g_mc_service   = NULL;
        g_mc_init_done = 0;
        ExReleaseFastMutex(&g_mc_init_mtx);

        InterlockedIncrement(&g_mc_generation);

        ExReleaseResourceLite(&g_mc_resource);
        KeLeaveCriticalRegion();

        if (iPort)  ObDereferenceObject(iPort);
        if (iClass) ObDereferenceObject(iClass);
    }

    PoStartNextPowerIrp(Irp);
    Irp->IoStatus.Status      = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS DriverDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = STATUS_SUCCESS;
    ULONG_PTR information = 0;

    switch (stack->MajorFunction) {
    case IRP_MJ_CREATE:
    case IRP_MJ_CLOSE:
        status = STATUS_SUCCESS; break;
    case IRP_MJ_DEVICE_CONTROL:
        status = HandleIoctl(stack, Irp, &information); break;
    case IRP_MJ_POWER:
        return HandlePower(DeviceObject, Irp);
    default:
        status = STATUS_INVALID_DEVICE_REQUEST; break;
    }

    Irp->IoStatus.Status      = status;
    Irp->IoStatus.Information = information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

VOID DriverUnloadDummy(PDRIVER_OBJECT DriverObject)
{
    PDEVICE_OBJECT device = g_RtcioDeviceObject;
    if (!device && DriverObject) device = DriverObject->DeviceObject;
    if (DriverObject == g_DriverObject) {
        /* The ERESOURCE drains active MOVE/IOCTL users. Fast mutexes remain
           try-only because an abandoned owner must not wedge service unload. */
        DriverObject->DriverUnload = NULL;
        g_DriverObject = NULL;
        InterlockedExchange(&g_mouse_unloading, 1);

        BOOLEAN haveResource = FALSE;
        if (g_mc_resource_init) {
            KeEnterCriticalRegion();
            ExAcquireResourceExclusiveLite(&g_mc_resource, TRUE);
            haveResource = TRUE;
        }

        const BOOLEAN haveDirect = ExTryToAcquireFastMutex(&g_mc_direct_mtx);
        const BOOLEAN haveInit = ExTryToAcquireFastMutex(&g_mc_init_mtx);
        if (!haveDirect || !haveInit)
            ((void)0);

        if (haveDirect) {
            RtcioClearDirectLocked();
        }

        PDEVICE_OBJECT portDev = NULL;
        PDEVICE_OBJECT classDev = NULL;
        if (haveInit) {
            portDev = g_mc_port_dev;
            classDev = g_mc_device;
            g_mc_port_dev = NULL;
            g_mc_device = NULL;
            g_mc_service = NULL;
            g_mc_init_done = 0;
        }

        /*
         * Release nested fast mutexes in reverse acquisition order.
         * Each acquisition saves the prior IRQL in its mutex: releasing
         * direct before init can leave this unload routine at APC_LEVEL.
         */
        if (haveInit) ExReleaseFastMutex(&g_mc_init_mtx);
        if (haveDirect) ExReleaseFastMutex(&g_mc_direct_mtx);

        /* Drain any in-flight shared MOVE/legacy operation before deleting the
         * resource or the device object. */
        if (haveResource) {
            ExReleaseResourceLite(&g_mc_resource);
            KeLeaveCriticalRegion();
        }

        /* Unregister only after no callback can be inside the section above:
           g_mouse_unloading is set, and both mutexes are free again or were
           never taken. Unregistering while a callback waited on a mutex held
           here would deadlock the unload against itself. */
        if (g_mouse_interface_notify) {
            IoUnregisterPlugPlayNotificationEx(g_mouse_interface_notify);
            g_mouse_interface_notify = NULL;
        }

        if (haveInit) {
            if (portDev) ObDereferenceObject(portDev);
            if (classDev) ObDereferenceObject(classDev);
        }

        RTCIO_PID_ENTRY oldEntries[RTCIO_PID_ALLOWLIST_CAP] = {};
        KIRQL pidIrql;
        KeAcquireSpinLock(&g_pid_lock, &pidIrql);
        ULONG oldCount = g_pid_count;
        RtlCopyMemory(oldEntries, g_pid_allowlist,
            oldCount * sizeof(RTCIO_PID_ENTRY));
        RtlZeroMemory(g_pid_allowlist, sizeof(g_pid_allowlist));
        g_pid_count = 0;
        KeReleaseSpinLock(&g_pid_lock, pidIrql);
        for (ULONG i = 0; i < oldCount; i++)
            if (oldEntries[i].Process) ObDereferenceObject(oldEntries[i].Process);

        /* Unconditionally delete the symlink we created in DriverEntry.
           RtcioAliasTargetsDevice (IoGetDeviceObjectPointer) fails once the
           device is mid-teardown, leaving the symlink dangling and causing
           IoCreateSymbolicLink to return STATUS_OBJECT_NAME_COLLISION on the
           very next StartService call (Win32=183 in the loader). */
        UNICODE_STRING rtcioAlias;
        RtlInitUnicodeString(&rtcioAlias, L"\\DosDevices\\NvvHci");
        IoDeleteSymbolicLink(&rtcioAlias);
        if (device) IoDeleteDevice(device);
        g_RtcioDeviceObject = NULL;
        g_DriverBase       = NULL;
        g_DriverSize       = 0;
        RtlZeroMemory(g_DriverTextSha256, sizeof(g_DriverTextSha256));

        if (g_mc_resource_init) {
            g_mc_resource_init = FALSE;
            ExDeleteResourceLite(&g_mc_resource);
        }

        ((void)0);
    }
    NT_ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
}
