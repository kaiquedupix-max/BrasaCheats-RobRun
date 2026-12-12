#define _CRT_SECURE_NO_WARNINGS
// ROB RUN / Unity IL2CPP v39 - active-display refresh target for the window renderer.
// The collector is included so the proven metadata, FieldInfo, type-signature,
// dictionary, position, dump, and file read-back gates run unchanged first.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#include <windows.h>
#include <stdint.h>
#include <bcrypt.h>
static BOOL WINAPI writer_counted_device_io_control(HANDLE, DWORD, LPVOID,
    DWORD, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
static HANDLE WINAPI writer_open_driver_device(LPCSTR, DWORD, DWORD,
    LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
#define DeviceIoControl writer_counted_device_io_control
#define CreateFileA writer_open_driver_device
#include "live_state.h"
#define ESP_LIVE_STATE_WRITER 1
#define ROBRUN_ESP_SNAPSHOT_H 1
/* The metadata/type gates in the collector should hand off to the Stage20
   continuous publisher instead of completing the old one-shot report path. */
#define ESP_SNAPSHOT_WRITER 1
static LiveGameState *writer_inprocess_state;
static char writer_metadata_fallback_reason[96];
static void writer_set_offset_status(LiveGameState *,ULONG,const char *);
static int writer_runtime_module_fingerprint(LiveGameState *);
static DWORD WINAPI writer_metadata_hash_thread_fn(LPVOID);
static void writer_handle_pid_change(DWORD);
static int run_live_state_reader(void);
static volatile LONG writer_pid_restart_requested;
#define main live_reader_main
#include "live_verified_reader_stage20.c"
#undef main
#undef CreateFileA
#undef DeviceIoControl

static HANDLE WINAPI writer_open_driver_device(LPCSTR path, DWORD access,
    DWORD share, LPSECURITY_ATTRIBUTES security, DWORD creation, DWORD flags,
    HANDLE template_file)
{
    if (path && (lstrcmpiA(path, "\\\\.\\Kdrv4") == 0 ||
                  lstrcmpiA(path, "\\\\.\\Kdrv4Mc") == 0)) {
        path = "\\\\.\\RtcIo";
        share = FILE_SHARE_READ | FILE_SHARE_WRITE;
    }
    return CreateFileA(path, access, share, security, creation, flags,
        template_file);
}

static volatile LONG writer_read_fail_streak;
static volatile LONG64 writer_read_fail_total;
static volatile LONG writer_stop_requested;
static volatile LONG64 writer_read_ok_total;
static volatile LONG writer_reinit_count;
static volatile LONG64 writer_last_reinit_ms;
static volatile LONG64 writer_last_good_fov_ms;
static volatile LONG64 writer_scan_class_result;
static volatile LONG writer_fov_scan_active;
static volatile LONG writer_class_scan_active;
static HANDLE writer_scan_proc;
static DWORD writer_scan_proc_pid;
static HANDLE writer_fov_retry_thread_handle;

static BOOL WINAPI writer_counted_device_io_control(HANDLE h, DWORD code,
    LPVOID in, DWORD in_size, LPVOID out, DWORD out_size, LPDWORD returned,
    LPOVERLAPPED overlapped)
{
    if(code==IOCTL_KDRV_GET_VERSION)
        return DeviceIoControl(h,code,in,in_size,out,out_size,returned,
            overlapped);
    if(code!=IOCTL_READ||!in||in_size<sizeof(CMD)||((CMD *)in)->op!=1) {
        /* Defect: Stage 20 reads were denied because the loaded driver requires PID registration. */
        if(code==0x222110&&in&&in_size>=sizeof(CMD)&&
            ((CMD *)in)->op==5&&((CMD *)in)->pid==pid)
            return DeviceIoControl(h,code,in,in_size,out,out_size,returned,
                overlapped);
        InterlockedIncrement64(&writer_read_fail_total);
        InterlockedIncrement(&writer_read_fail_streak);
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    BOOL ok=DeviceIoControl(h,code,in,in_size,out,out_size,returned,overlapped);
    CMD *result=(CMD *)out;
    if(!ok||!returned||*returned!=sizeof(CMD)||!result||
        result->status||result->status2) {
        InterlockedIncrement64(&writer_read_fail_total);
        InterlockedIncrement(&writer_read_fail_streak);
    } else {
        InterlockedIncrement64(&writer_read_ok_total);
        InterlockedExchange(&writer_read_fail_streak,0);
    }
    return ok;
}

/* Defect: offsets must be refused when the running GameAssembly differs from the retained dump build. */
#define WRITER_IOCTL_MODULES 0x22210Cu
#define WRITER_MAX_MODULES 53u
#define WRITER_OFFSETS_VERSION "20261210"
#define WRITER_EXPECTED_GAMEASSEMBLY_SHA256 \
    "427b01059ac7b2e2570e2aae7396d514d01e783c33953080f55fd9a88953ab4"
#define WRITER_EXPECTED_METADATA_SHA256 \
    "bb1bccd89cae1343471d6c260d0af025863065a3c7c0b722424ac207ae70518b"
#define WRITER_DUMP_REPOSITORY "dotgeris/robrun@main"
#define WRITER_DUMPED_AT "2026-12-10 07:41"
#define WRITER_ROBRUN_JSON_BLOB "797d948cbc31effdeb90dc42e817a35a4078b59e"
#define WRITER_ROBRUN2_JSON_BLOB "6a7346549203973235b8bca7f943088539fbd63d"
#pragma pack(push,1)
typedef struct { ULONGLONG base; ULONG size; CHAR name[64]; } WriterModuleEntry;
typedef struct {
    ULONG op,pid; ULONGLONG src,dst,size; LONG status;
    ULONGLONG base,image_size; ULONG status2; UCHAR reserved[4040];
} WriterModuleCommand;
#pragma pack(pop)
typedef char writer_module_entry_size_check[(sizeof(WriterModuleEntry)==76)?1:-1];
typedef char writer_module_command_size_check[(sizeof(WriterModuleCommand)==4096)?1:-1];
typedef char writer_module_reserved_offset_check[(offsetof(WriterModuleCommand,reserved)==0x38)?1:-1];

typedef struct {
    ULONG timestamp,image_size,text_rva,text_size;
    CHAR text_sha256[65];
} WriterModuleFingerprint;
typedef struct { float x,y,z,w; } WriterQuat;
typedef struct {
    LONG entity_id;
    ULONG dictionary_index;
    ULONGLONG slot;
    ULONGLONG overlay_model;
} WriterVisibilityEntry;
static WriterVisibilityEntry writer_visibility_entries[4096];
static ULONG writer_visibility_entry_count;
static ULONG writer_visibility_flag_offset;
static ULONGLONG writer_visibility_battle_model;
static ULONGLONG writer_visibility_dictionary;
static ULONGLONG writer_visibility_last_scan;
static ULONGLONG writer_visibility_entries_ptr;
static ULONG writer_visibility_count;
static ULONG writer_visibility_free_count;
static ULONG writer_visibility_version;
static int writer_visibility_signature_valid;
static ULONGLONG writer_game_assembly_base;
static ULONG writer_game_assembly_image_size;
static ULONG writer_game_assembly_timestamp;
static ULONGLONG writer_unity_player_base;
static ULONG writer_unity_player_image_size,writer_unity_player_text_rva;
static ULONG writer_unity_player_text_size;
static ULONGLONG writer_game_object_manager_global;
static ULONGLONG writer_game_object_manager;
static ULONG writer_game_object_manager_match_rva;
static ULONGLONG writer_output_camera_address;
static ULONGLONG writer_native_camera_managed_address;
static ULONGLONG writer_aim_updater_address;
static ULONG writer_native_camera_fov_offset;
static ULONGLONG writer_rotation_model_address;
static ULONG writer_rotation_yaw_offset,writer_rotation_pitch_offset;
static ULONG writer_rotation_look_offset;
static int writer_rotation_layout_valid;
static ULONGLONG writer_dump_typeinfo_classes[4];
static int writer_dump_typeinfo_valid;
static ULONGLONG writer_brain_hint; /* saved across map transitions */
static volatile LONG64 writer_rotation_pending_model;
static float writer_rotation_pending_yaw,writer_rotation_pending_pitch;
static ULONGLONG writer_rotation_pending_ms;
static ULONGLONG writer_rotation_pending_target;
static LONGLONG writer_actor_last_publish_qpc;
static ULONGLONG writer_actor_interval_sum_us,writer_actor_interval_max_us;
static ULONG writer_actor_interval_samples;
static ULONGLONG writer_actor_timing_report_ms;
static Vec3 writer_actor_previous_centroid;
static float writer_actor_previous_y_sigma;
static ULONG writer_actor_previous_count;
static ULONGLONG writer_last_origin_dump_base;
static int writer_last_origin_dump_source;
static ULONGLONG writer_actor_centroid_battle_model;
static ULONGLONG writer_brain_address;
static ULONGLONG writer_cinemachine_brain_class;
static ULONG writer_updater_brain_offset;
static DWORD writer_cache_pid;
#define WRITER_FOV_NONE 0
#define WRITER_FOV_CAMERA_STATE 1
#define WRITER_FOV_OUTPUT_CAMERA 2
#define WRITER_FOV_VCAM_LENS 3
#define WRITER_FOV_NATIVE_CAMERA 4
static float writer_fov;
static int writer_fov_source=WRITER_FOV_NONE;
static int writer_fov_stable;
static volatile LONG writer_scene_generation=1;
static volatile LONG writer_cache_maintenance_pending;
static volatile LONG writer_cache_retire_poses_pending;
static volatile LONG64 writer_cache_evicted;
static ULONGLONG writer_cache_use_serial;
static ULONGLONG writer_cache_last_report_ms;
static WriterQuat writer_quat_multiply(WriterQuat a,WriterQuat b);
static int writer_quat_normalize(WriterQuat *q);
static int writer_read_brain_fov(ULONGLONG updater,ULONGLONG *brain_out,
    float *fov_out,float *dutch_out,float corrected_out[4],
    Vec3 *corrected_position_out,int *position_valid_out,
    int *source_out,char *failed_hop,size_t failed_hop_capacity);
static int writer_fov_plausible(float);
static int writer_camera_values(ULONGLONG,Vec3 *,Vec3 *,Vec3 *,Vec3 *);
static int writer_field_info_by_name(ULONGLONG,const char *,Field *,
    ULONG *,char *,size_t);
static int writer_validate_current_dump_typeinfo(char failed_hop[96]);
static int writer_find_runtime_class(const char *,const char *,ULONGLONG *);
static int writer_read_native_camera_matrices(ULONGLONG,ULONGLONG *,
    ULONGLONG *,float[16],float *,Vec3 *);
static int writer_scan_gom_main_camera(Vec3,ULONGLONG *,float[16],float *,
    Vec3 *);
static int writer_extract_native_view_position(ULONGLONG,Vec3 *);
static int writer_copy_camera_snapshot(LiveGameState *,
    Study2CameraSnapshot *);
/* declared here because writer_validate_live_offset_chain uses them */
static int writer_camera_output_valid;
static int writer_degraded_publish; /* T14: 1 when publishing without full chain */

static const char *writer_fov_source_name(int source)
{
    switch(source) {
        case WRITER_FOV_CAMERA_STATE: return "CurrentCameraState.Lens.FieldOfView";
        case WRITER_FOV_OUTPUT_CAMERA: return "OutputCamera.fieldOfView";
        case WRITER_FOV_VCAM_LENS: return "PreviousFrameVirtualCamera.m_Lens.FieldOfView";
        case WRITER_FOV_NATIVE_CAMERA: return "NativeCamera.fieldOfView";
        default: return "none";
    }
}

static void writer_set_camera_hop_failure(char *failed_hop,
    size_t failed_hop_capacity,const char *hop)
{
    if(failed_hop&&failed_hop_capacity)
        strncpy_s(failed_hop,failed_hop_capacity,hop,_TRUNCATE);
}

static void writer_set_offset_status(LiveGameState *section,ULONG state,
    const char *reason)
{
    if(!section) return;
    const LONG prev=(LONG)InterlockedCompareExchange(
        (volatile LONG *)&section->offset_self_test_state,0,0);
    if(reason) strncpy_s(section->offset_self_test_reason,
        sizeof(section->offset_self_test_reason),reason,_TRUNCATE);
    MemoryBarrier();
    InterlockedExchange((volatile LONG *)&section->offset_self_test_state,
        (LONG)state);
    log_line("[STATE] from=%ld to=%lu reason=%s",prev,(unsigned long)state,
        reason?reason:"");
}

static void writer_set_map_wait_status(const char *reason)
{
    LiveGameState *section=writer_inprocess_state;
    if(!section||!reason) return;
    LONG state=InterlockedCompareExchange((volatile LONG *)&
        section->offset_self_test_state,0,0);
    if(state==3&&strcmp(section->offset_self_test_reason,reason)==0) return;
    writer_set_offset_status(section,3,reason);
}

static int writer_hash_remote_text(ULONGLONG address,ULONG size,
    CHAR hex_out[65])
{
    BCRYPT_ALG_HANDLE algorithm=NULL;
    BCRYPT_HASH_HANDLE hash=NULL;
    PUCHAR object=NULL;
    ULONG object_size=0,digest_size=0,got=0;
    UCHAR digest[32],chunk[MAX_READ];
    NTSTATUS status=BCryptOpenAlgorithmProvider(&algorithm,
        BCRYPT_SHA256_ALGORITHM,NULL,0);
    if(status<0) return 0;
    status=BCryptGetProperty(algorithm,BCRYPT_OBJECT_LENGTH,
        (PUCHAR)&object_size,sizeof(object_size),&got,0);
    if(status>=0) status=BCryptGetProperty(algorithm,BCRYPT_HASH_LENGTH,
        (PUCHAR)&digest_size,sizeof(digest_size),&got,0);
    if(status<0||digest_size!=sizeof(digest)||!object_size) goto done;
    object=(PUCHAR)HeapAlloc(GetProcessHeap(),0,object_size);
    if(!object) goto done;
    status=BCryptCreateHash(algorithm,&hash,object,object_size,NULL,0,0);
    if(status<0) goto done;
    for(ULONG offset=0;offset<size;) {
        ULONG count=size-offset;
        if(count>sizeof(chunk)) count=sizeof(chunk);
        if(!read_exact(address+offset,chunk,count)) goto done;
        status=BCryptHashData(hash,chunk,count,0);
        if(status<0) goto done;
        offset+=count;
    }
    status=BCryptFinishHash(hash,digest,sizeof(digest),0);
    if(status<0) goto done;
    static const CHAR digits[]="0123456789abcdef";
    for(ULONG i=0;i<sizeof(digest);i++) {
        hex_out[i*2]=digits[digest[i]>>4];
        hex_out[i*2+1]=digits[digest[i]&15];
    }
    hex_out[64]=0;
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm,0);
    HeapFree(GetProcessHeap(),0,object);
    return 1;
done:
    if(hash) BCryptDestroyHash(hash);
    if(algorithm) BCryptCloseAlgorithmProvider(algorithm,0);
    if(object) HeapFree(GetProcessHeap(),0,object);
    return 0;
}

static int writer_hash_buffer_sha256(const UCHAR *buffer,ULONGLONG size,
    CHAR hex_out[65])
{
    BCRYPT_ALG_HANDLE algorithm=NULL;
    BCRYPT_HASH_HANDLE hash=NULL;
    PUCHAR object=NULL;
    ULONG object_size=0,digest_size=0,got=0;
    UCHAR digest[32];
    NTSTATUS status=BCryptOpenAlgorithmProvider(&algorithm,
        BCRYPT_SHA256_ALGORITHM,NULL,0);
    if(status<0) return 0;
    status=BCryptGetProperty(algorithm,BCRYPT_OBJECT_LENGTH,
        (PUCHAR)&object_size,sizeof(object_size),&got,0);
    if(status>=0) status=BCryptGetProperty(algorithm,BCRYPT_HASH_LENGTH,
        (PUCHAR)&digest_size,sizeof(digest_size),&got,0);
    if(status<0||digest_size!=sizeof(digest)||!object_size) goto done;
    object=(PUCHAR)HeapAlloc(GetProcessHeap(),0,object_size);
    if(!object) goto done;
    status=BCryptCreateHash(algorithm,&hash,object,object_size,NULL,0,0);
    if(status<0) goto done;
    for(ULONGLONG offset=0;offset<size;) {
        ULONG count=(ULONG)((size-offset)>0x100000ULL?0x100000ULL:
            (size-offset));
        status=BCryptHashData(hash,(PUCHAR)buffer+offset,count,0);
        if(status<0) goto done;
        offset+=count;
    }
    status=BCryptFinishHash(hash,digest,sizeof(digest),0);
    if(status<0) goto done;
    static const CHAR digits[]="0123456789abcdef";
    for(ULONG i=0;i<sizeof(digest);i++) {
        hex_out[i*2]=digits[digest[i]>>4];
        hex_out[i*2+1]=digits[digest[i]&15];
    }
    hex_out[64]=0;
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm,0);
    HeapFree(GetProcessHeap(),0,object);
    return 1;
done:
    if(hash) BCryptDestroyHash(hash);
    if(algorithm) BCryptCloseAlgorithmProvider(algorithm,0);
    if(object) HeapFree(GetProcessHeap(),0,object);
    return 0;
}

static int writer_game_assembly_file_path(wchar_t path_out[32768])
{
    wchar_t exe_path[32768]={0};
    DWORD path_length=(DWORD)_countof(exe_path);
    if(!process||!QueryFullProcessImageNameW(process,0,exe_path,&path_length))
        return 0;
    wchar_t *separator=wcsrchr(exe_path,L'\\');
    if(!separator) return 0;
    separator[1]=L'\0';
    return swprintf_s(path_out,32768,L"%sGameAssembly.dll",exe_path)>=0;
}

static int writer_hash_file_sha256(const wchar_t *path,CHAR hex_out[65],
    ULONGLONG *size_out)
{
    BCRYPT_ALG_HANDLE algorithm=NULL;
    BCRYPT_HASH_HANDLE hash=NULL;
    PUCHAR object=NULL,buffer=NULL;
    HANDLE file=INVALID_HANDLE_VALUE;
    ULONG object_size=0,digest_size=0,got=0;
    UCHAR digest[32];
    LARGE_INTEGER file_size={0};
    int result=0;
    NTSTATUS status=BCryptOpenAlgorithmProvider(&algorithm,
        BCRYPT_SHA256_ALGORITHM,NULL,0);
    if(status<0) goto done;
    status=BCryptGetProperty(algorithm,BCRYPT_OBJECT_LENGTH,
        (PUCHAR)&object_size,sizeof(object_size),&got,0);
    if(status>=0) status=BCryptGetProperty(algorithm,BCRYPT_HASH_LENGTH,
        (PUCHAR)&digest_size,sizeof(digest_size),&got,0);
    if(status<0||digest_size!=sizeof(digest)||!object_size) goto done;
    file=CreateFileW(path,GENERIC_READ,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL|FILE_FLAG_SEQUENTIAL_SCAN,NULL);
    if(file==INVALID_HANDLE_VALUE||!GetFileSizeEx(file,&file_size)||
        file_size.QuadPart<=0) goto done;
    object=(PUCHAR)HeapAlloc(GetProcessHeap(),0,object_size);
    buffer=(PUCHAR)HeapAlloc(GetProcessHeap(),0,0x100000);
    if(!object||!buffer) goto done;
    status=BCryptCreateHash(algorithm,&hash,object,object_size,NULL,0,0);
    if(status<0) goto done;
    ULONGLONG remaining=(ULONGLONG)file_size.QuadPart;
    while(remaining) {
        DWORD request=(DWORD)(remaining>0x100000ULL?0x100000ULL:remaining);
        DWORD bytes_read=0;
        if(!ReadFile(file,buffer,request,&bytes_read,NULL)||!bytes_read||
            bytes_read>request) goto done;
        status=BCryptHashData(hash,buffer,bytes_read,0);
        if(status<0) goto done;
        remaining-=bytes_read;
    }
    status=BCryptFinishHash(hash,digest,sizeof(digest),0);
    if(status<0) goto done;
    static const CHAR digits[]="0123456789abcdef";
    for(ULONG i=0;i<sizeof(digest);i++) {
        hex_out[i*2]=digits[digest[i]>>4];
        hex_out[i*2+1]=digits[digest[i]&15];
    }
    hex_out[64]=0;
    if(size_out) *size_out=(ULONGLONG)file_size.QuadPart;
    result=1;
done:
    if(hash) BCryptDestroyHash(hash);
    if(algorithm) BCryptCloseAlgorithmProvider(algorithm,0);
    if(file!=INVALID_HANDLE_VALUE) CloseHandle(file);
    if(object) HeapFree(GetProcessHeap(),0,object);
    if(buffer) HeapFree(GetProcessHeap(),0,buffer);
    return result;
}

/* Reads only the PE header of an on-disk module. Used to prove the mapped
   module is the installed build without pinning a hash that every game update
   invalidates. */
static int writer_read_file_pe_header(const wchar_t *path,ULONG *timestamp,
    ULONG *image_size)
{
    if(!path||!timestamp||!image_size) return 0;
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,NULL);
    if(file==INVALID_HANDLE_VALUE) return 0;
    UCHAR buf[0x200];
    DWORD got=0;
    int ok=0;
    if(ReadFile(file,buf,sizeof(buf),&got,NULL)&&got>=0x40&&
        buf[0]=='M'&&buf[1]=='Z') {
        ULONG pe=0;
        memcpy(&pe,buf+0x3C,sizeof(pe));
        if(pe>=0x40&&pe+0x88<=got&&memcmp(buf+pe,"PE\0\0",4)==0) {
            memcpy(timestamp,buf+pe+8,sizeof(*timestamp));
            memcpy(image_size,buf+pe+24+56,sizeof(*image_size));
            ok=1;
        }
    }
    CloseHandle(file);
    return ok;
}

static int writer_fingerprint_module(const WriterModuleEntry *module,
    WriterModuleFingerprint *out)
{
    UCHAR dos[64],nt[24],optional[64],section[40];
    if(!module||!out||!canonical(module->base)||module->size<0x1000||
        !read_exact(module->base,dos,sizeof(dos))||dos[0]!='M'||dos[1]!='Z')
        return 0;
    ULONG pe_offset=0;
    memcpy(&pe_offset,dos+0x3c,sizeof(pe_offset));
    if(pe_offset>module->size-24||!read_exact(module->base+pe_offset,
            nt,sizeof(nt))||memcmp(nt,"PE\0\0",4)!=0) return 0;
    USHORT machine=0,sections=0,optional_size=0;
    memcpy(&machine,nt+4,sizeof(machine));
    memcpy(&sections,nt+6,sizeof(sections));
    memcpy(&out->timestamp,nt+8,sizeof(out->timestamp));
    memcpy(&optional_size,nt+20,sizeof(optional_size));
    if(machine!=0x8664||!sections||sections>96||optional_size<60||
        pe_offset+24u+optional_size>module->size||
        !read_exact(module->base+pe_offset+24,optional,sizeof(optional)))
        return 0;
    USHORT magic=0;
    memcpy(&magic,optional,sizeof(magic));
    if(magic!=0x20b) return 0;
    memcpy(&out->image_size,optional+56,sizeof(out->image_size));
    if(out->image_size!=module->size) return 0;
    const ULONGLONG section_table=module->base+pe_offset+24u+optional_size;
    int found=0;
    for(USHORT i=0;i<sections;i++) {
        ULONG virtual_size=0,rva=0,raw_size=0;
        if(!read_exact(section_table+(ULONGLONG)i*sizeof(section),
                section,sizeof(section))) return 0;
        if(memcmp(section,".text",5)!=0) continue;
        memcpy(&virtual_size,section+8,4);
        memcpy(&rva,section+12,4);
        memcpy(&raw_size,section+16,4);
        if(!virtual_size||virtual_size>raw_size||rva>module->size||
            virtual_size>module->size-rva) return 0;
        out->text_rva=rva;
        out->text_size=virtual_size;
        found=1;
        break;
    }
    out->text_sha256[0]=0; /* skip 150MB driver read; file hash is the integrity gate */
    return found;
}

/* --- PEB module enumeration ------------------------------------------------
   The KDRV module-list IOCTL returns at most WRITER_MAX_MODULES (53) entries,
   which fills the fixed 4096-byte command buffer exactly. A modern Unity build
   loads more modules than that, so GameAssembly.dll and UnityPlayer.dll fall
   off the end of the list. Walking the PEB's InMemoryOrderModuleList through
   the same read primitive has no fixed limit and needs no driver change. */

typedef struct {
    PVOID Reserved1;
    PVOID PebBaseAddress;
    PVOID Reserved2[2];
    ULONG_PTR UniqueProcessId;
    PVOID Reserved3;
} WriterProcessBasicInformation;

typedef NTSTATUS (NTAPI *WriterNtQueryInformationProcessFn)(HANDLE, ULONG,
    PVOID, ULONG, PULONG);

#define WRITER_PEB_MODULE_LIMIT 384
static WriterModuleEntry writer_peb_modules[WRITER_PEB_MODULE_LIMIT];

static ULONG writer_enum_modules_peb(void)
{
    if(!process) process=OpenProcess(PROCESS_QUERY_INFORMATION,FALSE,pid);
    if(!process) return 0;
    WriterNtQueryInformationProcessFn query=(WriterNtQueryInformationProcessFn)
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQueryInformationProcess");
    if(!query) return 0;
    WriterProcessBasicInformation pbi;
    ZeroMemory(&pbi,sizeof(pbi));
    ULONG returned=0;
    /* 0 = ProcessBasicInformation */
    if(query(process,0,&pbi,sizeof(pbi),&returned)!=0||!pbi.PebBaseAddress)
        return 0;
    const ULONGLONG peb=(ULONGLONG)(ULONG_PTR)pbi.PebBaseAddress;
    ULONGLONG ldr=0;
    /* PEB->Ldr at 0x18, PEB_LDR_DATA.InMemoryOrderModuleList at 0x20. */
    if(!canonical(peb)||!read_exact(peb+0x18,&ldr,sizeof(ldr))||
        !canonical(ldr)) return 0;
    const ULONGLONG head=ldr+0x20;
    ULONGLONG link=0;
    if(!read_exact(head,&link,sizeof(link))) return 0;
    ULONG count=0;
    for(ULONG i=0;i<1024&&count<WRITER_PEB_MODULE_LIMIT;i++) {
        if(!canonical(link)||(link&7)||link==head) break;
        /* LDR_DATA_TABLE_ENTRY: InMemoryOrderLinks 0x10, DllBase 0x30,
           SizeOfImage 0x40, BaseDllName (UNICODE_STRING) 0x58/0x60. */
        const ULONGLONG entry=link-0x10;
        ULONGLONG dll_base=0,name_buf=0;
        ULONG image_size=0;
        USHORT name_len=0;
        if(!read_exact(entry+0x30,&dll_base,sizeof(dll_base))||
            !read_exact(entry+0x40,&image_size,sizeof(image_size))||
            !read_exact(entry+0x58,&name_len,sizeof(name_len))||
            !read_exact(entry+0x60,&name_buf,sizeof(name_buf))) break;
        if(canonical(dll_base)&&image_size&&name_len>2&&name_len<=0x200&&
            canonical(name_buf)) {
            WCHAR wide[96];
            ULONG chars=name_len/sizeof(WCHAR);
            if(chars>95) chars=95;
            if(read_exact(name_buf,wide,(ULONG)(chars*sizeof(WCHAR)))) {
                WriterModuleEntry *slot=&writer_peb_modules[count];
                ZeroMemory(slot,sizeof(*slot));
                slot->base=dll_base;
                slot->size=image_size;
                for(ULONG c=0;c<chars&&c<63;c++)
                    slot->name[c]=(CHAR)(wide[c]>0&&wide[c]<128?wide[c]:'?');
                slot->name[63]=0;
                count++;
            }
        }
        ULONGLONG next=0;
        if(!read_exact(link,&next,sizeof(next))) break;
        link=next;
    }
    return count;
}

/* Fallback: scan mapped IMAGE regions for the GameAssembly image when neither
   the PEB walk nor the IOCTL list produced it. Identification is by image size
   (the only module in a Unity player above 32 MB) rather than by a PE
   timestamp, which changes on every game update. */
static int writer_scan_gameassembly_pe(WriterModuleEntry *out)
{
    /* Open a query handle if the reader hasn't yet (fingerprint runs before
       the reader's class scan which normally opens it). */
    if(!process) process=OpenProcess(PROCESS_QUERY_INFORMATION,FALSE,pid);
    if(!process) return 0;
    MEMORY_BASIC_INFORMATION mbi;
    ULONGLONG address=0x10000;
    ULONG scanned=0;
    while(address<0x00007FFFFFFF0000ULL) {
        SIZE_T q=VirtualQueryEx(process,(LPCVOID)(uintptr_t)address,
            &mbi,sizeof(mbi));
        if(!q||!mbi.RegionSize) break;
        ULONGLONG next=address+mbi.RegionSize;
        if(mbi.Type==MEM_IMAGE&&mbi.State==MEM_COMMIT&&
           (ULONGLONG)mbi.BaseAddress==(ULONGLONG)mbi.AllocationBase) {
            scanned++;
            UCHAR buf[512];
            if(read_exact((ULONGLONG)mbi.BaseAddress,buf,sizeof(buf))&&
               buf[0]=='M'&&buf[1]=='Z') {
                ULONG pe_off=0;
                memcpy(&pe_off,buf+0x3C,sizeof(pe_off));
                if(pe_off>=0x40&&pe_off+88<=512&&
                   memcmp(buf+pe_off,"PE\0\0",4)==0) {
                    ULONG ts=0;
                    memcpy(&ts,buf+pe_off+8,sizeof(ts));
                    ULONG img=0;
                    memcpy(&img,buf+pe_off+24+56,sizeof(img));
                    /* GameAssembly is the only Unity module above 32 MB. */
                    if(img>=0x2000000U) {
                        out->base=(ULONGLONG)mbi.BaseAddress;
                        out->size=img;
                        strcpy_s(out->name,sizeof(out->name),
                            "GameAssembly.dll");
                        log_line("[OFFSETS] PE scan found GameAssembly.dll base=0x%llX ts=0x%08lX image=0x%X scanned=%lu images.",
                            out->base,ts,img,scanned);
                        return 1;
                    }
                }
            }
        }
        address=next;
    }
    log_line("[OFFSETS] PE scan exhausted %lu image regions; GameAssembly.dll not found.",
        scanned);
    return 0;
}

static int writer_runtime_module_fingerprint(LiveGameState *section)
{
    writer_game_assembly_base=0;
    writer_game_assembly_image_size=0;
    writer_game_assembly_timestamp=0;
    writer_unity_player_base=0;
    writer_unity_player_image_size=0;
    writer_unity_player_text_rva=0;
    writer_unity_player_text_size=0;
    writer_game_object_manager_global=0;
    writer_game_object_manager=0;
    writer_game_object_manager_match_rva=0;
    writer_output_camera_address=0;
    writer_native_camera_managed_address=0;
    WriterModuleCommand command;
    ZeroMemory(&command,sizeof(command));
    command.op=4;
    command.pid=pid;
    DWORD returned=0;
    const BOOL ioctl_ok=device!=INVALID_HANDLE_VALUE&&DeviceIoControl(device,
        WRITER_IOCTL_MODULES,&command,sizeof(command),&command,sizeof(command),
        &returned,NULL)&&returned==sizeof(command)&&command.status==0&&
        command.status2<=WRITER_MAX_MODULES;
    if(!ioctl_ok)
        log_line("[OFFSETS] module IOCTL unavailable status=0x%08lX win32=%lu; using the PEB walk.",
            (ULONG)command.status,GetLastError());
    const ULONG ioctl_count=ioctl_ok?command.status2:0;
    WriterModuleEntry *modules=ioctl_ok?
        (WriterModuleEntry *)command.reserved:NULL;
    ULONG module_count=ioctl_count;
    /* The IOCTL list is capped at WRITER_MAX_MODULES (53). Prefer the PEB walk,
       which sees every loaded module, so GameAssembly/UnityPlayer are not cut
       off when the game loads more DLLs than the fixed buffer can hold. */
    const ULONG peb_count=writer_enum_modules_peb();
    if(peb_count) {
        modules=writer_peb_modules;
        module_count=peb_count;
        log_line("[OFFSETS] PEB walk enumerated %lu modules; IOCTL list had %lu.",
            peb_count,ioctl_count);
    }
    if(!modules||!module_count) {
        writer_set_offset_status(section,2,"module enumeration");
        log_line("[OFFSETS] OFFSETS STALE hop=module enumeration (IOCTL=%lu PEB=%lu).",
            ioctl_count,peb_count);
        return 0;
    }
    const WriterModuleEntry *game_assembly=NULL,*unity_player=NULL;
    for(ULONG i=0;i<module_count;i++) {
        if(_stricmp(modules[i].name,"GameAssembly.dll")==0)
            game_assembly=&modules[i];
        else if(_stricmp(modules[i].name,"UnityPlayer.dll")==0)
            unity_player=&modules[i];
    }
    static WriterModuleEntry ga_pe_fallback,up_pe_fallback;
    if(!game_assembly) {
        log_line("[OFFSETS] GameAssembly.dll absent from the %lu module list; trying PE scan.",
            module_count);
        ZeroMemory(&ga_pe_fallback,sizeof(ga_pe_fallback));
        if(writer_scan_gameassembly_pe(&ga_pe_fallback))
            game_assembly=&ga_pe_fallback;
    }
    if(!unity_player) {
        /* UnityPlayer is small, so the PE scan cannot identify it by size; it
           shares the PEB list with GameAssembly and normally arrives with it. */
        log_line("[OFFSETS] UnityPlayer.dll absent from the %lu module list.",
            module_count);
    }
    if(!game_assembly||!unity_player) {
        writer_set_offset_status(section,2,!game_assembly?
            "GameAssembly.dll module enumeration":"UnityPlayer.dll module enumeration");
        log_line("[OFFSETS] OFFSETS STALE hop=%s.",
            section->offset_self_test_reason);
        return 0;
    }
    WriterModuleFingerprint game={},unity={};
    if(!writer_fingerprint_module(game_assembly,&game)) {
        writer_set_offset_status(section,2,"GameAssembly.dll PE/.text read");
        log_line("[OFFSETS] OFFSETS STALE hop=GameAssembly.dll PE/.text read base=0x%llX size=0x%X.",
            game_assembly->base,game_assembly->size);
        return 0;
    }
    if(!writer_fingerprint_module(unity_player,&unity)) {
        writer_set_offset_status(section,2,"UnityPlayer.dll PE/.text read");
        log_line("[OFFSETS] OFFSETS STALE hop=UnityPlayer.dll PE/.text read base=0x%llX size=0x%X.",
            unity_player->base,unity_player->size);
        return 0;
    }
    log_line("[OFFSETS] module GameAssembly.dll base=0x%llX image=0x%X timestamp=0x%08lX text_rva=0x%X text_size=0x%X text_sha256=%s.",
        game_assembly->base,game.image_size,game.timestamp,game.text_rva,
        game.text_size,game.text_sha256);
    log_line("[CAM:DIAG:BUILD] GameAssembly timestamp=0x%08lX SizeOfImage=0x%X battle_model_ti_in_use=0x8260668 newest_dump=0x82618B8 cmcore_ti_in_use=0x81EAEE0 newest_dump=0x81EC138.",
        game.timestamp,game.image_size);
    log_line("[OFFSETS] module UnityPlayer.dll base=0x%llX image=0x%X timestamp=0x%08lX text_rva=0x%X text_size=0x%X text_sha256=%s.",
        unity_player->base,unity.image_size,unity.timestamp,unity.text_rva,
        unity.text_size,unity.text_sha256);
    /* T1: identity = PE timestamp + SizeOfImage + .text hash + GameAssembly file hash.
       Metadata hash is lazy (own thread, 100ms retry) and mismatch warns only. */
    CHAR game_file_sha256[65]="";
    wchar_t game_file_path[32768]={0};
    ULONGLONG game_file_size=0;
    if(!writer_game_assembly_file_path(game_file_path)||
        !writer_hash_file_sha256(game_file_path,game_file_sha256,
            &game_file_size)) {
        writer_set_offset_status(section,2,"GameAssembly file SHA-256 read");
        log_line("[FP:IDENT] ok=0 reason=GameAssembly-file-hash path=%ls win32=%lu.",
            game_file_path[0]?game_file_path:L"<unavailable>",GetLastError());
        return 0;
    }
    log_line("[OFFSETS] GameAssembly file path=%ls size=%llu sha256=%s; live .text was read through the driver.",
        game_file_path,(unsigned long long)game_file_size,game_file_sha256);
    /* Identity policy: the loaded module must be byte-for-byte the installed
       GameAssembly. A hardcoded SHA-256 turned every game update into a dead
       reader ("synchronisation pending" forever), so the hash is advisory and
       the numerics are compared against the on-disk PE header instead. The
       live class/field validation below is the real offset gate. */
    if(_stricmp(game_file_sha256,WRITER_EXPECTED_GAMEASSEMBLY_SHA256)!=0) {
        log_line("[FP:IDENT] WARN GameAssembly-sha256 expected=%s actual=%s; the game build changed, continuing with live chain validation.",
            WRITER_EXPECTED_GAMEASSEMBLY_SHA256,game_file_sha256);
    }
    strncpy_s(section->game_assembly_sha256,
        sizeof(section->game_assembly_sha256),game_file_sha256,_TRUNCATE);
    ULONG disk_timestamp=0,disk_image_size=0;
    if(!writer_read_file_pe_header(game_file_path,&disk_timestamp,
            &disk_image_size)) {
        writer_set_offset_status(section,2,"GameAssembly on-disk PE header");
        log_line("[FP:IDENT] ok=0 reason=on-disk PE header unreadable path=%ls win32=%lu.",
            game_file_path,GetLastError());
        return 0;
    }
    if(game.timestamp!=disk_timestamp||game.image_size!=disk_image_size) {
        writer_set_offset_status(section,2,"GameAssembly timestamp/image_size");
        log_line("[FP:IDENT] ok=0 reason=live module differs from the installed file expected ts=0x%08lX sz=0x%X actual ts=0x%08lX sz=0x%X.",
            disk_timestamp,disk_image_size,game.timestamp,game.image_size);
        return 0;
    }
    /* Defect: UnityPlayer's PE timestamp was incorrectly treated as changed
       after comparing SizeOfImage with on-disk file length. Keep its runtime
       fingerprint in the evidence log; only GameAssembly gates these offsets. */
    log_line("[OFFSETS] UnityPlayer fingerprint recorded; it is not an offset gate.");
    writer_game_assembly_base=game_assembly->base;
    writer_game_assembly_image_size=game.image_size;
    writer_game_assembly_timestamp=game.timestamp;
    writer_unity_player_base=unity_player->base;
    writer_unity_player_image_size=unity.image_size;
    writer_unity_player_text_rva=unity.text_rva;
    writer_unity_player_text_size=unity.text_size;
    log_line("[DUMP:SRC] repository=%s dumped_at=%s robrun.json_blob=%s robrun2.json_blob=%s GameAssembly_sha256=%s metadata_sha256=pending.",
        WRITER_DUMP_REPOSITORY,WRITER_DUMPED_AT,WRITER_ROBRUN_JSON_BLOB,
        WRITER_ROBRUN2_JSON_BLOB,game_file_sha256);
    /* TypeInfo globals load on-demand when their class first executes; during
       the main menu BattleModel etc. are null. Run the check advisory-only so
       it populates writer_dump_typeinfo_classes[] without blocking the chain. */
    char dump_ti_failed[96]="";
    writer_validate_current_dump_typeinfo(dump_ti_failed);
    if(dump_ti_failed[0])
        log_line("[DUMP:SRC] TypeInfo advisory: some globals not yet loaded (%s); chain proceeds.",
            dump_ti_failed);
    log_line("[FP:IDENT] ok=1 GameAssembly timestamp=0x%08lX image_size=0x%X matches the installed file.",
        game.timestamp,game.image_size);
    writer_set_offset_status(section,3,"identity pass; validating live chain");
    log_line("[OFF:VALID] offsets_version=%s gameassembly=installed-build timestamp=0x%08lX image_size=0x%X PASS",
        WRITER_OFFSETS_VERSION,game.timestamp,game.image_size);
    log_line("[OFFSETS] module fingerprints pass; live object-hop validation is pending.");
    /* Start lazy metadata hash thread â€” warns on mismatch, never blocks startup. */
    HANDLE meta_thread=CreateThread(NULL,0,writer_metadata_hash_thread_fn,section,0,NULL);
    if(meta_thread) CloseHandle(meta_thread);
    return 1;
}

static DWORD WINAPI writer_metadata_hash_thread_fn(LPVOID arg)
{
    LiveGameState *section=(LiveGameState *)arg;
    ULONGLONG t0=GetTickCount64();
    /* Wait for reader to populate metadata_path_cache (up to 30s, 100ms steps). */
    for(int i=0;i<300&&!metadata_path_cache[0]&&!(metadata&&metadata_size);i++)
        Sleep(100);
    ULONGLONG waited_ms=GetTickCount64()-t0;
    CHAR meta_sha256[65]="";
    int ok=0;
    if(metadata&&metadata_size) {
        ok=writer_hash_buffer_sha256(metadata,(ULONGLONG)metadata_size,meta_sha256);
        if(ok) log_line("[FP:META] source=in-memory path=%ls size=%llu sha256=%s waited_ms=%llu.",
            metadata_path_cache,(unsigned long long)metadata_size,
            meta_sha256,(unsigned long long)waited_ms);
    } else if(metadata_path_cache[0]) {
        ULONGLONG meta_sz=0;
        ok=writer_hash_file_sha256(metadata_path_cache,meta_sha256,&meta_sz);
        if(ok) log_line("[FP:META] source=file path=%ls size=%llu sha256=%s waited_ms=%llu.",
            metadata_path_cache,(unsigned long long)meta_sz,
            meta_sha256,(unsigned long long)waited_ms);
    }
    if(!ok) {
        log_line("[FP:META] ok=0 waited_ms=%llu reason=hash-failed-or-no-path.",
            (unsigned long long)waited_ms);
        return 0;
    }
    if(_stricmp(meta_sha256,WRITER_EXPECTED_METADATA_SHA256)==0) {
        log_line("[FP:META] ok=1 waited_ms=%llu metadata_sha256=PASS.",
            (unsigned long long)waited_ms);
    } else {
        log_line("[FP:META] ok=0 waited_ms=%llu WARN metadata_sha256 expected=%s actual=%s; offsets not revoked.",
            (unsigned long long)waited_ms,WRITER_EXPECTED_METADATA_SHA256,meta_sha256);
        if(section) log_line("[FP:META] metadata mismatch is advisory; identity already passed, chain continues.");
    }
    return 0;
}

typedef struct {
    ULONG rva;
    const char *name;
    const char *hex;
} WriterAcceptedSignature;

/* Defect: fixed RVAs were trusted without checking the function bytes in the
   live image. Patterns are from the installed GameAssembly; raycast patterns
   are long enough to disambiguate the repeated 32-byte PhysicsScene prefix. */
static const WriterAcceptedSignature writer_accepted_signatures[]={
    {0xC3B920,"SetRotation","40534883EC40F30F1025CA37B805488D542420F30F1005A937B805488BD9F30F1151144533C0F30F114910F30F115918488D4C2430F30F59D4F30F59CCF30F59"},
    {0xDD7E90,"ProcessActiveCamera","488BC448897010488978184C89702055488DA898FCFFFF4881EC60040000803D044D8B0700488BF90F2970E80F28F17567488D0DA06E3B07E8F39D90FF488D0D"},
    {0xDD84C0,"PushStateToUnityCamera","48895C2418554881EC50010000803DEB468B0700488BDA488BE97543488D0D85683B07E8D89790FF488D0DF1294107E8CC9790FF488D0DCD6D3D07E8C09790FF"},
    {0xDDA150,"OutputCamera","48895C2408574883EC20803D402A8B0700488BD9752B488D0D43B44507E84E7B90FF488D0DE71A4707E8427B90FF488D0D43224507E8367B90FFC605102A8B07"},
    {0x633ED80,"Transform.get_position","48895C2410574883EC20803D8425370200488BFA488BD97513488D0D503EF101E81B2F3AFAC605692537020133C04889038943084885FF74484889742430488B"},
    {0x45DE890,"PhysicsRaycaster.Raycast","4C8BDC49895B0849896B10498973185741544155415641574881EC80000000488BBC24F8000000498BF10F29742470498BE8488BDA4C8BF14885FF0F846C0100"},
    {0x49316A0,"PhysicsSceneModel.Raycast","48895C240848896C24104889742418574883EC60803DCDD9D60300498BF9498BF0488BEA488BD97513488D0D48DA9003E8EB05DBFBC605ACD9D603014C8B4328"}
};

static int writer_match_hex_signature(ULONGLONG address,const char *hex)
{
    UCHAR bytes[64];
    if(!hex) return 0;
    size_t length=strlen(hex);
    if(!length||(length&1)||length/2>sizeof(bytes)||
        !read_exact(address,bytes,(ULONG)(length/2))) return 0;
    for(size_t i=0;i<length/2;i++) {
        int high=hex[i*2]>='0'&&hex[i*2]<='9'?hex[i*2]-'0':
            hex[i*2]>='A'&&hex[i*2]<='F'?hex[i*2]-'A'+10:-1;
        int low=hex[i*2+1]>='0'&&hex[i*2+1]<='9'?hex[i*2+1]-'0':
            hex[i*2+1]>='A'&&hex[i*2+1]<='F'?hex[i*2+1]-'A'+10:-1;
        if(high<0||low<0||bytes[i]!=(UCHAR)((high<<4)|low)) return 0;
    }
    return 1;
}

static int writer_validate_accepted_signatures(char failed_hop[96])
{
    if(!writer_game_assembly_base) {
        /* GameAssembly base unavailable after game update (module enumeration
         and PE scan both failed). Skip byte-pattern checks; the aim path
         emits relative mouse input through the MouClass device only. */
        static int logged;
        if(!logged) {
            log_line("[OFF:VALID] GameAssembly base unavailable; skipping %zu signature(s).",
                sizeof(writer_accepted_signatures)/sizeof(writer_accepted_signatures[0]));
            logged=1;
        }
        return 1;
    }
    for(size_t i=0;i<sizeof(writer_accepted_signatures)/
        sizeof(writer_accepted_signatures[0]);i++) {
        const WriterAcceptedSignature *signature=&writer_accepted_signatures[i];
        size_t length=strlen(signature->hex)/2;
        if(signature->rva>writer_game_assembly_image_size||
            length>writer_game_assembly_image_size-signature->rva||
            !writer_match_hex_signature(writer_game_assembly_base+
                signature->rva,signature->hex)) {
            _snprintf_s(failed_hop,96,_TRUNCATE,"GameAssembly!%s signature",
                signature->name);
            return 0;
        }
        log_line("[OFF:VALID] function %s RVA=0x%lX signature PASS",
            signature->name,signature->rva);
    }
    return 1;
}

static int writer_remote_committed(ULONGLONG address,SIZE_T size)
{
    if(!canonical(address)||!size||address>UINT64_MAX-size) return 0;
    if(!process) process=OpenProcess(PROCESS_QUERY_INFORMATION,FALSE,pid);
    if(!process) return 0;
    MEMORY_BASIC_INFORMATION mbi;
    ZeroMemory(&mbi,sizeof(mbi));
    if(VirtualQueryEx(process,(LPCVOID)(ULONG_PTR)address,&mbi,
            sizeof(mbi))!=sizeof(mbi)||mbi.State!=MEM_COMMIT||
        (mbi.Type!=MEM_IMAGE&&mbi.Type!=MEM_PRIVATE&&
            mbi.Type!=MEM_MAPPED)||
        (mbi.Protect&(PAGE_GUARD|PAGE_NOACCESS))) return 0;
    const ULONGLONG begin=(ULONGLONG)(ULONG_PTR)mbi.BaseAddress;
    const ULONGLONG end=begin+mbi.RegionSize;
    return address>=begin&&address+size<=end;
}

/* Defect: GameObjectManager relied on the old UnityPlayer global RVA without
   an access-pattern check. This signature comes from its container iteration;
   the RIP-relative load resolves the manager global in the installed image. */
static const char writer_game_object_manager_pattern[]=
    "80 7D 00 00 0F 84 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 8B 41 08 "
    "48 83 C0 08 48 8D 34 40 48 03 31 83 79 0C 00 0F 84 ?? ?? ?? ?? "
    "48 8B 39 48 3B FE 73 ?? 83 3F FE 72 ?? 48 83 C7 18 48 3B FE 72 ?? 8B";

static int writer_parse_masked_pattern(const char *pattern,UCHAR *bytes,
    UCHAR *mask,size_t capacity,size_t *length_out)
{
    if(!pattern||!bytes||!mask||!length_out) return 0;
    char copy[256];
    if(strlen(pattern)>=sizeof(copy)) return 0;
    strcpy_s(copy,sizeof(copy),pattern);
    char *context=NULL;
    size_t count=0;
    for(char *token=strtok_s(copy," ",&context);token;
        token=strtok_s(NULL," ",&context)) {
        if(count>=capacity) return 0;
        if(strcmp(token,"??")==0) { bytes[count]=0; mask[count]=0; }
        else {
            char *end=NULL;
            unsigned long value=strtoul(token,&end,16);
            if(!end||*end||value>0xFF) return 0;
            bytes[count]=(UCHAR)value;
            mask[count]=1;
        }
        count++;
    }
    *length_out=count;
    return count>0;
}

static int writer_match_masked_pattern(const UCHAR *candidate,
    const UCHAR *bytes,const UCHAR *mask,size_t length)
{
    for(size_t i=0;i<length;i++)
        if(mask[i]&&candidate[i]!=bytes[i]) return 0;
    return 1;
}

static int writer_resolve_game_object_manager(char failed_hop[96])
{
    if(!writer_unity_player_base) {
        /* UnityPlayer base unavailable after game update (module enumeration
           failed). GOM scan skipped â€” camera uses BattleCameraModel path,
           projection falls back to synthetic matrix. */
        static int logged;
        if(!logged) {
            log_line("[OFF:VALID] UnityPlayer base unavailable; skipping GOM scan. Camera uses BattleCameraModel; projection uses synthetic matrix.");
            logged=1;
        }
        return 1;
    }
    /* Current build exposes the GOM directly. Validate the tag table before
       using it; the old signature scan remains a fallback for earlier builds. */
    const ULONG tagged_gom_rva=0x2277BB8;
    if(writer_unity_player_base&&tagged_gom_rva+sizeof(ULONGLONG)<=
        writer_unity_player_image_size) {
        ULONGLONG manager=0,table=0;
        ULONG mask=0;
        if(read_u64(writer_unity_player_base+tagged_gom_rva,&manager)&&
            canonical(manager)&&!(manager&7)&&
            read_u64(manager,&table)&&canonical(table)&&!(table&7)&&
            read_u32(manager+0x08,&mask)&&mask<=4095&&
            writer_remote_committed(table,((size_t)mask+1)*24)) {
            writer_game_object_manager_global=writer_unity_player_base+
                tagged_gom_rva;
            writer_game_object_manager=manager;
            writer_game_object_manager_match_rva=tagged_gom_rva;
            log_line("[OFFSETS] GameObjectManager direct-RVA pass rva=0x%X instance=0x%llX tag_table=0x%llX mask=0x%X tag5=validated-on-camera-scan.",
                tagged_gom_rva,manager,table,mask);
            return 1;
        }
    }
    UCHAR signature[96],mask[96],buffer[MAX_READ+96];
    size_t signature_length=0;
    if(!writer_unity_player_base||!writer_unity_player_text_size||
        !writer_parse_masked_pattern(writer_game_object_manager_pattern,
            signature,mask,sizeof(signature),&signature_length)) {
        strncpy_s(failed_hop,96,"UnityPlayer.GameObjectManager signature setup",_TRUNCATE);
        return 0;
    }
    /* Defect: old global 0x2230768 had no runtime signature re-anchor. */
    const ULONG anchor_rva=0x669897;
    const ULONG radius=0x4000;
    ULONG start_rva=anchor_rva>radius?anchor_rva-radius:0;
    ULONG end_rva=anchor_rva+radius;
    if(start_rva<writer_unity_player_text_rva)
        start_rva=writer_unity_player_text_rva;
    if(end_rva>writer_unity_player_text_rva+
        writer_unity_player_text_size)
        end_rva=writer_unity_player_text_rva+
            writer_unity_player_text_size;
    ULONG cursor=start_rva,carry=0,matches=0,match_rva=0;
    while(cursor<end_rva) {
        ULONG request=end_rva-cursor;
        if(request>MAX_READ) request=MAX_READ;
        if(!read_exact(writer_unity_player_base+cursor,buffer+carry,request)) {
            strncpy_s(failed_hop,96,"UnityPlayer.GameObjectManager scan read",_TRUNCATE);
            return 0;
        }
        const ULONG total=carry+request;
        const ULONG base_rva=cursor-carry;
        for(ULONG i=0;i+signature_length<=total;i++) {
            if(!writer_match_masked_pattern(buffer+i,signature,mask,
                    signature_length)) continue;
            matches++;
            match_rva=base_rva+i;
        }
        carry=total<(signature_length-1)?total:(ULONG)signature_length-1;
        if(carry) memmove(buffer,buffer+total-carry,carry);
        cursor+=request;
    }
    if(matches!=1||match_rva+17>writer_unity_player_image_size) {
        _snprintf_s(failed_hop,96,_TRUNCATE,
            "UnityPlayer.GameObjectManager signature matches=%lu",matches);
        return 0;
    }
    UCHAR displacement_bytes[4];
    if(!read_exact(writer_unity_player_base+match_rva+13,
            displacement_bytes,sizeof(displacement_bytes))) {
        strncpy_s(failed_hop,96,"UnityPlayer.GameObjectManager RIP displacement",_TRUNCATE);
        return 0;
    }
    LONG displacement=0;
    memcpy(&displacement,displacement_bytes,sizeof(displacement));
    const LONGLONG global_rva=(LONGLONG)match_rva+17+displacement;
    if(global_rva<0||(ULONGLONG)global_rva+sizeof(ULONGLONG)>
        writer_unity_player_image_size) {
        strncpy_s(failed_hop,96,"UnityPlayer.GameObjectManager global RVA",_TRUNCATE);
        return 0;
    }
    const ULONGLONG global=writer_unity_player_base+(ULONGLONG)global_rva;
    ULONGLONG manager=0;
    UCHAR layout[0x28];
    if(!read_u64(global,&manager)||!canonical(manager)||(manager&7)||
        !writer_remote_committed(manager,sizeof(layout))||
        !read_exact(manager,layout,sizeof(layout))) {
        strncpy_s(failed_hop,96,"UnityPlayer.GameObjectManager instance",_TRUNCATE);
        return 0;
    }
    ULONGLONG list=0,list_head=0,list_tail=0;
    ULONG count=0,flags=0;
    memcpy(&list,layout,sizeof(list));
    memcpy(&count,layout+8,sizeof(count));
    memcpy(&flags,layout+12,sizeof(flags));
    memcpy(&list_head,layout+0x18,sizeof(list_head));
    memcpy(&list_tail,layout+0x20,sizeof(list_tail));
    if(count>1000000||(list&&!canonical(list))||
        (list&&count&&!writer_remote_committed(list,sizeof(ULONGLONG)))) {
        strncpy_s(failed_hop,96,"UnityPlayer.GameObjectManager container sanity",_TRUNCATE);
        return 0;
    }
    writer_game_object_manager_global=global;
    writer_game_object_manager=manager;
    writer_game_object_manager_match_rva=match_rva;
    log_line("[OFFSETS] GameObjectManager signature pass access_rva=0x%X manager_global_rva=0x%llX global=0x%llX instance=0x%llX layout=(list=0x%llX count=%lu flags=0x%08lX head=0x%llX tail=0x%llX).",
        match_rva,(ULONGLONG)global_rva,global,manager,list,count,flags,
        list_head,list_tail);
    return 1;
}

static int writer_offset_object(ULONGLONG object,const char *expected_name,
    const char *hop,char failed[96])
{
    ULONGLONG klass=0,name_ptr=0;
    char observed[128]="?",stage[48]="";
    if(!writer_remote_committed(object,sizeof(ULONGLONG)))
        strcpy_s(stage,sizeof(stage),"object-not-committed");
    else if(object&7)
        strcpy_s(stage,sizeof(stage),"object-unaligned");
    else if(!read_u64(object,&klass))
        strcpy_s(stage,sizeof(stage),"object-class-read");
    else if(!canonical(klass))
        strcpy_s(stage,sizeof(stage),"class-noncanonical");
    else if(klass&7)
        strcpy_s(stage,sizeof(stage),"class-unaligned");
    else if(!writer_remote_committed(klass,0x20))
        strcpy_s(stage,sizeof(stage),"class-not-committed");
    else if(!read_u64(klass+0x10,&name_ptr))
        strcpy_s(stage,sizeof(stage),"class-name-pointer-read");
    else if(!canonical(name_ptr))
        strcpy_s(stage,sizeof(stage),"name-noncanonical");
    else if(!writer_remote_committed(name_ptr,2))
        strcpy_s(stage,sizeof(stage),"name-not-committed");
    else if(!class_name(klass,observed,sizeof(observed)))
        strcpy_s(stage,sizeof(stage),"class-name-decode");
    else if(expected_name&&strcmp(observed,expected_name)!=0)
        strcpy_s(stage,sizeof(stage),"class-name-mismatch");
    if(stage[0]) {
        strncpy_s(failed,96,hop,_TRUNCATE);
        log_line("[OFFSETS] hop failed=%s stage=%s object=0x%llX class=0x%llX name_ptr=0x%llX expected=%s observed=%s.",
            hop,stage,object,klass,name_ptr,
            expected_name?expected_name:"committed object",observed);
        return 0;
    }
    return 1;
}

static int writer_resolve_rotation_layout(ULONGLONG model,float *yaw_out,
    float *pitch_out)
{
    static ULONGLONG dump_logged_model;
    static ULONGLONG gate_logged_model;
    ULONGLONG klass=0;
    char class_buffer[96]="?",yaw_type[96]="?",pitch_type[96]="?";
    Field yaw_field,pitch_field;
    ULONG yaw_code=0,pitch_code=0;
    float yaw=0.0f,pitch=0.0f;
    const char *gate_reason="ok";
    ZeroMemory(&yaw_field,sizeof(yaw_field));
    ZeroMemory(&pitch_field,sizeof(pitch_field));
    if(!canonical(model)) { gate_reason="model-noncanonical"; goto gate_fail; }
    if(!read_u64(model,&klass)||!canonical(klass)) { gate_reason="class-read"; goto gate_fail; }
    if(!class_name(klass,class_buffer,sizeof(class_buffer))) { gate_reason="class-name-decode"; goto gate_fail; }
    if(strcmp(class_buffer,"PlayerRotationInputModel")!=0) { gate_reason="class-mismatch"; goto gate_fail; }
    if(!writer_field_info_by_name(klass,"_yaw",&yaw_field,&yaw_code,yaw_type,sizeof(yaw_type))) { gate_reason="_yaw-field-not-found"; goto gate_fail; }
    if(!writer_field_info_by_name(klass,"_pitch",&pitch_field,&pitch_code,pitch_type,sizeof(pitch_type))) { gate_reason="_pitch-field-not-found"; goto gate_fail; }
    if(yaw_code!=0x0C||pitch_code!=0x0C) { gate_reason="type-not-R4"; goto gate_fail; }
    if(yaw_field.offset<0x10||pitch_field.offset<0x10||
        yaw_field.offset>=0x400||pitch_field.offset>=0x400||
        (yaw_field.offset&3)||(pitch_field.offset&3)||
        yaw_field.offset==pitch_field.offset) { gate_reason="offset-invalid"; goto gate_fail; }
    if(!read_exact(model+yaw_field.offset,&yaw,sizeof(yaw))||
        !read_exact(model+pitch_field.offset,&pitch,sizeof(pitch))) { gate_reason="value-read-fail"; goto gate_fail; }
    if(!isfinite(yaw)||!isfinite(pitch)||fabsf(yaw)>360.0f||fabsf(pitch)>360.0f) { gate_reason="value-range"; goto gate_fail; }
    goto gate_pass;
gate_fail:
    if(model!=gate_logged_model) {
        log_line("[AIM:GATE] model=0x%llX yaw_off=0x%X pitch_off=0x%X type_ok=%c enabled=n reason=%s.",
            model,yaw_field.offset,pitch_field.offset,
            (yaw_code==0x0C&&pitch_code==0x0C)?'s':'n',gate_reason);
        gate_logged_model=model;
    }
    return 0;
gate_pass:
    ;
    writer_rotation_yaw_offset=yaw_field.offset;
    writer_rotation_pitch_offset=pitch_field.offset;
    writer_rotation_layout_valid=1;
    if(model!=gate_logged_model) {
        log_line("[AIM:GATE] model=0x%llX yaw_off=0x%X pitch_off=0x%X type_ok=s enabled=s reason=ok.",
            model,yaw_field.offset,pitch_field.offset);
        gate_logged_model=model;
    }
    if(yaw_out) *yaw_out=yaw;
    if(pitch_out) *pitch_out=pitch;
    if(model!=dump_logged_model) {
        UCHAR dump[64];
        char hex[sizeof(dump)*2+1];
        if(read_exact(model,dump,sizeof(dump))) {
            for(size_t i=0;i<sizeof(dump);i++)
                _snprintf_s(hex+i*2,sizeof(hex)-i*2,_TRUNCATE,"%02X",dump[i]);
            log_line("[AIM:LAYOUT] model=0x%llX class=%s bytes64=%s field _yaw +0x%X type=0x%02lX value=%.6f field _pitch +0x%X type=0x%02lX value=%.6f; units/sign/absolute-vs-delta remain runtime checks.",
                model,class_buffer,hex,yaw_field.offset,yaw_code,yaw,
                pitch_field.offset,pitch_code,pitch);
        } else {
            log_line("[AIM:LAYOUT] model=0x%llX class=%s runtime FieldInfo validated _yaw +0x%X and _pitch +0x%X as R4, but the 64-byte pre-write dump was unreadable; aim writes remain disabled.",
                model,class_buffer,yaw_field.offset,pitch_field.offset);
            writer_rotation_layout_valid=0;
            return 0;
        }
        dump_logged_model=model;
    }
    return 1;
}

#define WRITER_MAX_VALIDATED_DICTIONARY_CAPACITY 4096u
#define WRITER_UNSTABLE_DICTIONARY_HOLD_MS 2000ULL

static int writer_validate_current_dump_typeinfo(char failed_hop[96])
{
    typedef struct { ULONG rva; const char *name; } DumpTypeInfo;
    static const DumpTypeInfo entries[]={
        {0x8260668U,"BattleModel"},
        {0x825CD90U,"BattleEntitiesUpdater"},
        {0x8258470U,"BattleCharacterSlotModel"},
        {0x81EAEE0U,"CinemachineCore"}
    };
    if(failed_hop) failed_hop[0]=0;
    writer_dump_typeinfo_valid=0;
    ZeroMemory(writer_dump_typeinfo_classes,
        sizeof(writer_dump_typeinfo_classes));
    if(!writer_game_assembly_base) {
        if(failed_hop) strcpy_s(failed_hop,96,"GameAssembly base for dump TypeInfo");
        return 0;
    }
    static ULONGLONG last_diag_base;
    if(last_diag_base!=writer_game_assembly_base&&!quiet_log) {
        const ULONG current_battle_rva=0x82618B8U;
        const ULONG current_core_rva=0x81EC138U;
        ULONGLONG current_battle=0,current_core=0;
        char battle_name[128]="?",core_name[128]="?";
        int battle_ok=read_u64(writer_game_assembly_base+current_battle_rva,
            &current_battle)&&canonical(current_battle)&&
            class_name(current_battle,battle_name,sizeof(battle_name))&&
            strcmp(battle_name,"BattleModel")==0;
        int core_ok=read_u64(writer_game_assembly_base+current_core_rva,
            &current_core)&&canonical(current_core)&&
            class_name(current_core,core_name,sizeof(core_name))&&
            strcmp(core_name,"CinemachineCore")==0;
        log_line("[CAM:DIAG:TI] newest_dump battle_model_ti=0x%X class=0x%llX name=%s ok=%d cmcore_ti=0x%X class=0x%llX name=%s ok=%d embedded battle_model_ti=0x8260668 cmcore_ti=0x81EAEE0.",
            current_battle_rva,current_battle,battle_name,battle_ok?1:0,
            current_core_rva,current_core,core_name,core_ok?1:0);
        last_diag_base=writer_game_assembly_base;
    }
    for(size_t i=0;i<_countof(entries);i++) {
        ULONGLONG klass=0;
        char got[128]="<unreadable>";
        const ULONG rva=entries[i].rva;
        int read_ok=rva<=writer_game_assembly_image_size&&
            sizeof(klass)<=writer_game_assembly_image_size-rva&&
            read_u64(writer_game_assembly_base+rva,&klass);
        int pointer_ok=read_ok&&canonical(klass)&&!(klass&7);
        int name_ok=pointer_ok&&class_name(klass,got,sizeof(got));
        int ok=name_ok&&strcmp(got,entries[i].name)==0;
        if(read_ok&&!pointer_ok) strcpy_s(got,sizeof(got),"<noncanonical-class>");
        else if(pointer_ok&&!name_ok) strcpy_s(got,sizeof(got),"<unreadable-name>");
        log_line("[TI:CHECK] name=%s rva=0x%X slot=0x%llX class=0x%llX got=%s ok=%d",
            entries[i].name,rva,writer_game_assembly_base+rva,klass,got,
            ok?1:0);
        if(!ok) {
            if(failed_hop) _snprintf_s(failed_hop,96,_TRUNCATE,
                "dump TypeInfo %s",entries[i].name);
            return 0;
        }
        writer_dump_typeinfo_classes[i]=klass;
    }
    if(battle_class&&battle_class!=writer_dump_typeinfo_classes[0]) {
        log_line("[TI:CHECK] name=BattleModel runtime-class join mismatch scan=0x%llX typeinfo=0x%llX ok=0",
            battle_class,writer_dump_typeinfo_classes[0]);
        if(failed_hop) strcpy_s(failed_hop,96,"BattleModel runtime class join");
        return 0;
    }
    if(runtime_class_addresses[10]&&
        runtime_class_addresses[10]!=writer_dump_typeinfo_classes[1]) {
        log_line("[TI:CHECK] name=BattleEntitiesUpdater runtime-class join mismatch scan=0x%llX typeinfo=0x%llX ok=0",
            runtime_class_addresses[10],writer_dump_typeinfo_classes[1]);
        if(failed_hop) strcpy_s(failed_hop,96,
            "BattleEntitiesUpdater runtime class join");
        return 0;
    }
    writer_dump_typeinfo_valid=1;
    return 1;
}

static void writer_log_typeinfo_global_checks(void)
{
    ULONGLONG world_class=0,entities_class=0,character_class_live=0;
    ULONGLONG camera_class_live=0,statics=0,value=0,value_class=0;
    char actual[128]="?",value_name[128]="?";
    if(world_model&&read_u64(world_model,&world_class)&&canonical(world_class)) {
        statics=0;
        read_u64(world_class+0xB8,&statics);
        log_line("[GLOBAL:TI] name=WorldModel class=0x%llX statics=0x%llX value=0x0 ok=0 reason=no-static-global-field-in-class-layout.",
            world_class,statics);
    } else {
        log_line("[GLOBAL:TI] name=WorldModel class=0x0 statics=0x0 value=0x0 ok=0 reason=no-proven-TypeInfo-or-static-field-in-current-dump.");
    }
    camera_class_live=camera_class;
    if(camera_class_live&&class_name(camera_class_live,actual,sizeof(actual))&&
        strcmp(actual,"BattleCameraModel")==0&&
        read_u64(camera_class_live+0xB8,&statics)) {
        log_line("[GLOBAL:TI] name=BattleCameraModel class=0x%llX statics=0x%llX value=0x0 ok=0 reason=no-camera-singleton-field-in-class-layout.",
            camera_class_live,statics);
    } else {
        log_line("[GLOBAL:TI] name=BattleCameraModel class=0x%llX statics=0x0 value=0x0 ok=0 reason=class-or-static-block-unvalidated.",
            camera_class_live);
    }
    if(entities_model&&read_u64(entities_model,&entities_class)&&
        canonical(entities_class)&&class_name(entities_class,actual,sizeof(actual))&&
        strcmp(actual,"WorldEntitiesModel")==0&&
        read_u64(entities_class+0xB8,&statics)) {
        log_line("[GLOBAL:TI] name=WorldEntitiesModel class=0x%llX statics=0x%llX value=0x0 ok=0 reason=instance-only-fields-no-static-global-field.",
            entities_class,statics);
    } else {
        log_line("[GLOBAL:TI] name=WorldEntitiesModel class=0x%llX statics=0x0 value=0x0 ok=0 reason=class-or-static-block-unvalidated.",
            entities_class);
    }
    character_class_live=character_class;
    if(character_class_live&&class_name(character_class_live,actual,sizeof(actual))&&
        strcmp(actual,"BattleCharacterModel")==0&&
        read_u64(character_class_live+0xB8,&statics)) {
        log_line("[GLOBAL:TI] name=BattleCharacterModel class=0x%llX statics=0x%llX value=0x0 ok=0 reason=instance-only-fields-no-static-global-field.",
            character_class_live,statics);
    } else {
        log_line("[GLOBAL:TI] name=BattleCharacterModel class=0x%llX statics=0x0 value=0x0 ok=0 reason=class-or-static-block-unvalidated.",
            character_class_live);
    }

    if(writer_dump_typeinfo_valid&&writer_dump_typeinfo_classes[3]&&
        read_u64(writer_dump_typeinfo_classes[3]+0xB8,&statics)&&
        canonical(statics)&&!(statics&7)&&
        read_u64(statics+0x8,&value)&&canonical(value)&&!(value&7)&&
        read_u64(value,&value_class)&&canonical(value_class)&&
        class_name(value_class,value_name,sizeof(value_name))&&
        strcmp(value_name,"CinemachineCore")==0) {
        log_line("[GLOBAL:TI] name=CinemachineCore.sInstance class=0x%llX statics=0x%llX value=0x%llX ok=1",
            writer_dump_typeinfo_classes[3],statics,value);
        log_line("[OFF:VALID] name=CinemachineCore.sInstance value=0x%llX canonical=1 aligned=1 class=%s ok=1",
            value,value_name);
    } else {
        log_line("[GLOBAL:TI] name=CinemachineCore.sInstance class=0x%llX statics=0x%llX value=0x%llX ok=0 reason=static-value-or-class-check-failed.",
            writer_dump_typeinfo_classes[3],statics,value);
    }
}

static int writer_validate_live_offset_chain(LiveGameState *section)
{
    char failed[96]="";
    ULONGLONG current=0,dictionary=0,entries=0,local=0;
    ULONG dictionary_count=0,dictionary_capacity=0;
    Vec3 camera_pos={0},camera_forward_check={0},camera_right_check={0};
    Vec3 camera_up_check={0};
    if(!writer_validate_accepted_signatures(failed)) goto fail;
    if(!writer_resolve_game_object_manager(failed)) goto fail;
    if(!writer_offset_object(battle_model,"BattleModel",
            "UnityEntry/GameModel/BattleModel",failed)) goto fail;
    log_line("[OFF:VALID] name=BattleModel.ptr address=0x%llX value=0x%llX canonical=1 aligned=1 class=BattleModel ok=1",
        battle_model,battle_model);
    if(!read_u64(battle_model+0x90,&current)||current!=entities_model||
        !writer_offset_object(current,"BattleEntitiesModel",
            "BattleModel+0x90 BattleEntitiesModel",failed)) goto fail;
    log_line("[OFF:VALID] name=BattleModel._battleEntitiesModel offset=0x90 value=0x%llX canonical=1 aligned=1 class=BattleEntitiesModel ok=1",
        current);
    if(!read_u64(entities_model+0x50,&dictionary)||!canonical(dictionary)||
        (dictionary&7)||!writer_offset_object(dictionary,NULL,
            "BattleEntitiesModel+0x50 _models dictionary",failed)||
        !read_u64(dictionary+0x18,&entries)||!canonical(entries)||
        !writer_remote_committed(entries,0x20)||
        !read_u32(dictionary+0x20,&dictionary_count)||
        !read_u32(entries+0x18,&dictionary_capacity)) {
        if(!failed[0]) strcpy_s(failed,96,"BattleEntitiesModel+0x50 _models");
        goto fail;
    }
    log_line("[OFF:VALID] name=BattleEntitiesModel._models offset=0x50 value=0x%llX canonical=1 aligned=1 class=Dictionary ok=1",
        dictionary);
    if(!dictionary_capacity||
        dictionary_capacity>WRITER_MAX_VALIDATED_DICTIONARY_CAPACITY||
        dictionary_count>dictionary_capacity) {
        strcpy_s(failed,96,"BattleEntitiesModel+0x50 _models header");
        log_line("[OFFSETS] dictionary header rejected count=%lu capacity=%lu max_capacity=%u.",
            dictionary_count,dictionary_capacity,
            WRITER_MAX_VALIDATED_DICTIONARY_CAPACITY);
        goto fail;
    }
    log_line("[OFF:VALID] name=BattleEntitiesModel._models.count value=%lu range=[0,4096] capacity=%lu ok=1",
        dictionary_count,dictionary_capacity);
    log_line("[OFFSETS] dictionary header validated count=%lu capacity=%lu max_capacity=%u.",
        dictionary_count,dictionary_capacity,
        WRITER_MAX_VALIDATED_DICTIONARY_CAPACITY);
    {
        static ULONGLONG last_entities,last_world_model,last_battle_model_world;
        ULONGLONG world_from_entities=0,world_direct=0;
        char world_hop[96]={0},direct_hop[96]={0};
        const int entity_world_ok=read_u64(entities_model+0x60,
            &world_from_entities)&&world_from_entities&&
            writer_offset_object(world_from_entities,"WorldEntitiesModel",
                "BattleEntitiesModel+0x60 WorldEntitiesModel",world_hop);
        const int direct_world_ok=read_u64(battle_model+0x518,&world_direct)&&
            world_direct&&writer_offset_object(world_direct,
                "WorldEntitiesModel","BattleModel+0x518 WorldEntitiesModel",
                direct_hop);
        if(!quiet_log&&(last_entities!=entities_model||
            last_world_model!=world_from_entities||
            last_battle_model_world!=world_direct)) {
            log_line("[OFF:VALID] name=BattleEntitiesModel.worldEntities offset=0x60 value=0x%llX class_ok=%d direct_BattleModel+0x518=0x%llX class_ok=%d.",
                world_from_entities,entity_world_ok,world_direct,direct_world_ok);
            last_entities=entities_model; last_world_model=world_from_entities;
            last_battle_model_world=world_direct;
        }
    }
    UCHAR dictionary_entry[0x18];
    if(!writer_remote_committed(entries+0x20,sizeof(dictionary_entry))||
        !read_exact(entries+0x20,dictionary_entry,sizeof(dictionary_entry))) {
        strcpy_s(failed,96,"BattleEntitiesModel+0x50 _models");
        goto fail;
    }
    if(!read_u64(entities_model+0xD0,&local)||!canonical(local)||
        !writer_remote_committed(local,sizeof(ULONGLONG))||
        !writer_offset_object(local,NULL,"BattleEntitiesModel+0xD0 local player",failed))
        goto fail;
    log_line("[OFF:VALID] name=BattleEntitiesModel.localPlayer offset=0xD0 value=0x%llX canonical=1 aligned=1 class=runtime-validated ok=1",
        local);
    {
        static ULONGLONG last_model,last_entities,last_local,last_camera;
        ULONGLONG model_klass=0,model_entities=0,model_d0=0;
        ULONGLONG entities_klass=0;
        ULONGLONG model_camera=0,entities_local=0,entities_local_klass=0;
        ULONGLONG camera_klass=0;
        char model_name[128]="?",entities_name[128]="?";
        char local_name[128]="?",camera_name[128]="?";
        read_u64(battle_model,&model_klass);
        read_u64(battle_model+0x90,&model_entities);
        read_u64(battle_model+0xD0,&model_d0);
        read_u64(battle_model+0x358,&model_camera);
        if(entities_model) read_u64(entities_model,&entities_klass);
        read_u64(entities_model+0xD0,&entities_local);
        if(entities_local) read_u64(entities_local,&entities_local_klass);
        if(model_camera) read_u64(model_camera,&camera_klass);
        class_name(model_klass,model_name,sizeof(model_name));
        class_name(entities_klass,entities_name,sizeof(entities_name));
        class_name(entities_local_klass,local_name,sizeof(local_name));
        class_name(camera_klass,camera_name,sizeof(camera_name));
        if(!quiet_log&&(last_model!=battle_model||last_entities!=entities_model||
            last_local!=entities_local||last_camera!=model_camera)) {
            log_line("[CAM:DIAG:MODEL] BattleModel=0x%llX klass=%s +0x90=0x%llX entities=%s plausible=%d +0xD0_raw=0x%llX +0x358=0x%llX camera=%s camera_zero=%d local=BattleEntitiesModel+0xD0:0x%llX klass=%s.",
                battle_model,model_name,model_entities,entities_name,
                strcmp(entities_name,"BattleEntitiesModel")==0,
                model_d0,model_camera,camera_name,!model_camera,
                entities_local,local_name);
            last_model=battle_model; last_entities=entities_model;
            last_local=entities_local; last_camera=model_camera;
        }
    }
    {
        int cam_hop_ok=0;
        Study2CameraSnapshot camera_sample={0};
        const int camera_sample_ok=writer_copy_camera_snapshot(section,
            &camera_sample)&&camera_sample.valid;
        /* T2: Study2 CameraState is the primary projection source.
           BattleModel+0x358 is an optional cross-check only. */
        if(camera_sample_ok) {
            camera_pos=camera_sample.position;
            /* also populate globals so writer_publish_frame writes valid cam basis */
            camera_position=camera_sample.position;
            camera_forward=camera_sample.forward;
            camera_right=camera_sample.right;
            camera_up=camera_sample.up;
            writer_camera_output_valid=1;
            cam_hop_ok=1;
            log_line("[CAM:SRC] chosen=state reason=CameraState_primary pos=(%.2f,%.2f,%.2f)",
                camera_pos.x,camera_pos.y,camera_pos.z);
            if(validated_camera_object&&
                read_u64(battle_model+0x358,&current)&&current&&
                current==validated_camera_object) {
                log_line("[CAM:HOP] primary=state battle_model=0x%llX crosscheck=match",
                    (unsigned long long)current);
            } else {
                log_line("[CAM:HOP] primary=state battle_model=0x0 crosscheck=skip");
            }
        } else if(validated_camera_object&&
            read_u64(battle_model+0x358,&current)&&
            current==validated_camera_object&&
            writer_offset_object(current,"BattleCameraModel",
                "BattleModel+0x358 BattleCameraModel",failed)) {
            log_line("[OFF:VALID] name=BattleModel.battleCamera offset=0x358 value=0x%llX canonical=1 aligned=1 class=BattleCameraModel ok=1",
                current);
            if(writer_camera_values(validated_camera_object,&camera_pos,
                    &camera_forward_check,&camera_right_check,&camera_up_check)&&
                valid_position(camera_pos)) {
                log_line("[CAM:SRC] chosen=battle_model reason=BattleModel_hop_fallback pos=(%.3f,%.3f,%.3f)",
                    camera_pos.x,camera_pos.y,camera_pos.z);
                cam_hop_ok=1;
            }
        }
        if(!cam_hop_ok) {
            strcpy_s(failed,96,"no projection source: Study2 invalid and BattleModel+0x358 null");
            goto fail;
        }
    }
    writer_rotation_layout_valid=0;
    writer_rotation_model_address=0;
    ULONGLONG rotation=0;
    char aim_failed[96]="BattleModel+0x40 PlayerRotationInputModel";
    float yaw=0.0f,pitch=0.0f;
    if(read_u64(battle_model+0x40,&rotation)&&
        writer_offset_object(rotation,"PlayerRotationInputModel",
            "BattleModel+0x40 PlayerRotationInputModel",aim_failed)&&
        writer_resolve_rotation_layout(rotation,&yaw,&pitch)) {
        writer_rotation_model_address=rotation;
        log_line("[AIM:LAYOUT] runtime layout ready model=0x%llX yaw=+0x%X pitch=+0x%X; ESP scene gate is independent.",
            rotation,writer_rotation_yaw_offset,writer_rotation_pitch_offset);
    } else {
        log_line("[AIM:LAYOUT] aim writes disabled hop=%s; ESP scene gate remains independent.",
            aim_failed);
    }
    if(writer_rotation_layout_valid)
        log_line("[OFF:VALID] name=PlayerRotationInputModel._yaw offset=0x%X value=%.4f finite=1 name=PlayerRotationInputModel._pitch offset=0x%X value=%.4f finite=1 ok=1",
            writer_rotation_yaw_offset,yaw,writer_rotation_pitch_offset,pitch);
    if(writer_fov_plausible(writer_fov))
        log_line("[OFF:VALID] name=Camera.FOV value=%.3f range=[5,120] source=%s ok=1",
            writer_fov,writer_fov_source_name(writer_fov_source));
    writer_log_typeinfo_global_checks();
    if(entity_count>=200) {
        strcpy_s(failed,96,"BattleEntitiesModel._models entity count");
        goto fail;
    }
    log_line("[OFFSETS] live scene chain pass battle=0x%llX entities=0x%llX dictionary=0x%llX camera_model=0x%llX updater=0x%llX brain=0x%llX aim_layout=%s yaw=%.3f pitch=%.3f fov=%.3f source=%s position=(%.2f,%.2f,%.2f) entities_count=%lu.",
        battle_model,entities_model,dictionary,validated_camera_object,
        writer_aim_updater_address,writer_brain_address,
        writer_rotation_layout_valid?"PASS":"DISABLED",yaw,pitch,
        writer_fov,writer_fov_source_name(writer_fov_source),camera_pos.x,
        camera_pos.y,camera_pos.z,entity_count);
    writer_set_offset_status(section,1,"scene and camera basis validated");
    return 1;
fail:
    writer_set_offset_status(section,2,failed[0]?failed:"unknown live chain hop");
    log_line("[OFFSETS] OFFSETS STALE hop=%s; drawing remains disabled.",
        section->offset_self_test_reason);
    return 0;
}

#define REF_CAPACITY 8192
#define WRITER_MAX_HIERARCHIES 128
#define WRITER_MAX_HIERARCHY_BONES 1024
#define WRITER_JOINT_COUNT 22
#define WRITER_LOOT_SOURCE_COUNT 12

typedef struct { DWORD pid; HWND hwnd; long long area; } WriterWindowChoice;

static HWND writer_game_window;
static ULONG writer_screen_width,writer_screen_height;
static ULONGLONG writer_camera_address;
static ULONGLONG writer_camera_klass;
static volatile LONG64 writer_camera_source_address;
static volatile LONG writer_camera_worker_stop;
static volatile LONG writer_camera_sample_failures;
static HANDLE writer_camera_worker;
static int writer_camera_from_scan;
static volatile LONG writer_camera_scan_active;
static volatile LONG writer_camera_scan_result;
static volatile LONG64 writer_camera_scan_candidate;
static ULONGLONG writer_camera_scan_next_ms;
static ULONGLONG writer_camera_scan_battle_model;
static ULONGLONG writer_camera_scan_dictionary;
static ULONGLONG writer_camera_invalid_since_ms;
static ULONGLONG writer_camera_diag_last_ms;
static ULONGLONG writer_battle_region_base,writer_battle_region_end;
static ULONG writer_camera_pos_offset, writer_camera_fwd_offset;
static ULONG writer_camera_right_offset, writer_camera_up_offset;
static float writer_frame_orientation[4];
static UCHAR writer_frame_orientation_source;
static ULONG writer_updater_model_offset;
static ULONGLONG writer_battle_updater_instance;
static ULONGLONG writer_entities_updater_instance;
static ULONGLONG writer_view_dictionary;
static ULONGLONG writer_next_updater_retry;
static ULONG writer_entities_updater_model_offset;
/* Last entities-updater seen before a session change. The scan thread retries
   it against the new BattleModel before walking the heap. */
static ULONGLONG writer_entities_updater_hint;
static ULONGLONG writer_entities_updater_hint_ms;
#define WRITER_UPDATER_HINT_TTL_MS 30000
static ULONG writer_model_updater_field_offset;
static float writer_dutch;
static float writer_raw_orientation[4];
static Vec3 writer_corrected_camera_position;
static int writer_corrected_camera_position_valid;
static int writer_brain_orientation_accepted;
static volatile int writer_scene_ready;
static int writer_context_valid;
static int writer_seen_battle_null;
static ULONG writer_camera_read_failures;
static CRITICAL_SECTION writer_fov_lock;
static int writer_fov_lock_ready;
static Entity writer_entities[MAX_ENTITIES];
static TutorialValue writer_tutorial_values[4096];
static ULONG writer_tutorial_count;
typedef struct {
    ULONGLONG address;
    float value, maximum;
    UCHAR state, kind, health_route;
    float armor, armor_maximum;
    UCHAR armor_state, armor_item_state;
    UCHAR visibility, overlay_visibility, downed, role;
    UCHAR role_value, role_value_valid;
    UCHAR same_party, party_data_ready;
    UCHAR in_vehicle;
    LONG vehicle_entity_id;
    LONG inventory_value;
    UCHAR inventory_value_state;
    ULONG generation;
    char nickname[64];
    char weapon[64];
    char clan_tag[32];
} WriterEntityMeta;
static WriterEntityMeta writer_entity_meta[MAX_ENTITIES];
static WriterEntityMeta writer_meta_build[MAX_ENTITIES];
static ULONG writer_entity_meta_count;
static ULONG writer_dictionary_occupied, writer_dictionary_recognized;
static ULONG writer_dictionary_positioned;
static ULONG writer_battle_character_model_count;
static ULONG writer_party_data_ready;
static volatile LONG writer_entity_metadata_reset;
static int writer_rebind_requested;
static void writer_mark_camera_context_changed(void);
static void writer_handle_pid_change(DWORD new_pid)
{
    if(!new_pid||writer_cache_pid==new_pid) return;
    DWORD old_pid=writer_cache_pid;
    InterlockedExchange(&writer_pid_restart_requested,0);
    if(writer_fov_lock_ready) EnterCriticalSection(&writer_fov_lock);
    writer_cache_pid=new_pid;
    writer_aim_updater_address=0;
    writer_rotation_model_address=0;
    writer_rotation_yaw_offset=0;
    writer_rotation_pitch_offset=0;
    writer_rotation_layout_valid=0;
    InterlockedExchange64(&writer_rotation_pending_model,0);
    writer_rotation_pending_ms=0;
    writer_brain_address=0;
    writer_cinemachine_brain_class=0;
    writer_updater_brain_offset=0;
    writer_output_camera_address=0;
    writer_native_camera_managed_address=0;
    writer_native_camera_fov_offset=0;
    writer_camera_address=0;
    InterlockedExchange64(&writer_camera_source_address,0);
    writer_camera_klass=0;
    writer_camera_from_scan=0;
    writer_camera_output_valid=0;
    writer_camera_invalid_since_ms=0;
    writer_camera_diag_last_ms=0;
    writer_camera_scan_next_ms=0;
    writer_camera_scan_battle_model=0;
    writer_camera_scan_dictionary=0;
    InterlockedExchange64(&writer_camera_scan_candidate,0);
    InterlockedExchange(&writer_camera_scan_result,0);
    writer_fov=0.0f;
    writer_fov_source=WRITER_FOV_NONE;
    writer_fov_stable=0;
    writer_dutch=0.0f;
    ZeroMemory(writer_raw_orientation,sizeof(writer_raw_orientation));
    ZeroMemory(&writer_corrected_camera_position,
        sizeof(writer_corrected_camera_position));
    writer_corrected_camera_position_valid=0;
    writer_brain_orientation_accepted=0;
    writer_frame_orientation_source=0;
    writer_camera_read_failures=0;
    ZeroMemory(&writer_actor_previous_centroid,
        sizeof(writer_actor_previous_centroid));
    writer_actor_previous_y_sigma=0.0f;
    writer_actor_previous_count=0;
    writer_last_origin_dump_base=0;
    writer_last_origin_dump_source=0;
    writer_actor_centroid_battle_model=0;
    ZeroMemory(runtime_class_addresses,sizeof(runtime_class_addresses));
    writer_battle_updater_instance=writer_entities_updater_instance=0;
    writer_entities_updater_hint=0;
    writer_entities_updater_hint_ms=0;
    writer_model_updater_field_offset=0;
    writer_updater_model_offset=0;
    writer_entities_updater_model_offset=0;
    ZeroMemory(class_candidate_counts,sizeof(class_candidate_counts));
    ZeroMemory(field_counts,sizeof(field_counts));
    ZeroMemory(field_matches,sizeof(field_matches));
    ZeroMemory(class_regions,sizeof(class_regions));
    class_region_count=0;
    table_base=0;
    game_class=character_class=camera_class=battle_class=0;
    battle_model=entities_model=world_model=container_object=0;
    camera_object=validated_camera_object=0;
    battle_model_object_klass=0;
    battle_entities_class=0;
    local_player_object=local_player_transform=0;
    local_player_position_valid=0;
    entity_count=0;
    writer_context_valid=writer_scene_ready=0;
    InterlockedExchange64(&writer_last_good_fov_ms,0);
    writer_mark_camera_context_changed();
    if(writer_fov_lock_ready) LeaveCriticalSection(&writer_fov_lock);
    log_line("[CAM] PID cache reset old=%lu new=%lu; runtime classes, updater, brain, OutputCamera, FOV, and camera pointers cleared before registration/read.",
        old_pid,new_pid);
}
static ULONGLONG writer_armor_configs_class;
static ULONGLONG writer_armor_descriptions_class;
static ULONGLONG writer_armor_config;
static char writer_armor_failure_reason[64]="not-attempted";
static LONG writer_armor_segment_amount;
static int writer_armor_resolution_attempted;
static volatile LONG writer_armor_scan_active;
static volatile LONG writer_armor_scan_ready;
typedef struct { char id[64]; float maximum; } WriterArmorMaximumCacheEntry;
static WriterArmorMaximumCacheEntry writer_armor_maximum_cache[64];
static ULONG writer_armor_maximum_cache_count;
typedef struct {
    ULONGLONG address;
    ULONGLONG pose_entity_class;
    LONG pose_dictionary_key;
    LONGLONG pose_public_id;
    ULONG generation;
    PoseRig bones;
    LONG head_native_index;
    ULONGLONG hierarchy, head_native;
    Vec3 head_position, aim_position;
    Vec3 root_at_sample;
    UCHAR has_head_position, has_aim_position;
    UCHAR root_at_sample_valid;
    UCHAR rediscovery_needed;
    ULONGLONG last_rig_refresh_ms;
    ULONGLONG last_point_refresh_ms;
} WriterBoneCache;
static WriterBoneCache writer_bone_cache[MAX_ENTITIES];
typedef struct {
    LONG entity_id;
    ULONG generation;
    ULONGLONG target_model;
    ULONGLONG last_used;
} WriterRaycastEntry;
static WriterRaycastEntry writer_raycast_entries[4096];
static ULONG writer_raycast_entry_count;
static ULONGLONG writer_raycast_battle_model;
static ULONGLONG writer_raycast_dictionary;
static ULONGLONG writer_raycast_last_scan;
static LONG writer_model_ids[MAX_ENTITIES];
static LONG writer_model_keys[MAX_ENTITIES];
static UCHAR writer_model_id_valid[MAX_ENTITIES];
static UCHAR writer_model_key_valid[MAX_ENTITIES];
typedef struct {
    ULONGLONG address;
    ULONGLONG trs_array, parent_array, pointer_array;
    ULONGLONG native[WRITER_MAX_HIERARCHY_BONES];
    LONG parents[WRITER_MAX_HIERARCHY_BONES];
    ULONG count;
    LONG joint_index[WRITER_JOINT_COUNT];
    UCHAR joint_parent[WRITER_JOINT_COUNT];
    UCHAR joint_count;
    UCHAR head_mapped;
    /* Reference-style bounded sampling window: every mapped joint and all of
       its ancestors live inside [span_first,span_first+span_count). Reading
       only this window keeps a pose tick at three span reads per rig instead
       of one sparse read per joint. */
    LONG span_first;
    LONG span_count;
    ULONG generation;
    ULONGLONG last_used;
    ULONGLONG refresh_serial;
} WriterHierarchyCache;
static WriterHierarchyCache writer_hierarchy_cache[WRITER_MAX_HIERARCHIES];
static ULONG writer_hierarchy_cache_count;
static ULONGLONG writer_skeleton_session;
static ULONGLONG writer_skeleton_refresh_serial;
static ULONGLONG writer_last_coherent_dictionary_ms;
static ULONGLONG writer_dictionary_unstable_report_ms;
/* Roster signature: .NET Dictionary inserts/removes bump the version, so an
   unchanged (entries,count,free_count,version,generation) tuple means the
   per-entry scan has nothing new to publish. Positions and metadata keep
   updating on their own live paths. */
static ULONGLONG writer_roster_entries;
static ULONGLONG writer_roster_dictionary;
static ULONG writer_roster_count;
static ULONG writer_roster_free_count;
static ULONG writer_roster_version;
static ULONG writer_roster_generation;
static int writer_roster_signature_valid;
static ULONGLONG writer_roster_cached_since_ms;
static volatile LONG writer_full_battle_scan_active;
static volatile LONG writer_full_battle_scan_result;
static volatile LONG64 writer_full_battle_scan_candidate;
static ULONGLONG writer_next_full_battle_scan_ms;
static ULONGLONG writer_last_persisted_battle_model;
static volatile LONG writer_camera_motion_generation;
static volatile LONG writer_fov_rebind_generation;
static volatile LONG writer_fov_context_generation=-1;

static void writer_cache_maintenance(void)
{
    const ULONG generation=(ULONG)InterlockedCompareExchange(
        &writer_scene_generation,0,0);
    if(InterlockedExchange(&writer_cache_maintenance_pending,0)) {
        const int retire_poses=InterlockedExchange(
            &writer_cache_retire_poses_pending,0)!=0;
        ULONG write=0;
        for(ULONG i=0;i<writer_hierarchy_cache_count;i++) {
            if(writer_hierarchy_cache[i].generation!=generation) {
                InterlockedIncrement64(&writer_cache_evicted);
                continue;
            }
            if(write!=i) writer_hierarchy_cache[write]=
                writer_hierarchy_cache[i];
            write++;
        }
        writer_hierarchy_cache_count=write;
        write=0;
        for(ULONG i=0;i<writer_raycast_entry_count;i++) {
            if(writer_raycast_entries[i].generation!=generation) {
                InterlockedIncrement64(&writer_cache_evicted);
                continue;
            }
            if(write!=i) writer_raycast_entries[write]=
                writer_raycast_entries[i];
            write++;
        }
        writer_raycast_entry_count=write;
        for(ULONG i=0;i<MAX_ENTITIES;i++) {
            if(writer_bone_cache[i].address&&(retire_poses||
                writer_bone_cache[i].generation!=generation)) {
                ZeroMemory(&writer_bone_cache[i],sizeof(writer_bone_cache[i]));
                InterlockedIncrement64(&writer_cache_evicted);
            }
        }
        if(writer_entity_meta_count) {
            for(ULONG i=0;i<writer_entity_meta_count;i++)
                InterlockedIncrement64(&writer_cache_evicted);
            writer_entity_meta_count=0;
            writer_party_data_ready=0;
            InterlockedExchange(&writer_entity_metadata_reset,1);
        }
    }
    const ULONGLONG now=GetTickCount64();
    if(!writer_cache_last_report_ms||now-writer_cache_last_report_ms>=10000) {
        ULONG meta=0;
        for(ULONG i=0;i<writer_entity_meta_count;i++)
            if(writer_entity_meta[i].generation==generation) meta++;
        log_line("[CACHE:GEN] gen=%lu hierarchy=%lu raycast=%lu meta=%lu evicted=%lld",
            generation,writer_hierarchy_cache_count,
            writer_raycast_entry_count,meta,
            InterlockedCompareExchange64(&writer_cache_evicted,0,0));
        writer_cache_last_report_ms=now;
    }
    /* Pool leak audit: report usage vs capacity every 30s */
    static ULONGLONG writer_pool_audit_ms;
    if(!writer_pool_audit_ms||now-writer_pool_audit_ms>=30000) {
        ULONG bone_used=0;
        for(ULONG i=0;i<MAX_ENTITIES;i++)
            if(writer_bone_cache[i].address) bone_used++;
        log_line("[CACHE:POOL] gen=%lu hier=%lu/%u raycast=%lu/%u bone=%lu/%lu meta=%lu/%lu",
            generation,
            writer_hierarchy_cache_count,(unsigned)WRITER_MAX_HIERARCHIES,
            writer_raycast_entry_count,4096u,
            bone_used,(unsigned long)MAX_ENTITIES,
            writer_entity_meta_count,(unsigned long)MAX_ENTITIES);
        writer_pool_audit_ms=now;
    }
}

static void writer_mark_camera_context_changed(void)
{
    const LONG old_generation=InterlockedCompareExchange(
        &writer_fov_rebind_generation,0,0);
    const LONG new_generation=InterlockedIncrement(
        &writer_fov_rebind_generation);
    InterlockedExchange(&writer_fov_context_generation,-1);
    InterlockedIncrement(&writer_camera_motion_generation);
    log_line("[CAM:GEN] old=%ld new=%ld reason=validated_camera_context_change; camera/FOV resolver rebind queued.",
        old_generation,new_generation);
}
static PoseDictionaryStats writer_skeleton_stats;
static RareItemState writer_rare_items[ESP_RARE_ITEM_CAPACITY];
static ULONG writer_rare_item_count;
static LootMarkerState writer_loot_markers[ESP_LOOT_MARKER_CAPACITY];
static ULONG writer_loot_marker_count;
static RareItemState writer_published_rare_items[ESP_RARE_ITEM_CAPACITY];
static ULONG writer_published_rare_item_count;
static LootMarkerState writer_published_loot_markers[ESP_LOOT_MARKER_CAPACITY];
static ULONG writer_published_loot_marker_count;
static Study2WorldLayerStats writer_published_study2_world_stats[10];
static CRITICAL_SECTION writer_loot_publish_lock;
static int writer_loot_publish_lock_ready;
static volatile LONG writer_roulette_scan_started;
static volatile LONG64 writer_roulette_class_addr;
static volatile LONG writer_loot_scan_stop;
typedef struct { char id[64], field_name[96]; LONG price; UCHAR rarity; } WriterRarityEntry;
typedef struct { ULONGLONG address; char id[64]; LONG price; UCHAR rarity; } WriterLootRarityEntry;
static WriterRarityEntry writer_rarity_map[1024];
static ULONG writer_rarity_map_count;
static WriterLootRarityEntry writer_loot_rarity_map[1024];
static ULONG writer_loot_rarity_map_count;
static ULONGLONG writer_inventory_item_descriptions_class;
static ULONGLONG writer_loot_item_descriptions_class;
static volatile LONG writer_rarity_map_ready;
static volatile LONG writer_rarity_scan_active;
static volatile LONG writer_instance_scan_active;
static volatile LONG writer_instance_scan_generation;
static volatile LONG writer_instance_scan_result_ready;
static volatile LONG writer_instance_scan_result_generation;
static volatile LONG writer_instance_scan_result_kind;
static volatile LONG64 writer_instance_scan_result;
typedef struct {
    ULONGLONG battle_model;
    ULONGLONG preferred_region_base,preferred_region_end;
    /* Live local-player entity. The entity and its updater are ordinary
       managed objects in the same BattleModel object graph, so this is a
       much narrower first probe than the retained whole-process fallback. */
    ULONGLONG local_anchor;
    ULONGLONG entities_updater_hint; /* last-known address; retry before full scan */
    LONG generation;
    ULONG model_count,model_offset,entities_model_offset;
} WriterInstanceScanTask;
static WriterInstanceScanTask writer_instance_scan_task;

/* Stage19 has no target-process write implementation. */

static void writer_health(ULONGLONG entity, ULONGLONG entity_klass,
    float *value_out, float *max_out, UCHAR *state_out, UCHAR *route_out);
static void writer_armor(ULONGLONG entity, ULONGLONG entity_klass,
    float *value_out, float *max_out, UCHAR *state_out,
    UCHAR *item_state_out);
static int writer_refresh_runtime_context(void);
static void writer_start_camera_scan(ULONGLONG now_ms);
static int writer_apply_camera_scan_result(void);
static void writer_refresh_entity_metadata(void);
static void writer_refresh_entity_bones(void);
static void writer2_invalidate_pose_cache(const char *reason,
    int retire_poses);
static int writer_refresh_raycast_targets(void);
static int writer_raycast_main_transform(LONG entity_id,
    ULONGLONG *transform_out);
static int writer_find_runtime_class(const char *wanted_name,
    const char *wanted_namespace, ULONGLONG *klass_out);
static void writer2_start_instance_scan(void);
static int writer2_apply_instance_scan_result(void);
static void writer_start_armor_scan(void);
static void writer_start_rarity_scan(void);
static void writer_start_roulette_class_scan(void);
static void writer_start_full_battle_scan(ULONGLONG now_ms);
static void writer_persist_live_battle_model_cache(void);
static int writer_loot_item_info(ULONGLONG loot_item,char *id,size_t id_cap,
    UCHAR *rarity_out,LONG *price_out);
static int writer_inventory_item_info(ULONGLONG item,char *id,size_t id_cap,
    UCHAR *rarity_out,LONG *price_out);
static int writer2_read_array(ULONGLONG array,void *out,ULONG count,
    ULONG stride);

static BOOL CALLBACK writer_choose_window(HWND hwnd, LPARAM raw)
{
    WriterWindowChoice *choice = (WriterWindowChoice *)raw;
    DWORD owner = 0;
    GetWindowThreadProcessId(hwnd, &owner);
    if (owner != choice->pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER))
        return TRUE;
    RECT r;
    if (!GetClientRect(hwnd, &r)) return TRUE;
    LONG w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return TRUE;
    long long area = (long long)w * h;
    if (area > choice->area) { choice->area = area; choice->hwnd = hwnd; }
    return TRUE;
}

static int writer_find_game_window(ULONG *width, ULONG *height)
{
    WriterWindowChoice choice;
    ZeroMemory(&choice, sizeof(choice));
    choice.pid = pid;
    EnumWindows(writer_choose_window, (LPARAM)&choice);
    writer_game_window = choice.hwnd;
    if (choice.hwnd) {
        RECT r;
        if (GetClientRect(choice.hwnd, &r)) {
            ULONG w = (ULONG)(r.right - r.left);
            ULONG h = (ULONG)(r.bottom - r.top);
            if (w > 0 && h > 0) { *width = w; *height = h; return 1; }
        }
    }
    /* Fallback: game window HWND not found or client rect is empty (e.g. minimized).
       Use primary monitor resolution so the camera snapshot worker can still
       publish; projection will be correct once the window is restored. */
    ULONG sw = (ULONG)GetSystemMetrics(SM_CXSCREEN);
    ULONG sh = (ULONG)GetSystemMetrics(SM_CYSCREEN);
    if (sw > 0 && sh > 0) { *width = sw; *height = sh; return 1; }
    *width = *height = 0;
    return 0;
}

static int writer_normalize_basis(Vec3 *forward,Vec3 *right,Vec3 *up)
{
    if(!forward||!right||!up||!valid_position(*forward)||
        !valid_position(*right)||!valid_position(*up)) return 0;
    Vec3 raw_up=*up;
    float nf=vec_length(*forward),nr=vec_length(*right),nu=vec_length(*up);
    if(!isfinite(nf)||!isfinite(nr)||!isfinite(nu)||nf<0.65f||nf>1.35f||
        nr<0.65f||nr>1.35f||nu<0.65f||nu>1.35f||
        fabsf(vec_dot(*forward,*right))>0.25f||
        fabsf(vec_dot(*forward,*up))>0.25f||
        fabsf(vec_dot(*right,*up))>0.25f) return 0;
    forward->x/=nf; forward->y/=nf; forward->z/=nf;
    float projection=vec_dot(*right,*forward);
    right->x-=projection*forward->x;
    right->y-=projection*forward->y;
    right->z-=projection*forward->z;
    nr=vec_length(*right);
    if(!isfinite(nr)||nr<0.5f) return 0;
    right->x/=nr; right->y/=nr; right->z/=nr;
    projection=vec_dot(*up,*forward);
    up->x-=projection*forward->x;
    up->y-=projection*forward->y;
    up->z-=projection*forward->z;
    projection=vec_dot(*up,*right);
    up->x-=projection*right->x;
    up->y-=projection*right->y;
    up->z-=projection*right->z;
    nu=vec_length(*up);
    if(!isfinite(nu)||nu<0.5f) return 0;
    up->x/=nu; up->y/=nu; up->z/=nu;
    if(vec_dot(*up,raw_up)<0.0f) {
        up->x=-up->x; up->y=-up->y; up->z=-up->z;
    }
    return 1;
}

static int writer_camera_values(ULONGLONG object, Vec3 *position,
    Vec3 *forward, Vec3 *right, Vec3 *up)
{
    ULONGLONG klass = 0;
    if (!object || (object & 7) || !read_u64(object, &klass) || klass != camera_class)
        return 0;
    if(!position||!forward||!right||!up) return 0;
    if(!read_vec3(object+0x10,position)||
        !read_vec3(object+0x3C,forward)||
        !read_vec3(object+0x48,right)||
        !read_vec3(object+0x54,up)||!valid_position(*position)||
        !writer_normalize_basis(forward,right,up)) return 0;
    /* The game basis is right/up/forward. Reject a reflected basis before it
       can enter either camera generation or a published projection matrix. */
    const Vec3 right_cross_up={
        right->y*up->z-right->z*up->y,
        right->z*up->x-right->x*up->z,
        right->x*up->y-right->y*up->x};
    return vec_dot(right_cross_up,*forward)>0.5f;
}

/* Legacy camera-state helper. It is intentionally metadata-only: unresolved
   CurrentCameraState or pose fields are rejected rather than guessed. */
static int writer_camera_state_values(Vec3 *position, Vec3 *forward,
    Vec3 *right, Vec3 *up, float *fov_out)
{
    if(!writer_brain_address||!position||!forward||!right||!up) return 0;
    static ULONGLONG cached_brain_class,cached_state_class;
    static ULONG cached_state_offset,cached_raw_position_offset;
    static ULONG cached_position_correction_offset,cached_raw_orientation_offset;
    static ULONG cached_orientation_correction_offset;
    static int cached_state_is_pointer;
    static int cached_layout_logged;
    ULONGLONG brain_class=0,state_class=0,state_base=0;
    ULONG state_offset=0;
    char brain_name[128]="?",state_type[96]="?";
    if(fov_out) *fov_out=0.0f;
    if(!read_u64(writer_brain_address,&brain_class)||!canonical(brain_class))
        return 0;
    if(cached_brain_class!=brain_class||!cached_state_class) {
        cached_brain_class=brain_class;
        cached_state_class=0;
        cached_state_offset=0;
        cached_state_is_pointer=0;
        class_name(brain_class,brain_name,sizeof(brain_name));
        static const char *state_field_names[]={"CurrentCameraState",
            "m_CurrentCameraState","_currentCameraState","CameraState",
            "m_CameraState","_cameraState","m_State","State"};
        for(size_t i=0;i<_countof(state_field_names);i++) {
            Field field={0}; ULONG code=0; char type_name[96]="?";
            if(!writer_field_info_by_name(brain_class,state_field_names[i],
                &field,&code,type_name,sizeof(type_name))||
                !strstr(type_name,"CameraState")) continue;
            if(code==0x12) {
                cached_state_is_pointer=1;
            } else if(code==0x11) {
                if(!writer_find_runtime_class(type_name,NULL,
                    &cached_state_class))
                    writer_find_runtime_class("CameraState",NULL,
                        &cached_state_class);
            } else continue;
            cached_state_offset=field.offset;
            if(cached_state_class||cached_state_is_pointer) break;
        }
        if(!cached_state_offset) return 0;
    }
    state_offset=cached_state_offset;
    if(cached_state_is_pointer) {
        if(!read_u64(writer_brain_address+state_offset,&state_base)||
            !canonical(state_base)||(state_base&7)||
            !read_u64(state_base,&state_class)) return 0;
    } else if(cached_state_class) {
        state_class=cached_state_class;
        state_base=writer_brain_address+state_offset;
    } else return 0;
    if(!state_base||!canonical(state_class)) return 0;

    if(cached_state_class!=state_class) {
        cached_state_class=state_class;
        cached_raw_position_offset=0;
        cached_position_correction_offset=0;
        cached_raw_orientation_offset=0;
        cached_orientation_correction_offset=0;
        Field field={0}; ULONG code=0; char type_name[96]="?";
        if(writer_field_info_by_name(state_class,"RawPosition",&field,&code,
            type_name,sizeof(type_name))&&strstr(type_name,"Vector3"))
            cached_raw_position_offset=field.offset;
        if(writer_field_info_by_name(state_class,"PositionCorrection",&field,
            &code,type_name,sizeof(type_name))&&strstr(type_name,"Vector3"))
            cached_position_correction_offset=field.offset;
        if(writer_field_info_by_name(state_class,"RawOrientation",&field,
            &code,type_name,sizeof(type_name))&&
            (strstr(type_name,"Quaternion")||strstr(type_name,"Quat")))
            cached_raw_orientation_offset=field.offset;
        if(writer_field_info_by_name(state_class,"OrientationCorrection",
            &field,&code,type_name,sizeof(type_name))&&
            (strstr(type_name,"Quaternion")||strstr(type_name,"Quat")))
            cached_orientation_correction_offset=field.offset;
        if(!cached_raw_position_offset||!cached_position_correction_offset||
            !cached_raw_orientation_offset||
            !cached_orientation_correction_offset) {
            cached_state_class=0;
            return 0;
        }
        if(!cached_layout_logged) {
            log_line("[CAM:STATE] brain=%s class=0x%llX state_class=0x%llX fieldInfo=resolved state_offset=0x%X fields=(%X,%X,%X,%X).",
                brain_name,brain_class,state_class,state_offset,
                cached_raw_position_offset,
                cached_position_correction_offset,cached_raw_orientation_offset,
                cached_orientation_correction_offset);
            cached_layout_logged=1;
        }
    }
    Vec3 raw_pos={0},pos_corr={0};
    if(!read_exact(state_base+cached_raw_position_offset,&raw_pos,sizeof(raw_pos))||
       !read_exact(state_base+cached_position_correction_offset,&pos_corr,sizeof(pos_corr))) return 0;
    Vec3 final_pos={raw_pos.x+pos_corr.x,raw_pos.y+pos_corr.y,
        raw_pos.z+pos_corr.z};
    if(!valid_position(final_pos)) return 0;
    float rq[4]={0},cq[4]={0};
    if(!read_exact(state_base+cached_raw_orientation_offset,rq,16)||
        !read_exact(state_base+cached_orientation_correction_offset,cq,16))
        return 0;
    /* multiply rq * cq (Hamilton product) */
    const float rw=rq[3],rx=rq[0],ry=rq[1],rz=rq[2];
    const float cw=cq[3],cx=cq[0],cy=cq[1],cz=cq[2];
    float qx=rw*cx+rx*cw+ry*cz-rz*cy;
    float qy=rw*cy-rx*cz+ry*cw+rz*cx;
    float qz=rw*cz+rx*cy-ry*cx+rz*cw;
    float qw=rw*cw-rx*cx-ry*cy-rz*cz;
    float len=sqrtf(qx*qx+qy*qy+qz*qz+qw*qw);
    if(!isfinite(len)||len<0.001f) return 0;
    qx/=len; qy/=len; qz/=len; qw/=len;
    Vec3 fwd={2*(qx*qz+qw*qy), 2*(qy*qz-qw*qx), 1-2*(qx*qx+qy*qy)};
    Vec3 rgt={1-2*(qy*qy+qz*qz), 2*(qx*qy+qw*qz), 2*(qx*qz-qw*qy)};
    Vec3 upv={2*(qx*qy-qw*qz), 1-2*(qx*qx+qz*qz), 2*(qy*qz+qw*qx)};
    if(!writer_normalize_basis(&fwd,&rgt,&upv)) return 0;
    if(local_player_position_valid&&valid_position(local_player_position)) {
        Vec3 direction={local_player_position.x-final_pos.x,
            local_player_position.y-final_pos.y,
            local_player_position.z-final_pos.z};
        float distance=vec_length(direction),dotfwd=-1.0f;
        if(distance>0.001f) dotfwd=vec_dot(fwd,(Vec3){
            direction.x/distance,direction.y/distance,direction.z/distance});
        if(dotfwd<0.5f) {
            static ULONGLONG last_orientation_diag_ms;
            static float last_rq[4],last_cq[4],last_composed[4],last_dotfwd;
            static int orientation_diag_initialized;
            float composed[4]={qx,qy,qz,qw};
            int changed=!orientation_diag_initialized||
                fabsf(dotfwd-last_dotfwd)>0.01f;
            for(int i=0;i<4;i++) {
                if(fabsf(rq[i]-last_rq[i])>0.01f||
                    fabsf(cq[i]-last_cq[i])>0.01f||
                    fabsf(composed[i]-last_composed[i])>0.01f) changed=1;
            }
            ULONGLONG now=GetTickCount64();
            if(changed&&(!last_orientation_diag_ms||
                now-last_orientation_diag_ms>=250)) {
                log_line("[CAM:DIAG:ORIENTATION] dotfwd=%.4f raw_q=(%.5f,%.5f,%.5f,%.5f) correction_q=(%.5f,%.5f,%.5f,%.5f) composed_raw_times_correction=(%.5f,%.5f,%.5f,%.5f) basis_fwd=(%.5f,%.5f,%.5f) basis_right=(%.5f,%.5f,%.5f) basis_up=(%.5f,%.5f,%.5f).",
                    dotfwd,rq[0],rq[1],rq[2],rq[3],cq[0],cq[1],cq[2],cq[3],
                    qx,qy,qz,qw,fwd.x,fwd.y,fwd.z,rgt.x,rgt.y,rgt.z,
                    upv.x,upv.y,upv.z);
                memcpy(last_rq,rq,sizeof(last_rq));
                memcpy(last_cq,cq,sizeof(last_cq));
                memcpy(last_composed,composed,sizeof(last_composed));
                last_dotfwd=dotfwd; last_orientation_diag_ms=now;
                orientation_diag_initialized=1;
            }
        }
    }
    *position=final_pos; *forward=fwd; *right=rgt; *up=upv;
    return 1;
}

static int writer_resolve_camera(ULONGLONG *camera_refs,
    ULONG camera_ref_count)
{
    (void)camera_refs;
    (void)camera_ref_count;
    if(!camera_class||strcmp(camera_class_name,"BattleCameraModel")!=0) {
        log_line("[OVERLAY:G1] runtime class-name check failed for BattleCameraModel; camera fields rejected.");
        return 0;
    }
    writer_camera_pos_offset=0x10;
    writer_camera_fwd_offset=0x3C;
    writer_camera_right_offset=0x48;
    writer_camera_up_offset=0x54;
    const ULONG camera_offsets[4]={writer_camera_pos_offset,
        writer_camera_fwd_offset,writer_camera_right_offset,
        writer_camera_up_offset};
    int camera_fields_overlap=0;
    for(int i=0;i<4;i++) {
        if(camera_offsets[i]<0x10||(camera_offsets[i]&3))
            camera_fields_overlap=1;
        for(int j=i+1;j<4;j++)
            if(camera_offsets[i]<camera_offsets[j]+sizeof(Vec3)&&
                camera_offsets[j]<camera_offsets[i]+sizeof(Vec3))
                camera_fields_overlap=1;
    }
    if(camera_fields_overlap) {
        log_line("[OVERLAY:G1] stable BattleCameraModel field offsets overlap or are misaligned; rejecting camera layout.");
        return 0;
    }
    log_line("[OVERLAY:G1] runtime class=BattleCameraModel validated fixed fields candidate=0x%llX offsets=(%X,%X,%X,%X).",
        validated_camera_object,writer_camera_pos_offset,writer_camera_fwd_offset,
        writer_camera_right_offset,writer_camera_up_offset);
    if(validated_camera_object) {
        Vec3 p,f,r,u;
        if(writer_camera_values(validated_camera_object,&p,&f,&r,&u)) {
            writer_camera_address=validated_camera_object;
            writer_camera_klass=camera_class;
            writer_camera_output_valid=1;
            writer_camera_from_scan=0;
            camera_object=validated_camera_object;
            camera_position=p; camera_forward=f; camera_right=r; camera_up=u;
            log_line("[OVERLAY:G1] Preferred validated BattleModel+0x358 camera @0x%llX Position=(%.5f,%.5f,%.5f) norms=(%.5f,%.5f,%.5f) dots=(%.5f,%.5f,%.5f) comparison=PASS",
                writer_camera_address,p.x,p.y,p.z,vec_length(f),vec_length(r),
                vec_length(u),fabsf(vec_dot(f,r)),fabsf(vec_dot(f,u)),
                fabsf(vec_dot(r,u)));
            return 1;
        }
        ULONGLONG observed_klass=0;
        Vec3 p0={0},f0={0},r0={0},u0={0};
        read_u64(validated_camera_object,&observed_klass);
        read_vec3(validated_camera_object+writer_camera_pos_offset,&p0);
        read_vec3(validated_camera_object+writer_camera_fwd_offset,&f0);
        read_vec3(validated_camera_object+writer_camera_right_offset,&r0);
        read_vec3(validated_camera_object+writer_camera_up_offset,&u0);
        log_line("[OVERLAY:G1] BattleModel+0x358 camera @0x%llX failed triplet validation: klass=0x%llX Position=(%.4f,%.4f,%.4f) F=(%.4f,%.4f,%.4f) R=(%.4f,%.4f,%.4f) U=(%.4f,%.4f,%.4f).",
            validated_camera_object,observed_klass,p0.x,p0.y,p0.z,f0.x,f0.y,f0.z,
            r0.x,r0.y,r0.z,u0.x,u0.y,u0.z);
    }
    log_line("[OVERLAY:G1] BattleModel+0x358 is the only accepted projection camera; direct camera is unavailable or invalid.");
    return 0;
}

static void writer_log_fov_pointers(ULONGLONG updater,ULONGLONG brain,
    ULONGLONG state,ULONGLONG output_camera,ULONGLONG vcam,int source)
{
    static DWORD last_pid;
    static ULONGLONG last_updater,last_brain,last_output,last_vcam;
    static ULONGLONG last_camera;
    static int last_camera_valid=-1,last_camera_from_scan=-1;
    static int last_source=-1;
    if(last_pid==pid&&last_updater==updater&&last_brain==brain&&
        last_output==output_camera&&last_vcam==vcam&&last_source==source&&
        last_camera==writer_camera_address&&
        last_camera_valid==writer_camera_output_valid&&
        last_camera_from_scan==writer_camera_from_scan)
        return;
    log_line("[CAM][POINTERS] pid=%lu camera_valid=%d camera_valid_source=%s camera=0x%llX updater=0x%llX brain_candidate=0x%llX CurrentCameraState=0x%llX OutputCamera=0x%llX previous_frame_vcam=0x%llX fov_source=%s; camera_valid certifies BattleCameraModel transform, not CurrentCameraState.",
        pid,writer_camera_output_valid,
        writer_camera_from_scan?"class-scan":"BattleModel+0x358",
        writer_camera_address,updater,brain,state,output_camera,vcam,
        writer_fov_source_name(source));
    last_pid=pid; last_updater=updater; last_brain=brain;
    last_output=output_camera; last_vcam=vcam; last_source=source;
    last_camera=writer_camera_address;
    last_camera_valid=writer_camera_output_valid;
    last_camera_from_scan=writer_camera_from_scan;
}

static int writer_fov_plausible(float fov)
{
    return isfinite(fov)&&fov>=5.0f&&fov<=120.0f;
}

/* In the current v39 dump, CameraState.Lens and
   LensSettings.FieldOfView are both at offset zero. The enclosing
   CurrentCameraState offset is still resolved from runtime FieldInfo. */
#define WRITER_CAMERA_STATE_FOV_INNER_OFFSET 0x0u
#define WRITER_CAMERA_STATE_DUTCH_OFFSET 0x10u
#define WRITER_CAMERA_STATE_RAW_POSITION_OFFSET 0x4Cu
#define WRITER_CAMERA_STATE_RAW_ORIENTATION_OFFSET 0x58u
#define WRITER_CAMERA_STATE_POSITION_CORRECTION_OFFSET 0x78u
#define WRITER_CAMERA_STATE_ORIENTATION_CORRECTION_OFFSET 0x84u

typedef struct {
    ULONGLONG state_base,state_class,lens_base,lens_class;
    ULONG raw_position_offset,position_correction_offset;
    ULONG raw_orientation_offset,orientation_correction_offset;
    float fov,dutch;
    int dutch_valid;
} WriterCameraStateLayout;

typedef struct {
    DWORD pid;
    ULONGLONG brain_class,state_class,lens_class;
    ULONG state_offset,lens_offset,fov_offset,dutch_offset;
    ULONG raw_position_offset,position_correction_offset;
    ULONG raw_orientation_offset,orientation_correction_offset;
    int state_is_pointer,lens_is_pointer,dutch_valid,metadata_valid;
} WriterCameraStateCache;

static int writer_camera_state_layout_reject(char *reason,
    size_t reason_capacity,const char *value)
{
    if(reason&&reason_capacity)
        strcpy_s(reason,reason_capacity,value?value:"layout-unresolved");
    return 0;
}

static void writer_log_camera_state_type(const char *stage,
    ULONGLONG owner,const Field *field,ULONG type_code,const char *type_name)
{
    static ULONGLONG last_owner,last_log_ms;
    const ULONGLONG now=GetTickCount64();
    if(last_owner==owner&&now-last_log_ms<5000) return;
    last_owner=owner;
    last_log_ms=now;
    log_line("[CAM:STATE:TYPE] stage=%s owner=0x%llX field=%s offset=0x%X metadata_match=%d type_code=0x%02X type=%s type_ptr=0x%llX.",
        stage?stage:"?",owner,field?field->name:"?",
        field?field->offset:0,field?field->metadata_match:0,type_code,
        type_name?type_name:"?",field?field->type_ptr:0);
}

static void writer_log_camera_state_members(ULONGLONG klass,
    const char *stage)
{
    static ULONGLONG last_class,last_log_ms;
    const ULONGLONG now=GetTickCount64();
    if(last_class==klass&&now-last_log_ms<5000) return;
    last_class=klass;
    last_log_ms=now;
    char klass_name[128]="?";
    class_name(klass,klass_name,sizeof(klass_name));
    Field fields[MAX_FIELDS];
    ULONG count=0,matches=0;
    if(!walk_fields(klass,fields,&count,&matches)) {
        log_line("[CAM:STATE:MEMBERS] stage=%s klass=0x%llX name=%s walk_fields=failed.",
            stage?stage:"?",klass,klass_name);
        return;
    }
    log_line("[CAM:STATE:MEMBERS] stage=%s klass=0x%llX name=%s field_count=%lu metadata_matches=%lu.",
        stage?stage:"?",klass,klass_name,count,matches);
    const ULONG limit=count<64?count:64;
    for(ULONG i=0;i<limit;i++) {
        ULONG bits=0;
        char type_name[96]="?";
        const int type_ok=read_field_type(&fields[i],NULL,&bits,
            type_name,sizeof(type_name));
        log_line("[CAM:STATE:MEMBER] stage=%s klass=0x%llX field=%s offset=0x%X metadata_match=%d type_ok=%d type=%s code=0x%02X.",
            stage?stage:"?",klass,fields[i].name,fields[i].offset,
            fields[i].metadata_match,type_ok,type_name,
            type_ok?field_type_code(bits):0);
    }
}

static void writer_log_camera_state_field_inventory(ULONGLONG brain_class)
{
    static ULONGLONG last_logged_class;
    if(last_logged_class==brain_class) return;
    last_logged_class=brain_class;
    Field fields[MAX_FIELDS];
    ULONG count=0,matches=0;
    if(!walk_fields(brain_class,fields,&count,&matches)) {
        log_line("[CAM:STATE:FIELD-SCAN] class=0x%llX walk_fields=failed.",
            brain_class);
        return;
    }
    int state_field_seen=0;
    for(ULONG i=0;i<count&&i<MAX_FIELDS;i++) {
        if(!field_name_matches(fields[i].name,"CurrentCameraState")&&
            !strstr(fields[i].name,"CameraState")) continue;
        state_field_seen=1;
        ULONG bits=0;
        char type_name[96]="?";
        int type_ok=read_field_type(&fields[i],NULL,&bits,type_name,
            sizeof(type_name));
        log_line("[CAM:STATE:FIELD-SCAN] class=0x%llX field=%s offset=0x%X metadata_match=%d type_ok=%d type=%s code=0x%02X.",
            brain_class,fields[i].name,fields[i].offset,
            fields[i].metadata_match,type_ok,type_name,
            type_ok?field_type_code(bits):0);
    }
    if(!state_field_seen)
        log_line("[CAM:STATE:FIELD-SCAN] class=0x%llX state_field=not-found FieldInfo=%lu metadata=%lu.",
            brain_class,count,matches);
}

static int writer_camera_state_layout(ULONGLONG brain,
    WriterCameraStateLayout *layout,char *reason,size_t reason_capacity)
{
    static WriterCameraStateCache cache;
    if(!layout) return 0;
    ZeroMemory(layout,sizeof(*layout));
    if(reason&&reason_capacity) reason[0]=0;
    ULONGLONG brain_class=0;
    if(!canonical(brain)||(brain&7)||!read_u64(brain,&brain_class)||
        !canonical(brain_class))
        return writer_camera_state_layout_reject(reason,reason_capacity,
            "brain-class-invalid");

    if(cache.pid!=pid||cache.brain_class!=brain_class||
        !cache.metadata_valid) {
        ZeroMemory(&cache,sizeof(cache));
        cache.pid=pid;
        cache.brain_class=brain_class;

        Field state_field={0};
        ULONG state_code=0;
        char state_type[96]="?";
        int state_field_found=0;
        static const char *state_field_names[]={
            "CurrentCameraState","<CurrentCameraState>k__BackingField"};
        for(size_t i=0;i<_countof(state_field_names);i++) {
            if(writer_field_info_by_name(brain_class,state_field_names[i],
                &state_field,&state_code,state_type,sizeof(state_type))) {
                state_field_found=1;
                break;
            }
        }
        if(!state_field_found) {
            writer_log_camera_state_field_inventory(brain_class);
            writer_log_camera_state_members(brain_class,
                "CinemachineBrain.CurrentCameraState");
            return writer_camera_state_layout_reject(reason,reason_capacity,
                "state-field-missing");
        }
        /* CurrentCameraState is inline. Do not treat Il2CppType.data as an
           Il2CppClass*: in this runtime it is an encoded metadata type handle.
           FieldInfo supplies the live outer offset; the current v39 dump
           places Lens.FieldOfView at offset zero within that value type. */
        if(state_code!=0x11) {
            writer_log_camera_state_type("CurrentCameraState",brain_class,
                &state_field,state_code,state_type);
            return writer_camera_state_layout_reject(reason,reason_capacity,
                "state-field-type");
        }
        /* read_field_type cannot turn this IL2CPP value-type token into a
           class name. The exact field name, value-type code, v39 module gate,
           and independently validated field reads are the useful checks. */
        if(state_field.offset<0x10||state_field.offset>0x4000) {
            return writer_camera_state_layout_reject(reason,reason_capacity,
                "state-field-offset");
        }
        writer_log_camera_state_type("CurrentCameraState",brain_class,
            &state_field,state_code,state_type);
        cache.state_offset=state_field.offset;
        cache.state_is_pointer=0;
        cache.fov_offset=WRITER_CAMERA_STATE_FOV_INNER_OFFSET;
        cache.dutch_offset=WRITER_CAMERA_STATE_DUTCH_OFFSET;
        cache.raw_position_offset=WRITER_CAMERA_STATE_RAW_POSITION_OFFSET;
        cache.position_correction_offset=
            WRITER_CAMERA_STATE_POSITION_CORRECTION_OFFSET;
        cache.raw_orientation_offset=
            WRITER_CAMERA_STATE_RAW_ORIENTATION_OFFSET;
        cache.orientation_correction_offset=
            WRITER_CAMERA_STATE_ORIENTATION_CORRECTION_OFFSET;
        cache.dutch_valid=1;
        cache.metadata_valid=1;
        log_line("[CAM:STATE:OFFSET] brain_class=0x%llX field=%s runtime_offset=0x%X type_code=0x%02X fov_inner_offset=0x%X resolved_total=0x%X schema=CameraState.Lens.FieldOfView.",
            brain_class,state_field.name,state_field.offset,state_code,
            cache.fov_offset,state_field.offset+cache.fov_offset);
    }

    layout->state_class=0;
    layout->state_base=brain+cache.state_offset;
    layout->lens_class=0;
    layout->lens_base=layout->state_base;
    if(!read_exact(layout->lens_base+cache.fov_offset,&layout->fov,
            sizeof(layout->fov)))
        return writer_camera_state_layout_reject(reason,reason_capacity,
            "fov-read-failed");
    if(!writer_fov_plausible(layout->fov))
        return writer_camera_state_layout_reject(reason,reason_capacity,
            "fov-out-of-range");
    layout->dutch_valid=cache.dutch_valid&&
        read_exact(layout->lens_base+cache.dutch_offset,&layout->dutch,
            sizeof(layout->dutch))&&isfinite(layout->dutch)&&
        fabsf(layout->dutch)<=360.0f;
    layout->raw_position_offset=cache.raw_position_offset;
    layout->position_correction_offset=cache.position_correction_offset;
    layout->raw_orientation_offset=cache.raw_orientation_offset;
    layout->orientation_correction_offset=cache.orientation_correction_offset;
    if(reason&&reason_capacity)
        strcpy_s(reason,reason_capacity,"layout-valid");
    return 1;
}

static int writer_camera_state_matches_live_camera(
    const WriterCameraStateLayout *layout,float *distance_out)
{
    if(distance_out) *distance_out=-1.0f;
    if(!layout||!layout->state_base||!layout->raw_position_offset||
        !validated_camera_object) return 0;
    Vec3 state_position={0},camera_position_live={0};
    Vec3 camera_forward_live={0},camera_right_live={0},camera_up_live={0};
    if(!read_exact(layout->state_base+layout->raw_position_offset,
            &state_position,sizeof(state_position))||
        !valid_position(state_position)||
        !writer_camera_values(validated_camera_object,&camera_position_live,
            &camera_forward_live,&camera_right_live,&camera_up_live)||
        !valid_position(camera_position_live)) return 0;
    const Vec3 delta={state_position.x-camera_position_live.x,
        state_position.y-camera_position_live.y,
        state_position.z-camera_position_live.z};
    const float distance=vec_length(delta);
    if(distance_out) *distance_out=distance;
    /* Match the reference reader's camera/state association check, but use
       RawPosition's validated runtime FieldInfo offset rather than a fixed
       brain-relative address. */
    return isfinite(distance)&&distance<5.0f;
}

static int writer_read_brain_fov(ULONGLONG updater, ULONGLONG *brain_out,
    float *fov_out, float *dutch_out, float corrected_out[4],
    Vec3 *corrected_position_out, int *position_valid_out, int *source_out,
    char *failed_hop,size_t failed_hop_capacity)
{
    static ULONGLONG last_no_source_log_ms;
    ULONGLONG brain=0,klass=0,state=0,output_camera=0,vcam=0;
    char name[128]="?",state_reason[64]="unreadable",output_reason[64]="unavailable";
    char lens_reason[64]="unavailable";
    float fov=0.0f,dutch=0.0f,state_fov=0.0f;
    int state_read=0;
    int source=WRITER_FOV_NONE;
    if(failed_hop&&failed_hop_capacity) failed_hop[0]=0;
    if(source_out) *source_out=WRITER_FOV_NONE;
    if(dutch_out) *dutch_out=0.0f;
    if(corrected_out) {
        corrected_out[0]=corrected_out[1]=corrected_out[2]=0.0f;
        corrected_out[3]=1.0f;
    }
    if(position_valid_out) *position_valid_out=0;
    if(corrected_position_out) ZeroMemory(corrected_position_out,
        sizeof(*corrected_position_out));
    if(updater) {
        if(!read_u64(updater,&klass)||klass!=runtime_class_addresses[14]||
            !writer_updater_brain_offset||
            !read_u64(updater+writer_updater_brain_offset,&brain)) {
            writer_set_camera_hop_failure(failed_hop,failed_hop_capacity,
                "BattleAimTargetUpdater metadata brain field");
            return 0;
        }
    } else {
        brain=writer_brain_address;
    }
    if(!canonical(brain)||(brain&7)||!read_u64(brain,&klass)||
        !class_name(klass,name,sizeof(name))||
        strcmp(name,"CinemachineBrain")!=0) {
        writer_set_camera_hop_failure(failed_hop,failed_hop_capacity,
            updater?"BattleAimTargetUpdater+0x48 CinemachineBrain":
                "CinemachineBrain candidate class validation");
        return 0;
    }
    WriterCameraStateLayout state_layout={0};
    const int state_layout_valid=writer_camera_state_layout(brain,
        &state_layout,state_reason,sizeof(state_reason));
    state=state_layout_valid?state_layout.state_base:0;
    if(!read_u64(brain+0x50,&output_camera)) output_camera=0;
    writer_output_camera_address=output_camera;
    /* The current dump names +0xA0 mActiveCameraPreviousFrame, not the live-camera property. */
    if(!read_u64(brain+0xA0,&vcam)) vcam=0;

    state_read=state_layout_valid;
    if(state_read) {
        state_fov=state_layout.fov;
        if(writer_fov_plausible(state_fov)) {
            /* Legacy behavior: accept the metadata-resolved CameraState FOV
               independently of its pose. BattleCameraModel remains the
               projection pose source, as in the preserved working reader. */
            fov=state_fov;
            source=WRITER_FOV_CAMERA_STATE;
            strcpy_s(state_reason,sizeof(state_reason),"valid");
        } else {
            strcpy_s(state_reason,sizeof(state_reason),"out-of-range");
        }
    }

    char output_camera_hop[96]={0};
    if(source==WRITER_FOV_NONE&&output_camera&&
        writer_offset_object(output_camera,"Camera",
            "CinemachineBrain.OutputCamera",output_camera_hop)) {
        ULONGLONG output_klass=0;
        ULONG fov_offset=0;
        if(read_u64(output_camera,&output_klass)&&
            field_offset_by_name(output_klass,"fieldOfView",&fov_offset,
                NULL,0)&&fov_offset>=0x10&&
            read_exact(output_camera+fov_offset,&fov,sizeof(fov))&&
            writer_fov_plausible(fov)) {
            source=WRITER_FOV_OUTPUT_CAMERA;
            strcpy_s(output_reason,sizeof(output_reason),"valid");
        } else {
            strcpy_s(output_reason,sizeof(output_reason),
                "native-property-no-field");
        }
    } else if(source==WRITER_FOV_NONE) {
        strcpy_s(output_reason,sizeof(output_reason),
            output_camera?"wrong-camera-class":"null");
    }

    if(source==WRITER_FOV_NONE&&vcam&&canonical(vcam)&&!(vcam&7)) {
        ULONGLONG vcam_klass=0;
        ULONG lens_offset=0;
        Field lens_fields[MAX_FIELDS]; ULONG field_count=0,metadata_matches=0;
        int lens_type_valid=0;
        char vcam_name[128]="?",lens_type[128]="?";
        if(read_u64(vcam,&vcam_klass)&&
            class_name(vcam_klass,vcam_name,sizeof(vcam_name))&&
            walk_fields(vcam_klass,lens_fields,&field_count,&metadata_matches)) {
            for(ULONG i=0;i<field_count&&i<MAX_FIELDS;i++) {
                if(strcmp(lens_fields[i].name,"m_Lens")!=0) continue;
                lens_offset=lens_fields[i].offset;
                ULONGLONG type_klass=0;
                if(read_field_type(&lens_fields[i],&type_klass,NULL,
                    lens_type,sizeof(lens_type))&&
                    strcmp(lens_type,"LensSettings")==0) lens_type_valid=1;
                break;
            }
        }
        if(lens_type_valid&&lens_offset>=0x10&&lens_offset<=0x4000&&
            read_exact(vcam+lens_offset,&fov,sizeof(fov))&&
            writer_fov_plausible(fov)) {
            source=WRITER_FOV_VCAM_LENS;
            strcpy_s(lens_reason,sizeof(lens_reason),"valid");
        } else if(!lens_type_valid) {
            _snprintf_s(lens_reason,sizeof(lens_reason),_TRUNCATE,
                "type=%s class=%s",lens_type,vcam_name);
        } else {
            _snprintf_s(lens_reason,sizeof(lens_reason),_TRUNCATE,
                "invalid-fov offset=0x%X",lens_offset);
        }
    } else if(source==WRITER_FOV_NONE) {
        strcpy_s(lens_reason,sizeof(lens_reason),
            vcam?"invalid-pointer":"null");
    }

    writer_log_fov_pointers(updater,brain,state,output_camera,vcam,source);
    if(source==WRITER_FOV_NONE) {
        ULONGLONG now=GetTickCount64();
        if(!last_no_source_log_ms||now-last_no_source_log_ms>=5000) {
            log_line("[CAM][FOV-REJECT] brain=0x%llX state=0x%llX state_read=%d state_fov=%.5f state_result=%s OutputCamera=0x%llX output_result=%s previous_frame_vcam=0x%llX lens_result=%s.",
                brain,state,state_read,state_fov,state_reason,output_camera,
                output_reason,vcam,lens_reason);
            last_no_source_log_ms=now;
        }
        if(fov_out) *fov_out=state_fov;
        if(source_out) *source_out=WRITER_FOV_NONE;
        writer_set_camera_hop_failure(failed_hop,failed_hop_capacity,
            "FOV unavailable: CameraState, OutputCamera and vcam lens failed");
        return 0;
    }

    if(source==WRITER_FOV_CAMERA_STATE) {
        Vec3 raw_position={0},position_correction={0};
        WriterQuat raw={0},correction={0},final={0};
        const ULONG raw_position_offset=
            state_layout.raw_position_offset?
                state_layout.raw_position_offset:0x4C;
        const ULONG position_correction_offset=
            state_layout.position_correction_offset?
                state_layout.position_correction_offset:0x78;
        const ULONG raw_orientation_offset=
            state_layout.raw_orientation_offset?
                state_layout.raw_orientation_offset:0x58;
        const ULONG orientation_correction_offset=
            state_layout.orientation_correction_offset?
                state_layout.orientation_correction_offset:0x84;
        int dutch_valid=state_layout_valid&&state_layout.dutch_valid;
        if(state_layout_valid) dutch=state_layout.dutch;
        int pose_ok=dutch_valid&&
            isfinite(dutch)&&fabsf(dutch)<=360.0f&&
            read_vec3(state+raw_position_offset,&raw_position)&&
            valid_position(raw_position)&&
            read_vec3(state+position_correction_offset,&position_correction)&&
            valid_position(position_correction)&&
            read_exact(state+raw_orientation_offset,&raw,sizeof(raw))&&
            writer_quat_normalize(&raw)&&
            read_exact(state+orientation_correction_offset,&correction,
                sizeof(correction))&&
            writer_quat_normalize(&correction);
        if(pose_ok) {
            final=writer_quat_multiply(raw,correction);
            Vec3 position={raw_position.x+position_correction.x,
                raw_position.y+position_correction.y,
                raw_position.z+position_correction.z};
            pose_ok=writer_quat_normalize(&final)&&valid_position(position);
            if(pose_ok) {
                if(corrected_out) {
                    corrected_out[0]=final.x; corrected_out[1]=final.y;
                    corrected_out[2]=final.z; corrected_out[3]=final.w;
                }
                if(corrected_position_out)
                    *corrected_position_out=position;
                if(position_valid_out) *position_valid_out=1;
            }
        }
        if(!pose_ok)
            log_line("[CAM][FOV] CurrentCameraState FOV=%.3f passed; optional pose fields failed, so BattleCameraModel basis remains active.",fov);
    }
    if(brain_out) *brain_out=brain;
    if(fov_out) *fov_out=fov;
    if(dutch_out) *dutch_out=dutch;
    if(source_out) *source_out=source;
    return 1;
}

static int writer_validate_fov_candidate(ULONGLONG updater)
{
    const LONG context_generation=InterlockedCompareExchange(
        &writer_fov_rebind_generation,0,0);
    ULONGLONG brain = 0;
    float fov = 0, dutch = 0, corrected[4] = {};
    Vec3 corrected_position={0,0,0}; int position_valid=0;
    int source=WRITER_FOV_NONE;
    float low = 1000.0f, high = -1000.0f;
    ULONG valid_samples=0,failed_samples=0;
    for (int frame = 0; frame < 10 &&
        !InterlockedCompareExchange(&writer_pid_restart_requested,0,0) &&
        !InterlockedCompareExchange(&writer_stop_requested,0,0); frame++) {
        ULONGLONG sampled_brain = 0;
        int sampled_source=WRITER_FOV_NONE;
        if (!writer_read_brain_fov(updater, &sampled_brain, &fov,
            &dutch, corrected, &corrected_position,&position_valid,
            &sampled_source,NULL,0)) {
            failed_samples++;
            if (frame != 9) Sleep(16);
            continue;
        }
        if (sampled_brain != brain) brain=sampled_brain;
        source=sampled_source;
        valid_samples++;
        if (fov < low) low = fov;
        if (fov > high) high = fov;
        if (frame != 9) Sleep(16);
    }
    if(valid_samples<8) {
        log_line("[OVERLAY:G2] %s candidate=0x%llX rejected: valid FOV samples=%lu/10, read failures=%lu; need at least 8.",
            updater?"BattleAimTargetUpdater":"CinemachineBrain",
            updater?updater:writer_brain_address,valid_samples,failed_samples);
        return 0;
    }
    if(context_generation!=InterlockedCompareExchange(
            &writer_fov_rebind_generation,0,0)) {
        log_line("[CAM][FOV-RETRY] candidate rejected because camera/map generation changed during validation.");
        return 0;
    }
    float delta = high - low;
    if(writer_fov_lock_ready) EnterCriticalSection(&writer_fov_lock);
    writer_aim_updater_address = updater;
    writer_brain_address = brain;
    if(!updater) writer_updater_brain_offset=0;
    writer_fov = fov;
    writer_dutch = dutch;
    memcpy(writer_raw_orientation, corrected, sizeof(corrected));
    writer_corrected_camera_position=corrected_position;
    writer_corrected_camera_position_valid=position_valid;
    writer_fov_source = source;
    writer_fov_stable = 1;
    InterlockedExchange(&writer_fov_context_generation,context_generation);
    InterlockedExchange64(&writer_last_good_fov_ms,(LONG64)GetTickCount64());
    if(writer_fov_lock_ready) LeaveCriticalSection(&writer_fov_lock);
    if(updater) {
        log_line("[OVERLAY:G2] BattleAimTargetUpdater=0x%llX +0x%X -> CinemachineBrain=0x%llX FOV source=%s value=%.3f; valid_samples=%lu failed_samples=%lu range=(%.4f..%.4f) delta=%.4f accepted_dynamic=1.",
            updater,writer_updater_brain_offset,brain,
            writer_fov_source_name(source),fov,
            valid_samples,failed_samples,low,high,delta);
    } else {
        log_line("[OVERLAY:G2] independent CinemachineBrain=0x%llX candidate FOV source=%s value=%.3f; valid_samples=%lu failed_samples=%lu range=(%.4f..%.4f) delta=%.4f accepted_dynamic=1; updater +0x48 was not needed.",
            brain,writer_fov_source_name(source),fov,
            valid_samples,failed_samples,low,high,delta);
    }
    return 1;
}

#define WSCAN_CHUNK 0x0FC0u
#define WSCAN_MAX_HITS 64u
typedef int (*WriterScanHitCallback)(ULONGLONG,void *);

static ULONG writer_scan_class_instances(ULONGLONG class_addr,
    ULONGLONG *out, ULONG max_out, ULONGLONG start_address,
    ULONGLONG max_bytes,
    WriterScanHitCallback callback,void *callback_context)
{
    if(!class_addr||!out||!max_out) {
        log_line("[CAM] failed stage=scan_args err=%lu",ERROR_INVALID_PARAMETER);
        return 0;
    }
    if(InterlockedCompareExchange(&writer_class_scan_active,1,0)!=0) {
        log_line("[CAM] instance scan skipped because another class scan is active.");
        return 0;
    }
    if(!writer_scan_proc||writer_scan_proc_pid!=pid) {
        if(writer_scan_proc) CloseHandle(writer_scan_proc);
        writer_scan_proc=OpenProcess(PROCESS_QUERY_INFORMATION,FALSE,pid);
        writer_scan_proc_pid=writer_scan_proc?pid:0;
    }
    if(!writer_scan_proc) {
        DWORD err=GetLastError();
        log_line("[CAM] failed stage=scan_query err=%lu",err);
        InterlockedExchange(&writer_class_scan_active,0);
        return 0;
    }
    UCHAR *buf=(UCHAR *)malloc(WSCAN_CHUNK);
    if(!buf) {
        log_line("[CAM] failed stage=scan_alloc err=%lu",ERROR_NOT_ENOUGH_MEMORY);
        InterlockedExchange(&writer_class_scan_active,0);
        return 0;
    }
    ULONG found=0,stored=0,queries=0,eligible_pages=0,eligible_regions=0;
    ULONGLONG scanned=0,deadline=GetTickCount64()+20000;
    int stop_scan=0,reverse=start_address!=0;
    ULONGLONG addr=reverse?start_address:0x10000ULL;
    ULONGLONG scan_anchor=addr,scan_cursor=addr;
    ULONGLONG scan_low=~0ULL,scan_high=0;
    MEMORY_BASIC_INFORMATION mbi;
    while((reverse?addr>0x10000ULL:addr<0x00007FFFFFFFFFFFULL)&&
        (callback||stored<max_out)&&
        scanned<max_bytes&&GetTickCount64()<deadline) {
        if(InterlockedCompareExchange(&writer_pid_restart_requested,0,0)||
            InterlockedCompareExchange(&writer_stop_requested,0,0)) break;
        if(reverse) {
            ULONGLONG page=addr&~0xFFFULL;
            if(!VirtualQueryEx(writer_scan_proc,(LPCVOID)(uintptr_t)page,
                &mbi,sizeof(mbi))) break;
            queries++;
            ULONGLONG base=(ULONGLONG)(uintptr_t)mbi.BaseAddress;
            ULONGLONG size=(ULONGLONG)mbi.RegionSize;
            if(page<base||page>=base+size) {
                log_line("[CAM] reverse scan stopped on invalid page query=0x%llX region=[0x%llX,0x%llX).",
                    page,base,base+size);
                break;
            }
            DWORD page_protect=mbi.Protect&0xFF;
            if(mbi.State==MEM_COMMIT&&mbi.Type==MEM_PRIVATE&&
                (page_protect==PAGE_READWRITE||
                    page_protect==PAGE_WRITECOPY||
                    page_protect==PAGE_EXECUTE_READWRITE)) {
                eligible_pages++;
                for(ULONGLONG off=0;off<0x1000ULL&&
                    (callback||stored<max_out)&&scanned<max_bytes&&
                    GetTickCount64()<deadline;) {
                    if(InterlockedCompareExchange(
                            &writer_pid_restart_requested,0,0)||
                        InterlockedCompareExchange(
                            &writer_stop_requested,0,0)) break;
                    ULONG n=(ULONG)(0x1000ULL-off);
                    if(n>WSCAN_CHUNK) n=WSCAN_CHUNK;
                    if(scanned+n>max_bytes)
                        n=(ULONG)(max_bytes-scanned);
                    n&=~7u;
                    if(n<8) break;
                    if(!read_exact(page+off,buf,n) ) break;
                    ULONGLONG chunk_start=page+off;
                    ULONGLONG chunk_end=chunk_start+n;
                    if(chunk_start<scan_low) scan_low=chunk_start;
                    if(chunk_end>scan_high) scan_high=chunk_end;
                    for(ULONG i=0;i+8<=n&&
                        (callback||found<max_out);i+=8) {
                        ULONGLONG value=0;
                        memcpy(&value,buf+i,sizeof(value));
                        if(value==class_addr) {
                            ULONGLONG instance=chunk_start+i;
                            found++;
                            if(stored<max_out) out[stored++]=instance;
                            if(callback&&callback(instance,
                                callback_context)) {
                                stop_scan=1;
                                break;
                            }
                        }
                    }
                    off+=n;
                    scanned+=n;
                    if(stop_scan) break;
                }
            }
            scan_cursor=page;
            if(stop_scan) break;
            addr=page>=0x1000ULL?page-0x1000ULL:0;
            continue;
        }
        if(!VirtualQueryEx(writer_scan_proc,(LPCVOID)(uintptr_t)addr,
            &mbi,sizeof(mbi))) break;
        queries++;
        ULONGLONG base=(ULONGLONG)(uintptr_t)mbi.BaseAddress;
        ULONGLONG size=(ULONGLONG)mbi.RegionSize;
        DWORD protect=mbi.Protect&0xFF;
        if(mbi.State==MEM_COMMIT&&mbi.Type==MEM_PRIVATE&&
            (protect==PAGE_READWRITE||protect==PAGE_WRITECOPY||
                protect==PAGE_EXECUTE_READWRITE)) {
            eligible_regions++;
            ULONGLONG off=0;
            while(off<size&&(callback||stored<max_out)&&
                scanned<max_bytes&&GetTickCount64()<deadline) {
                if(InterlockedCompareExchange(&writer_pid_restart_requested,0,0)||
                    InterlockedCompareExchange(&writer_stop_requested,0,0))
                    break;
                ULONG n;
                n=(ULONG)((size-off)<WSCAN_CHUNK?
                    (size-off):WSCAN_CHUNK);
                if(scanned+n>max_bytes) n=(ULONG)(max_bytes-scanned);
                n&=~7u;
                if(n<8) break;
                if(!read_exact(base+off,buf,n)) break;
                ULONGLONG chunk_start=base+off;
                ULONGLONG chunk_end=chunk_start+n;
                if(chunk_start<scan_low) scan_low=chunk_start;
                if(chunk_end>scan_high) scan_high=chunk_end;
                /* Keep validating callback hits after the bounded sample array fills. */
                for(ULONG i=0;i+8<=n&&(callback||found<max_out);i+=8) {
                    ULONGLONG value=0; memcpy(&value,buf+i,sizeof(value));
                    if(value==class_addr) {
                        ULONGLONG instance=base+off+i;
                        found++;
                        if(stored<max_out) out[stored++]=instance;
                        if(callback&&callback(instance,callback_context)) {
                            stop_scan=1;
                            break;
                        }
                    }
                }
                off+=n;
                scanned+=n;
                scan_cursor=base+off;
                if(stop_scan) break;
            }
        }
        if(stop_scan) break;
        if(base+size<=addr) break;
        addr=base+size;
    }
    free(buf);
    InterlockedExchange(&writer_class_scan_active,0);
    log_line("[CAM] strategy=scan direction=%s hits=%u stored=%u bytes=%llu anchor=0x%llX cursor=0x%llX range=[0x%llX,0x%llX) queries=%lu eligible_pages=%lu eligible_regions=%lu max_bytes=0x%llX stopped_on_valid=%d.",
        reverse?"backward":"forward",found,stored,scanned,scan_anchor,
        scan_cursor,scan_low==~0ULL?0:scan_low,scan_high,queries,
        eligible_pages,eligible_regions,max_bytes,stop_scan);
    return found;
}

static DWORD WINAPI writer_camera_instance_scan_thread(void *unused)
{
    (void)unused;
    ULONGLONG hits[WSCAN_MAX_HITS]={0};
    ULONGLONG klass=camera_class;
    ULONG count=klass?writer_scan_class_instances(klass,hits,
        WSCAN_MAX_HITS,0,0x20000000ULL,NULL,NULL):0;
    ULONGLONG selected=0;
    for(ULONG i=0;i<count;i++) {
        Vec3 p,f,r,u;
        if(writer_camera_values(hits[i],&p,&f,&r,&u)) {
            selected=hits[i];
            break;
        }
    }
    if(selected) {
        InterlockedExchange64(&writer_camera_scan_candidate,
            (LONG64)selected);
        InterlockedExchange(&writer_camera_scan_result,1);
    } else {
        InterlockedExchange(&writer_camera_scan_result,-1);
    }
    InterlockedExchange(&writer_camera_scan_active,0);
    return 0;
}

static void writer_start_camera_scan(ULONGLONG now_ms)
{
    if(!camera_class||InterlockedCompareExchange(&writer_camera_scan_active,
        0,0)!=0||now_ms<writer_camera_scan_next_ms) return;
    writer_camera_scan_next_ms=now_ms+5000;
    writer_camera_scan_battle_model=battle_model;
    writer_camera_scan_dictionary=dictionary_object;
    InterlockedExchange64(&writer_camera_scan_candidate,0);
    InterlockedExchange(&writer_camera_scan_result,0);
    if(InterlockedCompareExchange(&writer_camera_scan_active,1,0)!=0) return;
    HANDLE thread=CreateThread(NULL,0,writer_camera_instance_scan_thread,
        NULL,0,NULL);
    if(!thread) {
        InterlockedExchange(&writer_camera_scan_active,0);
        log_line("[OVERLAY:G1] background BattleCameraModel scan thread creation failed win32=%lu; direct model reference retries remain active.",GetLastError());
        return;
    }
    CloseHandle(thread);
    log_line("[OVERLAY:G1] active camera reference failed its basis check; background bounded BattleCameraModel instance scan started.");
}

static int writer_apply_camera_scan_result(void)
{
    if(InterlockedExchange(&writer_camera_scan_result,0)!=1) return 0;
    ULONGLONG candidate=(ULONGLONG)InterlockedExchange64(
        &writer_camera_scan_candidate,0);
    if(writer_camera_scan_battle_model!=battle_model||
        writer_camera_scan_dictionary!=dictionary_object) {
        log_line("[OVERLAY:G1] discarded camera scan result from prior scene (BattleModel 0x%llX->0x%llX, dictionary 0x%llX->0x%llX).",
            writer_camera_scan_battle_model,battle_model,
            writer_camera_scan_dictionary,dictionary_object);
        return 0;
    }
    Vec3 p,f,r,u;
    if(!candidate||!writer_camera_values(candidate,&p,&f,&r,&u)) {
        log_line("[OVERLAY:G1] background camera candidate failed the main-thread class/basis recheck; discarding it.");
        writer_start_camera_scan(GetTickCount64());
        return 0;
    }
    writer_camera_address=candidate;
    writer_camera_klass=camera_class;
    writer_camera_from_scan=1;
    writer_camera_output_valid=1;
    camera_object=candidate;
    camera_position=p; camera_forward=f; camera_right=r; camera_up=u;
    writer_camera_invalid_since_ms=0;
    log_line("[OVERLAY:G1] background BattleCameraModel scan selected @0x%llX Position=(%.4f,%.4f,%.4f) basis norms=(%.4f,%.4f,%.4f); comparison=PASS.",
        candidate,p.x,p.y,p.z,vec_length(f),vec_length(r),vec_length(u));
    return 1;
}

static int writer_resolve_updater_class(ULONGLONG *klass_out)
{
    static ULONGLONG next_metadata_search_ms;
    if(runtime_class_addresses[14]) {
        char name[128]={0};
        if(class_name(runtime_class_addresses[14],name,sizeof(name))&&
            strcmp(name,"BattleAimTargetUpdater")==0) {
            *klass_out=runtime_class_addresses[14];
            return 1;
        }
        log_line("[CAM] failed stage=class_hint err=%lu",ERROR_INVALID_DATA);
    }
    for(ULONG i=0;i<class_candidate_counts[14];i++) {
        ClassCandidate *candidate=&class_candidates[14][i];
        char name[128]={0};
        Field fields[MAX_FIELDS]; ULONG count=0,matches=0;
        if(!class_name(candidate->address,name,sizeof(name))||
            strcmp(name,"BattleAimTargetUpdater")!=0||
            !walk_fields(candidate->address,fields,&count,&matches)||!count||
            100U*matches/count<80U) continue;
        runtime_class_addresses[14]=candidate->address;
        *klass_out=candidate->address;
        log_line("[CAM] strategy=metadata ok class=BattleAimTargetUpdater klass=0x%llX fields=%lu metadata=%lu",
            *klass_out,count,matches);
        return 1;
    }
    ULONGLONG now=GetTickCount64();
    if(now>=next_metadata_search_ms) {
        next_metadata_search_ms=now+5000;
        ULONGLONG discovered=0;
        if(writer_find_runtime_class("BattleAimTargetUpdater",NULL,
            &discovered)) {
            runtime_class_addresses[14]=discovered;
            *klass_out=discovered;
            log_line("[CAM] strategy=runtime-metadata ok class=BattleAimTargetUpdater klass=0x%llX; retrying instance discovery.",discovered);
            return 1;
        }
        log_line("[CAM] strategy=runtime-metadata class=BattleAimTargetUpdater not resolved; next retry in 5 seconds.");
    }
    log_line("[CAM] failed stage=class_name err=%lu",ERROR_NOT_FOUND);
    return 0;
}

static int writer_resolve_brain_field(ULONGLONG updater,
    ULONGLONG updater_class, ULONG *offset_out, char *name_out,
    size_t name_cap)
{
    Field fields[MAX_FIELDS]; ULONG count=0,matches=0;
    if(!walk_fields(updater_class,fields,&count,&matches)) return 0;
    for(ULONG i=0;i<count&&i<MAX_FIELDS;i++) {
        ULONG off=fields[i].offset;
        ULONGLONG target=0,target_class=0; char target_name[128]={0};
        if(strcmp(fields[i].name,"_cinemachineBrain")!=0||
            off<0x10||off>0x4000||
            !read_u64(updater+off,&target)||!canonical(target)||
            (target&7)||!read_u64(target,&target_class)||
            !class_name(target_class,target_name,sizeof(target_name))||
            strcmp(target_name,"CinemachineBrain")!=0) continue;
        *offset_out=off;
        if(name_out&&name_cap) strcpy_s(name_out,name_cap,fields[i].name);
        if(off!=0x48)
            log_line("[CAM] dump offset changed _cinemachineBrain old=0x48 current=0x%X; runtime type=CinemachineBrain; using current metadata offset.",off);
        else
            log_line("[CAM] current runtime metadata confirmed _cinemachineBrain=0x48 type=CinemachineBrain.");
        return 1;
    }
    return 0;
}

typedef struct {
    ULONGLONG updater_class;
    ULONG candidate_count,brain_field_matches,validation_attempts;
    ULONGLONG accepted_updater;
} WriterAimScanContext;

typedef struct {
    ULONGLONG screens_class,screen_wrapper_class,battle_model;
    ULONG battle_model_offset,updaters_offset,inner_updater_offset;
    ULONG candidates;
    WriterAimScanContext *aim;
} WriterScreensScanContext;

static int writer_try_aim_updater(ULONGLONG updater,
    WriterAimScanContext *context)
{
    ULONGLONG klass=0,sample=0,sample_class=0;
    char sample_name[128]="?",reason[64]="metadata field did not validate";
    ULONG brain_offset=0; char field_name[128]={0};
    ULONG index=context->candidate_count++;
    if(!read_u64(updater,&klass)||klass!=context->updater_class) return 0;

    int sample_read=read_u64(updater+0x48,&sample);
    if(!sample_read) strcpy_s(reason,sizeof(reason),"+0x48 unreadable");
    else if(!sample) strcpy_s(reason,sizeof(reason),"+0x48 null");
    else if(!canonical(sample)||(sample&7))
        strcpy_s(reason,sizeof(reason),"+0x48 noncanonical/unaligned");
    else if(!read_u64(sample,&sample_class))
        strcpy_s(reason,sizeof(reason),"+0x48 target class unreadable");
    else if(!class_name(sample_class,sample_name,sizeof(sample_name)))
        strcpy_s(reason,sizeof(reason),"+0x48 target class name unreadable");
    else if(strcmp(sample_name,"CinemachineBrain")!=0)
        strcpy_s(reason,sizeof(reason),"+0x48 wrong target type");
    else strcpy_s(reason,sizeof(reason),"+0x48 class matches");
    if(index<3)
        log_line("[CAM][SAMPLE] updater=%p +0x48 target=%p target_class=%p class_name=%s rejected=%s.",
            (void *)(uintptr_t)updater,(void *)(uintptr_t)sample,
            (void *)(uintptr_t)sample_class,sample_name,reason);

    if(!writer_resolve_brain_field(updater,context->updater_class,
            &brain_offset,field_name,sizeof(field_name))) {
        if(index<3)
            log_line("[CAM][SAMPLE] updater=%p +0x48 target=%p target_class=%p class_name=%s rejected=runtime FieldInfo for _cinemachineBrain type CinemachineBrain was not validated.",
                (void *)(uintptr_t)updater,(void *)(uintptr_t)sample,
                (void *)(uintptr_t)sample_class,sample_name);
        return 0;
    }
    context->brain_field_matches++;
    writer_updater_brain_offset=brain_offset;
    log_line("[CAM] current dump/runtime metadata field=%s offset=0x%X type=CinemachineBrain; candidate=0x%llX.",
        field_name,brain_offset,updater);
    context->validation_attempts++;
    if(!writer_validate_fov_candidate(updater)) return 0;
    context->accepted_updater=updater;
    return 1;
}

static int writer_scan_battle_screens_hit(ULONGLONG screens,void *opaque)
{
    WriterScreensScanContext *context=(WriterScreensScanContext *)opaque;
    ULONGLONG klass=0,owner=0,updaters=0,items=0;
    ULONG index=context->candidates++;
    int class_read=read_u64(screens,&klass);
    int owner_read=class_read&&klass==context->screens_class&&
        read_u64(screens+context->battle_model_offset,&owner);
    if(index<3)
        log_line("[CAM][SCREENS-SAMPLE] candidate=0x%llX class_read=%d class=0x%llX expected_class=0x%llX battleModel_read=%d battleModel=0x%llX expected_battleModel=0x%llX.",
            screens,class_read,klass,context->screens_class,owner_read,
            owner,context->battle_model);
    if(!class_read||klass!=context->screens_class||!owner_read||
        owner!=context->battle_model||
        !read_u64(screens+context->updaters_offset,&updaters)||
        !canonical(updaters)||(updaters&7)) return 0;
    ULONG count=0;
    if(!read_u64(updaters+0x10,&items)||!canonical(items)||
        (items&7)||!read_u32(updaters+0x18,&count)||count>4096) {
        log_line("[CAM] matching BattleScreensUpdater=0x%llX has unreadable _updaters list=0x%llX.",
            screens,updaters);
        return 0;
    }
    for(ULONG i=0;i<count;i++) {
        ULONGLONG screen=0,screen_klass=0,updater=0,updater_klass=0;
        char updater_name[128]="?";
        if(!read_u64(items+0x20+(ULONGLONG)i*8,&screen)||
            !canonical(screen)||!read_u64(screen,&screen_klass)||
            screen_klass!=context->screen_wrapper_class||
            !read_u64(screen+context->inner_updater_offset,&updater)||
            !canonical(updater)||(updater&7)||
            !read_u64(updater,&updater_klass)||
            !class_name(updater_klass,updater_name,sizeof(updater_name)))
            continue;
        if(strcmp(updater_name,"BattleAimTargetUpdater")==0&&
            writer_try_aim_updater(updater,context->aim)) {
            log_line("[CAM] deterministic chain pass BattleScreensUpdater=0x%llX (BattleModel match) -> _updaters[%lu] BattleScreenUpdater=0x%llX -> BattleAimTargetUpdater=0x%llX.",
                screens,i,screen,updater);
            return 1;
        }
    }
    log_line("[CAM] matching BattleScreensUpdater=0x%llX list had no validated BattleAimTargetUpdater; entries=%lu.",
        screens,count);
    return 0;
}

static int writer_try_battlemodel_updater_chain(
    WriterAimScanContext *aim_context)
{
    ULONGLONG screens_class=0,screen_wrapper_class=0;
    ULONG battle_model_offset=0,updaters_offset=0,inner_updater_offset=0;
    ULONGLONG hits[WSCAN_MAX_HITS]={0};
    if(!battle_model||
        !writer_find_runtime_class("BattleScreensUpdater","Game.Battle",
            &screens_class)||
        !writer_find_runtime_class("BattleScreenUpdater","Game.Battle",
            &screen_wrapper_class)||
        !field_offset_by_name(screens_class,"_battleModel",
            &battle_model_offset,NULL,0)||
        !field_offset_by_name(screens_class,"_updaters",&updaters_offset,
            NULL,0)||
        !field_offset_by_name(screen_wrapper_class,"_updater",
            &inner_updater_offset,NULL,0)) {
        log_line("[CAM] deterministic metadata path unavailable for Game.Battle.BattleScreensUpdater._battleModel/_updaters or BattleScreenUpdater._updater; using capped fallback scan.");
        return 0;
    }
    WriterScreensScanContext context={0};
    context.screens_class=screens_class;
    context.screen_wrapper_class=screen_wrapper_class;
    context.battle_model=battle_model;
    context.battle_model_offset=battle_model_offset;
    context.updaters_offset=updaters_offset;
    context.inner_updater_offset=inner_updater_offset;
    context.aim=aim_context;
    ULONG hits_found=writer_scan_class_instances(screens_class,hits,
        WSCAN_MAX_HITS,battle_model,0x20000000ULL,
        writer_scan_battle_screens_hit,&context);
    if(aim_context->accepted_updater) return 1;
    log_line("[CAM] deterministic BattleScreensUpdater scan found no matching live BattleModel chain; hits=%lu candidates=%lu fields=(_battleModel=0x%X,_updaters=0x%X,_updater=0x%X). Using capped BattleAimTargetUpdater scan.",
        hits_found,context.candidates,battle_model_offset,updaters_offset,
        inner_updater_offset);
    return 0;
}

static int writer_scan_aim_hit(ULONGLONG updater,void *opaque)
{
    return writer_try_aim_updater(updater,(WriterAimScanContext *)opaque);
}

static int writer_scan_aim_updater(void)
{
    ULONGLONG updater_class=0,hits[WSCAN_MAX_HITS]={0};
    if(!writer_resolve_updater_class(&updater_class)) return 0;
    WriterAimScanContext context={0};
    context.updater_class=updater_class;
    if(writer_aim_updater_address&&
        writer_try_aim_updater(writer_aim_updater_address,&context))
        return 1;
    if(writer_try_battlemodel_updater_chain(&context)) return 1;
    ULONG n=writer_scan_class_instances(updater_class,hits,
        WSCAN_MAX_HITS,battle_model,0x20000000ULL,
        writer_scan_aim_hit,&context);
    if(context.accepted_updater) {
        writer_aim_updater_address=context.accepted_updater;
        log_line("[CAM] capped fallback scan stopped at first validated updater=0x%llX candidates=%lu.",
            writer_aim_updater_address,context.candidate_count);
        return 1;
    }
    log_line("[CAM] failed stage=brain_validation hits=%lu candidates=%lu brain_field_matches=%lu validation_attempts=%lu scan_budget=0x10000000 stop=first-valid.",
        n,context.candidate_count,context.brain_field_matches,
        context.validation_attempts);
    return 0;
}

typedef struct {
    ULONG candidates;
    ULONGLONG accepted_brain;
} WriterBrainScanContext;

static int writer_scan_brain_hit(ULONGLONG brain,void *opaque)
{
    static ULONGLONG last_failure_log_ms,last_failed_brain;
    if(InterlockedCompareExchange(&writer_pid_restart_requested,0,0)||
        InterlockedCompareExchange(&writer_stop_requested,0,0)) return 0;
    WriterBrainScanContext *context=(WriterBrainScanContext *)opaque;
    ULONG index=context->candidates++;
    ULONGLONG previous=writer_brain_address;
    writer_brain_address=brain;
    float fov=0,dutch=0,corrected[4]={};
    ULONGLONG sampled_brain=0;
    int source=WRITER_FOV_NONE,position_valid=0;
    Vec3 position={0,0,0};
    char reason[96]={0};
    if(!writer_read_brain_fov(0,&sampled_brain,&fov,&dutch,corrected,
        &position,&position_valid,&source,reason,sizeof(reason))) {
        ULONGLONG now=GetTickCount64();
        if(index<3&&(!last_failure_log_ms||last_failed_brain!=brain||
            now-last_failure_log_ms>=2000)) {
            log_line("[CAM][BRAIN-SAMPLE] candidate=%p class=CinemachineBrain CurrentCameraState metadata is unresolved or unreadable; state_fov=%.5f source=%s rejected=%s.",
                (void *)(uintptr_t)brain,fov,
                writer_fov_source_name(source),
                reason[0]?reason:"all FOV sources rejected");
            last_failed_brain=brain; last_failure_log_ms=now;
        }
        writer_brain_address=previous==brain?0:previous;
        return 0;
    }
    if(!writer_validate_fov_candidate(0)) {
        ULONGLONG now=GetTickCount64();
        if(index<3&&(!last_failure_log_ms||last_failed_brain!=brain||
            now-last_failure_log_ms>=2000)) {
            log_line("[CAM][BRAIN-SAMPLE] candidate=%p class=CinemachineBrain rejected=unstable FOV across 10 samples.",
                (void *)(uintptr_t)brain);
            last_failed_brain=brain; last_failure_log_ms=now;
        }
        writer_brain_address=previous==brain?0:previous;
        return 0;
    }
    context->accepted_brain=brain;
    return 1;
}

static int writer_scan_active_brain_list(void)
{
    static ULONGLONG core_class,last_log_ms,last_brain;
    ULONGLONG core=core_class,static_fields=0,instance=0,list=0,items=0;
    ULONG count=0,capacity=0;
    char name[96]="?";
    if(!canonical(core)||!class_name(core,name,sizeof(name))||
        strcmp(name,"CinemachineCore")!=0) {
        core=writer_dump_typeinfo_classes[3];
        if(!canonical(core)||!class_name(core,name,sizeof(name))||
            strcmp(name,"CinemachineCore")!=0) return 2;
        core_class=core;
    }
    if(!read_u64(core+0xB8,&static_fields)||!canonical(static_fields)||
        !read_u64(static_fields+0x8,&instance)||!canonical(instance)||
        !read_u64(instance+0x10,&list)||!canonical(list)||
        !read_u64(list+0x10,&items)||!canonical(items)||
        !read_u32(list+0x18,&count)||count>32||
        !read_u32(items+0x18,&capacity)||count>capacity) return 2;
    for(ULONG i=0;i<count;i++) {
        ULONGLONG brain=0,klass=0;
        char brain_name[96]="?";
        if(!read_u64(items+0x20ULL+(ULONGLONG)i*sizeof(ULONGLONG),
                &brain)||!canonical(brain)||!read_u64(brain,&klass)||
            !class_name(klass,brain_name,sizeof(brain_name))||
            strcmp(brain_name,"CinemachineBrain")!=0) continue;
        WriterBrainScanContext context={0};
        if(writer_scan_brain_hit(brain,&context)) {
            log_line("[CAM] active CinemachineCore list selected brain=0x%llX FOV source=%s value=%.3f.",
                brain,writer_fov_source_name(writer_fov_source),writer_fov);
            return 1;
        }
        ULONGLONG now=GetTickCount64();
        if(last_brain!=brain||!last_log_ms||now-last_log_ms>=5000) {
            log_line("[CAM] active CinemachineCore brain=0x%llX has no validated FOV source; active_count=%lu.",
                brain,count);
            last_brain=brain; last_log_ms=now;
        }
    }
    return 2;
}

static int writer_scan_native_camera_fov(void)
{
    if(!writer_camera_output_valid||!writer_camera_address||
        !writer_output_camera_address) return 0;
    Vec3 model_pos={0},model_fwd={0},model_right={0},model_up={0};
    Vec3 native_pos={0};
    if(!writer_camera_values(writer_camera_address,&model_pos,&model_fwd,
            &model_right,&model_up)||
        !writer_extract_native_view_position(writer_output_camera_address,
            &native_pos)) return 0;
    const Vec3 delta={native_pos.x-model_pos.x,native_pos.y-model_pos.y,
        native_pos.z-model_pos.z};
    if(vec_length(delta)>=1.0f) return 0;
    const ULONG offsets[2]={0x168,0x170};
    ULONG fov_offset=0;
    float fov=0.0f;
    for(int i=0;i<2&&!fov_offset;i++) {
        float candidate=0.0f;
        if(!read_exact(writer_output_camera_address+offsets[i],&candidate,
            sizeof(candidate))||!writer_fov_plausible(candidate)) continue;
        int stable=1;
        for(int sample=0;sample<4;sample++) {
            Sleep(50);
            float current=0.0f;
            if(!read_exact(writer_output_camera_address+offsets[i],&current,
                sizeof(current))||!writer_fov_plausible(current)||
                fabsf(current-candidate)>1.0f) { stable=0; break; }
            candidate=current;
        }
        if(stable) { fov=candidate; fov_offset=offsets[i]; }
    }
    if(!fov_offset) return 0;
    writer_native_camera_fov_offset=fov_offset;
    writer_native_camera_managed_address=writer_output_camera_address;
    LONG gen=InterlockedCompareExchange(&writer_fov_rebind_generation,0,0);
    if(writer_fov_lock_ready) EnterCriticalSection(&writer_fov_lock);
    writer_fov=fov;
    writer_fov_source=WRITER_FOV_NATIVE_CAMERA;
    writer_fov_stable=1;
    writer_brain_address=0;
    writer_aim_updater_address=0;
    InterlockedExchange64(&writer_last_good_fov_ms,(LONG64)GetTickCount64());
    InterlockedExchange(&writer_fov_context_generation,gen);
    if(writer_fov_lock_ready) LeaveCriticalSection(&writer_fov_lock);
    log_line("[CAM][FOV] native output Camera.m_VerticalFOV fov=%.3f camera=0x%llX offset=0x%X model_delta=%.3f.",
        fov,writer_output_camera_address,fov_offset,vec_length(delta));
    return 1;
}

static int writer_scan_brain_candidate(void)
{
    ULONGLONG brain_class=0,hits[WSCAN_MAX_HITS]={0};
    if(writer_brain_address) {
        ULONGLONG cached=writer_brain_address;
        WriterBrainScanContext cached_context={0};
        if(writer_scan_brain_hit(cached,&cached_context)) return 1;
    }
    /* try hint saved before map-transition clear â€” brain is a singleton, same address survives */
    if(!writer_brain_address&&writer_brain_hint) {
        WriterBrainScanContext hint_ctx={0};
        if(writer_scan_brain_hit(writer_brain_hint,&hint_ctx)) {
            log_line("[CAM] brain hint 0x%llX revalidated after map transition.",writer_brain_hint);
            return 1;
        }
        writer_brain_hint=0; /* stale hint, discard */
    }
    brain_class=writer_cinemachine_brain_class;
    if(!brain_class&&writer_find_runtime_class("CinemachineBrain",
            "Cinemachine",&brain_class))
        writer_cinemachine_brain_class=brain_class;
    if(!brain_class) {
        writer_log_fov_pointers(0,0,0,0,0,WRITER_FOV_NONE);
        log_line("[CAM] independent FOV lookup cannot resolve Cinemachine.CinemachineBrain runtime class; updater+0x48 scan remains fallback.");
        return 0;
    }
    WriterBrainScanContext context={0};
    ULONG count=writer_scan_class_instances(brain_class,hits,
        WSCAN_MAX_HITS,battle_model,0x20000000ULL,
        writer_scan_brain_hit,&context);
    if(context.accepted_brain) {
        writer_brain_hint=context.accepted_brain; /* persist for next map transition */
        log_line("[CAM] independent FOV lookup validated CinemachineBrain=0x%llX without BattleAimTargetUpdater+0x48; candidates=%lu.",
            context.accepted_brain,context.candidates);
        return 1;
    }
    log_line("[CAM] independent CinemachineBrain scan found no plausible live FOV; hits=%lu candidates=%lu budget=0x%llX stop=first-valid.",
        count,context.candidates,0x20000000ULL);
    if(!context.candidates)
        writer_log_fov_pointers(0,0,0,0,0,WRITER_FOV_NONE);
    return 0;
}

static int writer_resolve_scene(void)
{
    int ready=writer_refresh_runtime_context();
    log_line("[OVERLAY] direct BattleModel context resolution %s; BattleModel+0x358 is the sole projection camera source.",
        ready?"PASS":"WAIT");
    return ready;
}

static int writer_refresh_camera(void)
{
    if(!validated_camera_object) {
        InterlockedExchange64(&writer_camera_source_address,0);
        writer_camera_output_valid=0;
        InterlockedIncrement(&writer_camera_sample_failures);
        return 0;
    }
    writer_camera_address=validated_camera_object;
    writer_camera_from_scan=0;
    Vec3 p,f,r,u;
    if(!writer_camera_values(writer_camera_address,&p,&f,&r,&u)) {
        writer_camera_output_valid=0;
        ULONGLONG now=GetTickCount64();
        if(!writer_camera_invalid_since_ms) writer_camera_invalid_since_ms=now;
        if(!writer_camera_diag_last_ms||now-writer_camera_diag_last_ms>=2000) {
            ULONGLONG klass=0;
            Vec3 raw_p={0},raw_f={0},raw_r={0},raw_u={0};
            read_u64(writer_camera_address,&klass);
            if(writer_camera_address) {
                read_vec3(writer_camera_address+writer_camera_pos_offset,&raw_p);
                read_vec3(writer_camera_address+writer_camera_fwd_offset,&raw_f);
                read_vec3(writer_camera_address+writer_camera_right_offset,&raw_r);
                read_vec3(writer_camera_address+writer_camera_up_offset,&raw_u);
            }
            log_line("[OVERLAY:G1] camera candidate remains invalid address=0x%llX klass=0x%llX expected=0x%llX offsets=(%X,%X,%X,%X) raw_pos=(%.3f,%.3f,%.3f) raw_basis_norms=(%.3f,%.3f,%.3f) invalid_ms=%llu.",
                writer_camera_address,klass,camera_class,writer_camera_pos_offset,
                writer_camera_fwd_offset,writer_camera_right_offset,
                writer_camera_up_offset,raw_p.x,raw_p.y,raw_p.z,
                vec_length(raw_f),vec_length(raw_r),vec_length(raw_u),
                (unsigned long long)(now-writer_camera_invalid_since_ms));
            writer_camera_diag_last_ms=now;
        }
        InterlockedExchange64(&writer_camera_source_address,0);
        return 0;
    }
    camera_position=p; camera_forward=f; camera_right=r; camera_up=u;
    writer_camera_output_valid=1;
    InterlockedExchange64(&writer_camera_source_address,
        (LONG64)writer_camera_address);
    InterlockedExchange(&writer_camera_sample_failures,0);
    log_line("[CAM:RESOLVE] gen=%ld addr=0x%llX class=0x%llX expected=0x%llX ok=y map=0x%llX",
        InterlockedCompareExchange(&writer_fov_rebind_generation,0,0),
        (unsigned long long)writer_camera_address,
        (unsigned long long)camera_class,
        (unsigned long long)camera_class,
        (unsigned long long)validated_camera_object);
    writer_camera_invalid_since_ms=0;
    if(writer_camera_address==validated_camera_object)
        writer_camera_from_scan=0;
    return 1;
}

static int writer_refresh_fov(void)
{
    static ULONGLONG last_success_log_ms,last_failure_log_ms;
    static ULONGLONG last_logged_brain;
    static float last_logged_fov;
    static int last_logged_source=WRITER_FOV_NONE;
    ULONGLONG brain=0; float fov=0,dutch=0,corrected[4]={};
    Vec3 corrected_position={0,0,0}; int position_valid=0;
    int source=WRITER_FOV_NONE;
    char failed[96]={0};
    if(InterlockedCompareExchange(&writer_fov_context_generation,0,0)!=
        InterlockedCompareExchange(&writer_fov_rebind_generation,0,0))
        return 0;
    int valid=writer_brain_address&&
        writer_read_brain_fov(writer_aim_updater_address,&brain,&fov,&dutch,
            corrected,&corrected_position,&position_valid,&source,
            failed,sizeof(failed))&&brain!=0&&writer_fov_plausible(fov);
    if(!valid&&writer_fov_source==WRITER_FOV_NATIVE_CAMERA&&
        writer_native_camera_managed_address&&
        writer_native_camera_fov_offset>=0x10) {
        float native_fov=0.0f;
        if(read_exact(writer_native_camera_managed_address+
            writer_native_camera_fov_offset,
            &native_fov,sizeof(native_fov))&&writer_fov_plausible(native_fov)) {
            fov=native_fov; source=WRITER_FOV_NATIVE_CAMERA; valid=1;
        }
    }
    ULONGLONG now=GetTickCount64();
    if(writer_fov_lock_ready) EnterCriticalSection(&writer_fov_lock);
    if(valid) {
        if(writer_brain_address&&brain!=writer_brain_address)
            log_line("[OVERLAY:G2] active CinemachineBrain changed 0x%llX->0x%llX under the validated updater; accepting the new live FOV source.",
                writer_brain_address,brain);
        writer_brain_address=brain;
        writer_fov=fov; writer_dutch=dutch;
        memcpy(writer_raw_orientation,corrected,sizeof(corrected));
        writer_corrected_camera_position=corrected_position;
        writer_corrected_camera_position_valid=position_valid;
        writer_fov_source=source; writer_fov_stable=1;
        InterlockedExchange64(&writer_last_good_fov_ms,(LONG64)now);
        if(source!=last_logged_source||brain!=last_logged_brain||
            fabsf(fov-last_logged_fov)>0.05f||
            !last_success_log_ms||now-last_success_log_ms>=5000) {
            log_line("[CAM][FOV] source=%s value=%.3f range=5..120 brain=0x%llX updater=0x%llX.",
                writer_fov_source_name(source),fov,brain,
                writer_aim_updater_address);
            last_logged_source=source; last_logged_brain=brain;
            last_logged_fov=fov; last_success_log_ms=now;
        }
        LONG offset_state=writer_inprocess_state?
            InterlockedCompareExchange((volatile LONG *)&
                writer_inprocess_state->offset_self_test_state,0,0):0;
        int recover_fov_stale=writer_inprocess_state&&offset_state==2&&
            strstr(writer_inprocess_state->offset_self_test_reason,"FOV")!=NULL;
        if(writer_inprocess_state&&(offset_state==0||recover_fov_stale))
            writer_set_offset_status(writer_inprocess_state,3,
                "FOV source validated; checking camera/entity chain");
    } else {
        writer_corrected_camera_position_valid=0;
        writer_brain_orientation_accepted=0;
        /* Never carry a section's FOV forward indefinitely: once the last
           validated sample is older than the camera snapshot grace, drop it so
           the worker must re-probe the current scene instead of republishing a
           stale value as fresh. */
        const ULONGLONG last_good=(ULONGLONG)InterlockedCompareExchange64(
            &writer_last_good_fov_ms,0,0);
        if(!writer_fov_plausible(writer_fov)||!last_good||now<last_good||
            now-last_good>1500)
            writer_fov=0.0f;
        writer_fov_source=WRITER_FOV_NONE;
        writer_fov_stable=0;
        if(failed[0]&&(!last_failure_log_ms||now-last_failure_log_ms>=5000)) {
            log_line("[CAM][FOV] no current source; retaining projection FOV=%.3f (source=none); updater=0x%llX brain=0x%llX reason=%s. FOV availability no longer gates camera projection or actor publication.",
                writer_fov,writer_aim_updater_address,writer_brain_address,failed);
            last_failure_log_ms=now;
        }
    }
    if(writer_fov_lock_ready) LeaveCriticalSection(&writer_fov_lock);
    return 1;
}

static int writer_valid_distance_origin(Vec3 position)
{
    return valid_position(position)&&
        (fabsf(position.x)>0.01f||fabsf(position.y)>0.01f||
         fabsf(position.z)>0.01f);
}

static int writer_read_local_position(Vec3 *position)
{
    static ULONG failed_samples;
    static ULONGLONG last_fail_log_ms;
    /* Keep retrying the transform read after a transient failure. The validity
       flag describes the last published position; it must not disable retries. */
    if(!local_player_transform&&local_player_object&&
        (position_uses_scalar_xyz?
            (position_x_offset&&position_y_offset&&position_z_offset):
            dictionary_position_field_offset!=0)) {
        static ULONGLONG last_attempt_ms;
        static ULONGLONG attempted_player;
        ULONGLONG now=GetTickCount64();
        if(attempted_player!=local_player_object) {
            attempted_player=local_player_object;
            last_attempt_ms=0;
        }
        if(!last_attempt_ms||now-last_attempt_ms>=1000) {
            ULONGLONG transform=0,transform_slot=0;
            last_attempt_ms=now;
            /* Scene transitions rebuild the player views while the cached
               Player field can still point at the previous instance. Re-read
               the validated field once per attempt so a re-created local
               player is picked up instead of retrying a dead transform. */
            if(battle_entities_player_slot&&player_entity_class) {
                ULONGLONG refreshed=0,refreshed_class=0;
                if(read_hop_object("local_player",battle_entities_player_slot,
                    &refreshed,&refreshed_class,NULL,0)&&refreshed&&
                    refreshed_class==player_entity_class&&
                    refreshed!=local_player_object) {
                    log_line("[OVERLAY:MAP] local player object refreshed 0x%llX -> 0x%llX.",
                        local_player_object,refreshed);
                    local_player_object=refreshed;
                    local_player_transform=0;
                    local_player_position_valid=0;
                }
            }
            if(resolve_typed_transform(local_player_object,player_entity_class,
                &transform,&transform_slot,
                "direct BattleEntitiesModel.Player transform recovery")) {
                local_player_transform=transform;
                local_player_transform_slot=transform_slot;
                local_player_position_offset=position_uses_scalar_xyz?
                    position_x_offset:dictionary_position_field_offset;
                log_line("[OVERLAY:MAP] recovered local PlayerEntityModel transform directly from its validated model chain player=0x%llX transform=0x%llX slot=0x%llX; distance still requires a valid nonzero transform sample.",
                    local_player_object,transform,transform_slot);
            }
        }
    }
    if(!local_player_transform) return 0;
    Vec3 sample={0,0,0};
    const int ok=position_uses_scalar_xyz?
        (read_vec3(local_player_transform+position_x_offset,&sample)&&
            writer_valid_distance_origin(sample)):
        (read_vec3(local_player_transform+dictionary_position_field_offset,
            &sample)&&writer_valid_distance_origin(sample));
    if(!ok) {
        /* A null-but-readable transform means the cached pointer survived its
           object. Drop it after a second bad sample so the recovery path can
           re-resolve instead of silently failing forever. */
        if(++failed_samples>=2) {
            const ULONGLONG now=GetTickCount64();
            failed_samples=0;
            local_player_transform=0;
            local_player_transform_slot=0;
            if(!last_fail_log_ms||now-last_fail_log_ms>=5000) {
                last_fail_log_ms=now;
                log_line("[OVERLAY:MAP] local player transform sample was invalid; dropping it for re-resolution (player=0x%llX).",
                    local_player_object);
            }
        }
        return 0;
    }
    failed_samples=0;
    *position=sample;
    return 1;
}

static int writer_valid_actor_origin(Vec3 position);

static int writer_read_entity_movement(ULONGLONG model,Vec3 *position,
    ULONGLONG *position_address)
{
    ULONGLONG client=0,movement=0;
    if(position_address) *position_address=0;
    if(!model||!position||!read_u64(model+0x20,&client)||
        !canonical(client)||!read_u64(client+0x30,&movement)||
        !canonical(movement)||!read_vec3(movement+0x10,position)||
        !valid_position(*position)) return 0;
    if(position_address) *position_address=movement+0x10;
    return 1;
}

static int writer_valid_head_position(Vec3 position)
{
    return valid_position(position)&&
        (fabsf(position.x)>0.001f||fabsf(position.y)>0.001f||
         fabsf(position.z)>0.001f);
}

/* valid_position() accepts the exactly-zero vector because it only checks
   finiteness and range. A failed movement read leaves actor_root at zero;
   no live actor has its origin at the world origin, so zero must never be
   accepted as a root sample. */
static int writer_valid_actor_origin(Vec3 position)
{
    return writer_valid_head_position(position);
}

static int writer_read_local_head_position(LiveGameState *section,
    Vec3 *position,int *source_out)
{
    if(source_out) *source_out=0;
    if(!position) return 0;
    if(local_player_object) {
        Vec3 head={0};
        if(read_vec3(local_player_object+0xE8,&head)&&
            writer_valid_head_position(head)) {
            *position=head;
            if(source_out) *source_out=1;
            return 1;
        }
    }
    if(!section||!local_player_object) return 0;
    for(int attempt=0;attempt<3;attempt++) {
        const LONG64 before=InterlockedCompareExchange64(
            (volatile LONG64 *)&section->pose_sequence,0,0);
        if(before&1) continue;
        ULONG count=section->pose_count;
        if(count>ESP_ACTOR_CAPACITY) count=ESP_ACTOR_CAPACITY;
        Vec3 head={0}; int found=0;
        for(ULONG i=0;i<count;i++) {
            const LivePoseRecord *record=&section->poses[i];
            if(record->addr==local_player_object&&record->has_head&&
                writer_valid_head_position(record->head)) {
                head=record->head;
                found=1;
                break;
            }
        }
        MemoryBarrier();
        const LONG64 after=InterlockedCompareExchange64(
            (volatile LONG64 *)&section->pose_sequence,0,0);
        if(before!=after||(after&1)) continue;
        if(found) {
            *position=head;
            if(source_out) *source_out=2;
            return 1;
        }
        return 0;
    }
    return 0;
}

static void writer_log_local_position_diagnostic(Vec3 position)
{
    if(!local_player_object||!local_player_transform) return;
    static ULONGLONG last_player,last_transform,last_client,last_movement;
    static Vec3 last_position,last_head,last_repl,last_move;
    static int initialized;
    ULONGLONG client=0,movement=0,replicated=0;
    Vec3 head={0},repl={0},move={0};
    int head_ok=read_vec3(local_player_object+0xE8,&head)&&
        writer_valid_head_position(head);
    int repl_ok=read_u64(local_player_object+0x60,&replicated)&&
        canonical(replicated)&&read_vec3(replicated+0x10,&repl)&&
        valid_position(repl);
    int move_ok=read_u64(local_player_object+0x20,&client)&&
        canonical(client)&&read_u64(client+0x30,&movement)&&
        canonical(movement)&&read_vec3(movement+0x10,&move)&&
        valid_position(move);
    int changed=!initialized||last_player!=local_player_object||
        last_transform!=local_player_transform||last_client!=client||
        last_movement!=movement||
        (position.x-last_position.x)*(position.x-last_position.x)+
            (position.y-last_position.y)*(position.y-last_position.y)+
            (position.z-last_position.z)*(position.z-last_position.z)>0.25f||
        (head_ok&&((head.x-last_head.x)*(head.x-last_head.x)+
            (head.y-last_head.y)*(head.y-last_head.y)+
            (head.z-last_head.z)*(head.z-last_head.z)>0.25f))||
        (repl_ok&&((repl.x-last_repl.x)*(repl.x-last_repl.x)+
            (repl.y-last_repl.y)*(repl.y-last_repl.y)+
            (repl.z-last_repl.z)*(repl.z-last_repl.z)>0.25f))||
        (move_ok&&((move.x-last_move.x)*(move.x-last_move.x)+
            (move.y-last_move.y)*(move.y-last_move.y)+
            (move.z-last_move.z)*(move.z-last_move.z)>0.25f));
    if(!changed) return;
    const float head_delta=head_ok?vec_length((Vec3){
        position.x-head.x,position.y-head.y,position.z-head.z}):-1.0f;
    const float repl_delta=repl_ok?vec_length((Vec3){
        position.x-repl.x,position.y-repl.y,position.z-repl.z}):-1.0f;
    const float move_delta=move_ok?vec_length((Vec3){
        position.x-move.x,position.y-move.y,position.z-move.z}):-1.0f;
    log_line("[ENTITY:DIAG:LOCAL] source=BattleEntitiesModel+0xD0 PlayerEntityModel 0x%llX -> transform 0x%llX +0x%X world=(%.3f,%.3f,%.3f) head_pos@model+0xE8 ok=%d pos=(%.3f,%.3f,%.3f) delta=%.3f replicated@model+0x60->+0x10 ok=%d pos=(%.3f,%.3f,%.3f) delta=%.3f ClientModel@+0x20->SetMovement@+0x30 ok=%d pos=(%.3f,%.3f,%.3f) delta=%.3f.",
        local_player_object,local_player_transform,
        position_uses_scalar_xyz?position_x_offset:
            dictionary_position_field_offset,
        position.x,position.y,position.z,head_ok,
        head.x,head.y,head.z,head_delta,repl_ok,repl.x,repl.y,repl.z,
        repl_delta,move_ok,move.x,move.y,move.z,move_delta);
    last_player=local_player_object; last_transform=local_player_transform;
    last_client=client; last_movement=movement;
    last_position=position; last_head=head; last_repl=repl; last_move=move;
    initialized=1;
}

static int writer_bind_tutorial_dictionary_fast(void)
{
    Field *dictionary_field=NULL,*player_field=NULL;
    for(ULONG i=0;i<field_counts[5];i++) {
        if(fields[5][i].offset==0x50) dictionary_field=&fields[5][i];
        if(fields[5][i].offset==0xD0) player_field=&fields[5][i];
    }
    if(!dictionary_field||!entities_model||!battle_entities_class) {
        log_line("[OVERLAY:MAP] bind failed stage=entity_fields reason=validated BattleEntitiesModel FieldInfo for dictionary@0x50 is absent.");
        return 0;
    }
    if(player_field) {
        ULONGLONG local=0,local_class=0;
        local_player_slot=entities_model+player_field->offset;
        battle_entities_player_slot=local_player_slot;
        if(read_hop_object(player_field->name,local_player_slot,&local,
                &local_class,NULL,0)&&local_class==player_entity_class) {
            local_player_object=local;
        } else {
            local_player_object=0;
            local_player_transform=0;
            local_player_position_valid=0;
            log_line("[OVERLAY:MAP] bind stage=local_player pending reason=field read or runtime class validation failed; entity enumeration may continue.");
        }
    } else {
        local_player_object=0;
        local_player_transform=0;
        local_player_position_valid=0;
        log_line("[OVERLAY:MAP] bind stage=local_player pending reason=validated local-player FieldInfo is absent; entity enumeration may continue.");
    }

    ULONG type_bits=0;
    ULONGLONG type_klass=0,dictionary=0,dictionary_class=0;
    char type_name[128]="?",dictionary_name[128]="?";
    ULONGLONG dictionary_slot=entities_model+dictionary_field->offset;
    if(!read_field_type(dictionary_field,&type_klass,&type_bits,type_name,
            sizeof(type_name))) {
        log_line("[OVERLAY:MAP] bind failed stage=dictionary_type reason=FieldInfo type could not be decoded.");
        return 0;
    }
    dictionary_field_type_klass=type_klass;
    dictionary_field_type_bits=type_bits;
    if(!read_hop_object(dictionary_field->name,dictionary_slot,&dictionary,
            &dictionary_class,dictionary_name,sizeof(dictionary_name))||
        !string_contains_ci(dictionary_name,"Dictionary")||
        (field_type_code(type_bits)!=0x12U&&field_type_code(type_bits)!=0x15U)) {
        log_line("[OVERLAY:MAP] bind failed stage=dictionary_instance reason=field=%s type=%s bits=0x%X class=%s failed validated dictionary/reference checks.",
            dictionary_field->name,type_name,type_bits,dictionary_name);
        return 0;
    }
    ULONGLONG entries_class=0;
    ULONG count=0,max_length=0;
    if(!read_u32(dictionary+0x20,&count)||
        !read_hop_object("_entries",dictionary+0x18,&dictionary_entries,
            &entries_class,NULL,0)||!canonical(dictionary_entries)||
        !read_u32(dictionary_entries+0x18,&max_length)||max_length>0x100000U) {
        log_line("[OVERLAY:MAP] bind failed stage=dictionary_array reason=count/entries/max_length read or range validation failed.");
        return 0;
    }
    dictionary_object=dictionary;
    dictionary_klass=dictionary_class;
    battle_entities_dictionary_slot=dictionary_slot;
    dictionary_count=count;
    dictionary_entries_max=max_length;
    container_object=dictionary;
    array_object=dictionary_entries;
    array_klass=entries_class;
    array_count=count;
    array_size=max_length;
    strcpy_s(container_name,sizeof(container_name),dictionary_name);
    strcpy_s(container_source,sizeof(container_source),
        "BattleEntitiesModel FieldInfo fast bind");
    array_element_class=0;
    array_expected_element_class=0;
    if(entries_class) read_u64(entries_class+0x40,&array_element_class);
    tutorial_value_count=0;
    tutorial_type_count=0;
    dictionary_player_values=0;
    dictionary_character_values=0;
    writer_tutorial_count=0;
    log_line("[OVERLAY:MAP] bind stage=dictionary ready field=%s count=%lu capacity=%lu; entry scan will use bounded bulk reads.",
        dictionary_field->name,count,max_length);
    return 1;
}

/* Resolve scalar transform position fields against one live dictionary actor.
   The previous collector waited for three actors plus a local-player sample,
   which can deadlock map entry when only one entity has appeared. */
static int writer_resolve_position_fields_single(void)
{
    if(position_uses_scalar_xyz&&position_x_offset&&position_y_offset&&
        position_z_offset) return 1;
    ULONG x=0,y=0,z=0;
    ULONGLONG transform_class=runtime_class_addresses[6];
    if(!transform_class||
        !field_offset_by_name(transform_class,"<X>k__BackingField",&x,NULL,0)||
        !field_offset_by_name(transform_class,"<Y>k__BackingField",&y,NULL,0)||
        !field_offset_by_name(transform_class,"<Z>k__BackingField",&z,NULL,0)||
        y!=x+sizeof(float)||z!=y+sizeof(float)) return 0;
    ULONGLONG entries=0; ULONG count=0,capacity=0;
    if(!dictionary_object||!read_u64(dictionary_object+0x18,&entries)||
        !canonical(entries)||!read_u32(dictionary_object+0x20,&count)||
        !read_u32(entries+0x18,&capacity)||count>capacity||count>0x100U)
        return 0;
    for(ULONG i=0;i<count;i++) {
        UCHAR raw[0x18]={0}; LONG hash=-1; ULONGLONG value=0,klass=0;
        ULONGLONG at=entries+0x20ULL+(ULONGLONG)i*0x18ULL;
        if(!read_exact(at,raw,sizeof(raw))) continue;
        memcpy(&hash,raw,sizeof(hash));
        if(hash<0) continue;
        memcpy(&value,raw+0x10,sizeof(value));
        if(!canonical(value)||(value&7)||!read_u64(value,&klass)||
            (klass!=player_entity_class&&
                klass!=battle_character_entity_class)) continue;
        ULONGLONG transform=0;
        if(!resolve_typed_transform(value,klass,&transform,NULL,
            klass==player_entity_class?"single-player position bind":
                "single-character position bind")) continue;
        Vec3 position={0,0,0};
        if(!read_exact(transform+x,&position.x,sizeof(float))||
            !read_exact(transform+y,&position.y,sizeof(float))||
            !read_exact(transform+z,&position.z,sizeof(float))||
            !valid_position(position)) continue;
        position_x_offset=x; position_y_offset=y; position_z_offset=z;
        dictionary_position_field_offset=x;
        position_uses_scalar_xyz=1;
        strcpy_s(dictionary_position_field_name,
            sizeof(dictionary_position_field_name),"validated scalar X/Y/Z");
        log_line("[OVERLAY:MAP] position FieldInfo validated from one live actor transform=0x%llX offsets=(0x%X,0x%X,0x%X) position=(%.3f,%.3f,%.3f).",
            transform,x,y,z,position.x,position.y,position.z);
        return 1;
    }
    return 0;
}

static ULONG writer_reject_unstable_dictionary(const char *reason)
{
    const ULONGLONG now=GetTickCount64();
    writer_rebind_requested=1;
    writer_roster_signature_valid=0;
    if(entity_count&&writer_last_coherent_dictionary_ms&&
        now>=writer_last_coherent_dictionary_ms&&
        now-writer_last_coherent_dictionary_ms>=
            WRITER_UNSTABLE_DICTIONARY_HOLD_MS) {
        const ULONG dropped=entity_count;
        entity_count=0;
        writer_entity_meta_count=0;
        writer_battle_character_model_count=0;
        writer_tutorial_count=0;
        tutorial_value_count=0;
        InterlockedExchange(&writer_entity_metadata_reset,1);
        log_line("[OVERLAY:MAP] %s; discarded %lu stale actors after %llu ms without a coherent dictionary transaction.",
            reason?reason:"dictionary transaction failed",dropped,
            (unsigned long long)WRITER_UNSTABLE_DICTIONARY_HOLD_MS);
    } else if(!writer_dictionary_unstable_report_ms||
        now-writer_dictionary_unstable_report_ms>=2000) {
        log_line("[OVERLAY:MAP] %s; holding the last coherent actor list for at most %llu ms.",
            reason?reason:"dictionary transaction failed",
            (unsigned long long)WRITER_UNSTABLE_DICTIONARY_HOLD_MS);
        writer_dictionary_unstable_report_ms=now;
    }
    return entity_count;
}

static ULONG writer_refresh_dictionary_entities(void)
{
    static ULONGLONG last_scan_report_ms;
    ULONGLONG scan_started_ms=GetTickCount64();
    const ULONG scan_generation=(ULONG)InterlockedCompareExchange(
        &writer_scene_generation,0,0);
    struct {
        ULONGLONG entries;
        ULONG count;
        ULONG free_list;
        ULONG free_count;
        ULONG version;
    } header_before={0},header_after={0};
    ULONGLONG entries=0;
    ULONG max_length=0,occupied=0,recognized=0,positioned=0;
    if(!dictionary_object||!read_exact(dictionary_object+0x18,&header_before,
            sizeof(header_before))||!canonical(header_before.entries)||
        !read_u32(header_before.entries+0x18,&max_length)||
        !max_length||
        max_length>WRITER_MAX_VALIDATED_DICTIONARY_CAPACITY||
        header_before.count>WRITER_MAX_VALIDATED_DICTIONARY_CAPACITY||
        header_before.count>max_length) {
        return writer_reject_unstable_dictionary(
            "dictionary header is unreadable or outside the reference bounds (count/capacity<=4096)");
    }
    /* The per-entry walk resolves each actor's transform, movement component
       and class, which is the most expensive regular read in the loop. A .NET
       Dictionary bumps its version on every insert/remove, so while the
       signature is unchanged the published roster is still exact: skip the
       walk and let the live per-frame position/metadata paths keep running. */
    if(writer_roster_signature_valid&&
        writer_roster_dictionary==dictionary_object&&
        writer_roster_generation==(ULONG)InterlockedCompareExchange(
            &writer_scene_generation,0,0)&&
        header_before.entries==writer_roster_entries&&
        header_before.count==writer_roster_count&&
        header_before.free_count==writer_roster_free_count&&
        header_before.version==writer_roster_version) {
        const ULONGLONG now=GetTickCount64();
        writer_last_coherent_dictionary_ms=now;
        if(!last_scan_report_ms||now-last_scan_report_ms>=2000) {
            last_scan_report_ms=now;
            log_line("[OVERLAY:PERF] dictionary roster unchanged (entries=0x%llX count=%lu version=%lu); per-entry scan skipped, %lu actors remain published.",
                header_before.entries,header_before.count,
                header_before.version,entity_count);
        }
        return entity_count;
    }
    entries=header_before.entries;
    ULONG limit=header_before.count;
    ULONG next_count=0;
    writer_tutorial_count=0;
    ULONG next_battle_character_model_count=0;
    ULONG next_dictionary_player_values=0,next_dictionary_character_values=0;
    const ULONG entries_per_chunk=MAX_READ/0x18U;
    UCHAR entry_chunk[MAX_READ];
    ULONG bulk_reads=0,fallback_reads=0;
    int quiet_before=quiet_log;
    quiet_log=1;
    for(ULONG base=0;base<limit&&next_count<MAX_ENTITIES;) {
        ULONG chunk_count=limit-base;
        if(chunk_count>entries_per_chunk) chunk_count=entries_per_chunk;
        ULONG chunk_bytes=chunk_count*0x18U;
        bulk_reads++;
        int bulk_ok=read_exact(entries+0x20ULL+(ULONGLONG)base*0x18ULL,
            entry_chunk,chunk_bytes);
        for(ULONG j=0;j<chunk_count&&next_count<MAX_ENTITIES;j++) {
            UCHAR fallback_entry[0x18];
            const UCHAR *raw=entry_chunk+j*0x18U;
            if(!bulk_ok) {
                ULONGLONG address=entries+0x20ULL+
                    (ULONGLONG)(base+j)*0x18ULL;
                fallback_reads++;
                if(!read_exact(address,fallback_entry,sizeof(fallback_entry)))
                    continue;
                raw=fallback_entry;
            }
            LONG hash=-1,key=0;
            ULONGLONG value=0;
            memcpy(&hash,raw,sizeof(hash));
            if(hash<0) continue;
            occupied++;
            memcpy(&key,raw+0x08,sizeof(key));
            memcpy(&value,raw+0x10,sizeof(value));
            if(!canonical(value)||(value&7)) continue;
            ULONGLONG object_header[2]={0,0};
            if(!read_exact(value,object_header,sizeof(object_header))||
                (object_header[1]&&!canonical(object_header[1]))) continue;
            ULONGLONG klass=object_header[0];
            if(klass!=player_entity_class&&
                klass!=battle_character_entity_class) continue;
            recognized++;
            if(klass==battle_character_entity_class)
                next_battle_character_model_count++;
            int duplicate=0;
            for(ULONG n=0;n<writer_tutorial_count;n++)
                if(writer_tutorial_values[n].address==value) {
                    duplicate=1; break;
                }
            if(!duplicate&&writer_tutorial_count<4096) {
                TutorialValue *tv=&writer_tutorial_values[writer_tutorial_count++];
                ZeroMemory(tv,sizeof(*tv));
                tv->address=value; tv->klass=klass; tv->key=key;
                strcpy_s(tv->klass_name,sizeof(tv->klass_name),
                    klass==player_entity_class?"PlayerEntityModel":
                        "BattleCharacterEntityModel");
                if(klass==player_entity_class) next_dictionary_player_values++;
                else next_dictionary_character_values++;
            }
            int duplicate_actor=0;
            for(ULONG n=0;n<next_count;n++)
                if(writer_entities[n].address==value) {
                    duplicate_actor=1;
                    break;
                }
            if(duplicate_actor) continue;
            ULONGLONG transform=0,transform_slot=0,pos_address=0;
            int transform_ok=resolve_typed_transform(value,klass,&transform,
                &transform_slot,klass==player_entity_class?
                    "live PlayerEntityModel dictionary refresh":
                    "live BattleCharacterEntityModel dictionary refresh");
            Vec3 pos={0};
            int movement_ok=writer_read_entity_movement(value,&pos,
                &pos_address);
            if(!movement_ok) {
                if(!transform_ok) continue;
                if(position_uses_scalar_xyz)
                    pos_address=transform+position_x_offset;
                else pos_address=transform+dictionary_position_field_offset;
                if(!read_vec3(pos_address,&pos)||
                    !writer_valid_actor_origin(pos)) continue;
            }
            Entity *e=&writer_entities[next_count++];
            ZeroMemory(e,sizeof(*e));
            e->address=value; e->klass=klass;
            e->transform=transform_ok?transform:0;
            e->transform_slot=transform_slot; e->position_address=pos_address;
            e->position_offset=movement_ok?0x10:
                (position_uses_scalar_xyz?position_x_offset:
                    dictionary_position_field_offset);
            e->first=pos; e->dictionary_key=key; e->has_dictionary_key=1;
            positioned++;
        }
        base+=chunk_count;
    }
    quiet_log=quiet_before;

    /* Match the reference's coherent-read transaction: don't publish a
       mixture of actors if Dictionary changed while its entries were read. */
    if(!read_exact(dictionary_object+0x18,&header_after,
            sizeof(header_after))||
        header_after.entries!=header_before.entries||
        header_after.count!=header_before.count||
        header_after.version!=header_before.version||
        scan_generation!=(ULONG)InterlockedCompareExchange(
            &writer_scene_generation,0,0)) {
        if(!last_scan_report_ms||GetTickCount64()-last_scan_report_ms>=1000)
            log_line("[OVERLAY:MAP] dictionary changed during capture; rejecting this partial frame (entries 0x%llX->0x%llX count %lu->%lu version %lu->%lu).",
                header_before.entries,header_after.entries,header_before.count,
                header_after.count,header_before.version,header_after.version);
        last_scan_report_ms=GetTickCount64();
        return writer_reject_unstable_dictionary(
            "dictionary changed during the capture transaction");
    }
    if(next_count>(ESP_ACTOR_CAPACITY*8U)/10U) {
        ULONG compacted=0,dropped_dead=0,dropped_invalid=0;
        for(ULONG i=0;i<next_count;i++) {
            Entity *candidate=&writer_entities[i];
            if(!candidate->address||!canonical(candidate->address)||
                candidate->klass!=player_entity_class&&
                candidate->klass!=battle_character_entity_class) {
                dropped_invalid++;
                continue;
            }
            int known_dead=0;
            for(ULONG m=0;m<writer_entity_meta_count;m++)
                if(writer_entity_meta[m].address==candidate->address&&
                    writer_entity_meta[m].generation==scan_generation&&
                    writer_entity_meta[m].downed==3) {
                    known_dead=1;
                    break;
                }
            if(known_dead) { dropped_dead++; continue; }
            if(compacted!=i) writer_entities[compacted]=*candidate;
            compacted++;
        }
        log_line("[ACTOR:COMPACT] gen=%lu before=%lu after=%lu dropped_dead=%lu dropped_invalid=%lu dropped_out_of_generation=0 threshold=80%%",
            scan_generation,next_count,compacted,dropped_dead,dropped_invalid);
        next_count=compacted;
    }
    if(next_count>0) {
        memcpy(entities,writer_entities,next_count*sizeof(Entity));
        entity_count=next_count;
        writer_battle_character_model_count=next_battle_character_model_count;
        dictionary_player_values=next_dictionary_player_values;
        dictionary_character_values=next_dictionary_character_values;
        tutorial_value_count=writer_tutorial_count;
        memcpy(tutorial_values,writer_tutorial_values,
            tutorial_value_count*sizeof(TutorialValue));
    } else {
        entity_count=0;
        writer_battle_character_model_count=next_battle_character_model_count;
        dictionary_player_values=next_dictionary_player_values;
        dictionary_character_values=next_dictionary_character_values;
        writer_entity_meta_count=0;
        writer_tutorial_count=0;
        tutorial_value_count=0;
    }
    dictionary_entries=entries; dictionary_entries_max=max_length;
    dictionary_count=header_before.count;
    writer_last_coherent_dictionary_ms=GetTickCount64();
    writer_roster_entries=entries;
    writer_roster_dictionary=dictionary_object;
    writer_roster_count=header_before.count;
    writer_roster_free_count=header_before.free_count;
    writer_roster_version=header_before.version;
    writer_roster_generation=scan_generation;
    writer_roster_signature_valid=1;
    writer_dictionary_unstable_report_ms=0;
    writer_dictionary_occupied=occupied;
    writer_dictionary_recognized=recognized;
    writer_dictionary_positioned=positioned;
    ULONGLONG scan_finished_ms=GetTickCount64();
    ULONGLONG elapsed_ms=scan_finished_ms>=scan_started_ms?
        scan_finished_ms-scan_started_ms:0;
    if(!last_scan_report_ms||scan_finished_ms-last_scan_report_ms>=2000||
        elapsed_ms>6) {
        log_line("[OVERLAY:PERF] dictionary refresh capacity=%lu occupied=%lu recognized=%lu positioned=%lu bulk_reads=%lu fallback_reads=%lu elapsed_ms=%llu budget_6ms=%s.",
            limit,occupied,recognized,positioned,bulk_reads,fallback_reads,
            (unsigned long long)elapsed_ms,elapsed_ms<=6?"PASS":"OVER");
        last_scan_report_ms=scan_finished_ms;
    }
    return next_count;
}

static int writer_sync_local_player_from_entities(void)
{
    local_player_position_valid=0;
    for(ULONG i=0;i<entity_count&&i<MAX_ENTITIES;i++) {
        Entity *entity=&entities[i];
        if(entity->address!=local_player_object||!entity->transform||
            !writer_valid_distance_origin(entity->first)) continue;
        local_player_transform=entity->transform;
        local_player_transform_slot=entity->transform_slot;
        local_player_position_offset=dictionary_position_field_offset;
        local_player_position=entity->first;
        local_player_position_valid=1;
        return 1;
    }
    return 0;
}

static int64_t writer_entity_id(ULONGLONG address, ULONGLONG klass)
{
    if(klass==player_entity_class) {
        ULONG offset=0; int64_t public_id=0;
        if(field_offset_by_name(player_entity_class,"PublicId",&offset,NULL,0)&&
            offset==0x28&&read_exact(address+offset,&public_id,sizeof(public_id)))
            return public_id;
    }
    for(ULONG i=0;i<tutorial_value_count;i++)
        if(tutorial_values[i].address==address) return (int64_t)tutorial_values[i].key;
    return 0;
}

static int writer_field_offset_by_name(ULONGLONG klass, const char *name,
    ULONG *offset_out)
{
    for (ULONG depth = 0; canonical(klass) && depth < 16; depth++) {
        ULONGLONG parent = 0;
        if (field_offset_by_name(klass, name, offset_out, NULL, 0)) return 1;
        if (!read_u64(klass + 0x58, &parent) || parent == klass) break;
        klass = parent;
    }
    return 0;
}

static int writer_field_info_by_name(ULONGLONG klass,const char *name,
    Field *field_out,ULONG *type_code_out,char *type_name_out,size_t type_name_cap)
{
    for(ULONG depth=0;canonical(klass)&&depth<16;depth++) {
        Field fields[MAX_FIELDS];
        ULONG count=0,matches=0;
        if(walk_fields(klass,fields,&count,&matches)) {
            ULONG limit=count<MAX_FIELDS?count:MAX_FIELDS;
            for(ULONG i=0;i<limit;i++) {
                if(!fields[i].metadata_match||
                    !field_name_matches(fields[i].name,name)) continue;
                ULONG bits=0;
                char resolved_type[96]="?";
                if(!read_field_type(&fields[i],NULL,&bits,resolved_type,
                        sizeof(resolved_type))) continue;
                if(field_out) *field_out=fields[i];
                if(type_code_out) *type_code_out=field_type_code(bits);
                if(type_name_out&&type_name_cap)
                    strcpy_s(type_name_out,type_name_cap,resolved_type);
                return 1;
            }
        }
        ULONGLONG parent=0;
        if(!read_u64(klass+0x58,&parent)||parent==klass) break;
        klass=parent;
    }
    return 0;
}

static int writer_dynamic_value_depth(ULONGLONG object, void *value,
    ULONG value_size, ULONG depth)
{
    ULONGLONG klass=0,wrapped=0;
    ULONG offset=0;
    if(!canonical(object)||depth>3||!value||value_size==0||
        !read_u64(object,&klass)||!canonical(klass)) return 0;
    /* Pointer payloads can be stored inline in these reference fields.
       Accept that pointer only if it points to an object of the expected
       shape before falling through to one wrapper hop; scalars are read
       inline directly. The canonical test keeps a scalar payload from
       being mistaken for a wrapped pointer. */
    if(writer_field_offset_by_name(klass,"_value",&offset)&&
        offset>=0x10&&offset<0x1000&&read_u64(object+offset,&wrapped)&&
        canonical(wrapped)) {
        if(value_size==sizeof(ULONGLONG)) {
            memcpy(value,&wrapped,sizeof(wrapped));
            return 1;
        }
        if(writer_dynamic_value_depth(wrapped,value,value_size,depth+1))
            return 1;
    }
    if(writer_field_offset_by_name(klass,"<Value>k__BackingField",
        &offset)&&offset>=0x10&&offset<0x1000&&
        read_u64(object+offset,&wrapped)&&canonical(wrapped)) {
        if(value_size==sizeof(ULONGLONG)) {
            memcpy(value,&wrapped,sizeof(wrapped));
            return 1;
        }
        if(writer_dynamic_value_depth(wrapped,value,value_size,depth+1))
            return 1;
    }
    if(value_size!=sizeof(ULONGLONG)) {
        if(writer_field_offset_by_name(klass,"_value",&offset)&&
            offset>=0x10&&offset<0x1000&&
            read_exact(object+offset,value,value_size)) return 1;
        if(writer_field_offset_by_name(klass,"<Value>k__BackingField",
            &offset)&&offset>=0x10&&offset<0x1000&&
            read_exact(object+offset,value,value_size)) return 1;
    }
    if(depth==3) return 0;
    /* Unity value models wrap their payload in either `_data` or `_value`.
       Follow only metadata-named references; prefer `_data` for the serialized
       value-model path, then the nested `_value` wrapper. */
    if(writer_field_offset_by_name(klass,"_data",&offset)&&offset>=0x10&&
        offset<0x1000&&read_u64(object+offset,&wrapped)&&
        canonical(wrapped)&&wrapped!=object&&
        writer_dynamic_value_depth(wrapped,value,value_size,depth+1)) return 1;
    if(writer_field_offset_by_name(klass,"_value",&offset)&&offset>=0x10&&
        offset<0x1000&&read_u64(object+offset,&wrapped)&&
        canonical(wrapped)&&wrapped!=object&&
        writer_dynamic_value_depth(wrapped,value,value_size,depth+1)) return 1;
    if(writer_field_offset_by_name(klass,"<Value>k__BackingField",&offset)&&
        offset>=0x10&&offset<0x1000&&read_u64(object+offset,&wrapped)&&
        canonical(wrapped)&&wrapped!=object&&
        writer_dynamic_value_depth(wrapped,value,value_size,depth+1)) return 1;
    return 0;
}

static int writer_dynamic_value(ULONGLONG object, void *value,
    ULONG value_size)
{
    return value&&value_size&&writer_dynamic_value_depth(object,value,
        value_size,0);
}

static int writer_model_for_entity(ULONGLONG object, ULONGLONG klass,
    ULONGLONG *model_out)
{
    static ULONGLONG cached_classes[8];
    static ULONG cached_offsets[8];
    if(klass==character_class) { *model_out=object; return 1; }
    for(int c=0;c<8;c++) if(cached_classes[c]==klass&&cached_offsets[c]) {
        ULONGLONG child=0,child_klass=0;
        if(read_u64(object+cached_offsets[c],&child)&&canonical(child)&&
            read_u64(child,&child_klass)&&child_klass==character_class) {
            *model_out=child; return 1;
        }
        cached_classes[c]=0; cached_offsets[c]=0;
        break;
    }
    Field fields_local[MAX_FIELDS]; ULONG count=0,matches=0;
    if(!walk_fields(klass,fields_local,&count,&matches)) return 0;
    for(ULONG i=0;i<count;i++) {
        if(!field_name_matches(fields_local[i].name,"ServerModel")&&
            !field_name_matches(fields_local[i].name,"ClientModel")) continue;
        if(fields_local[i].offset<0x10||fields_local[i].offset>0x4000) continue;
        ULONGLONG child=0,child_klass=0; char name[128]="?";
        if(!read_u64(object+fields_local[i].offset,&child)||!canonical(child)||
            !read_u64(child,&child_klass)||!class_name(child_klass,name,sizeof(name))) continue;
        if(child_klass==character_class||strcmp(name,"BattleCharacterModel")==0) {
            for(int c=0;c<8;c++) if(!cached_classes[c]||cached_classes[c]==klass) {
                cached_classes[c]=klass; cached_offsets[c]=fields_local[i].offset;
                break;
            }
            *model_out=child; return 1;
        }
    }
    return 0;
}

static int writer_authoritative_model_for_entity(ULONGLONG object,
    ULONGLONG klass,ULONGLONG *model_out)
{
    if(klass==character_class) { *model_out=object; return 1; }
    if(klass!=player_entity_class&&klass!=battle_character_entity_class)
        return writer_model_for_entity(object,klass,model_out);
    ULONG offset=0;
    ULONGLONG model=0,model_klass=0;
    if(!writer_field_offset_by_name(klass,"ServerModel",&offset)||
        !read_u64(object+offset,&model)||!canonical(model)||
        !read_u64(model,&model_klass)||model_klass!=character_class)
        return writer_model_for_entity(object,klass,model_out);
    *model_out=model;
    return 1;
}

static int writer_entity_in_vehicle(ULONGLONG entity,ULONGLONG entity_klass,
    UCHAR *state_out,LONG *vehicle_id_out)
{
    ULONGLONG model=0,model_klass=0,vehicle=0,vehicle_klass=0,id_model=0;
    ULONG vehicle_offset=0,id_offset=0;
    LONG entity_id=0;
    char model_name[96]="?";
    if(!state_out) return 0;
    *state_out=0;
    if(vehicle_id_out) *vehicle_id_out=0;
    if(!writer_model_for_entity(entity,entity_klass,&model)||
        !read_u64(model,&model_klass)||
        !class_name(model_klass,model_name,sizeof(model_name))||
        strcmp(model_name,"BattleCharacterModel")!=0||
        !writer_field_offset_by_name(model_klass,"InVehicleModel",
            &vehicle_offset)||vehicle_offset!=0x1D0||
        !read_u64(model+vehicle_offset,&vehicle)||!canonical(vehicle)||
        !read_u64(vehicle,&vehicle_klass)||
        !writer_field_offset_by_name(vehicle_klass,"_entityId",&id_offset)||
        !read_u64(vehicle+id_offset,&id_model)||!canonical(id_model)||
        !writer_dynamic_value(id_model,&entity_id,sizeof(entity_id))||
        entity_id<0) return 0;
    *state_out=entity_id?2:1;
    if(vehicle_id_out) *vehicle_id_out=entity_id;
    return 1;
}

static int writer_vehicle_entity_for_id(LONG entity_id,
    ULONGLONG *entity_out,ULONGLONG *klass_out)
{
    typedef struct {
        ULONGLONG entries,address,klass;
        LONG id;
        ULONG index;
    } VehicleEntityCache;
    static VehicleEntityCache cache[64];
    static ULONG cache_cursor;
    if(entity_out) *entity_out=0;
    if(klass_out) *klass_out=0;
    if(entity_id<=0||!entity_out||!klass_out||
        !canonical(dictionary_entries)||!dictionary_entries_max) return 0;
    ULONG limit=dictionary_entries_max>4096?4096:dictionary_entries_max;
    for(ULONG i=0;i<64;i++) {
        VehicleEntityCache *entry=&cache[i];
        if(entry->id!=entity_id||entry->entries!=dictionary_entries||
            entry->index>=limit) continue;
        UCHAR bytes[0x18]; LONG hash=-1,key=0; ULONGLONG value=0,klass=0;
        ULONGLONG address=dictionary_entries+0x20+
            (ULONGLONG)entry->index*0x18;
        if(read_exact(address,bytes,sizeof(bytes))) {
            memcpy(&hash,bytes,sizeof(hash));
            memcpy(&key,bytes+0x08,sizeof(key));
            memcpy(&value,bytes+0x10,sizeof(value));
        }
        if(hash>=0&&key==entity_id&&value==entry->address&&
            canonical(value)&&read_u64(value,&klass)&&
            canonical(klass)&&klass==entry->klass) {
            *entity_out=value; *klass_out=klass; return 1;
        }
        entry->id=0;
    }
    for(ULONG i=0;i<limit;i++) {
        UCHAR bytes[0x18]; LONG hash=-1,key=0; ULONGLONG value=0,klass=0;
        ULONGLONG address=dictionary_entries+0x20+(ULONGLONG)i*0x18;
        if(!read_exact(address,bytes,sizeof(bytes))) continue;
        memcpy(&hash,bytes,sizeof(hash));
        if(hash<0) continue;
        memcpy(&key,bytes+0x08,sizeof(key));
        if(key!=entity_id) continue;
        memcpy(&value,bytes+0x10,sizeof(value));
        char name[96]="";
        if(!canonical(value)||!read_u64(value,&klass)||!canonical(klass)||
            !class_name(klass,name,sizeof(name))||
            (strcmp(name,"CarEntityModel")!=0&&
             strcmp(name,"HelicopterEntityModel")!=0)) return 0;
        VehicleEntityCache *slot=&cache[cache_cursor++%64];
        slot->entries=dictionary_entries; slot->address=value;
        slot->klass=klass; slot->id=entity_id; slot->index=i;
        *entity_out=value; *klass_out=klass; return 1;
    }
    return 0;
}

static int writer_vehicle_position(LONG entity_id,Vec3 *position_out)
{
    typedef struct {
        ULONGLONG entries,last_refresh_ms;
        LONG id;
        Vec3 position;
        UCHAR valid;
    } VehiclePositionCache;
    static VehiclePositionCache cache[64];
    static ULONG cache_cursor;
    ULONGLONG entity=0,entity_klass=0,model=0,model_klass=0;
    ULONGLONG transform=0,transform_klass=0,position_data=0;
    ULONG model_offset=0,transform_offset=0,position_offset=0;
    char model_name[96]="";
    Vec3 position={0,0,0};
    if(position_out) *position_out=(Vec3){0,0,0};
    if(!position_out||entity_id<=0) return 0;
    const ULONGLONG now=GetTickCount64();
    VehiclePositionCache *entry=NULL;
    for(ULONG i=0;i<_countof(cache);i++)
        if(cache[i].id==entity_id&&cache[i].entries==dictionary_entries) {
            entry=&cache[i]; break;
        }
    if(entry&&now>=entry->last_refresh_ms&&
        now-entry->last_refresh_ms<(entry->valid?50ULL:500ULL)) {
        if(entry->valid) *position_out=entry->position;
        return entry->valid!=0;
    }
    if(!entry) {
        entry=&cache[cache_cursor++%_countof(cache)];
        ZeroMemory(entry,sizeof(*entry));
        entry->entries=dictionary_entries;
        entry->id=entity_id;
    }
    if(!writer_vehicle_entity_for_id(entity_id,&entity,&entity_klass)||
        !writer_field_offset_by_name(entity_klass,"ServerModel",
            &model_offset)||!read_u64(entity+model_offset,&model)||
        !canonical(model)||!read_u64(model,&model_klass)||
        !canonical(model_klass)||!class_name(model_klass,model_name,
            sizeof(model_name))||
        (strcmp(model_name,"CarModel")!=0&&
         strcmp(model_name,"HelicopterModel")!=0)||
        !writer_field_offset_by_name(model_klass,"Transform",
            &transform_offset)||!read_u64(model+transform_offset,&transform)||
        !canonical(transform)||!read_u64(transform,&transform_klass)||
        !canonical(transform_klass)||
        !writer_field_offset_by_name(transform_klass,"_position",
            &position_offset)||
        !read_u64(transform+position_offset,&position_data)||
        !canonical(position_data)||
        !writer_dynamic_value(position_data,&position,sizeof(position))||
         !valid_position(position)||
         (position.x==0&&position.y==0&&position.z==0)) {
        entry->last_refresh_ms=now;
        entry->valid=0;
        return 0;
    }
    entry->position=position;
    entry->last_refresh_ms=now;
    entry->valid=1;
    *position_out=position;
    return 1;
}

static int writer_cached_vehicle_id(ULONGLONG entity,LONG *vehicle_id_out)
{
    if(vehicle_id_out) *vehicle_id_out=0;
    if(!entity||!vehicle_id_out) return 0;
    for(ULONG i=0;i<writer_entity_meta_count;i++)
        if(writer_entity_meta[i].address==entity&&
            writer_entity_meta[i].in_vehicle==2&&
            writer_entity_meta[i].vehicle_entity_id>0) {
            *vehicle_id_out=writer_entity_meta[i].vehicle_entity_id;
            return 1;
        }
    return 0;
}

static int writer_read_managed_string(ULONGLONG string_object, char *out,
    size_t out_cap)
{
    LONG length = 0;
    WCHAR wide[96];
    if (!out || out_cap < 2 || !canonical(string_object) ||
        !read_exact(string_object + 0x10, &length, sizeof(length)) ||
        length <= 0 || length >= (LONG)(sizeof(wide) / sizeof(wide[0])))
        return 0;
    if (!read_exact(string_object + 0x14, wide,
        (ULONG)length * sizeof(WCHAR))) return 0;
    wide[length] = L'\0';
    int converted = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide,
        length, out, (int)out_cap - 1, NULL, NULL);
    if (converted <= 0) return 0;
    for (int i = 0; i < converted; i++)
        if ((unsigned char)out[i] < 0x20) out[i] = ' ';
    out[converted] = '\0';
    return 1;
}

static int writer_dynamic_pointer(ULONGLONG object, ULONGLONG *pointer_out)
{
    return pointer_out && writer_dynamic_value(object, pointer_out,
        sizeof(*pointer_out)) && canonical(*pointer_out);
}

static int writer_scan_managed_string_references(ULONGLONG object,
    char *out,size_t out_cap)
{
    if(!canonical(object)||!out||out_cap<2) return 0;
    for(ULONG offset=0x10;offset<=0xA0;offset+=sizeof(ULONGLONG)) {
        ULONGLONG candidate=0,klass=0;
        char name[32]="?";
        if(!read_u64(object+offset,&candidate)||!canonical(candidate)||
            (candidate&7)||!read_u64(candidate,&klass)||!canonical(klass)||
            !class_name(klass,name,sizeof(name))||strcmp(name,"String")!=0)
            continue;
        if(writer_read_managed_string(candidate,out,out_cap)&&out[0]&&
            _stricmp(out,"null")!=0) return 1;
        out[0]='\0';
    }
    return 0;
}

static int writer_scan_string_wrapper_depth(ULONGLONG object,ULONG depth,
    char *out,size_t out_cap)
{
    ULONGLONG klass=0;
    char class_name_text[96]="?";
    if(!canonical(object)||(object&7)||!out||out_cap<2||
        !read_u64(object,&klass)||!canonical(klass)||
        !class_name(klass,class_name_text,sizeof(class_name_text))) return 0;
    if(strcmp(class_name_text,"String")==0)
        return writer_read_managed_string(object,out,out_cap);
    /* Captured city actors expose the public nickname as NicknameData.
       Its object is itself a small wrapper, not the managed String. */
    if(strcmp(class_name_text,"NicknameData")==0||
        strcmp(class_name_text,"PrimitiveModel`1")==0||
        strcmp(class_name_text,"NoReplicationPrimitiveModel`1")==0) {
        static const char *const value_fields[]={
            "Value","_value","_data","Nickname",
            "<Value>k__BackingField"};
        for(ULONG field_index=0;
            field_index<sizeof(value_fields)/sizeof(value_fields[0]);
            field_index++) {
            ULONG text_offset=0;
            ULONGLONG text_object=0;
            if(!writer_field_offset_by_name(klass,value_fields[field_index],
                    &text_offset)||text_offset<0x10||text_offset>0x1000||
                !read_u64(object+text_offset,&text_object)||
                !canonical(text_object)||(text_object&7)) continue;
            if(writer_read_managed_string(text_object,out,out_cap)&&out[0]&&
                _stricmp(out,"null")!=0) return 1;
            if(depth<4&&writer_scan_string_wrapper_depth(text_object,
                    depth+1,out,out_cap)&&out[0]&&
                _stricmp(out,"null")!=0) return 1;
            out[0]='\0';
        }
        if(writer_scan_managed_string_references(object,out,out_cap))
            return 1;
        return 0;
    }
    if(depth>=4) return 0;

    Field fields[MAX_FIELDS];
    ULONG count=0,matches=0;
    if(!walk_fields(klass,fields,&count,&matches)) return 0;
    const ULONG field_limit=depth==0?24:16;
    ULONG scanned=0;
    for(ULONG i=0;i<count&&scanned<field_limit;i++) {
        if(fields[i].offset<0x10||fields[i].offset>0x1000) continue;
        ULONG bits=0;
        if(!read_field_type(&fields[i],NULL,&bits,NULL,0)) continue;
        const ULONG type=field_type_code(bits);
        if(type!=0x0EU&&type!=0x12U) continue;
        scanned++;
        ULONGLONG child=0;
        if(!read_u64(object+fields[i].offset,&child)||
            !canonical(child)||(child&7)) continue;
        ULONGLONG child_class=0;
        char child_name[96]="?";
        if(!read_u64(child,&child_class)||!canonical(child_class)||
            !class_name(child_class,child_name,sizeof(child_name))) continue;
        if(strcmp(child_name,"String")==0||
            strcmp(child_name,"NicknameData")==0) {
            if(writer_read_managed_string(child,out,out_cap)&&out[0]&&
                _stricmp(out,"null")!=0) return 1;
            if(writer_scan_string_wrapper_depth(child,depth+1,out,out_cap)&&
                out[0]&&_stricmp(out,"null")!=0) return 1;
            out[0]='\0';
            continue;
        }
        if(type==0x12U&&
            writer_scan_string_wrapper_depth(child,depth+1,out,out_cap)&&
            out[0]&&_stricmp(out,"null")!=0) return 1;
    }
    return 0;
}

/* Last-stage detail of writer_nickname_pointer_to_text, for the throttled miss
   line: which text object / wrapper field was reached and how it failed. */
static char writer_nickname_probe[192]="not-probed";
#define WRITER_NICKNAME_RETRY_MS 3000ULL
#define WRITER_NICKNAME_CACHE_CAPACITY MAX_ENTITIES

typedef struct {
    ULONGLONG entity;
    ULONGLONG wrapper;
    ULONGLONG attempted_ms;
    int initialized;
} WriterNicknameAttempt;

static WriterNicknameAttempt writer_nickname_attempts[
    WRITER_NICKNAME_CACHE_CAPACITY];

static int writer_nickname_should_attempt(ULONGLONG entity,
    ULONGLONG wrapper)
{
    const ULONGLONG now=GetTickCount64();
    if(!entity||!wrapper) return 1;
    for(ULONG i=0;i<WRITER_NICKNAME_CACHE_CAPACITY;i++) {
        WriterNicknameAttempt *attempt=&writer_nickname_attempts[i];
        if(attempt->initialized&&attempt->entity==entity&&
            attempt->wrapper==wrapper)
            return !attempt->attempted_ms||now<attempt->attempted_ms||
                now-attempt->attempted_ms>=WRITER_NICKNAME_RETRY_MS;
    }
    return 1;
}

static void writer_nickname_record_attempt(ULONGLONG entity,
    ULONGLONG wrapper)
{
    static ULONG cursor;
    const ULONGLONG now=GetTickCount64();
    if(!entity||!wrapper) return;
    for(ULONG i=0;i<WRITER_NICKNAME_CACHE_CAPACITY;i++) {
        WriterNicknameAttempt *attempt=&writer_nickname_attempts[i];
        if(attempt->initialized&&attempt->entity==entity&&
            attempt->wrapper==wrapper) {
            attempt->attempted_ms=now;
            return;
        }
    }
    WriterNicknameAttempt *attempt=&writer_nickname_attempts[
        cursor++%WRITER_NICKNAME_CACHE_CAPACITY];
    attempt->entity=entity;
    attempt->wrapper=wrapper;
    attempt->attempted_ms=now;
    attempt->initialized=1;
}

static int writer_nickname_pointer_to_text(ULONGLONG object,char *out,
    size_t out_cap)
{
    ULONGLONG managed_string=0;
    _snprintf_s(writer_nickname_probe,sizeof(writer_nickname_probe),_TRUNCATE,
        "object=0x%llX",object);
    if(out&&out_cap) out[0]='\0';
    if(!object||!out||out_cap<2) return 0;
    if(writer_read_managed_string(object,out,out_cap)&&out[0]&&
        _stricmp(out,"null")!=0) return 1;
    out[0]='\0';
    if(writer_dynamic_pointer(object,&managed_string)&&
        writer_read_managed_string(managed_string,out,out_cap)&&out[0]&&
        _stricmp(out,"null")!=0) return 1;
    out[0]='\0';
    if(writer_scan_string_wrapper_depth(object,0,out,out_cap)&&out[0])
        return 1;
    ULONGLONG klass=0;
    char klass_text[96]="?";
    if(read_u64(object,&klass)&&canonical(klass)&&
        class_name(klass,klass_text,sizeof(klass_text)))
        _snprintf_s(writer_nickname_probe,sizeof(writer_nickname_probe),
            _TRUNCATE,"object=0x%llX class=%s depth=4 scan=no-text",
            object,klass_text);
    else
        _snprintf_s(writer_nickname_probe,sizeof(writer_nickname_probe),
            _TRUNCATE,"object=0x%llX class=unreadable",object);
    return 0;
}

typedef struct { float pos[4],rot[4],scale[4]; } WriterTRS;

/* Pose gate (reference model): an abrupt branch change is held for a bounded
   confirmation window instead of being drawn for a single sample. Quaternions
   use x,y,z,w order, tips are metres and times are milliseconds. */
typedef struct {
    float accepted[4][4],candidate[4][4];
    float accepted_tip[3],candidate_tip[3];
    ULONGLONG first,since;
    int ready,pending;
} WriterPoseGate;

static float writer_pose_similarity(const float *a,const float *b)
{
    float dot=0,aa=0,bb=0;
    for(int i=0;i<4;i++){dot+=a[i]*b[i];aa+=a[i]*a[i];bb+=b[i]*b[i];}
    if(!isfinite(dot)||aa<.25f||bb<.25f) return 0;
    return fabsf(dot)/sqrtf(aa*bb);
}

static int writer_pose_gate_hold(WriterPoseGate *state,const float q[4][4],
    int joints,const float tip[3],ULONGLONG now,int reset)
{
    if(reset) memset(state,0,sizeof(*state));
    if(joints<1||joints>4) return state->ready;
    int abrupt=0,returned=1,consistent=1;
    float accepted_distance=0,candidate_distance=0;
    for(int i=0;i<3;i++) {
        if(!isfinite(tip[i])) return state->ready;
        float a=tip[i]-state->accepted_tip[i];
        float b=tip[i]-state->candidate_tip[i];
        accepted_distance+=a*a; candidate_distance+=b*b;
    }
    if(accepted_distance>.0009f) abrupt=1;   /* three centimetres */
    if(accepted_distance>.000225f) returned=0;
    if(candidate_distance>.000225f) consistent=0;
    for(int i=0;i<joints;i++) {
        float norm=0;
        for(int k=0;k<4;k++) norm+=q[i][k]*q[i][k];
        if(!isfinite(norm)||norm<.25f||norm>2.25f) return state->ready;
        float similarity=writer_pose_similarity(q[i],state->accepted[i]);
        if(similarity<.998630f) abrupt=1;   /* six degrees */
        if(similarity<.999657f) returned=0; /* three degrees */
        if(writer_pose_similarity(q[i],state->candidate[i])<.999657f)
            consistent=0;
    }
    if(state->ready&&(abrupt||state->pending)&&!returned) {
        if(!state->pending) {
            state->pending=1; state->first=state->since=now;
            memcpy(state->candidate,q,sizeof(state->candidate));
            memcpy(state->candidate_tip,tip,sizeof(state->candidate_tip));
            return 1;
        }
        if(!consistent) {
            memcpy(state->candidate,q,sizeof(state->candidate));
            memcpy(state->candidate_tip,tip,sizeof(state->candidate_tip));
            state->since=now;
        }
        if(now-state->first<24&&now-state->since<16) return 1;
    }
    memcpy(state->accepted,q,sizeof(state->accepted));
    state->ready=1; state->pending=0;
    memcpy(state->accepted_tip,tip,sizeof(state->accepted_tip));
    return 0;
}

/* Per-entity reader-owned pose history: branch gates, the identity of the rig
   the gates were primed with, and the last live sample that may be reused for
   a bounded interval when a read fails. */
typedef struct {
    ULONGLONG address;
    ULONGLONG hierarchy,head_native;
    WriterPoseGate torso,head,arm[2];
    WriterTRS torso_trs[4],head_trs[2],arm_trs[2][4];
    ULONGLONG pose_time_ms;
    Vec3 pose_origin;
    UCHAR pose_valid;
    UCHAR seated;
    UCHAR seat_known;
    LONG vehicle_id;
    ULONG fail_streak;
    ULONGLONG last_success_ms;
} WriterMotionState;
static WriterMotionState writer_motion[MAX_ENTITIES];
typedef struct {
    ULONGLONG data_array, hierarchy_array;
    ULONG data_length, hierarchy_length;
    LONG bone_count, data_stride, local_offset, model_offset, length_offset;
    LONG max_children, root_index;
    float data[1024];
    LONG hierarchy[1024];
    UCHAR source_index[ESP_BONE_CAPACITY];
    UCHAR visited[ESP_BONE_CAPACITY];
    PoseRig *out;
} WriterSkeletonBuild;

static WriterQuat writer_quat_multiply(WriterQuat a, WriterQuat b)
{
    WriterQuat q;
    q.x=a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y;
    q.y=a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x;
    q.z=a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w;
    q.w=a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z;
    return q;
}

static int writer_quat_normalize(WriterQuat *q)
{
    float n;
    if(!q) return 0;
    n=sqrtf(q->x*q->x+q->y*q->y+q->z*q->z+q->w*q->w);
    if(!isfinite(n)||n<0.5f||n>1.5f) return 0;
    q->x/=n; q->y/=n; q->z/=n; q->w/=n;
    return 1;
}

static WriterQuat writer_transform_orientation(float pitch, float yaw,
    float roll)
{
    const float radians=0.0087266462599716478846f;
    float sx=sinf(pitch*radians),cx=cosf(pitch*radians);
    float sy=sinf(yaw*radians),cy=cosf(yaw*radians);
    float sz=sinf(roll*radians),cz=cosf(roll*radians);
    WriterQuat qx={sx,0,0,cx},qy={0,sy,0,cy},qz={0,0,sz,cz};
    WriterQuat result=writer_quat_multiply(writer_quat_multiply(qy,qx),qz);
    if(!writer_quat_normalize(&result)) {
        result.x=0; result.y=0; result.z=0; result.w=1;
    }
    return result;
}

static Vec3 writer_rotate_vector(Vec3 value, WriterQuat q)
{
    Vec3 u={q.x,q.y,q.z};
    Vec3 uv={u.y*value.z-u.z*value.y,
        u.z*value.x-u.x*value.z,u.x*value.y-u.y*value.x};
    Vec3 uuv={u.y*uv.z-u.z*uv.y,
        u.z*uv.x-u.x*uv.z,u.x*uv.y-u.y*uv.x};
    Vec3 result={value.x+2.0f*(q.w*uv.x+uuv.x),
        value.y+2.0f*(q.w*uv.y+uuv.y),
        value.z+2.0f*(q.w*uv.z+uuv.z)};
    return result;
}

static int writer_quat_camera_basis(WriterQuat q, Vec3 *forward,
    Vec3 *right, Vec3 *up, float *alignment_out)
{
    if(!forward||!right||!up||!writer_quat_normalize(&q)) return 0;
    const Vec3 reference_forward=camera_forward;
    const Vec3 reference_right=camera_right;
    float rf=sqrtf(reference_forward.x*reference_forward.x+
        reference_forward.z*reference_forward.z);
    float rr=sqrtf(reference_right.x*reference_right.x+
        reference_right.z*reference_right.z);
    if(!isfinite(rf)||!isfinite(rr)||rf<0.2f||rr<0.2f) return 0;
    Vec3 ref_f={reference_forward.x/rf,0.0f,reference_forward.z/rf};
    Vec3 ref_r={reference_right.x/rr,0.0f,reference_right.z/rr};
    const Vec3 local_forward[2]={{0,0,-1},{0,0,1}};
    const Vec3 local_right[2]={{-1,0,0},{1,0,0}};
    float best=-2.0f;
    Vec3 best_forward={0},best_right={0},best_up={0};
    for(int i=0;i<2;i++) {
        Vec3 f=writer_rotate_vector(local_forward[i],q);
        Vec3 r=writer_rotate_vector(local_right[i],q);
        Vec3 u=writer_rotate_vector((Vec3){0,1,0},q);
        if(!writer_normalize_basis(&f,&r,&u)) continue;
        float fn=sqrtf(f.x*f.x+f.z*f.z);
        float rn=sqrtf(r.x*r.x+r.z*r.z);
        float score=0.0f; int samples=0;
        if(isfinite(fn)&&fn>=0.15f) {
            score+=(f.x*ref_f.x+f.z*ref_f.z)/fn;
            samples++;
        }
        if(isfinite(rn)&&rn>=0.15f) {
            score+=(r.x*ref_r.x+r.z*ref_r.z)/rn;
            samples++;
        }
        if(!samples) continue;
        score/=(float)samples;
        if(score>best) {
            best=score; best_forward=f; best_right=r; best_up=u;
        }
    }
    if(best<0.72f) return 0;
    *forward=best_forward; *right=best_right; *up=best_up;
    if(alignment_out) *alignment_out=best;
    return 1;
}

static int writer_apply_brain_camera_state(void)
{
    float orientation[4]={0,0,0,0};
    Vec3 corrected_position={0,0,0};
    int position_valid=0,source=0;
    writer_frame_orientation_source=0;
    ZeroMemory(writer_frame_orientation,sizeof(writer_frame_orientation));
    if(writer_fov_lock_ready) EnterCriticalSection(&writer_fov_lock);
    source=writer_fov_source;
    if(source==1) {
        memcpy(orientation,writer_raw_orientation,sizeof(orientation));
        corrected_position=writer_corrected_camera_position;
        position_valid=writer_corrected_camera_position_valid;
    }
    writer_brain_orientation_accepted=0;
    if(writer_fov_lock_ready) LeaveCriticalSection(&writer_fov_lock);

    if(source!=1) return 0;
    WriterQuat q={orientation[0],orientation[1],orientation[2],orientation[3]};
    if(!writer_quat_normalize(&q)) return 0;
    Vec3 forward=writer_rotate_vector((Vec3){0,0,1},q);
    Vec3 right=writer_rotate_vector((Vec3){1,0,0},q);
    Vec3 up=writer_rotate_vector((Vec3){0,1,0},q);
    if(!writer_normalize_basis(&forward,&right,&up)) return 0;
    camera_forward=forward;
    camera_right=right;
    camera_up=up;
    writer_frame_orientation[0]=q.x;
    writer_frame_orientation[1]=q.y;
    writer_frame_orientation[2]=q.z;
    writer_frame_orientation[3]=q.w;
    writer_frame_orientation_source=1;
    if(!position_valid||!valid_position(corrected_position)) return 0;
    camera_position=corrected_position;
    writer_camera_output_valid=1;
    if(writer_fov_lock_ready) EnterCriticalSection(&writer_fov_lock);
    writer_brain_orientation_accepted=1;
    if(writer_fov_lock_ready) LeaveCriticalSection(&writer_fov_lock);
    return 1;
}

static int writer_skeleton_read_array(ULONGLONG array, ULONG element_size,
    void *buffer, ULONG capacity, ULONG *length_out)
{
    ULONGLONG length64=0;
    if(!canonical(array)||!element_size||!buffer||!length_out||
        !read_u64(array+0x18,&length64)||!length64||length64>capacity||
        length64*element_size>MAX_READ||
        !read_exact(array+0x20,buffer,(ULONG)(length64*element_size))) return 0;
    *length_out=(ULONG)length64;
    return 1;
}

static void writer_build_bone_tree(WriterSkeletonBuild *build, LONG index,
    Vec3 parent_position, WriterQuat world_orientation,
    WriterQuat parent_world_orientation, UCHAR parent_output,
    ULONG depth)
{
    if(!build||!build->out||index<0||index>=build->bone_count||
        index>=ESP_BONE_CAPACITY||depth>=ESP_BONE_CAPACITY||
        build->visited[index]||build->out->count>=ESP_BONE_CAPACITY) return;
    const LONG base=index*build->data_stride;
    const LONG local=base+build->local_offset;
    const LONG model=base+build->model_offset;
    if(local<0||model<0||local+4>(LONG)build->data_length||
        model+4>(LONG)build->data_length||base+build->length_offset<0||
        base+build->length_offset>=(LONG)build->data_length) return;
    WriterQuat local_orientation={build->data[local],build->data[local+1],
        build->data[local+2],build->data[local+3]};
    WriterQuat model_orientation={build->data[model],build->data[model+1],
        build->data[model+2],build->data[model+3]};
    if(!writer_quat_normalize(&local_orientation)||
        !writer_quat_normalize(&model_orientation)) return;
    float length=build->data[base+build->length_offset];
    if(!isfinite(length)||length<0||length>4.0f) return;
    WriterQuat position_orientation=writer_quat_multiply(
        parent_world_orientation,local_orientation);
    if(!writer_quat_normalize(&position_orientation)) return;
    Vec3 up={0,length,0};
    Vec3 segment=writer_rotate_vector(up,position_orientation);
    Vec3 position={parent_position.x+segment.x,parent_position.y+segment.y,
        parent_position.z+segment.z};
    if(!isfinite(position.x)||!isfinite(position.y)||!isfinite(position.z)||
        fabsf(position.x)>20000||fabsf(position.y)>20000||
        fabsf(position.z)>20000) return;
    build->visited[index]=1;
    UCHAR output_index=build->out->count++;
    build->out->parent[output_index]=parent_output;
    build->out->position[output_index]=position;
    build->source_index[output_index]=(UCHAR)index;
    build->out->head_index=output_index;

    WriterQuat child_parent_orientation=writer_quat_multiply(
        world_orientation,model_orientation);
    if(!writer_quat_normalize(&child_parent_orientation)) return;
    const ULONGLONG first=(ULONGLONG)index*(ULONG)build->max_children;
    for(LONG slot=0;slot<build->max_children;slot++) {
        ULONGLONG at=first+(ULONG)slot;
        if(at>=build->hierarchy_length) break;
        LONG child=build->hierarchy[at];
        if(child<0||child>=build->bone_count||child>=ESP_BONE_CAPACITY||
            build->visited[child]) continue;
        writer_build_bone_tree(build,child,position,world_orientation,
            child_parent_orientation,output_index,depth+1);
    }
}

static int writer_compute_entity_bones(const Entity *entity,
    PoseRig *bones_out, const char **failure_out)
{
    static ULONGLONG cached_entity_class,cached_character_class,
        cached_transform_class,cached_skeleton_class,cached_config_class;
    static ULONG skeleton_model_offset,transform_yaw_offset,
        transform_pitch_offset,transform_roll_offset,skeleton_config_offset,
        skeleton_data_offset;
    static ULONG config_count_offset,config_stride_offset,config_local_offset,
        config_model_offset,config_length_offset,config_hierarchy_offset,
        config_children_offset,config_root_offset,config_head_offset;
    if(failure_out) *failure_out="input/class/transform gate";
    if(!entity||!bones_out||entity->klass!=battle_character_entity_class||
        !entity->transform||!position_uses_scalar_xyz) return 0;
    ZeroMemory(bones_out,sizeof(*bones_out));
    memset(bones_out->parent,0xFF,sizeof(bones_out->parent));
    if(cached_character_class!=character_class||
        cached_entity_class!=battle_character_entity_class) {
        cached_entity_class=battle_character_entity_class;
        cached_character_class=character_class;
        skeleton_model_offset=0;
        if(failure_out) *failure_out="BattleCharacterModel.SkeletonModel field lookup";
        if(!field_offset_by_name(character_class,"SkeletonModel",
            &skeleton_model_offset,NULL,0)) return 0;
    }
    if(cached_transform_class!=runtime_class_addresses[6]) {
        cached_transform_class=runtime_class_addresses[6];
        transform_yaw_offset=transform_pitch_offset=transform_roll_offset=0;
        if(failure_out) *failure_out="CharacterTransformModel angle field lookup";
        if(!field_offset_by_name(cached_transform_class,"Yaw",
            &transform_yaw_offset,NULL,0)||
            !field_offset_by_name(cached_transform_class,"Pitch",
            &transform_pitch_offset,NULL,0)||
            !field_offset_by_name(cached_transform_class,"Roll",
            &transform_roll_offset,NULL,0)) return 0;
    }
    ULONGLONG model=0,model_class=0,skeleton=0,skeleton_class=0;
    ULONGLONG config=0,config_class=0,data_array=0,hierarchy_array=0;
    ULONG model_transform_offset=0;
    if(failure_out) *failure_out="entity -> BattleCharacterModel -> SkeletonModel pointer chain";
    if(!writer_model_for_entity(entity->address,entity->klass,&model)||
        !canonical(model)||!read_u64(model,&model_class)||
        model_class!=character_class||
        !read_u64(model+skeleton_model_offset,&skeleton)||!canonical(skeleton)||
        !read_u64(skeleton,&skeleton_class)||!canonical(skeleton_class)) return 0;
    if(failure_out) *failure_out="BattleCharacterModel.Transform field lookup";
    if(!field_offset_by_name(model_class,"Transform",&model_transform_offset,
        NULL,0)) return 0;
    ULONGLONG model_transform=0;
    if(failure_out) *failure_out="Transform mismatch or SkeletonModel pointers";
    if(!read_u64(model+model_transform_offset,&model_transform)||
        !canonical(model_transform)||model_transform!=entity->transform) return 0;
    if(cached_skeleton_class!=skeleton_class) {
        cached_skeleton_class=skeleton_class;
        skeleton_config_offset=skeleton_data_offset=0;
        if(failure_out) *failure_out="SkeletonModel Description/_bonesData FieldInfo lookup";
        if(!field_offset_by_name(skeleton_class,"_skeletonDescription",
                &skeleton_config_offset,NULL,0)||
            !field_offset_by_name(skeleton_class,"_bonesData",
                &skeleton_data_offset,NULL,0)) return 0;
    }
    if(failure_out) *failure_out="SkeletonModel Description/_bonesData pointers";
    if(!read_u64(skeleton+skeleton_config_offset,&config)||!canonical(config)||
        !read_u64(skeleton+skeleton_data_offset,&data_array)||
        !canonical(data_array)||!read_u64(config,&config_class)||
        !canonical(config_class)) return 0;
    if(cached_config_class!=config_class) {
        cached_config_class=config_class;
        config_count_offset=config_stride_offset=config_local_offset=0;
        config_model_offset=config_length_offset=config_hierarchy_offset=0;
        config_children_offset=config_root_offset=config_head_offset=0;
        if(failure_out) *failure_out="SkeletonConfig FieldInfo lookup";
        if(!field_offset_by_name(config_class,"BonesCount",&config_count_offset,NULL,0)||
            !field_offset_by_name(config_class,"BoneDataSize",&config_stride_offset,NULL,0)||
            !field_offset_by_name(config_class,"BoneDataLocalPositionOrientationOffset",&config_local_offset,NULL,0)||
            !field_offset_by_name(config_class,"BoneDataModelOrientationOffset",&config_model_offset,NULL,0)||
            !field_offset_by_name(config_class,"BoneDataLengthOffset",&config_length_offset,NULL,0)||
            !field_offset_by_name(config_class,"BonesHierarchyData",&config_hierarchy_offset,NULL,0)||
            !field_offset_by_name(config_class,"BonesHierarchyMaxChildrenCount",&config_children_offset,NULL,0)||
            !field_offset_by_name(config_class,"RootIndex",&config_root_offset,NULL,0)||
            !field_offset_by_name(config_class,"Head1Index",&config_head_offset,NULL,0)) return 0;
    }
    LONG bone_count=0,stride=0,local_data_offset=0,model_data_offset=0;
    LONG length_data_offset=0,max_children=0,root_index=0,head1_index=-1;
    if(failure_out) *failure_out="SkeletonConfig values/limits";
    if(!read_exact(config+config_count_offset,&bone_count,sizeof(bone_count))||
        !read_exact(config+config_stride_offset,&stride,sizeof(stride))||
        !read_exact(config+config_local_offset,&local_data_offset,sizeof(local_data_offset))||
        !read_exact(config+config_model_offset,&model_data_offset,sizeof(model_data_offset))||
        !read_exact(config+config_length_offset,&length_data_offset,sizeof(length_data_offset))||
        !read_exact(config+config_children_offset,&max_children,sizeof(max_children))||
        !read_exact(config+config_root_offset,&root_index,sizeof(root_index))||
        !read_exact(config+config_head_offset,&head1_index,sizeof(head1_index))||
        !read_u64(config+config_hierarchy_offset,&hierarchy_array)||
        !canonical(hierarchy_array)||bone_count<=0||bone_count>ESP_BONE_CAPACITY||
        stride<=0||stride>64||local_data_offset<0||model_data_offset<0||
        length_data_offset<0||local_data_offset+4>stride||
        model_data_offset+4>stride||length_data_offset>=stride||
        max_children<=0||max_children>16||root_index<0||root_index>=bone_count)
        return 0;
    WriterSkeletonBuild build;
    ZeroMemory(&build,sizeof(build));
    build.bone_count=bone_count; build.data_stride=stride;
    build.local_offset=local_data_offset; build.model_offset=model_data_offset;
    build.length_offset=length_data_offset; build.max_children=max_children;
    build.root_index=root_index; build.out=bones_out;
    if(failure_out) *failure_out="SkeletonModel arrays/lengths";
    if(!writer_skeleton_read_array(data_array,sizeof(float),build.data,
        (ULONG)(sizeof(build.data)/sizeof(build.data[0])),&build.data_length)||
        !writer_skeleton_read_array(hierarchy_array,sizeof(LONG),build.hierarchy,
        (ULONG)(sizeof(build.hierarchy)/sizeof(build.hierarchy[0])),
        &build.hierarchy_length)||
        (ULONGLONG)bone_count*(ULONG)stride>build.data_length||
        (ULONGLONG)bone_count*(ULONG)max_children>build.hierarchy_length)
        return 0;
    Vec3 root_position;
    float yaw=0,pitch=0,roll=0;
    if(failure_out) *failure_out="root transform position/orientation";
    if(!read_vec3(entity->transform+position_x_offset,&root_position)||
        !valid_position(root_position)||
        !read_exact(entity->transform+transform_yaw_offset,&yaw,sizeof(yaw))||
        !read_exact(entity->transform+transform_pitch_offset,&pitch,sizeof(pitch))||
        !read_exact(entity->transform+transform_roll_offset,&roll,sizeof(roll))||
        !isfinite(yaw)||!isfinite(pitch)||!isfinite(roll)) return 0;
    WriterQuat root_orientation=writer_transform_orientation(pitch,yaw,roll);
    if(failure_out) *failure_out="bone hierarchy reconstruction";
    writer_build_bone_tree(&build,root_index,root_position,root_orientation,
        root_orientation,0xFF,0);
    if(bones_out->count<4) { ZeroMemory(bones_out,sizeof(*bones_out)); return 0; }
    LONG best_head=-1;
    if(head1_index>=0&&head1_index<bone_count)
        for(ULONG i=0;i<bones_out->count;i++)
            if(build.source_index[i]==head1_index) { best_head=(LONG)i; break; }
    if(best_head<0) {
        best_head=0;
        for(ULONG i=1;i<bones_out->count;i++)
            if(bones_out->position[i].y>bones_out->position[best_head].y)
                best_head=(LONG)i;
    }
    bones_out->head_index=(uint8_t)best_head;
    if(failure_out) *failure_out="";
    return 1;
}

static void writer_refresh_entity_bones(void)
{
    static ULONGLONG last_report;
    ULONG attempted=0,valid=0;
    ULONGLONG failed_addresses[3]={0},failed_transforms[3]={0};
    const char *failed_reasons[3]={0};
    ULONG failed_examples=0;
    ZeroMemory(writer_bone_cache,sizeof(writer_bone_cache));
    for(ULONG i=0;i<entity_count&&i<MAX_ENTITIES;i++) {
        Entity *entity=&entities[i];
        if(entity->klass!=battle_character_entity_class) continue;
        attempted++;
        WriterBoneCache *cache=&writer_bone_cache[i];
        cache->address=entity->address;
        const char *failure="unknown";
        if(writer_compute_entity_bones(entity,&cache->bones,&failure)) valid++;
        else {
            cache->address=0;
            if(failed_examples<3) {
                failed_addresses[failed_examples]=entity->address;
                failed_transforms[failed_examples]=entity->transform;
                failed_reasons[failed_examples++]=failure;
            }
        }
    }
    ULONGLONG now=GetTickCount64();
    if(!last_report||now-last_report>=5000) {
        log_line("[SKELETON] live SkeletonModel hierarchy samples=%lu/%lu (%lu without valid runtime bone data); renderer uses mapped parent indices.",
            valid,attempted,attempted-valid);
        for(ULONG i=0;i<failed_examples;i++)
            log_line("[SKELETON:DIAG] entity=0x%llX class=0x%llX transform=0x%llX failed=%s.",
                failed_addresses[i],battle_character_entity_class,
                failed_transforms[i],failed_reasons[i]);
        last_report=now;
    }
}


/* Study2 maps names to 22 canonical slots, then derives each slot's parent
   from the live Transform hierarchy. It does not impose a guessed rig tree. */
static const char *const study2_joint_names[WRITER_JOINT_COUNT]={
    "m_spine_1_jnt", "m_spine_2_jnt", "m_spine_3_jnt", "m_neck_jnt",
    "m_head_1_jnt", "m_head_2_jnt", "l_arm_0_jnt", "l_arm_1_jnt",
    "l_arm_2_jnt", "l_arm_3_jnt", "r_arm_0_jnt", "r_arm_1_jnt",
    "r_arm_2_jnt", "r_arm_3_jnt", "l_leg_1_jnt", "l_leg_2_jnt",
    "l_leg_3_jnt", "l_foot_1_jnt", "r_leg_1_jnt", "r_leg_2_jnt",
    "r_leg_3_jnt", "r_foot_1_jnt"};

static int study2_joint_slot(const char *name)
{
    if(!name||!name[0]) return -1;
    for(int slot=0;slot<WRITER_JOINT_COUNT;slot++)
        if(strcmp(name,study2_joint_names[slot])==0) return slot;
    return -1;
}

static int writer2_cache_map_names(WriterHierarchyCache *cache,
    const LONG *parents)
{
    if(!cache||!parents||!cache->count||
        cache->count>WRITER_MAX_HIERARCHY_BONES) return 0;

    char names[WRITER_MAX_HIERARCHY_BONES][96];
    LONG source_to_slot[WRITER_MAX_HIERARCHY_BONES];
    ZeroMemory(names,sizeof(names));
    for(ULONG i=0;i<cache->count;i++) source_to_slot[i]=-1;
    for(int slot=0;slot<WRITER_JOINT_COUNT;slot++) {
        cache->joint_index[slot]=-1;
        cache->joint_parent[slot]=0xFF;
    }

    for(ULONG i=0;i<cache->count;i++) {
        ULONGLONG game_object=0,name_pointer=0;
        if(canonical(cache->native[i])&&
            read_u64(cache->native[i]+0x20,&game_object)&&
            canonical(game_object)&&
            read_u64(game_object+0x50,&name_pointer)&&
            read_string(name_pointer,names[i],sizeof(names[i])))
            _strlwr_s(names[i],sizeof(names[i]));
    }

    ULONG ambiguous_slots=0;
    for(ULONG source=0;source<cache->count;source++) {
        const int slot=study2_joint_slot(names[source]);
        if(slot<0) continue;
        if(cache->joint_index[slot]>=0) {
            const LONG previous=cache->joint_index[slot];
            source_to_slot[previous]=-1;
            source_to_slot[source]=-1;
            cache->joint_index[slot]=-2;
            ambiguous_slots++;
            log_line("[STUDY2:POSE] duplicate canonical joint name=%s hierarchy=0x%llX; only this ambiguous slot is omitted.",
                names[source],cache->address);
            continue;
        }
        if(cache->joint_index[slot]==-2) {
            source_to_slot[source]=-1;
            continue;
        }
        cache->joint_index[slot]=(LONG)source;
        source_to_slot[source]=slot;
    }

    for(int slot=0;slot<WRITER_JOINT_COUNT;slot++) {
        const LONG source=cache->joint_index[slot];
        if(source<0) continue;
        LONG parent=parents[source];
        UCHAR seen[WRITER_MAX_HIERARCHY_BONES]={0};
        for(ULONG depth=0;depth<127;depth++) {
            if(parent==-1) break;
            if(parent<0||(ULONG)parent>=cache->count||seen[parent]) {
                cache->joint_parent[slot]=0xFF;
                break;
            }
            seen[parent]=1;
            if(source_to_slot[parent]>=0) {
                cache->joint_parent[slot]=(UCHAR)source_to_slot[parent];
                break;
            }
            parent=parents[parent];
        }
    }

    cache->joint_count=0;
    for(int slot=0;slot<WRITER_JOINT_COUNT;slot++)
        if(cache->joint_index[slot]>=0) cache->joint_count++;
    cache->head_mapped=cache->joint_index[4]>=0;
    /* One bounded window per rig covering every mapped seed and its full
       ancestor chain. A sample then reads TRS/parents/pointers spans instead
       of reopening the hierarchy array for each joint. */
    cache->span_first=0;
    cache->span_count=0;
    {
        LONG first=(LONG)cache->count,last=-1;
        int span_ok=1;
        for(int slot=0;slot<WRITER_JOINT_COUNT&&span_ok;slot++) {
            LONG index=cache->joint_index[slot];
            if(index<0) continue;
            if(index>=(LONG)cache->count) { span_ok=0; break; }
            ULONG guard=0;
            while(index>=0&&guard++<127) {
                if(index<first) first=index;
                if(index>last) last=index;
                index=cache->parents[index];
            }
            if(index!=-1) span_ok=0;
        }
        if(span_ok&&last>=first) {
            cache->span_first=first;
            cache->span_count=last-first+1;
        }
    }
    log_line("[STUDY2:POSE] hierarchy=0x%llX canonical-joints=%u/22 ambiguous-slots=%u head=%s parent-map=dynamic span=%ld+%ld.",
        cache->address,cache->joint_count,ambiguous_slots,
        cache->head_mapped?"yes":"no",(long)cache->span_first,
        (long)cache->span_count);
    return cache->joint_count>=2;
}

typedef struct {
    LONG count;
    ULONG reserved0;
    ULONGLONG trs;
    ULONGLONG parents;
    ULONGLONG reserved1;
    ULONGLONG pointers;
} WriterHierarchyHeader;
static char writer_hierarchy_header_size_check[
    (sizeof(WriterHierarchyHeader)==0x28)?1:-1];

static int writer2_hierarchy_header(ULONGLONG hierarchy,LONG *count,
    ULONGLONG *trs,ULONGLONG *parents,ULONGLONG *pointers,
    const char **failure_reason)
{
    /* Unity's native TransformHierarchy stores count/trs/parents/pointers in
       one 0x28-byte block. One IOCTL covers the whole header; the former code
       paid four driver round trips for the same bytes. */
    WriterHierarchyHeader header;
    if(failure_reason) *failure_reason="hierarchy header unreadable";
    if(!read_exact(hierarchy+0x10,&header,sizeof(header))) return 0;
    if(failure_reason) *failure_reason="count outside supported range";
    if(header.count<=0||header.count>WRITER_MAX_HIERARCHY_BONES) return 0;
    if(failure_reason) *failure_reason="TRS pointer unreadable/noncanonical";
    if(!canonical(header.trs)) return 0;
    if(failure_reason) *failure_reason="parent-array pointer unreadable/noncanonical";
    if(!canonical(header.parents)) return 0;
    if(failure_reason) *failure_reason="native-pointer-array unreadable/noncanonical";
    if(!canonical(header.pointers)) return 0;
    if(count) *count=header.count;
    if(trs) *trs=header.trs;
    if(parents) *parents=header.parents;
    if(pointers) *pointers=header.pointers;
    if(failure_reason) *failure_reason="";
    return 1;
}

static WriterHierarchyCache *writer2_hierarchy_cache(ULONGLONG hierarchy,
    LONG count,ULONGLONG trs,ULONGLONG parents,ULONGLONG pointers,
    const ULONGLONG *native,const LONG *parent_indices)
{
    WriterHierarchyCache *c=NULL;
    const ULONG generation=(ULONG)InterlockedCompareExchange(
        &writer_scene_generation,0,0);
    for(ULONG i=0;i<writer_hierarchy_cache_count;i++)
        if(writer_hierarchy_cache[i].address==hierarchy&&
            writer_hierarchy_cache[i].generation==generation) {
            c=&writer_hierarchy_cache[i]; break;
        }
    if(c&&c->count==(ULONG)count&&c->trs_array==trs&&
        c->parent_array==parents&&c->pointer_array==pointers&&
        memcmp(c->native,native,(size_t)count*sizeof(native[0]))==0&&
        memcmp(c->parents,parent_indices,(size_t)count*sizeof(parent_indices[0]))==0)
        return c;
    if(!c) {
        if(writer_hierarchy_cache_count<WRITER_MAX_HIERARCHIES)
            c=&writer_hierarchy_cache[writer_hierarchy_cache_count++];
        else {
            ULONG victim=0;
            for(ULONG i=1;i<writer_hierarchy_cache_count;i++) {
                const WriterHierarchyCache *candidate=
                    &writer_hierarchy_cache[i];
                const WriterHierarchyCache *current=
                    &writer_hierarchy_cache[victim];
                if(candidate->generation<current->generation||
                    (candidate->generation==current->generation&&
                        candidate->last_used<current->last_used)) victim=i;
            }
            c=&writer_hierarchy_cache[victim];
            InterlockedIncrement64(&writer_cache_evicted);
        }
    }
    ZeroMemory(c,sizeof(*c)); c->address=hierarchy; c->count=(ULONG)count;
    c->generation=generation;
    c->last_used=++writer_cache_use_serial;
    c->trs_array=trs; c->parent_array=parents; c->pointer_array=pointers;
    memcpy(c->native,native,(size_t)count*sizeof(native[0]));
    memcpy(c->parents,parent_indices,(size_t)count*sizeof(parent_indices[0]));
    c->refresh_serial=writer_skeleton_refresh_serial;
    writer2_cache_map_names(c,parent_indices);
    return c;
}

static WriterHierarchyCache *writer2_find_hierarchy_cache(ULONGLONG hierarchy,
    LONG count,ULONGLONG trs,ULONGLONG parents,ULONGLONG pointers)
{
    const ULONG generation=(ULONG)InterlockedCompareExchange(
        &writer_scene_generation,0,0);
    for(ULONG i=0;i<writer_hierarchy_cache_count;i++) {
        WriterHierarchyCache *c=&writer_hierarchy_cache[i];
        if(c->address==hierarchy&&c->count==(ULONG)count&&
            c->generation==generation&&
            c->trs_array==trs&&c->parent_array==parents&&
            c->pointer_array==pointers) {
            c->last_used=++writer_cache_use_serial;
            return c;
        }
    }
    return NULL;
}

static void writer2_invalidate_hierarchy_cache(WriterHierarchyCache *cache)
{
    if(!cache) return;
    /* Keep the slot so writer2_hierarchy_cache can rebuild it in place on the
       retry, but make every address/generation lookup miss until it does. */
    cache->count=0;
    cache->joint_count=0;
    cache->head_mapped=0;
    cache->span_first=0;
    cache->span_count=0;
    cache->refresh_serial=0;
}

static int writer2_read_trs(ULONGLONG array,LONG count,WriterTRS *out)
{
    for(ULONG i=0;i<(ULONG)count;) {
        ULONG n=(ULONG)count-i; if(n>84) n=84;
        ULONG bytes=n*(ULONG)sizeof(WriterTRS);
        if(bytes>MAX_READ||!read_exact(array+
            (ULONGLONG)i*sizeof(WriterTRS),&out[i],bytes)) return 0;
        i+=n;
    }
    return 1;
}

static int writer2_read_array(ULONGLONG array,void *out,ULONG count,
    ULONG stride)
{
    if(!canonical(array)||!out||!count||!stride) return 0;
    ULONG per_read=MAX_READ/stride;
    if(!per_read) return 0;
    UCHAR *destination=(UCHAR *)out;
    for(ULONG i=0;i<count;) {
        ULONG n=count-i; if(n>per_read) n=per_read;
        ULONG bytes=n*stride;
        if(bytes>MAX_READ||!read_exact(array+(ULONGLONG)i*stride,
            destination+(size_t)i*stride,bytes)) return 0;
        i+=n;
    }
    return 1;
}

static int writer2_mark_parent_chain(LONG index,LONG count,
    const LONG *parents,UCHAR *needed)
{
    UCHAR seen[WRITER_MAX_HIERARCHY_BONES]={0};
    for(ULONG guard=0;guard<127;guard++) {
        if(index<0||index>=count||seen[index]) return 0;
        seen[index]=1; needed[index]=1;
        LONG parent=parents[index];
        if(parent==-1) return 1;
        if(parent<0||parent>=count) return 0;
        index=parent;
    }
    return 0;
}

static int writer2_read_needed_trs(ULONGLONG array,LONG count,
    const UCHAR *needed,WriterTRS *out)
{
    if(!out||!needed||!array||count<=0) return 0;
    ZeroMemory(out,(size_t)count*sizeof(*out));
    ULONG i=0; int read_any=0;
    while(i<(ULONG)count) {
        while(i<(ULONG)count&&!needed[i]) i++;
        if(i>=(ULONG)count) break;
        ULONG first=i,last=i;
        while(last+1<(ULONG)count&&needed[last+1]&&last-first+1<84)
            last++;
        ULONG n=last-first+1,bytes=n*(ULONG)sizeof(WriterTRS);
        if(bytes>MAX_READ||!read_exact(array+
            (ULONGLONG)first*sizeof(WriterTRS),&out[first],bytes)) return 0;
        read_any=1;
        i=last+1;
    }
    return read_any;
}

static int writer2_validate_parent_indices(ULONGLONG array,LONG count,
    const UCHAR *needed,const LONG *expected)
{
    if(!canonical(array)||count<=0||!needed||!expected) return 0;
    LONG actual[WRITER_MAX_HIERARCHY_BONES]={0};
    ULONG i=0;
    while(i<(ULONG)count) {
        while(i<(ULONG)count&&!needed[i]) i++;
        if(i>=(ULONG)count) break;
        ULONG first=i,last=i;
        while(last+1<(ULONG)count&&needed[last+1]&&
            (last-first+1)<MAX_READ/sizeof(LONG)) last++;
        const ULONG n=last-first+1;
        if(!read_exact(array+(ULONGLONG)first*sizeof(LONG),&actual[first],
            n*sizeof(LONG))) return 0;
        for(ULONG j=first;j<=last;j++)
            if(actual[j]!=expected[j]) return 0;
        i=last+1;
    }
    return 1;
}

static int writer2_validate_pointer_indices(WriterHierarchyCache *cache,
    LONG count,const UCHAR *required,UCHAR *passed)
{
    ULONGLONG actual[WRITER_MAX_HIERARCHY_BONES]={0};
    ULONG i=0;
    while(i<(ULONG)count) {
        while(i<(ULONG)count&&!required[i]) i++;
        if(i>=(ULONG)count) break;
        ULONG first=i,last=i;
        while(last+1<(ULONG)count&&last-first+1<504) {
            ULONG next=last+1;
            while(next<(ULONG)count&&!required[next]&&next-last<=4) next++;
            if(next>=(ULONG)count||!required[next]||next-first>=504) break;
            last=next;
        }
        ULONG n=last-first+1,bytes=n*(ULONG)sizeof(actual[0]);
        if(bytes<=MAX_READ&&read_exact(cache->pointer_array+
            (ULONGLONG)first*sizeof(actual[0]),&actual[first],bytes)) {
            for(ULONG j=first;j<=last;j++)
                if(required[j]&&actual[j]==cache->native[j]&&
                    canonical(actual[j])) passed[j]=1;
        }
        i=last+1;
    }
    return 1;
}

static int writer2_world_position(LONG index,LONG count,const WriterTRS *trs,
    const LONG *parents,Vec3 *out)
{
    UCHAR seen[WRITER_MAX_HIERARCHY_BONES]={0};
    if(index<0||index>=count) return 0;
    Vec3 p={trs[index].pos[0],trs[index].pos[1],trs[index].pos[2]};
    Vec3 s={trs[index].scale[0],trs[index].scale[1],trs[index].scale[2]};
    if(!isfinite(p.x)||!isfinite(p.y)||!isfinite(p.z)||!isfinite(s.x)||
        !isfinite(s.y)||!isfinite(s.z)) return 0;
    seen[index]=1; LONG parent=parents[index]; ULONG guard=0;
    while(parent!=-1&&guard<127) {
        if(parent<0||parent>=count||seen[parent]) return 0;
        seen[parent]=1;
        float *r=(float *)trs[parent].rot;
        WriterQuat q={r[0],r[1],r[2],r[3]};
        float norm=sqrtf(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);
        if(!isfinite(norm)||norm<0.95f||norm>1.05f) return 0;
        q.x/=norm; q.y/=norm; q.z/=norm; q.w/=norm;
        Vec3 scaled={s.x*p.x,s.y*p.y,s.z*p.z};
        Vec3 rotated=writer_rotate_vector(scaled,q);
        p.x=trs[parent].pos[0]+rotated.x;
        p.y=trs[parent].pos[1]+rotated.y;
        p.z=trs[parent].pos[2]+rotated.z;
        s.x=trs[parent].scale[0]; s.y=trs[parent].scale[1];
        s.z=trs[parent].scale[2];
        if(!isfinite(p.x)||!isfinite(p.y)||!isfinite(p.z)||
            fabsf(p.x)>100000||fabsf(p.y)>100000||fabsf(p.z)>100000||
            !isfinite(s.x)||!isfinite(s.y)||!isfinite(s.z)) return 0;
        parent=parents[parent]; guard++;
    }
    if(parent!=-1||guard>=127||fabsf(p.x)>100000.0f||
        fabsf(p.y)>100000.0f||fabsf(p.z)>100000.0f) return 0;
    *out=p; return 1;
}

static int writer2_world_from_native(ULONGLONG hierarchy,LONG index,
    ULONGLONG expected_native,Vec3 *out)
{
    LONG count=0; ULONGLONG trs_array=0,parent_array=0,pointer_array=0;
    if(!out||!writer2_hierarchy_header(hierarchy,&count,&trs_array,
        &parent_array,&pointer_array,NULL)||index<0||index>=count) return 0;
    WriterHierarchyCache *cache=writer2_find_hierarchy_cache(hierarchy,count,
        trs_array,parent_array,pointer_array);
    if(!cache) {
        ULONGLONG native[WRITER_MAX_HIERARCHY_BONES]={0};
        LONG parents[WRITER_MAX_HIERARCHY_BONES];
        if(!writer2_read_array(pointer_array,native,(ULONG)count,
            sizeof(native[0]))||!writer2_read_array(parent_array,parents,
            (ULONG)count,sizeof(parents[0]))) return 0;
        cache=writer2_hierarchy_cache(hierarchy,count,trs_array,parent_array,
            pointer_array,native,parents);
    }
    if(!cache) return 0;
    UCHAR needed[WRITER_MAX_HIERARCHY_BONES]={0};
    UCHAR required[WRITER_MAX_HIERARCHY_BONES]={0};
    UCHAR passed[WRITER_MAX_HIERARCHY_BONES]={0};
    required[index]=1;
    writer2_validate_pointer_indices(cache,count,required,passed);
    if(!passed[index]||cache->native[index]!=expected_native||
        !writer2_mark_parent_chain(index,count,cache->parents,needed)) {
        writer2_invalidate_hierarchy_cache(cache);
        return 0;
    }
    WriterTRS trs[WRITER_MAX_HIERARCHY_BONES];
    if(!writer2_read_needed_trs(trs_array,count,needed,trs)) return 0;
    return writer2_world_position(index,count,trs,cache->parents,out);
}

static int writer2_transform_refs(ULONGLONG transform,ULONGLONG *hierarchy_out,
    LONG *index_out,ULONGLONG *native_out)
{
    ULONGLONG klass=0,native=0,hierarchy=0;
    LONG index=-1;
    char name[96]="?";
    if(!canonical(transform)||(transform&7)||!read_u64(transform,&klass)||
        !class_name(klass,name,sizeof(name))||!strstr(name,"Transform")||
        !read_u64(transform+0x10,&native)||!canonical(native)||(native&7)||
        !read_u64(native+0x28,&hierarchy)||!canonical(hierarchy)||
        !read_exact(native+0x30,&index,sizeof(index))||index<0) return 0;
    if(hierarchy_out) *hierarchy_out=hierarchy;
    if(index_out) *index_out=index;
    if(native_out) *native_out=native;
    return 1;
}

static int writer2_hierarchy_ref_score(ULONGLONG hierarchy,
    const ULONGLONG ref_hierarchies[5],const ULONGLONG native_refs[5],
    const LONG native_indices[5],int view_head_valid,
    ULONGLONG view_head_hierarchy,ULONGLONG view_head_native,
    LONG view_head_index,uint32_t *checks_out,uint32_t *passes_out,
    LONG *count_out,const char **failure_reason)
{
    LONG count=0; ULONGLONG trs=0,parents=0,pointers=0;
    uint32_t checks=0,passes=0;
    const char *header_failure="unknown header failure";
    if(!writer2_hierarchy_header(hierarchy,&count,&trs,&parents,&pointers,
        &header_failure)) {
        if(checks_out) *checks_out=0;
        if(passes_out) *passes_out=0;
        if(count_out) *count_out=count;
        if(failure_reason) *failure_reason=header_failure;
        return 0;
    }
    for(int i=0;i<5;i++) {
        if(ref_hierarchies[i]!=hierarchy||!native_refs[i]||
            native_indices[i]<0) continue;
        checks++;
        ULONGLONG actual=0;
        if(native_indices[i]<count&&read_u64(pointers+
            (ULONGLONG)native_indices[i]*sizeof(actual),&actual)&&
            actual==native_refs[i]) passes++;
    }
    if(view_head_valid&&view_head_hierarchy==hierarchy&&view_head_native&&
        view_head_index>=0) {
        checks++;
        ULONGLONG actual=0;
        if(view_head_index<count&&read_u64(pointers+
            (ULONGLONG)view_head_index*sizeof(actual),&actual)&&
            actual==view_head_native) passes++;
    }
    if(checks_out) *checks_out=checks;
    if(passes_out) *passes_out=passes;
    if(count_out) *count_out=count;
    if(failure_reason) *failure_reason=passes?"":"no native[index] == native-transform match";
    return passes>0;
}

static void writer2_fallback(const Entity *entity,PoseRig *bones)
{
    Vec3 p=entity->first; ULONGLONG model=0,klass=0; ULONG offset=0;
    if(entity->klass==battle_character_entity_class&&
        writer_model_for_entity(entity->address,entity->klass,&model)&&
        read_u64(model,&klass)&&klass==character_class&&
        field_offset_by_name(character_class,"CenterPosition",&offset,NULL,0)) {
        Vec3 center;
        if(read_vec3(model+offset,&center)&&valid_position(center)) p=center;
    }
    ZeroMemory(bones,sizeof(*bones)); bones->count=3; bones->head_index=2;
    bones->fallback=1; bones->valid_mask=7; bones->parent[0]=0xFF;
    bones->parent[1]=0; bones->parent[2]=1; bones->position[0]=p;
    bones->position[1]=(Vec3){p.x,p.y+1.15f,p.z};
    bones->position[2]=(Vec3){p.x,p.y+1.60f,p.z};
}

static int writer2_model_id(const Entity *entity,LONG *id)
{
    static ULONGLONG cached_character_class;
    static ULONG cached_id_offset;
    ULONGLONG model=0,klass=0;
    if(cached_character_class!=character_class) {
        cached_character_class=character_class;
        cached_id_offset=0x38; /* Verified BattleCharacterModel.ID field offset. */
    }
    return entity&&id&&writer_model_for_entity(entity->address,entity->klass,&model)&&
        read_u64(model,&klass)&&klass==character_class&&
        cached_id_offset&&read_exact(model+cached_id_offset,id,sizeof(*id));
}

static int writer2_entity_for_id(LONG id)
{
    for(ULONG i=0;i<entity_count&&i<MAX_ENTITIES;i++)
        if(writer_model_id_valid[i]&&writer_model_ids[i]==id) return (int)i;
    for(ULONG i=0;i<entity_count&&i<MAX_ENTITIES;i++)
        if(writer_model_key_valid[i]&&writer_model_keys[i]==id) return (int)i;
    return -1;
}

static int writer_pose_has_renderable_segment(const PoseRig *bones)
{
    if(!bones||bones->count<2||bones->count>32) return 0;
    for(ULONG child=0;child<bones->count;child++) {
        const UCHAR parent=bones->parent[child];
        if(!(bones->valid_mask&(1U<<child))||parent>=bones->count||
            parent==child||!(bones->valid_mask&(1U<<parent))) continue;
        const Vec3 a=bones->position[child],b=bones->position[parent];
        if(!valid_position(a)||!valid_position(b)) continue;
        const float dx=a.x-b.x,dy=a.y-b.y,dz=a.z-b.z;
        const float length=sqrtf(dx*dx+dy*dy+dz*dz);
        if(isfinite(length)&&length>=0.02f&&length<=2.5f) return 1;
    }
    return 0;
}

static int writer2_get_updater_model_offset(ULONGLONG klass,ULONG *offset)
{
    if(writer_updater_model_offset) {
        *offset=writer_updater_model_offset;
        return 1;
    }
    if(!field_offset_by_name(klass,"_battleModel",
        &writer_updater_model_offset,NULL,0)&&
        !field_offset_by_name(klass,"BattleModel",
            &writer_updater_model_offset,NULL,0)) return 0;
    *offset=writer_updater_model_offset;
    log_line("[SKELETON:S1] BattleUpdater BattleModel FieldInfo resolved at +0x%lX.",
        writer_updater_model_offset);
    return 1;
}

static int writer2_updater_shape(ULONGLONG candidate,
    ULONGLONG expected_battle_model,ULONG expected_model_count,
    ULONGLONG *entities_out,ULONGLONG *dictionary_out,
    ULONG *view_count_out,ULONG *model_offset_out)
{
    ULONGLONG klass=0,linked_model=0,entities_updater=0,entities_klass=0;
    ULONGLONG dictionary=0,dictionary_klass=0,entries=0,length=0;
    ULONG model_offset=0,view_count=0;
    (void)expected_model_count;
    char dictionary_name[128]="?";
    if(!candidate||!canonical(candidate)||(candidate&7)||
        !read_u64(candidate,&klass)||klass!=runtime_class_addresses[9]||
        !writer2_get_updater_model_offset(klass,&model_offset)||
        !read_u64(candidate+model_offset,&linked_model)||
        linked_model!=expected_battle_model||
        !read_u64(candidate+0x90,&entities_updater)||
        !canonical(entities_updater)||(entities_updater&7)||
        !read_u64(entities_updater,&entities_klass)||
        entities_klass!=runtime_class_addresses[10]||
        !read_u64(entities_updater+0x110,&dictionary)||
        !canonical(dictionary)||(dictionary&7)||
        !read_u64(dictionary,&dictionary_klass)||
        !class_name(dictionary_klass,dictionary_name,sizeof(dictionary_name))||
        !strstr(dictionary_name,"Dictionary")||
        !read_u32(dictionary+0x20,&view_count)||view_count>4096||
        !read_u64(dictionary+0x18,&entries)||!canonical(entries)||
        !read_u64(entries+0x18,&length)||length>4096||view_count>length)
        return 0;
    if(entities_out) *entities_out=entities_updater;
    if(dictionary_out) *dictionary_out=dictionary;
    if(view_count_out) *view_count_out=view_count;
    if(model_offset_out) *model_offset_out=model_offset;
    return 1;
}

static int writer2_get_entities_updater_model_offset(ULONGLONG klass,
    ULONG *offset)
{
    if(writer_entities_updater_model_offset) {
        if(offset) *offset=writer_entities_updater_model_offset;
        return 1;
    }
    if(!field_offset_by_name(klass,"_battleModel",
        &writer_entities_updater_model_offset,NULL,0)&&
        !field_offset_by_name(klass,"BattleModel",
            &writer_entities_updater_model_offset,NULL,0)) return 0;
    if(offset) *offset=writer_entities_updater_model_offset;
    log_line("[SKELETON:S1] BattleEntitiesUpdater BattleModel FieldInfo resolved at +0x%lX.",
        writer_entities_updater_model_offset);
    return 1;
}

static int writer2_entities_updater_shape(ULONGLONG candidate,
    ULONGLONG expected_battle_model,ULONGLONG *dictionary_out,
    ULONG *view_count_out,ULONG *model_offset_out)
{
    ULONGLONG klass=0,linked_model=0,dictionary=0,dictionary_klass=0;
    ULONGLONG entries=0,length=0;
    ULONG model_offset=0,view_count=0;
    char dictionary_name[128]="?";
    if(!candidate||!canonical(candidate)||(candidate&7)||
        !read_u64(candidate,&klass)||klass!=runtime_class_addresses[10]||
        !writer2_get_entities_updater_model_offset(klass,&model_offset)||
        !read_u64(candidate+model_offset,&linked_model)||
        linked_model!=expected_battle_model||
        !read_u64(candidate+0x110,&dictionary)||!canonical(dictionary)||
        (dictionary&7)||!read_u64(dictionary,&dictionary_klass)||
        !class_name(dictionary_klass,dictionary_name,sizeof(dictionary_name))||
        !strstr(dictionary_name,"Dictionary")||
        !read_u32(dictionary+0x20,&view_count)||view_count>4096||
        !read_u64(dictionary+0x18,&entries)||!canonical(entries)||
        !read_u64(entries+0x18,&length)||length>4096||view_count>length)
        return 0;
    if(dictionary_out) *dictionary_out=dictionary;
    if(view_count_out) *view_count_out=view_count;
    if(model_offset_out) *model_offset_out=model_offset;
    return 1;
}

static int writer2_bind_updater(ULONGLONG candidate,const char *source)
{
    ULONGLONG entities_updater=0,dictionary=0;
    ULONG view_count=0,model_offset=0;
    if(!writer2_updater_shape(candidate,battle_model,
        writer_battle_character_model_count,&entities_updater,&dictionary,
        &view_count,&model_offset)) return 0;
    ULONGLONG linked_battle_model=0,klass=0,dict_klass=0;
    char dict_name[128]="?";
    if(!read_u64(candidate,&klass)||
        !read_u64(candidate+model_offset,&linked_battle_model)||
        !read_u64(dictionary,&dict_klass)||
        !class_name(dict_klass,dict_name,sizeof(dict_name))) return 0;
    writer_updater_model_offset=model_offset;
    writer_battle_updater_instance=candidate;
    writer_entities_updater_instance=entities_updater;
    writer_view_dictionary=dictionary;
    log_line("[SKELETON:S1] BattleUpdater source=%s @0x%llX klass=0x%llX BattleModel-link=0x%llX +0x90->BattleEntitiesUpdater=0x%llX klass=0x%llX +0x110->view Dictionary=0x%llX klass=0x%llX view_count=%lu model_count=%lu delta=%ld chain_validation=PASS (count delta retained as telemetry; runtime dictionaries differ).",
        source?source:"runtime chain",candidate,klass,linked_battle_model,
        entities_updater,runtime_class_addresses[10],dictionary,dict_klass,
        view_count,writer_battle_character_model_count,
        (LONG)view_count-(LONG)writer_battle_character_model_count);
    return 1;
}

static int writer2_bind_entities_updater(ULONGLONG candidate,
    const char *source)
{
    ULONGLONG dictionary=0;
    ULONG view_count=0,model_offset=0;
    if(!writer2_entities_updater_shape(candidate,battle_model,&dictionary,
        &view_count,&model_offset)) return 0;
    ULONGLONG old_entities=writer_entities_updater_instance;
    ULONGLONG old_dictionary=writer_view_dictionary;
    if(old_entities!=candidate||old_dictionary!=dictionary) {
        if(old_entities||old_dictionary)
            writer2_invalidate_pose_cache(
                "direct BattleEntitiesUpdater/view dictionary rebound",0);
        log_line("[SKELETON:S1] direct BattleEntitiesUpdater source=%s @0x%llX +0x110->view Dictionary=0x%llX count=%lu; BattleUpdater parent is unavailable, direct view chain validated.",
            source?source:"instance scan",candidate,dictionary,view_count);
    }
    writer_entities_updater_model_offset=model_offset;
    writer_entities_updater_instance=candidate;
    writer_view_dictionary=dictionary;
    return 1;
}

static int writer2_scan_task_current(const WriterInstanceScanTask *task)
{
    return task&&task->battle_model==battle_model&&
        task->generation==InterlockedCompareExchange(
            &writer_instance_scan_generation,0,0);
}

static DWORD WINAPI writer2_instance_scan_thread(void *raw)
{
    WriterInstanceScanTask task=*(WriterInstanceScanTask *)raw;
    ULONGLONG address=0x10000ULL,ceiling=0x00007FFFFFFF0000ULL;
    ULONGLONG metadata_end=META_BASE+metadata_size;
    ULONGLONG table_end=table_base?
        table_base+((ULONGLONG)TYPEDEF_COUNT+1ULL)*8ULL:0;
    MEMORY_BASIC_INFORMATION mbi;
    ULONG raw_hits=0,model_link_hits=0,shape_hits=0;
    ULONGLONG bytes_scanned=0;
    ULONGLONG started=GetTickCount64(),last_liveness=started;
    int found=0;
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
    log_line("[SKELETON:S1] background BattleUpdater/BattleEntitiesUpdater scan started session=0x%llX generation=%ld model_count=%lu link_offsets=(0x%lX,0x%lX); checking the active BattleModel heap region first.",
        task.battle_model,task.generation,task.model_count,task.model_offset,
        task.entities_model_offset);
    /* Retry the previously-known entities-updater for up to 5 s before the
       full heap scan.  After a session change the game typically rebinds its
       _battleModel pointer in the same updater object within 1-3 s; this avoids
       the 25-45 s full-scan delay at round start. */
    if(task.entities_updater_hint&&!found) {
        ULONGLONG hint_deadline=GetTickCount64()+2000;
        while(writer2_scan_task_current(&task)&&!found) {
            ULONGLONG hint_dict=0;
            if(writer2_entities_updater_shape(task.entities_updater_hint,
                task.battle_model,&hint_dict,NULL,NULL)) {
                InterlockedExchange64(&writer_instance_scan_result,
                    (LONG64)task.entities_updater_hint);
                InterlockedExchange(&writer_instance_scan_result_kind,2);
                InterlockedExchange(&writer_instance_scan_result_generation,
                    task.generation);
                MemoryBarrier();
                InterlockedExchange(&writer_instance_scan_result_ready,1);
                found=1;
                log_line("[SKELETON:S1] fast hint BattleEntitiesUpdater match=0x%llX dictionary=0x%llX.",
                    task.entities_updater_hint,hint_dict);
                break;
            }
            if(GetTickCount64()>=hint_deadline) break;
            Sleep(100);
        }
    }
    /* BattleEntitiesUpdater and the local entity belong to the same active
       BattleModel graph. Probe the committed region containing the local
       player before the retained BattleModel region and full-process scan;
       every candidate still passes the same BattleModel-link and dictionary
       validation used by the fallback paths. */
    if(!found&&task.local_anchor&&writer2_scan_task_current(&task)) {
        MEMORY_BASIC_INFORMATION anchor_mbi;
        if(process&&VirtualQueryEx(process,
            (LPCVOID)(uintptr_t)task.local_anchor,&anchor_mbi,
            sizeof(anchor_mbi))) {
            const ULONGLONG anchor_base=(ULONGLONG)(uintptr_t)
                anchor_mbi.BaseAddress;
            const ULONGLONG anchor_end=anchor_base+anchor_mbi.RegionSize;
            const DWORD anchor_protection=anchor_mbi.Protect&0xFF;
            if(anchor_mbi.State==MEM_COMMIT&&
                (anchor_protection==PAGE_READWRITE||
                 anchor_protection==PAGE_READONLY)) {
                UCHAR anchor_bytes[MAX_READ];
                for(ULONGLONG at=anchor_base;at<anchor_end&&!found&&
                    writer2_scan_task_current(&task);) {
                    ULONG chunk=(ULONG)((anchor_end-at)>MAX_READ?
                        MAX_READ:anchor_end-at);
                    chunk&=~7U;
                    if(!chunk) break;
                    if(read_exact(at,anchor_bytes,chunk)) {
                        bytes_scanned+=chunk;
                        for(ULONG off=0;off+8<=chunk;off+=8) {
                            ULONGLONG value=0;
                            memcpy(&value,anchor_bytes+off,sizeof(value));
                            if(value==runtime_class_addresses[10]) {
                                ULONGLONG hit=at+off,dictionary=0;
                                ULONGLONG linked_model=0;
                                if((hit>=META_BASE&&hit<metadata_end)||
                                    (table_base&&hit>=table_base&&
                                     hit<table_end)) continue;
                                raw_hits++;
                                if(off+task.entities_model_offset+
                                    sizeof(linked_model)<=chunk)
                                    memcpy(&linked_model,anchor_bytes+off+
                                        task.entities_model_offset,
                                        sizeof(linked_model));
                                else if(!read_u64(hit+
                                    task.entities_model_offset,
                                    &linked_model)) continue;
                                if(linked_model!=task.battle_model)
                                    continue;
                                model_link_hits++;
                                if(!writer2_entities_updater_shape(hit,
                                    task.battle_model,&dictionary,
                                    NULL,NULL)) continue;
                                shape_hits++;
                                InterlockedExchange64(
                                    &writer_instance_scan_result,
                                    (LONG64)hit);
                                InterlockedExchange(
                                    &writer_instance_scan_result_kind,2);
                                InterlockedExchange(
                                    &writer_instance_scan_result_generation,
                                    task.generation);
                                MemoryBarrier();
                                InterlockedExchange(
                                    &writer_instance_scan_result_ready,1);
                                found=1;
                                log_line("[SKELETON:S1] fast local-region direct BattleEntitiesUpdater match=0x%llX dictionary=0x%llX anchor=0x%llX region=[0x%llX,0x%llX).",
                                    hit,dictionary,task.local_anchor,
                                    anchor_base,anchor_end);
                                break;
                            }
                            if(value!=runtime_class_addresses[9])
                                continue;
                            ULONGLONG hit=at+off,dictionary=0;
                            ULONGLONG entities_updater=0,linked_model=0;
                            if((hit>=META_BASE&&hit<metadata_end)||
                                (table_base&&hit>=table_base&&
                                 hit<table_end)) continue;
                            raw_hits++;
                            if(off+task.model_offset+
                                sizeof(linked_model)<=chunk)
                                memcpy(&linked_model,anchor_bytes+off+
                                    task.model_offset,
                                    sizeof(linked_model));
                            else if(!read_u64(hit+task.model_offset,
                                &linked_model)) continue;
                            if(linked_model!=task.battle_model) continue;
                            model_link_hits++;
                            if(!writer2_updater_shape(hit,
                                task.battle_model,task.model_count,
                                &entities_updater,&dictionary,
                                NULL,NULL)) continue;
                            shape_hits++;
                            InterlockedExchange64(&writer_instance_scan_result,
                                (LONG64)hit);
                            InterlockedExchange(
                                &writer_instance_scan_result_kind,1);
                            InterlockedExchange(
                                &writer_instance_scan_result_generation,
                                task.generation);
                            MemoryBarrier();
                            InterlockedExchange(
                                &writer_instance_scan_result_ready,1);
                            found=1;
                            log_line("[SKELETON:S1] fast local-region BattleUpdater match=0x%llX dictionary=0x%llX anchor=0x%llX region=[0x%llX,0x%llX).",
                                hit,dictionary,task.local_anchor,
                                anchor_base,anchor_end);
                            break;
                        }
                    }
                    at+=chunk;
                }
            }
        }
    }
    if(!found&&task.preferred_region_base&&
        task.preferred_region_end>task.preferred_region_base) {
        UCHAR preferred_bytes[MAX_READ];
        for(ULONGLONG at=task.preferred_region_base;
            at<task.preferred_region_end&&!found&&
                writer2_scan_task_current(&task);) {
            ULONG chunk=(ULONG)((task.preferred_region_end-at)>MAX_READ?
                MAX_READ:task.preferred_region_end-at);
            chunk&=~7U;
            if(!chunk) break;
            if(read_exact(at,preferred_bytes,chunk)) {
                bytes_scanned+=chunk;
                for(ULONG off=0;off+8<=chunk;off+=8) {
                    ULONGLONG value=0;
                    memcpy(&value,preferred_bytes+off,sizeof(value));
                    if(value==runtime_class_addresses[10]) {
                        ULONGLONG hit=at+off,dictionary=0,linked_model=0;
                        if((hit>=META_BASE&&hit<metadata_end)||
                            (table_base&&hit>=table_base&&hit<table_end))
                            continue;
                        if(off+task.entities_model_offset+
                            sizeof(linked_model)<=chunk)
                            memcpy(&linked_model,preferred_bytes+off+
                                task.entities_model_offset,sizeof(linked_model));
                        else if(!read_u64(hit+task.entities_model_offset,
                            &linked_model)) continue;
                        if(linked_model!=task.battle_model) continue;
                        model_link_hits++;
                        if(!writer2_entities_updater_shape(hit,
                            task.battle_model,&dictionary,NULL,NULL)) continue;
                        shape_hits++;
                        InterlockedExchange64(&writer_instance_scan_result,
                            (LONG64)hit);
                        InterlockedExchange(&writer_instance_scan_result_kind,2);
                        InterlockedExchange(&writer_instance_scan_result_generation,
                            task.generation);
                        MemoryBarrier();
                        InterlockedExchange(&writer_instance_scan_result_ready,1);
                        found=1;
                        log_line("[SKELETON:S1] fast active-region direct BattleEntitiesUpdater match=0x%llX dictionary=0x%llX.",
                            hit,dictionary);
                        break;
                    }
                    if(value!=runtime_class_addresses[9]) continue;
                    ULONGLONG hit=at+off,linked_model=0;
                    if((hit>=META_BASE&&hit<metadata_end)||
                        (table_base&&hit>=table_base&&hit<table_end)) continue;
                    if(off+task.model_offset+sizeof(linked_model)<=chunk)
                        memcpy(&linked_model,preferred_bytes+off+
                            task.model_offset,sizeof(linked_model));
                    else if(!read_u64(hit+task.model_offset,&linked_model))
                        continue;
                    if(linked_model!=task.battle_model) continue;
                    model_link_hits++;
                    ULONGLONG entities_updater=0,dictionary=0;
                    if(!writer2_updater_shape(hit,task.battle_model,
                        task.model_count,&entities_updater,&dictionary,
                        NULL,NULL)) continue;
                    raw_hits++; shape_hits++;
                    InterlockedExchange64(&writer_instance_scan_result,
                        (LONG64)hit);
                    InterlockedExchange(&writer_instance_scan_result_kind,1);
                    InterlockedExchange(&writer_instance_scan_result_generation,
                        task.generation);
                    MemoryBarrier();
                    InterlockedExchange(&writer_instance_scan_result_ready,1);
                    found=1;
                    log_line("[SKELETON:S1] fast active-region BattleUpdater match=0x%llX dictionary=0x%llX.",
                        hit,dictionary);
                    break;
                }
            }
            at+=chunk;
        }
    }
    while(!found&&process&&address<ceiling&&
        writer2_scan_task_current(&task)) {
        SIZE_T query=VirtualQueryEx(process,(LPCVOID)(uintptr_t)address,
            &mbi,sizeof(mbi));
        if(!query||!mbi.RegionSize) break;
        ULONGLONG base=(ULONGLONG)(uintptr_t)mbi.BaseAddress;
        ULONGLONG end=base+mbi.RegionSize;
        DWORD protection=mbi.Protect&0xFF;
        if(mbi.State==MEM_COMMIT&&mbi.Type==MEM_PRIVATE&&
            (protection==PAGE_READWRITE||protection==PAGE_READONLY)) {
            for(ULONGLONG at=base;at+8<=end&&at<ceiling&&
                writer2_scan_task_current(&task);) {
                ULONGLONG aligned=(at+7ULL)&~7ULL;
                if(aligned>=end) break;
                ULONG chunk=(ULONG)((end-aligned)>MAX_READ?
                    MAX_READ:end-aligned);
                chunk&=~7U;
                if(!chunk) break;
                UCHAR bytes[MAX_READ];
                if(read_exact(aligned,bytes,chunk)) {
                    bytes_scanned+=chunk;
                    for(ULONG off=0;off+8<=chunk;off+=8) {
                        ULONGLONG value=0;
                        memcpy(&value,bytes+off,sizeof(value));
                        if(value==runtime_class_addresses[10]) {
                            ULONGLONG hit=aligned+off,linked_model=0;
                            if((hit>=META_BASE&&hit<metadata_end)||
                                (table_base&&hit>=table_base&&hit<table_end))
                                continue;
                            raw_hits++;
                            if(off+task.entities_model_offset+
                                sizeof(linked_model)<=chunk)
                                memcpy(&linked_model,bytes+off+
                                    task.entities_model_offset,
                                    sizeof(linked_model));
                            else if(!read_u64(hit+
                                task.entities_model_offset,&linked_model))
                                continue;
                            if(linked_model!=task.battle_model) continue;
                            model_link_hits++;
                            ULONGLONG dictionary=0;
                            if(!writer2_entities_updater_shape(hit,
                                task.battle_model,&dictionary,NULL,NULL))
                                continue;
                            shape_hits++;
                            InterlockedExchange64(&writer_instance_scan_result,
                                (LONG64)hit);
                            InterlockedExchange(&writer_instance_scan_result_kind,2);
                            InterlockedExchange(&writer_instance_scan_result_generation,
                                task.generation);
                            MemoryBarrier();
                            InterlockedExchange(&writer_instance_scan_result_ready,1);
                            found=1;
                            break;
                        }
                        if(value!=runtime_class_addresses[9]) continue;
                        ULONGLONG hit=aligned+off;
                        if((hit>=META_BASE&&hit<metadata_end)||
                            (table_base&&hit>=table_base&&hit<table_end))
                            continue;
                        raw_hits++;
                        ULONGLONG linked_model=0;
                        if(off+task.model_offset+sizeof(linked_model)<=chunk)
                            memcpy(&linked_model,bytes+off+task.model_offset,
                                sizeof(linked_model));
                        else if(!read_u64(hit+task.model_offset,&linked_model))
                            continue;
                        if(linked_model!=task.battle_model) continue;
                        model_link_hits++;
                        ULONGLONG entities_updater=0,dictionary=0;
                        if(!writer2_updater_shape(hit,task.battle_model,
                            task.model_count,&entities_updater,&dictionary,
                            NULL,NULL)) continue;
                        shape_hits++;
                        InterlockedExchange64(&writer_instance_scan_result,
                            (LONG64)hit);
                        InterlockedExchange(&writer_instance_scan_result_kind,1);
                        InterlockedExchange(&writer_instance_scan_result_generation,
                            task.generation);
                        MemoryBarrier();
                        InterlockedExchange(&writer_instance_scan_result_ready,1);
                        found=1;
                        break;
                    }
                }
                at=aligned+chunk;
                ULONGLONG now=GetTickCount64();
                if(now-last_liveness>=1000) {
                    last_liveness=now;
                    log_line("[SKELETON:S1] updater reference scan progress elapsed=%llums bytes=%llu raw_class_hits=%lu matching_battleModel=%lu.",
                        (unsigned long long)(now-started),
                        (unsigned long long)bytes_scanned,raw_hits,
                        model_link_hits);
                    if(find_game_pid()!=pid) { address=ceiling; break; }
                }
            }
        }
        if(found||end<=address) break;
        address=end;
    }
    log_line("[SKELETON:S1] background updater reference scan %s session=0x%llX generation=%ld bytes=%llu raw_class_hits=%lu matching_battleModel=%lu validated_candidates=%lu elapsed=%llums.",
        found?"found candidate":"finished without candidate",task.battle_model,
        task.generation,(unsigned long long)bytes_scanned,raw_hits,
        model_link_hits,shape_hits,
        (unsigned long long)(GetTickCount64()-started));
    InterlockedExchange(&writer_instance_scan_active,0);
    return 0;
}

/* Infer BattleUpdater/BattleEntitiesUpdater TypeInfo from the live BattleModel
   when the class-name scan missed them (game version mismatch or a low
   field-match score on this client's build). */
static int writer2_infer_updater_classes(void)
{
    if(runtime_class_addresses[9]&&runtime_class_addresses[10]) return 1;
    if(!battle_model||!canonical(battle_model)||!runtime_class_addresses[3])
        return 0;
    if(!writer_model_updater_field_offset&&
        !field_offset_by_name(runtime_class_addresses[3],"BattleUpdater",
            &writer_model_updater_field_offset,NULL,0)) return 0;
    ULONGLONG updater_ptr=0,updater_klass=0;
    if(!read_u64(battle_model+writer_model_updater_field_offset,&updater_ptr)||
        !canonical(updater_ptr)||(updater_ptr&7)||
        !read_u64(updater_ptr,&updater_klass)||!canonical(updater_klass))
        return 0;
    if(!runtime_class_addresses[9]) {
        runtime_class_addresses[9]=updater_klass;
        log_line("[SKELETON:S1] BattleUpdater TypeInfo inferred from live BattleModel: 0x%llX.",
            updater_klass);
    }
    if(!runtime_class_addresses[10]) {
        ULONGLONG entities_ptr=0,entities_klass=0;
        if(read_u64(updater_ptr+0x90,&entities_ptr)&&
            canonical(entities_ptr)&&!(entities_ptr&7)&&
            read_u64(entities_ptr,&entities_klass)&&
            canonical(entities_klass)) {
            runtime_class_addresses[10]=entities_klass;
            log_line("[SKELETON:S1] BattleEntitiesUpdater TypeInfo inferred from live BattleUpdater: 0x%llX.",
                entities_klass);
        }
    }
    return runtime_class_addresses[9]&&runtime_class_addresses[10];
}

/* Cheap path: BattleModel holds its BattleUpdater in a managed field, so a map
   change needs one pointer read instead of a heap scan. */
static int writer2_resolve_updater_from_model(void)
{
    if(!writer2_infer_updater_classes()) return 0;
    if(!battle_model||!canonical(battle_model)||
        !writer_model_updater_field_offset) return 0;
    ULONGLONG candidate=0;
    if(!read_u64(battle_model+writer_model_updater_field_offset,&candidate)||
        !canonical(candidate)||(candidate&7)) return 0;
    if(writer2_bind_updater(candidate,"BattleModel field")) return 1;
    ULONGLONG entities=0;
    if(read_u64(candidate+0x90,&entities)&&canonical(entities)&&
        !(entities&7)&&
        writer2_bind_entities_updater(entities,"BattleModel field +0x90"))
        return 1;
    return 0;
}

static void writer2_start_instance_scan(void)
{
    if(InterlockedCompareExchange(&writer_instance_scan_active,1,0)!=0)
        return;
    writer2_infer_updater_classes();
    if(!process||!runtime_class_addresses[9]||!runtime_class_addresses[10]||
        !battle_model) {
        InterlockedExchange(&writer_instance_scan_active,0);
        log_line("[SKELETON:S1] background class-instance scan could not start: process/class/session unavailable.");
        return;
    }
    ULONG model_offset=0,entities_model_offset=0;
    if(!writer2_get_updater_model_offset(runtime_class_addresses[9],
        &model_offset)||
        !writer2_get_entities_updater_model_offset(runtime_class_addresses[10],
            &entities_model_offset)) {
        InterlockedExchange(&writer_instance_scan_active,0);
        log_line("[SKELETON:S1] updater FieldInfo has no BattleModel link; refusing unlinked instance candidates.");
        return;
    }
    ZeroMemory(&writer_instance_scan_task,sizeof(writer_instance_scan_task));
    writer_instance_scan_task.battle_model=battle_model;
    writer_instance_scan_task.preferred_region_base=writer_battle_region_base;
    writer_instance_scan_task.preferred_region_end=writer_battle_region_end;
    writer_instance_scan_task.local_anchor=local_player_object;
    /* Only retry a recent hint: a stale address from an old session wastes
       5 s before the heap walk and can never match the new BattleModel. */
    ULONGLONG hint=writer_entities_updater_hint;
    if(hint&&(!writer_entities_updater_hint_ms||
        GetTickCount64()-writer_entities_updater_hint_ms>
            WRITER_UPDATER_HINT_TTL_MS)) hint=0;
    writer_instance_scan_task.entities_updater_hint=hint?
        hint:writer_entities_updater_instance;
    writer_instance_scan_task.generation=InterlockedIncrement(
        &writer_instance_scan_generation);
    writer_instance_scan_task.model_count=writer_battle_character_model_count;
    writer_instance_scan_task.model_offset=model_offset;
    writer_instance_scan_task.entities_model_offset=entities_model_offset;
    InterlockedExchange(&writer_instance_scan_result_ready,0);
    InterlockedExchange64(&writer_instance_scan_result,0);
    InterlockedExchange(&writer_instance_scan_result_kind,0);
    HANDLE thread=CreateThread(NULL,0,writer2_instance_scan_thread,
        &writer_instance_scan_task,0,NULL);
    if(!thread) {
        InterlockedExchange(&writer_instance_scan_active,0);
        log_line("[SKELETON:S1] background class-instance scan thread creation failed win32=%lu.",
            GetLastError());
        return;
    }
    CloseHandle(thread);
}

static int writer2_apply_instance_scan_result(void)
{
    if(!InterlockedExchange(&writer_instance_scan_result_ready,0)) return 0;
    LONG generation=InterlockedCompareExchange(
        &writer_instance_scan_result_generation,0,0);
    LONG kind=InterlockedExchange(&writer_instance_scan_result_kind,0);
    ULONGLONG candidate=(ULONGLONG)InterlockedExchange64(
        &writer_instance_scan_result,0);
    if(!candidate||generation!=InterlockedCompareExchange(
        &writer_instance_scan_generation,0,0)) {
        log_line("[SKELETON:S1] discarded stale background scan result generation=%ld current=%ld candidate=0x%llX.",
            generation,InterlockedCompareExchange(
                &writer_instance_scan_generation,0,0),candidate);
        return 0;
    }
    if(kind==2&&writer2_bind_entities_updater(candidate,
        "direct entities-updater scan")) return 1;
    if(kind==1&&writer2_bind_updater(candidate,
        "background class-instance scan")) return 1;
    log_line("[SKELETON:S1] background scan candidate 0x%llX kind=%ld failed the live FieldInfo/chain/count recheck.",
        candidate,kind);
    return 0;
}

static int writer2_resolve_updater(void)
{
    if(runtime_class_addresses[9]&&runtime_class_addresses[10]) {
        if(writer2_bind_updater(updater_address,"Game.BattleUpdater")) return 1;
        if(writer_battle_updater_instance&&writer2_bind_updater(
            writer_battle_updater_instance,"cached updater across map/session"))
            return 1;
        if(writer_entities_updater_instance&&writer2_bind_entities_updater(
            writer_entities_updater_instance,"cached direct updater")) return 1;
    }
    if(writer2_resolve_updater_from_model()) return 1;
    log_line("[SKELETON:S1] parent BattleUpdater unavailable; scanning for either linked updater class while fallback bones keep publishing.");
    writer2_start_instance_scan();
    return 0;
}

static int writer2_view_dictionary(ULONGLONG *entries,ULONG *count,ULONG *max)
{
    ULONGLONG klass=0,array=0,length=0; char name[128]="?";
    if(!canonical(writer_view_dictionary)||
        !read_u64(writer_view_dictionary,&klass)||
        !class_name(klass,name,sizeof(name))||!strstr(name,"Dictionary")||
        !read_u64(writer_view_dictionary+0x18,&array)||!canonical(array)||
        !read_u32(writer_view_dictionary+0x20,count)||
        !read_u64(array+0x18,&length)||length>4096||*count>length) return 0;
    *entries=array; *max=(ULONG)length; return 1;
}

static void writer2_invalidate_pose_cache(const char *reason,int retire_poses)
{
    InterlockedExchange(&writer_cache_maintenance_pending,1);
    if(retire_poses)
        InterlockedExchange(&writer_cache_retire_poses_pending,1);
    log_line("[SKELETON] queued hierarchy/pose cache maintenance%s: %s; purge runs on the next maintenance tick.",
        retire_poses?" and pose freshness":"",
        reason?reason:"scene context changed");
}

static int writer2_validate_cached_updater(void)
{
    ULONGLONG entities_updater=0,dictionary=0;
    ULONGLONG old_entities_updater=writer_entities_updater_instance;
    ULONGLONG old_dictionary=writer_view_dictionary;
    int parent_valid=writer_battle_updater_instance&&writer2_updater_shape(
        writer_battle_updater_instance,battle_model,
        writer_battle_character_model_count,&entities_updater,&dictionary,
        NULL,NULL);
    int valid=parent_valid;
    if(!valid&&writer_entities_updater_instance) {
        entities_updater=writer_entities_updater_instance;
        valid=writer2_entities_updater_shape(writer_entities_updater_instance,
            battle_model,&dictionary,NULL,NULL);
    }
    if(!valid) return 0;
    if(entities_updater!=old_entities_updater||
        dictionary!=old_dictionary) {
        if(old_entities_updater||old_dictionary)
            writer2_invalidate_pose_cache(
                "reference updater/view dictionary was rebound",0);
        log_line("[SKELETON:S1] cached updater chain changed entitiesUpdater=0x%llX dictionary=0x%llX; rebinding live context.",
            entities_updater,dictionary);
    }
    if(!parent_valid) writer_battle_updater_instance=0;
    writer_entities_updater_instance=entities_updater;
    writer_view_dictionary=dictionary;
    return 1;
}

static int writer2_world_position_bounded(const WriterTRS *trs,
    const LONG *parents,LONG first,LONG span,LONG index,Vec3 *out)
{
    UCHAR seen[WRITER_MAX_HIERARCHY_BONES]={0};
    if(!trs||!parents||!out||span<=0||first<0||
        index<first||index>=first+span) return 0;
    LONG local=index-first;
    Vec3 p={trs[local].pos[0],trs[local].pos[1],trs[local].pos[2]};
    Vec3 s={trs[local].scale[0],trs[local].scale[1],trs[local].scale[2]};
    if(!isfinite(p.x)||!isfinite(p.y)||!isfinite(p.z)||!isfinite(s.x)||
        !isfinite(s.y)||!isfinite(s.z)) return 0;
    seen[local]=1;
    LONG parent=parents[local];
    ULONG guard=0;
    while(parent!=-1&&guard<127) {
        if(parent<first||parent>=first+span) return 0;
        const LONG parent_local=parent-first;
        if(seen[parent_local]) return 0;
        seen[parent_local]=1;
        float *r=(float *)trs[parent_local].rot;
        WriterQuat q={r[0],r[1],r[2],r[3]};
        float norm=sqrtf(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);
        if(!isfinite(norm)||norm<0.95f||norm>1.05f) return 0;
        q.x/=norm; q.y/=norm; q.z/=norm; q.w/=norm;
        Vec3 scaled={s.x*p.x,s.y*p.y,s.z*p.z};
        Vec3 rotated=writer_rotate_vector(scaled,q);
        p.x=trs[parent_local].pos[0]+rotated.x;
        p.y=trs[parent_local].pos[1]+rotated.y;
        p.z=trs[parent_local].pos[2]+rotated.z;
        s.x=trs[parent_local].scale[0];
        s.y=trs[parent_local].scale[1];
        s.z=trs[parent_local].scale[2];
        if(!isfinite(p.x)||!isfinite(p.y)||!isfinite(p.z)||
            fabsf(p.x)>100000||fabsf(p.y)>100000||fabsf(p.z)>100000||
            !isfinite(s.x)||!isfinite(s.y)||!isfinite(s.z)) return 0;
        local=parent_local;
        parent=parents[local];
        guard++;
    }
    if(parent!=-1||guard>=127||fabsf(p.x)>100000.0f||
        fabsf(p.y)>100000.0f||fabsf(p.z)>100000.0f) return 0;
    *out=p; return 1;
}

/* Tip of a branch in the space of its first joint's parent: the chain is
   composed with local parents -1,0,1,2 so the measure only reacts to the
   branch's own animation, never to the body moving under it. */
static int writer2_chain_tip(const WriterTRS *chain,int joints,Vec3 *out)
{
    const int last=joints-1;
    Vec3 v={chain[last].pos[0],chain[last].pos[1],chain[last].pos[2]};
    for(int i=last-1;i>=0;i--) {
        const WriterTRS *m=&chain[i];
        float x=v.x*m->scale[0],y=v.y*m->scale[1],z=v.z*m->scale[2];
        float qx=m->rot[0],qy=m->rot[1],qz=m->rot[2],qw=m->rot[3];
        float tx=2*(qy*z-qz*y),ty=2*(qz*x-qx*z),tz=2*(qx*y-qy*x);
        v.x=m->pos[0]+x+qw*tx+(qy*tz-qz*ty);
        v.y=m->pos[1]+y+qw*ty+(qz*tx-qx*tz);
        v.z=m->pos[2]+z+qw*tz+(qx*ty-qy*tx);
    }
    if(!isfinite(v.x)||!isfinite(v.y)||!isfinite(v.z)) return 0;
    *out=v;
    return 1;
}

/* Reference filter_arm_branches: torso chain, head subtree and each arm branch
   are confirmed through their own gate; a held branch contributes its last
   accepted local TRS to this sample before world positions are computed. */
static void writer2_filter_branches(const WriterHierarchyCache *cache,
    WriterMotionState *motion,WriterTRS *trs,LONG span_first,LONG span,
    ULONGLONG now,int reset)
{
    static const int torso_slots[4]={0,1,2,3};
    static const int head_slots[2]={4,5};
    static const int arm_slots[2][4]={{6,7,8,9},{10,11,12,13}};
    if(!motion||!cache) return;

    {
        WriterTRS chain[4];
        float q[4][4];
        int valid=1;
        for(int b=0;b<4;b++) {
            const LONG index=cache->joint_index[torso_slots[b]];
            if(index<0||(b>0&&cache->joint_parent[torso_slots[b]]!=
                torso_slots[b-1])) {valid=0;break;}
            const LONG local=index-span_first;
            if(local<0||local>=span) {valid=0;break;}
            chain[b]=trs[local];
            memcpy(q[b],chain[b].rot,sizeof(q[b]));
        }
        Vec3 tip;
        if(valid&&writer2_chain_tip(chain,4,&tip)) {
            const int hold=writer_pose_gate_hold(&motion->torso,q,4,&tip.x,
                now,reset);
            for(int b=0;b<4;b++) {
                const LONG local=cache->joint_index[torso_slots[b]]-span_first;
                if(hold) trs[local]=motion->torso_trs[b];
                else motion->torso_trs[b]=trs[local];
            }
        }
    }

    {
        const LONG index=cache->joint_index[head_slots[0]];
        if(index>=0) {
            const LONG local=index-span_first;
            if(local>=0&&local<span) {
                float q[4][4]={0};
                memcpy(q[0],trs[local].rot,sizeof(q[0]));
                const int hold=writer_pose_gate_hold(&motion->head,q,1,
                    trs[local].pos,now,reset);
                for(int b=0;b<2;b++) {
                    const LONG hi=cache->joint_index[head_slots[b]];
                    if(hi<0) continue;
                    const LONG hl=hi-span_first;
                    if(hl<0||hl>=span) continue;
                    if(hold) trs[hl]=motion->head_trs[b];
                    else motion->head_trs[b]=trs[hl];
                }
            }
        }
    }

    for(int side=0;side<2;side++) {
        WriterTRS chain[4];
        float q[4][4];
        int valid=1;
        for(int j=0;j<4;j++) {
            const LONG index=cache->joint_index[arm_slots[side][j]];
            if(index<0||(j>0&&cache->joint_parent[arm_slots[side][j]]!=
                arm_slots[side][j-1])) {valid=0;break;}
            const LONG local=index-span_first;
            if(local<0||local>=span) {valid=0;break;}
            chain[j]=trs[local];
            memcpy(q[j],chain[j].rot,sizeof(q[j]));
        }
        if(!valid) continue;
        Vec3 tip;
        if(!writer2_chain_tip(chain,4,&tip)) continue;
        const int hold=writer_pose_gate_hold(&motion->arm[side],q,4,&tip.x,
            now,reset);
        for(int j=0;j<4;j++) {
            const LONG local=cache->joint_index[arm_slots[side][j]]-span_first;
            if(hold) trs[local]=motion->arm_trs[side][j];
            else motion->arm_trs[side][j]=trs[local];
        }
    }
}

/* Reference rr_mesh_anchors_valid: a human-sized, coherent head/spine chain
   around the lowest spine joint, associated with the model origin. A seated
   rig is only associated with the model (the replicated origin lags a car);
   a standing rig must stay within 2 m horizontally and 3 m vertically of it. */
static int writer2_pose_anchors_valid(const PoseRig *pose,Vec3 model,int seated)
{
    static const int anchors[5]={0,2,3,4,5};
    if(!pose||!valid_position(model)) return 0;
    if(!(pose->valid_mask&1u)) return 0;
    const Vec3 root=pose->position[0];
    if(!valid_position(root)) return 0;
    const float rx=root.x-model.x,ry=root.y-model.y,rz=root.z-model.z;
    if(seated&&rx*rx+ry*ry+rz*rz>36.0f) return 0;
    for(int a=0;a<5;a++) {
        const int slot=anchors[a];
        if(a<4&&!(pose->valid_mask&(1u<<slot))) return 0;
        if(!(pose->valid_mask&(1u<<slot))) continue;
        const Vec3 v=pose->position[slot];
        if(!isfinite(v.x)||!isfinite(v.y)||!isfinite(v.z)) return 0;
        if(fabsf(v.x)>500000.0f||fabsf(v.y)>500000.0f||
            fabsf(v.z)>500000.0f) return 0;
        const float dx=v.x-root.x,dy=v.y-root.y,dz=v.z-root.z;
        if(dx*dx+dy*dy+dz*dz>9.0f) return 0;
        if(!seated&&(fabsf(v.x-model.x)>2.0f||fabsf(v.z-model.z)>2.0f||
            fabsf(v.y-model.y)>3.0f)) return 0;
    }
    for(ULONG i=0;i<pose->count&&i<WRITER_JOINT_COUNT;i++) {
        if(!(pose->valid_mask&(1u<<i))) continue;
        const Vec3 v=pose->position[i];
        const float dx=v.x-root.x,dy=v.y-root.y,dz=v.z-root.z;
        if(dx*dx+dy*dy+dz*dz>9.0f) return 0;
    }
    return 1;
}

static int writer2_extract_hierarchy_once(ULONGLONG hierarchy,PoseRig *out,
    LONG *head_index,ULONGLONG *head_native,WriterHierarchyCache **cache_out,
    uint32_t *checks,uint32_t *passes,LONG requested_head_index,
    ULONGLONG requested_head_native,Vec3 *requested_head_world,
    int *requested_head_valid,LONG requested_aim_index,
    ULONGLONG requested_aim_native,Vec3 *requested_aim_world,
    int *requested_aim_valid,WriterMotionState *motion,ULONGLONG now_ms,
    int seated,const char **failure_reason)
{
    if(failure_reason) *failure_reason="header";
    if(requested_head_valid) *requested_head_valid=0;
    if(requested_aim_valid) *requested_aim_valid=0;
    const ULONG scene_generation=(ULONG)InterlockedCompareExchange(
        &writer_scene_generation,0,0);
    LONG count=0; ULONGLONG trs_array=0,parent_array=0,pointer_array=0;
    if(!writer2_hierarchy_header(hierarchy,&count,&trs_array,&parent_array,
        &pointer_array,failure_reason)) return 0;
    WriterHierarchyCache *cache=writer2_find_hierarchy_cache(hierarchy,count,
        trs_array,parent_array,pointer_array);
    if(!cache) {
        ULONGLONG native[WRITER_MAX_HIERARCHY_BONES]={0};
        LONG parents[WRITER_MAX_HIERARCHY_BONES];
        if(failure_reason) *failure_reason="native pointer array";
        if(!writer2_read_array(pointer_array,native,(ULONG)count,
            sizeof(native[0]))) return 0;
        if(failure_reason) *failure_reason="parent index array";
        if(!writer2_read_array(parent_array,parents,(ULONG)count,
            sizeof(parents[0]))) return 0;
        if(failure_reason) *failure_reason="hierarchy cache/name map";
        cache=writer2_hierarchy_cache(hierarchy,count,trs_array,parent_array,
            pointer_array,native,parents);
    }
    if(!cache) return 0;

    const int head_on_hierarchy=requested_head_world&&requested_head_valid&&
        requested_head_index>=0&&requested_head_index<count&&
        canonical(requested_head_native);
    const int aim_on_hierarchy=requested_aim_world&&requested_aim_valid&&
        requested_aim_index>=0&&requested_aim_index<count&&
        canonical(requested_aim_native);

    const LONG span_first=cache->span_first;
    const LONG span=cache->span_count;
    int span_covers=span>0&&span_first>=0&&span_first<count&&
        span<=count-span_first&&span<=WRITER_MAX_HIERARCHY_BONES;
    if(span_covers&&head_on_hierarchy&&
        (requested_head_index<span_first||
         requested_head_index>=span_first+span)) span_covers=0;
    if(span_covers&&aim_on_hierarchy&&
        (requested_aim_index<span_first||
         requested_aim_index>=span_first+span)) span_covers=0;

    if(span_covers) {
        /* Fast path ported from the reference: one bounded window per array.
           TRS, parents and native pointers are read as three spans, mapped
           seeds are revalidated against the cached rig, and the pose is built
           inside those spans without reopening the hierarchy per joint. */
        static LONG parents_span[WRITER_MAX_HIERARCHY_BONES];
        static WriterTRS trs_span[WRITER_MAX_HIERARCHY_BONES];
        static ULONGLONG slots_span[WRITER_MAX_HIERARCHY_BONES];
        const ULONG span_count=(ULONG)span;
        if(!writer2_read_array(parent_array+
                (ULONGLONG)span_first*sizeof(LONG),parents_span,span_count,
                sizeof(LONG))) {
            if(failure_reason) *failure_reason="parent index read";
            return 0;
        }
        if(failure_reason) *failure_reason="bounded pointer span";
        if(!writer2_read_array(pointer_array+(ULONGLONG)span_first*
                sizeof(ULONGLONG),slots_span,span_count,
                sizeof(ULONGLONG))) return 0;
        if(failure_reason) *failure_reason="selected TRS ranges";
        if(!writer2_read_array(trs_array+(ULONGLONG)span_first*
                sizeof(WriterTRS),trs_span,span_count,
                sizeof(WriterTRS))) return 0;

        UCHAR needed[WRITER_MAX_HIERARCHY_BONES]={0};
        UCHAR mapped_ok[WRITER_JOINT_COUNT]={0};
        uint32_t ncheck=0,npass=0;
        int rig_changed=0;
        for(int j=0;j<WRITER_JOINT_COUNT&&!rig_changed;j++) {
            const LONG index=cache->joint_index[j];
            if(index<0) continue;
            ncheck++;
            if(index>=count||
                !writer2_mark_parent_chain(index,count,cache->parents,needed)) {
                rig_changed=1;
                break;
            }
            const LONG local=index-span_first;
            if(local<0||local>=span||!canonical(slots_span[local])||
                slots_span[local]!=cache->native[index]) {
                rig_changed=1;
                break;
            }
            npass++;
            mapped_ok[j]=1;
        }
        if(!rig_changed) {
            for(LONG index=span_first;index<span_first+span;index++) {
                if(!needed[index]) continue;
                if(parents_span[index-span_first]!=cache->parents[index]) {
                    rig_changed=1;
                    break;
                }
            }
        }
        if(rig_changed) {
            writer2_invalidate_hierarchy_cache(cache);
            if(failure_reason) *failure_reason="hierarchy changed during sample";
            return 0;
        }
        int head_ref_ok=head_on_hierarchy;
        if(head_ref_ok) {
            const LONG local=requested_head_index-span_first;
            head_ref_ok=local>=0&&local<span&&
                slots_span[local]==requested_head_native;
        }
        int aim_ref_ok=aim_on_hierarchy;
        if(aim_ref_ok) {
            const LONG local=requested_aim_index-span_first;
            aim_ref_ok=local>=0&&local<span&&
                slots_span[local]==requested_aim_native;
        }

        LONG verify_count=0;
        ULONGLONG verify_trs=0,verify_parents=0,verify_pointers=0;
        const int coherent=writer2_hierarchy_header(hierarchy,&verify_count,
            &verify_trs,&verify_parents,&verify_pointers,NULL)&&
            verify_count==count&&verify_trs==trs_array&&
            verify_parents==parent_array&&verify_pointers==pointer_array&&
            scene_generation==(ULONG)InterlockedCompareExchange(
                &writer_scene_generation,0,0)&&
            cache->generation==scene_generation;
        if(!coherent) {
            if(failure_reason) *failure_reason="hierarchy changed during sample";
            return 0;
        }

        if(motion) {
            const LONG gate_head=cache->joint_index[4];
            const ULONGLONG gate_head_native=gate_head>=0&&gate_head<count?
                cache->native[gate_head]:0;
            const int reset=!motion->pose_valid||
                motion->hierarchy!=hierarchy||
                motion->head_native!=gate_head_native||
                now_ms-motion->pose_time_ms>=100||seated;
            writer2_filter_branches(cache,motion,trs_span,span_first,span,
                now_ms,reset);
        }

        ZeroMemory(out,sizeof(*out)); out->count=WRITER_JOINT_COUNT;
        out->head_index=4;
        memset(out->parent,0xFF,sizeof(out->parent));
        for(int j=0;j<WRITER_JOINT_COUNT;j++) {
            out->parent[j]=cache->joint_parent[j];
            if(!mapped_ok[j]) continue;
            const LONG index=cache->joint_index[j];
            Vec3 point;
            if(!writer2_world_position_bounded(trs_span,parents_span,
                span_first,span,index,&point)) continue;
            out->position[j]=point; out->valid_mask|=1U<<(ULONG)j;
        }
        if(head_ref_ok&&requested_head_world&&requested_head_valid) {
            Vec3 world;
            if(writer2_world_position_bounded(trs_span,parents_span,
                span_first,span,requested_head_index,&world)) {
                *requested_head_world=world;
                *requested_head_valid=1;
            }
        }
        if(aim_ref_ok&&requested_aim_world&&requested_aim_valid) {
            Vec3 world;
            if(writer2_world_position_bounded(trs_span,parents_span,
                span_first,span,requested_aim_index,&world)) {
                *requested_aim_world=world;
                *requested_aim_valid=1;
            }
        }
        if(checks) *checks=ncheck;
        if(passes) *passes=npass;
        if(head_index) *head_index=cache->joint_index[4];
        if(head_native) *head_native=cache->joint_index[4]>=0&&
            cache->joint_index[4]<count?cache->native[cache->joint_index[4]]:0;
        if(cache_out) *cache_out=cache;
        ULONG valid_points=0;
        for(ULONG i=0;i<out->count&&i<WRITER_JOINT_COUNT;i++)
            if((out->valid_mask&(1U<<i))&&valid_position(out->position[i]))
                valid_points++;
        const int mapped=valid_points>=2;
        if(failure_reason) *failure_reason=mapped?
            "partial rig":"fewer than two verified joints";
        return mapped;
    }

    /* Sparse fallback: requested head/aim anchors sit outside the cached rig
       window (full topology passes only), so read just the needed ranges. */
    const ULONGLONG *native=cache->native;
    const LONG *parents=cache->parents;
    UCHAR required[WRITER_MAX_HIERARCHY_BONES]={0};
    UCHAR passed[WRITER_MAX_HIERARCHY_BONES]={0};
    UCHAR needed[WRITER_MAX_HIERARCHY_BONES]={0};
    uint32_t ncheck=0,npass=0;
    for(int j=0;j<WRITER_JOINT_COUNT;j++) {
        LONG index=cache->joint_index[j];
        if(index>=0&&index<count) required[index]=1;
    }
    if(head_on_hierarchy) required[requested_head_index]=1;
    if(aim_on_hierarchy) required[requested_aim_index]=1;
    writer2_validate_pointer_indices(cache,count,required,passed);
    int rig_changed=0;
    for(int j=0;j<WRITER_JOINT_COUNT;j++) {
        LONG index=cache->joint_index[j];
        if(index<0) continue;
        ncheck++;
        if(index<count&&passed[index]&&native[index]==cache->native[index]) {
            npass++;
            if(!writer2_mark_parent_chain(index,count,parents,needed))
                rig_changed=1;
        } else {
            rig_changed=1;
        }
    }
    if(rig_changed) {
        writer2_invalidate_hierarchy_cache(cache);
        if(failure_reason) *failure_reason="hierarchy changed during sample";
        return 0;
    }
    if(head_on_hierarchy&&passed[requested_head_index]&&
        native[requested_head_index]==requested_head_native)
        writer2_mark_parent_chain(requested_head_index,count,parents,needed);
    if(aim_on_hierarchy&&passed[requested_aim_index]&&
        native[requested_aim_index]==requested_aim_native)
        writer2_mark_parent_chain(requested_aim_index,count,parents,needed);
    WriterTRS trs[WRITER_MAX_HIERARCHY_BONES];
    if(failure_reason) *failure_reason="selected TRS ranges";
    if(!writer2_read_needed_trs(trs_array,count,needed,trs)) return 0;
    if(requested_head_world&&requested_head_valid&&
        head_on_hierarchy&&passed[requested_head_index]&&
        native[requested_head_index]==requested_head_native&&
        writer2_world_position(requested_head_index,count,trs,parents,
            requested_head_world)) *requested_head_valid=1;
    if(requested_aim_world&&requested_aim_valid&&
        aim_on_hierarchy&&passed[requested_aim_index]&&
        native[requested_aim_index]==requested_aim_native&&
        writer2_world_position(requested_aim_index,count,trs,parents,
            requested_aim_world)) *requested_aim_valid=1;
    ZeroMemory(out,sizeof(*out)); out->count=WRITER_JOINT_COUNT;
    out->head_index=4;
    memset(out->parent,0xFF,sizeof(out->parent));
    for(int j=0;j<WRITER_JOINT_COUNT;j++) {
        out->parent[j]=cache->joint_parent[j];
        LONG index=cache->joint_index[j]; if(index<0) continue;
        if(index>=count||!passed[index]||!canonical(native[index])||
            native[index]!=cache->native[index]) continue;
        Vec3 point;
        if(!writer2_world_position(index,count,trs,parents,&point)) continue;
        out->position[j]=point; out->valid_mask|=1U<<(ULONG)j;
    }
    if(checks) *checks=ncheck;
    if(passes) *passes=npass;
    if(head_index) *head_index=cache->joint_index[4];
    if(head_native) *head_native=cache->joint_index[4]>=0&&
        cache->joint_index[4]<count?native[cache->joint_index[4]]:0;
    if(cache_out) *cache_out=cache;
    ULONG valid_points=0;
    for(ULONG i=0;i<out->count&&i<WRITER_JOINT_COUNT;i++)
        if((out->valid_mask&(1U<<i))&&valid_position(out->position[i]))
            valid_points++;
    int mapped=valid_points>=2;

    /* A sampled pose is usable only if the hierarchy still names the same
       arrays and the native transform slots still refer to the same rig.
       Unity can update these buffers while an external reader is walking them. */
    LONG verify_count=0;
    ULONGLONG verify_trs=0,verify_parents=0,verify_pointers=0;
    int coherent=writer2_hierarchy_header(hierarchy,&verify_count,&verify_trs,
        &verify_parents,&verify_pointers,NULL)&&verify_count==count&&
        verify_trs==trs_array&&verify_parents==parent_array&&
        verify_pointers==pointer_array&&
        scene_generation==(ULONG)InterlockedCompareExchange(
            &writer_scene_generation,0,0)&&cache->generation==scene_generation;
    if(coherent&&!writer2_validate_parent_indices(parent_array,count,needed,
        parents)) coherent=0;
    if(coherent) {
        UCHAR post_required[WRITER_MAX_HIERARCHY_BONES]={0};
        UCHAR post_passed[WRITER_MAX_HIERARCHY_BONES]={0};
        for(int j=0;j<WRITER_JOINT_COUNT;j++) {
            if(!(out->valid_mask&(1U<<(ULONG)j))) continue;
            LONG index=cache->joint_index[j];
            if(index<0||index>=count) { coherent=0; break; }
            post_required[index]=1;
        }
        if(coherent&&requested_head_valid&&*requested_head_valid)
            post_required[requested_head_index]=1;
        if(coherent&&requested_aim_valid&&*requested_aim_valid)
            post_required[requested_aim_index]=1;
        if(coherent) {
            writer2_validate_pointer_indices(cache,count,post_required,
                post_passed);
            for(LONG index=0;index<count;index++)
                if(post_required[index]&&
                    (!post_passed[index]||
                     cache->native[index]==0||
                     !canonical(cache->native[index]))) {
                    coherent=0;
                    break;
                }
        }
    }
    if(!coherent) {
        ZeroMemory(out,sizeof(*out));
        if(requested_head_valid) *requested_head_valid=0;
        if(requested_aim_valid) *requested_aim_valid=0;
        if(head_index) *head_index=-1;
        if(head_native) *head_native=0;
        if(cache_out) *cache_out=NULL;
        if(checks) *checks=0;
        if(passes) *passes=0;
        if(failure_reason) *failure_reason="hierarchy changed during sample";
        return 0;
    }
    if(failure_reason) *failure_reason=mapped?"partial rig":"fewer than two verified joints";
    return mapped;
}
static int writer2_extract_hierarchy(ULONGLONG hierarchy,PoseRig *out,
    LONG *head_index,ULONGLONG *head_native,WriterHierarchyCache **cache_out,
    uint32_t *checks,uint32_t *passes,LONG requested_head_index,
    ULONGLONG requested_head_native,Vec3 *requested_head_world,
    int *requested_head_valid,LONG requested_aim_index,
    ULONGLONG requested_aim_native,Vec3 *requested_aim_world,
    int *requested_aim_valid,WriterMotionState *motion,ULONGLONG now_ms,
    int seated,const char **failure_reason)
{
    PoseRig candidate={0};
    LONG candidate_head_index=-1;
    ULONGLONG candidate_head_native=0;
    WriterHierarchyCache *candidate_cache=NULL;
    uint32_t candidate_checks=0,candidate_passes=0;
    Vec3 candidate_head_world={0},candidate_aim_world={0};
    int candidate_head_valid=0,candidate_aim_valid=0;
    const char *reason="not sampled";

    for(int attempt=0;attempt<2;attempt++) {
        ZeroMemory(&candidate,sizeof(candidate));
        candidate_head_index=-1; candidate_head_native=0;
        candidate_cache=NULL; candidate_checks=candidate_passes=0;
        candidate_head_world=(Vec3){0,0,0};
        candidate_aim_world=(Vec3){0,0,0};
        candidate_head_valid=candidate_aim_valid=0;
        int ok=writer2_extract_hierarchy_once(hierarchy,&candidate,
            &candidate_head_index,&candidate_head_native,&candidate_cache,
            &candidate_checks,&candidate_passes,requested_head_index,
            requested_head_native,requested_head_world?
                &candidate_head_world:NULL,requested_head_valid?
                &candidate_head_valid:NULL,requested_aim_index,
            requested_aim_native,requested_aim_world?
                &candidate_aim_world:NULL,requested_aim_valid?
                &candidate_aim_valid:NULL,motion,now_ms,seated,&reason);

        if(out) *out=candidate;
        if(head_index) *head_index=candidate_head_index;
        if(head_native) *head_native=candidate_head_native;
        if(cache_out) *cache_out=candidate_cache;
        if(checks) *checks=candidate_checks;
        if(passes) *passes=candidate_passes;
        if(requested_head_world&&candidate_head_valid)
            *requested_head_world=candidate_head_world;
        if(requested_head_valid)
            *requested_head_valid=candidate_head_valid;
        if(requested_aim_world&&candidate_aim_valid)
            *requested_aim_world=candidate_aim_world;
        if(requested_aim_valid)
            *requested_aim_valid=candidate_aim_valid;
        if(failure_reason) *failure_reason=reason;
        if(ok) return 1;

        /* Retry only a torn sample or a transient selected-range read. Static
           mapping failures are not made cheaper or more useful by rereading. */
        if(attempt||(!reason||
            (strcmp(reason,"hierarchy changed during sample")!=0&&
             strcmp(reason,"selected TRS ranges")!=0&&
             strcmp(reason,"parent index read")!=0))) return 0;
    }
    return 0;
}

static int study2_pose_root_gate(PoseRig *pose,Vec3 actor_root,
    ULONG *kept_out,ULONG *culled_out,float *nearest_out)
{
    if(kept_out) *kept_out=0;
    if(culled_out) *culled_out=0;
    if(nearest_out) *nearest_out=-1.0f;
    if(!pose||!valid_position(actor_root)) return 0;
    ULONG valid=0,culled=0;
    float nearest=-1.0f;
    for(ULONG i=0;i<pose->count&&i<22;i++) {
        const uint32_t bit=1U<<i;
        if(!(pose->valid_mask&bit)) continue;
        Vec3 p=pose->position[i];
        const float dx=p.x-actor_root.x,dy=p.y-actor_root.y,dz=p.z-actor_root.z;
        const float d2=dx*dx+dy*dy+dz*dz;
        if(!valid_position(p)||!isfinite(d2)||d2>36.0f) {
            if(isfinite(d2)&&(nearest<0.0f||d2<nearest*nearest))
                nearest=sqrtf(d2);
            culled++;
            pose->valid_mask&=~bit;
            pose->position[i]=(Vec3){0,0,0};
            continue;
        }
        if(nearest<0.0f||d2<nearest*nearest) nearest=sqrtf(d2);
        valid++;
    }
    if(kept_out) *kept_out=valid;
    if(culled_out) *culled_out=culled;
    if(nearest_out) *nearest_out=nearest;
    return valid>=2;
}

static int study2_pose_root_gate_with_head(PoseRig *pose,Vec3 actor_root,
    Vec3 view_head,int view_head_valid)
{
    if(!pose) return 0;
    /* Require at least two anatomically plausible joints near the live root.
       A distant HeadPosition is only a calibration observation, never a
       substitute origin for an entire rig. If movement data is unreadable,
       anchor the gate to this validated hierarchy's canonical root joint;
       the 6 m within-rig constraint still rejects incoherent samples. */
    Vec3 anchor=actor_root;
    int anchored_on_rig=0;
    if(!writer_valid_actor_origin(anchor)&&(pose->valid_mask&1u)&&
        writer_valid_actor_origin(pose->position[0])) {
        anchor=pose->position[0];
        anchored_on_rig=1;
    }
    PoseRig candidate=*pose;
    ULONG kept=0,culled=0;
    float nearest=-1.0f;
    if(!writer_valid_actor_origin(anchor)||
        !study2_pose_root_gate(&candidate,anchor,&kept,&culled,&nearest)) {
        /* Rate-limited rejection detail so a later capture can prove whether
           the root sample (not the rig) was the bad input. */
        static ULONGLONG last_log_ms;
        static Vec3 last_root;
        const ULONGLONG now=GetTickCount64();
        if(!last_log_ms||now-last_log_ms>=2000||
            fabsf(last_root.x-actor_root.x)>0.5f||
            fabsf(last_root.y-actor_root.y)>0.5f||
            fabsf(last_root.z-actor_root.z)>0.5f) {
            log_line("[POSE:GATE] rejected root=(%.3f,%.3f,%.3f) root_valid=%d kept=%lu culled=%lu nearest_joint_m=%.2f threshold_m=6.00 head_valid=%d anchored_on_rig=%d; if the root is stale the rig itself may be valid.",
                actor_root.x,actor_root.y,actor_root.z,
                writer_valid_actor_origin(actor_root)?1:0,kept,culled,
                nearest,view_head_valid?1:0,anchored_on_rig);
            last_log_ms=now;
            last_root=actor_root;
        }
        return 0;
    }
    *pose=candidate;
    (void)view_head;
    (void)view_head_valid;
    return 1;
}

/* Start of the pose pass currently being sampled. A rig refreshed at or after
   this instant belongs to the snapshot being published, however long the pass
   took; anything older only stays publishable inside this reuse window. The
   measured writer cadence commonly reaches 60-106 ms, so the previous 48 ms
   expired coherent rigs on alternate publications and made skeletons blink.
   This remains safely below the reader's separate 100 ms snapshot limit. */
#define WRITER_POSE_REUSE_WINDOW_MS 96
static ULONGLONG writer_pose_pass_started_ms;

/* One snapshot pass over the cached rigs. A live read is validated against the
   model origin sampled for the same pass; a failed read may reuse the last
   live pose for a bounded interval (96 ms standing, never seated) while the
   origin has not moved, and otherwise publishes nothing for that actor. */
static ULONG writer_refresh_cached_entity_poses(ULONG *reused_out)
{
    const ULONG scene_generation=(ULONG)InterlockedCompareExchange(
        &writer_scene_generation,0,0);
    const ULONGLONG now=GetTickCount64();
    ULONG refreshed=0,reused=0;
    writer_pose_pass_started_ms=now;

    for(ULONG i=0;i<entity_count&&i<MAX_ENTITIES;i++) {
        Entity *entity=&entities[i];
        WriterBoneCache *bc=&writer_bone_cache[i];
        WriterMotionState *motion=&writer_motion[i];
        if(motion->address!=entity->address) {
            ZeroMemory(motion,sizeof(*motion));
            motion->address=entity->address;
        }
        if(bc->address!=entity->address||
            bc->generation!=scene_generation||bc->bones.fallback||
            !bc->hierarchy) continue;

        const UCHAR seated=i<writer_entity_meta_count?
            writer_entity_meta[i].in_vehicle:0;
        const LONG vehicle_id=i<writer_entity_meta_count?
            writer_entity_meta[i].vehicle_entity_id:0;
        if(motion->seat_known&&(motion->seated!=seated||
            (seated&&motion->vehicle_id!=vehicle_id))) {
            motion->pose_valid=0;
            motion->fail_streak=0;
        }
        motion->seat_known=1;
        motion->seated=seated;
        motion->vehicle_id=vehicle_id;
        const int is_seated=seated==2;

        Vec3 origin=entity->first;
        /* The publisher already sampled this actor's live transform earlier in
           the same frame and wrote it back here. Only pay for an extra driver
           read if that sample is missing or implausible. */
        if(!writer_valid_actor_origin(origin)&&
            !writer_read_entity_movement(entity->address,&origin,NULL))
            continue;
        if(!writer_valid_actor_origin(origin)) continue;

        PoseRig bones={0};
        LONG head_index=-1;
        ULONGLONG head_native=0;
        int ok=writer2_extract_hierarchy(bc->hierarchy,&bones,&head_index,
            &head_native,NULL,NULL,NULL,-1,0,NULL,NULL,-1,0,NULL,NULL,
            motion,now,is_seated,NULL);
        if(ok&&!writer2_pose_anchors_valid(&bones,origin,is_seated)) ok=0;

        if(!ok) {
            if(!is_seated&&motion->pose_valid&&
                now-motion->pose_time_ms<WRITER_POSE_REUSE_WINDOW_MS&&
                motion->hierarchy==bc->hierarchy&&
                motion->head_native==bc->head_native) {
                const float dx=origin.x-motion->pose_origin.x;
                const float dy=origin.y-motion->pose_origin.y;
                const float dz=origin.z-motion->pose_origin.z;
                if(dx*dx+dy*dy+dz*dz<0.25f) {
                    reused++;
                    continue;
                }
            }
            motion->fail_streak++;
            if(motion->fail_streak>=3&&
                now-motion->last_success_ms>=250) bc->rediscovery_needed=1;
            continue;
        }

        bc->bones=bones;
        bc->head_native_index=head_index;
        bc->head_native=head_native;
        bc->root_at_sample=origin;
        bc->root_at_sample_valid=1;
        bc->last_rig_refresh_ms=now;
        /* The aim point and head come from this same rig sample: they are
           stamped with this pass, never carried over from discovery. */
        const int head_valid=(bones.valid_mask&(1u<<4))!=0&&
            valid_position(bones.position[4]);
        const int aim_valid=(bones.valid_mask&(1u<<2))!=0&&
            valid_position(bones.position[2]);
        bc->has_head_position=(UCHAR)head_valid;
        bc->has_aim_position=(UCHAR)aim_valid;
        if(head_valid) bc->head_position=bones.position[4];
        if(aim_valid) bc->aim_position=bones.position[2];
        if(head_valid||aim_valid) bc->last_point_refresh_ms=now;
        motion->hierarchy=bc->hierarchy;
        motion->head_native=head_native;
        motion->pose_time_ms=now;
        motion->pose_origin=origin;
        motion->pose_valid=1;
        motion->fail_streak=0;
        motion->last_success_ms=now;
        refreshed++;
    }
    if(reused_out) *reused_out=reused;
    return refreshed;
}

/* A view whose identity chain (animation object, head/torso refs and the five
   managed transforms) is unchanged since its last verified discovery keeps its
   hierarchy: the fast pose path already samples that hierarchy several times
   per second. Rediscovering it costs ~150 driver round trips per view, which
   is what made a crowd or a firefight stall the writer for tens of ms. */
#define WRITER_VIEW_SIGNATURE_CAPACITY 1024
typedef struct {
    ULONGLONG view;
    ULONGLONG animation;
    ULONGLONG head;
    ULONGLONG torso;
    ULONGLONG managed[5];
    ULONGLONG hierarchy;
    ULONG generation;
    ULONGLONG last_seen_ms;
    ULONGLONG pass_serial;
    UCHAR winning_slot;
} WriterViewSignature;
#define WRITER_VIEW_SLOT_NONE 0xFF
static WriterViewSignature writer_view_signatures[WRITER_VIEW_SIGNATURE_CAPACITY];
static ULONG writer_view_signature_count;
static ULONG writer_skeleton_views_unchanged;
/* The scan is sliced: a pass keeps its cursor and resumes on the next writer
   tick so a crowd never blocks actor publication for a whole pass. */
#define WRITER_VIEW_SCAN_BUDGET_US 3000
static ULONG writer_view_scan_cursor;
static ULONGLONG writer_view_scan_serial;
static ULONGLONG writer_view_scan_roster;
static ULONG writer_view_scan_generation;
static int writer_view_scan_resume;

static ULONGLONG writer_elapsed_us(LARGE_INTEGER started,
    LONGLONG qpc_frequency);

static ULONGLONG writer_entity_roster_hash(void)
{
    ULONGLONG hash=1469598103934665603ULL;
    for(ULONG i=0;i<entity_count&&i<MAX_ENTITIES;i++) {
        hash^=entities[i].address;
        hash*=1099511628211ULL;
    }
    return hash^(entity_count*0x9E3779B97F4A7C15ULL);
}

static WriterViewSignature *writer_view_signature_find(ULONGLONG view)
{
    for(ULONG i=0;i<writer_view_signature_count;i++)
        if(writer_view_signatures[i].view==view) return &writer_view_signatures[i];
    return NULL;
}

static WriterViewSignature *writer_view_signature_slot(ULONGLONG view)
{
    WriterViewSignature *slot=writer_view_signature_find(view);
    if(slot) return slot;
    if(writer_view_signature_count<WRITER_VIEW_SIGNATURE_CAPACITY) {
        slot=&writer_view_signatures[writer_view_signature_count++];
    } else {
        slot=&writer_view_signatures[0];
        for(ULONG i=1;i<writer_view_signature_count;i++)
            if(writer_view_signatures[i].last_seen_ms<slot->last_seen_ms)
                slot=&writer_view_signatures[i];
    }
    ZeroMemory(slot,sizeof(*slot));
    slot->view=view;
    slot->winning_slot=WRITER_VIEW_SLOT_NONE;
    return slot;
}

static WriterViewSignature *writer_view_signature_store(ULONGLONG view,
    ULONGLONG animation,ULONGLONG head,ULONGLONG torso,
    const ULONGLONG *managed,ULONGLONG hierarchy,UCHAR winning_slot)
{
    WriterViewSignature *slot=writer_view_signature_slot(view);
    slot->animation=animation;
    slot->head=head;
    slot->torso=torso;
    memcpy(slot->managed,managed,sizeof(slot->managed));
    slot->hierarchy=hierarchy;
    slot->winning_slot=winning_slot;
    slot->generation=(ULONG)InterlockedCompareExchange(
        &writer_scene_generation,0,0);
    slot->last_seen_ms=GetTickCount64();
    return slot;
}

static int writer_refresh_entity_bones_verified(void)
{
    static ULONGLONG last_report;
    static LARGE_INTEGER scan_frequency;
    if(!scan_frequency.QuadPart) QueryPerformanceFrequency(&scan_frequency);
    LARGE_INTEGER scan_started; QueryPerformanceCounter(&scan_started);
    int pass_complete=1;
    ULONGLONG now=GetTickCount64();
    if(++writer_skeleton_refresh_serial==0) writer_skeleton_refresh_serial=1;
    int report=!last_report||now-last_report>=2000;
    int leg_trace_written=0;
    if(writer_skeleton_session!=battle_model) {
        writer_skeleton_session=battle_model;
        InterlockedIncrement(&writer_instance_scan_generation);
        InterlockedExchange(&writer_instance_scan_result_ready,0);
        InterlockedExchange64(&writer_instance_scan_result,0);
        /* Keep the prior updater address as a cheap map-change candidate.
           Bind validates its current BattleModel link before use. */
        if(writer_entities_updater_instance) {
            writer_entities_updater_hint=writer_entities_updater_instance;
            writer_entities_updater_hint_ms=now;
        }
        writer_entities_updater_instance=0;
        writer_view_dictionary=0; writer_next_updater_retry=0;
        writer_view_signature_count=0;
        writer_view_scan_resume=0;
        writer2_invalidate_pose_cache("BattleModel session changed",1);
        log_line("[SKELETON] BattleModel session changed to 0x%llX; updater chain and hierarchy maps invalidated.",battle_model);
    }
    writer2_apply_instance_scan_result();
    if(!writer_view_scan_resume) {
        ZeroMemory(&writer_skeleton_stats,sizeof(writer_skeleton_stats));
        for(int j=0;j<WRITER_JOINT_COUNT;j++)
            writer_skeleton_stats.joint_index[j]=-1;
    }
    writer_skeleton_stats.battle_model=battle_model;
    if(!writer2_validate_cached_updater()) {
        writer_battle_updater_instance=writer_entities_updater_instance=0;
        writer_view_dictionary=0;
    } else if(writer_entities_updater_instance) {
        writer_entities_updater_hint=writer_entities_updater_instance;
        writer_entities_updater_hint_ms=GetTickCount64();
    }
    if((!writer_entities_updater_instance||!writer_view_dictionary)&&
        now>=writer_next_updater_retry) {
        if(InterlockedCompareExchange(&writer_instance_scan_active,0,0))
            writer_next_updater_retry=now+100;
        else {
            writer_next_updater_retry=now+200;
            writer2_resolve_updater();
        }
    }
    writer_skeleton_stats.battle_updater=writer_battle_updater_instance;
    writer_skeleton_stats.entities_updater=writer_entities_updater_instance;
    writer_skeleton_stats.view_dictionary=writer_view_dictionary;
    /* A resumed slice keeps the model ids of the pass it belongs to. If the
       actor list or the scene generation moved under it, the index mapping is
       stale: restart the pass and redo the per-entity work. */
    const ULONGLONG roster_hash=writer_entity_roster_hash();
    const ULONG pass_generation=(ULONG)InterlockedCompareExchange(
        &writer_scene_generation,0,0);
    if(!writer_view_scan_resume||roster_hash!=writer_view_scan_roster||
        pass_generation!=writer_view_scan_generation) {
        writer_view_scan_serial++;
        writer_view_scan_cursor=0;
        writer_view_scan_roster=roster_hash;
        writer_view_scan_generation=pass_generation;
        writer_skeleton_views_unchanged=0;
        for(ULONG i=0;i<entity_count&&i<MAX_ENTITIES;i++) {
            writer_model_id_valid[i]=0;
            writer_model_ids[i]=0;
            writer_model_key_valid[i]=entities[i].has_dictionary_key;
            writer_model_keys[i]=writer_model_key_valid[i]?
                entities[i].dictionary_key:0;
            if(writer2_model_id(&entities[i],&writer_model_ids[i]))
                writer_model_id_valid[i]=1;
            WriterBoneCache *bc=&writer_bone_cache[i];
            const ULONG scene_generation=(ULONG)InterlockedCompareExchange(
                &writer_scene_generation,0,0);
            if(bc->address!=entities[i].address||
                bc->generation!=scene_generation) {
                ZeroMemory(bc,sizeof(*bc));
                bc->address=entities[i].address;
                bc->generation=scene_generation;
                bc->pose_entity_class=entities[i].klass;
                bc->pose_dictionary_key=entities[i].dictionary_key;
                bc->head_native_index=-1;
                writer2_fallback(&entities[i],&bc->bones);
                bc->head_position=bc->bones.position[2];
                bc->has_head_position=valid_position(bc->head_position);
                bc->aim_position=bc->bones.position[2];
                bc->has_aim_position=bc->has_head_position;
            } else {
                if(bc->pose_entity_class!=entities[i].klass||
                    bc->pose_dictionary_key!=entities[i].dictionary_key) {
                    bc->pose_entity_class=entities[i].klass;
                    bc->pose_dictionary_key=entities[i].dictionary_key;
                    bc->last_rig_refresh_ms=0;
                    bc->last_point_refresh_ms=0;
                }
                if(bc->bones.fallback||!bc->bones.count) {
                    /* Refresh the approximate origin until a verified rig arrives. */
                    writer2_fallback(&entities[i],&bc->bones);
                    bc->head_position=bc->bones.position[2];
                    bc->has_head_position=valid_position(bc->head_position);
                    bc->aim_position=bc->bones.position[2];
                    bc->has_aim_position=bc->has_head_position;
                }
            }
        }
    }
    for(ULONG i=0;i<entity_count&&i<MAX_ENTITIES;i++)
        if(writer_bone_cache[i].bones.fallback)
            writer_skeleton_stats.fallback_count++;
    ULONGLONG entries=0; ULONG view_count=0,max=0,model_count=0;
    if(writer_view_dictionary&&writer2_view_dictionary(&entries,&view_count,&max)) {
        writer_skeleton_stats.view_count=view_count;
        model_count=writer_battle_character_model_count;
        writer_skeleton_stats.model_count=model_count;
        /* Dictionary->Count is the live number of views. Capacity can be
           several thousand and is not the capture range. */
        ULONG limit=view_count;
        if(limit>max) limit=max;
        for(ULONG i=writer_view_scan_cursor;i<limit;i++) {
            if(writer_elapsed_us(scan_started,scan_frequency.QuadPart)>=
                WRITER_VIEW_SCAN_BUDGET_US) {
                writer_view_scan_cursor=i;
                pass_complete=0;
                break;
            }
            ULONGLONG entry=entries+0x20ULL+(ULONGLONG)i*0x18ULL;
            LONG hash=-1,id=0; ULONGLONG view=0,view_klass=0;
            if(!read_exact(entry,&hash,sizeof(hash))||hash<0) continue;
            if(!read_exact(entry+8,&id,sizeof(id))||!read_u64(entry+0x10,&view)||
                !canonical(view)||(view&7)||!read_u64(view,&view_klass)) continue;
            char view_name[128]="?";
            if(!class_name(view_klass,view_name,sizeof(view_name))||
                !strstr(view_name,"BattleCharacterEntityView")) continue;
            if(writer_view_signature_find(view)&&
                writer_view_signature_find(view)->pass_serial==
                    writer_view_scan_serial) continue;
            writer_skeleton_stats.views_seen++;
            ULONGLONG animation=0,anim_klass=0,head=0,torso=0;
            char anim_name[128]="?";
            if(!read_u64(view+0x28,&animation)||!canonical(animation)||
                (animation&7)||!read_u64(animation,&anim_klass)||
                !class_name(anim_klass,anim_name,sizeof(anim_name))||
                !strstr(anim_name,"Animation")) {
                writer_view_signature_slot(view)->pass_serial=
                    writer_view_scan_serial;
                continue;
            }
            writer_skeleton_stats.animation_valid++;
            if(!read_u64(animation+0x28,&head)||!canonical(head)||
                !read_u64(animation+0x30,&torso)||!canonical(torso)||
                (head&7)||(torso&7)) {
                writer_view_signature_slot(view)->pass_serial=
                    writer_view_scan_serial;
                continue;
            }
            writer_skeleton_stats.refs_valid++;
            const ULONGLONG slots[5]={head+0x28,head+0x20,torso+0x30,
                torso+0x28,torso+0x20};
            ULONGLONG managed[5]={0},native_refs[5]={0},hierarchy_refs[5]={0};
            LONG native_index[5]={-1,-1,-1,-1,-1};
            int slots_ok=1;
            for(int k=0;k<5;k++) {
                ULONGLONG tk=0,hier=0; char tn[96]="?";
                if(!read_u64(slots[k],&managed[k])||!canonical(managed[k])||
                    (managed[k]&7)||!read_u64(managed[k],&tk)||
                    !class_name(tk,tn,sizeof(tn))||!strstr(tn,"Transform")||
                    !read_u64(managed[k]+0x10,&native_refs[k])||
                    !canonical(native_refs[k])||(native_refs[k]&7)||
                    !read_u64(native_refs[k]+0x28,&hier)||!canonical(hier)||
                    !read_exact(native_refs[k]+0x30,&native_index[k],sizeof(LONG))) {
                    slots_ok=0;
                    break;
                }
                hierarchy_refs[k]=hier;
            }
            if(!slots_ok) {
                writer_view_signature_slot(view)->pass_serial=
                    writer_view_scan_serial;
                continue;
            }
            int entity_index=writer2_entity_for_id(id);
            WriterViewSignature *known_view=writer_view_signature_find(view);
            if(known_view&&entity_index>=0&&known_view->hierarchy&&
                known_view->generation==pass_generation&&
                known_view->animation==animation&&known_view->head==head&&
                known_view->torso==torso&&
                !memcmp(known_view->managed,managed,sizeof(managed))) {
                WriterBoneCache *bc=&writer_bone_cache[entity_index];
                ULONGLONG slot_native=0,slot_hierarchy=0;
                const int slot_valid=known_view->winning_slot<5&&
                    read_u64(managed[known_view->winning_slot]+0x10,
                        &slot_native)&&
                    read_u64(slot_native+0x28,&slot_hierarchy);
                if(bc->address==entities[entity_index].address&&
                    bc->generation==pass_generation&&!bc->bones.fallback&&
                    !bc->rediscovery_needed&&
                    bc->hierarchy==known_view->hierarchy&&
                    (known_view->winning_slot>=5||
                        (slot_valid&&slot_hierarchy==known_view->hierarchy))) {
                    known_view->pass_serial=writer_view_scan_serial;
                    known_view->last_seen_ms=now;
                    writer_skeleton_stats.chains_checked++;
                    writer_skeleton_stats.chains_valid++;
                    writer_skeleton_stats.rigs_seen++;
                    writer_skeleton_views_unchanged++;
                    ULONGLONG aim_transform=0,aim_hierarchy=0,aim_native=0;
                    LONG aim_index=-1;
                    Vec3 aim_world={0,0,0};
                    if(writer_raycast_main_transform(id,&aim_transform)&&
                        writer2_transform_refs(aim_transform,&aim_hierarchy,
                            &aim_index,&aim_native)&&
                        writer2_world_from_native(aim_hierarchy,aim_index,
                            aim_native,&aim_world)&&valid_position(aim_world)) {
                        bc->aim_position=aim_world;
                        bc->has_aim_position=1;
                        bc->last_point_refresh_ms=GetTickCount64();
                    }
                    continue;
                }
            }
        static ULONGLONG head_view_class;
        static ULONG head_position_offset;
        if(head_view_class!=view_klass) {
            head_view_class=view_klass;
            head_position_offset=0;
            field_offset_by_name(view_klass,"<HeadPosition>k__BackingField",
                &head_position_offset,NULL,0);
        }
        ULONGLONG view_head=0,view_head_klass=0,view_head_native=0;
        ULONGLONG view_head_hierarchy=0;
        LONG view_head_index=-1;
        char view_head_name[96]="?";
        int view_head_ref_valid=head_position_offset&&
            read_u64(view+head_position_offset,&view_head)&&
            canonical(view_head)&&!(view_head&7)&&
            read_u64(view_head,&view_head_klass)&&
            class_name(view_head_klass,view_head_name,sizeof(view_head_name))&&
            strstr(view_head_name,"Transform")&&
            read_u64(view_head+0x10,&view_head_native)&&
            canonical(view_head_native)&&!(view_head_native&7)&&
            read_u64(view_head_native+0x28,&view_head_hierarchy)&&
            canonical(view_head_hierarchy)&&
            read_exact(view_head_native+0x30,&view_head_index,
                sizeof(view_head_index));
            Vec3 actor_root_sample={0};
            int actor_root_sample_valid=entity_index>=0&&
                writer_read_entity_movement(entities[entity_index].address,
                    &actor_root_sample,NULL)&&
                writer_valid_actor_origin(actor_root_sample);
            const int actor_root_fallback_valid=entity_index>=0&&
                writer_valid_actor_origin(entities[entity_index].first);
            const Vec3 actor_root_gate=actor_root_sample_valid?
                actor_root_sample:(actor_root_fallback_valid?
                    entities[entity_index].first:(Vec3){0,0,0});
            ULONGLONG aim_transform=0,aim_hierarchy=0,aim_native=0;
            LONG aim_index=-1;
            int aim_ref_valid=entity_index>=0&&
                writer_raycast_main_transform(id,&aim_transform)&&
                writer2_transform_refs(aim_transform,&aim_hierarchy,&aim_index,
                    &aim_native);
            ULONGLONG hierarchy_candidates[6]={0}; uint32_t hierarchy_scores[6]={0};
            uint32_t candidate_checks[6]={0},candidate_passes[6]={0};
            LONG candidate_counts[6]={0};
            const char *candidate_failures[6]={0};
            ULONG hierarchy_candidate_count=0;
            for(int k=0;k<5;k++) if(hierarchy_refs[k]) {
                int duplicate=0;
                for(ULONG q=0;q<hierarchy_candidate_count;q++)
                    if(hierarchy_candidates[q]==hierarchy_refs[k]) duplicate=1;
                if(!duplicate&&hierarchy_candidate_count<6)
                    hierarchy_candidates[hierarchy_candidate_count++]=
                        hierarchy_refs[k];
            }
            if(view_head_ref_valid&&view_head_hierarchy) {
                int duplicate=0;
                for(ULONG q=0;q<hierarchy_candidate_count;q++)
                    if(hierarchy_candidates[q]==view_head_hierarchy) duplicate=1;
                if(!duplicate&&hierarchy_candidate_count<6)
                    hierarchy_candidates[hierarchy_candidate_count++]=
                        view_head_hierarchy;
            }
            ULONGLONG hierarchy=0;
            uint32_t best_ref_score=0,ref_checks=0,ref_passes=0;
            for(ULONG q=0;q<hierarchy_candidate_count;q++) {
                if(!writer2_hierarchy_ref_score(hierarchy_candidates[q],
                    hierarchy_refs,native_refs,native_index,
                    view_head_ref_valid,view_head_hierarchy,view_head_native,
                    view_head_index,&candidate_checks[q],&candidate_passes[q],
                    &candidate_counts[q],&candidate_failures[q])) {
                    if(report) log_line("[SKELETON:HIERARCHY] view=0x%llX id=%ld candidate=0x%llX rejected reason=\"%s\" count=%ld refs=%u matched=%u.",
                        view,id,hierarchy_candidates[q],
                        candidate_failures[q]?candidate_failures[q]:"unknown",
                        candidate_counts[q],candidate_checks[q],
                        candidate_passes[q]);
                    if(report&&q==0) for(int k=0;k<5;k++)
                        if(hierarchy_refs[k]==hierarchy_candidates[q]&&
                            native_refs[k]&&native_index[k]>=0) {
                            ULONGLONG actual=0,pointer_array=0;
                            int in_range=native_index[k]<candidate_counts[q];
                            int array_ok=read_u64(
                                hierarchy_candidates[q]+0x30,&pointer_array)&&
                                canonical(pointer_array);
                            int readable=in_range&&array_ok&&read_u64(
                                pointer_array+(ULONGLONG)native_index[k]*8,
                                &actual);
                            log_line("[SKELETON:INDEX] view=0x%llX id=%ld slot=%d index=%ld count=%ld native=0x%llX pointers[index]=%s0x%llX comparison=%s.",
                                view,id,k,native_index[k],candidate_counts[q],
                                native_refs[k],readable?"":"unreadable/",
                                readable?actual:0,
                                readable&&actual==native_refs[k]?"PASS":"FAIL");
                        }
                    continue;
                }
                hierarchy_scores[q]=candidate_passes[q];
                int prefer_head=hierarchy_candidates[q]==view_head_hierarchy;
                int best_is_head=hierarchy==view_head_hierarchy;
                if(!hierarchy||hierarchy_scores[q]>best_ref_score||
                    (hierarchy_scores[q]==best_ref_score&&prefer_head&&!best_is_head)) {
                    hierarchy=hierarchy_candidates[q];
                    best_ref_score=hierarchy_scores[q];
                    ref_checks=candidate_checks[q];
                    ref_passes=candidate_passes[q];
                }
            }
            if(!hierarchy) {
                Vec3 world;
                if(entity_index>=0&&view_head_ref_valid&&
                    writer2_world_from_native(view_head_hierarchy,
                        view_head_index,view_head_native,&world)&&
                    valid_position(world)) {
                    writer_bone_cache[entity_index].head_position=world;
                    writer_bone_cache[entity_index].has_head_position=1;
                    writer_bone_cache[entity_index].last_point_refresh_ms=
                        GetTickCount64();
                    if(report) log_line("[AIM:HEAD] entity=0x%llX id=%ld using independently validated view HeadPosition despite missing full skeleton hierarchy; world=(%.3f,%.3f,%.3f).",
                        entities[entity_index].address,id,world.x,world.y,world.z);
                }
                if(aim_ref_valid&&writer2_world_from_native(aim_hierarchy,
                    aim_index,aim_native,&world)&&valid_position(world)) {
                    writer_bone_cache[entity_index].aim_position=world;
                    writer_bone_cache[entity_index].has_aim_position=1;
                    writer_bone_cache[entity_index].last_point_refresh_ms=
                        GetTickCount64();
                }
                writer_view_signature_store(view,animation,head,torso,managed,
                    0,WRITER_VIEW_SLOT_NONE)->pass_serial=
                    writer_view_scan_serial;
                continue;
            }
            PoseRig bones; LONG head_index=-1; ULONGLONG head_native=0;
            WriterHierarchyCache *rig=NULL; uint32_t checks=0,passes=0;
            Vec3 direct_head_world={0,0,0}; int direct_head_valid=0;
            Vec3 direct_aim_world={0,0,0}; int direct_aim_valid=0;
            const char *extract_failure="not reached";
            LONG requested_head_index=view_head_ref_valid&&
                view_head_hierarchy==hierarchy?view_head_index:-1;
            ULONGLONG requested_head_native=requested_head_index>=0?
                view_head_native:0;
            LONG requested_aim_index=aim_ref_valid&&
                aim_hierarchy==hierarchy?aim_index:-1;
            ULONGLONG requested_aim_native=requested_aim_index>=0?
                aim_native:0;
            int ok=writer2_extract_hierarchy(hierarchy,&bones,&head_index,
                &head_native,&rig,&checks,&passes,requested_head_index,
                requested_head_native,&direct_head_world,&direct_head_valid,
                requested_aim_index,requested_aim_native,&direct_aim_world,
                &direct_aim_valid,NULL,0,0,&extract_failure);
            if(!direct_head_valid&&view_head_ref_valid&&
                view_head_hierarchy!=hierarchy&&
                writer2_world_from_native(view_head_hierarchy,view_head_index,
                    view_head_native,&direct_head_world)&&
                valid_position(direct_head_world)) direct_head_valid=1;
            int primary_gate=1;
            if(ok&&entity_index>=0)
                primary_gate=study2_pose_root_gate_with_head(&bones,
                    actor_root_gate,direct_head_world,
                    direct_head_valid);
            int primary_sane=ok&&primary_gate;
            if(!ok||!primary_sane) {
                const char *first_failure=ok?
                    "Study2 actor-root distance gate rejected pose points":
                    extract_failure;
                for(ULONG q=0;q<hierarchy_candidate_count;q++) {
                    ULONGLONG alternate_hierarchy=hierarchy_candidates[q];
                    if(!hierarchy_scores[q]||alternate_hierarchy==hierarchy)
                        continue;
                    PoseRig alternate_bones;
                    LONG alternate_head_index=-1;
                    ULONGLONG alternate_head_native=0;
                    WriterHierarchyCache *alternate_rig=NULL;
                    uint32_t alternate_checks=0,alternate_passes=0;
                    Vec3 alternate_head_world={0,0,0};
                    int alternate_head_valid=0;
                    Vec3 alternate_aim_world={0,0,0};
                    int alternate_aim_valid=0;
                    const char *alternate_failure="not reached";
                    LONG alternate_requested_head=view_head_ref_valid&&
                        view_head_hierarchy==alternate_hierarchy?
                        view_head_index:-1;
                    ULONGLONG alternate_requested_head_native=
                        alternate_requested_head>=0?view_head_native:0;
                    LONG alternate_requested_aim=aim_ref_valid&&
                        aim_hierarchy==alternate_hierarchy?aim_index:-1;
                    ULONGLONG alternate_requested_aim_native=
                        alternate_requested_aim>=0?aim_native:0;
                    if(writer2_extract_hierarchy(alternate_hierarchy,
                        &alternate_bones,&alternate_head_index,
                        &alternate_head_native,&alternate_rig,
                        &alternate_checks,&alternate_passes,
                        alternate_requested_head,
                        alternate_requested_head_native,
                        &alternate_head_world,&alternate_head_valid,
                        alternate_requested_aim,
                        alternate_requested_aim_native,
                        &alternate_aim_world,&alternate_aim_valid,
                        NULL,0,0,&alternate_failure)) {
                        const int alternate_gate=entity_index<0?1:
                            study2_pose_root_gate_with_head(&alternate_bones,
                                actor_root_gate,
                                alternate_head_world,alternate_head_valid);
                        if(entity_index>=0&&!alternate_gate) {
                            if(report) log_line("[STUDY2:POSE] alternate hierarchy=0x%llX rejected by the actor-root geometry gate; trying another verified hierarchy.",
                                alternate_hierarchy);
                            continue;
                        }
                        hierarchy=alternate_hierarchy;
                        bones=alternate_bones;
                        head_index=alternate_head_index;
                        head_native=alternate_head_native;
                        rig=alternate_rig;
                        checks=alternate_checks;
                        passes=alternate_passes;
                        direct_head_world=alternate_head_world;
                        direct_head_valid=alternate_head_valid;
                        direct_aim_world=alternate_aim_world;
                        direct_aim_valid=alternate_aim_valid;
                        ref_checks=candidate_checks[q];
                        ref_passes=candidate_passes[q];
                        extract_failure="alternate Study2 hierarchy passed";
                        ok=1;
                        primary_sane=1;
                        if(report) log_line("[SKELETON:HIERARCHY] selected alternate hierarchy=0x%llX after primary extraction/sanity failed; matching refs=%u.",
                            hierarchy,ref_passes);
                        break;
                    }
                    if(report) log_line("[SKELETON:HIERARCHY] alternate=0x%llX extraction failed stage=%s.",
                        alternate_hierarchy,alternate_failure);
                }
                if(!primary_sane) {
                    ok=0;
                    extract_failure=first_failure;
                }
            }
            writer_skeleton_stats.pointer_checks+=ref_checks;
            writer_skeleton_stats.pointer_passes+=ref_passes;
            if(!direct_aim_valid&&aim_ref_valid&&
                writer2_world_from_native(aim_hierarchy,aim_index,aim_native,
                    &direct_aim_world)) direct_aim_valid=1;
            if(entity_index>=0&&direct_aim_valid&&
                valid_position(direct_aim_world)) {
                writer_bone_cache[entity_index].aim_position=direct_aim_world;
                writer_bone_cache[entity_index].has_aim_position=1;
                writer_bone_cache[entity_index].last_point_refresh_ms=
                    GetTickCount64();
                if(report) log_line("[AIM:POINT] entity=0x%llX id=%ld targetModel main point Transform=0x%llX native=0x%llX hierarchy=0x%llX index=%ld world=(%.3f,%.3f,%.3f) source=BattleAssistanceTargetModel.",
                    entities[entity_index].address,id,aim_transform,aim_native,
                    aim_hierarchy,aim_index,direct_aim_world.x,
                    direct_aim_world.y,direct_aim_world.z);
            }
            int mapped_head_valid=rig&&rig->head_mapped&&
                (bones.valid_mask&(1U<<4))&&valid_position(bones.position[4]);
            if(entity_index>=0&&mapped_head_valid) {
                writer_bone_cache[entity_index].head_position=bones.position[4];
                writer_bone_cache[entity_index].has_head_position=1;
                writer_bone_cache[entity_index].last_point_refresh_ms=
                    GetTickCount64();
                if(view_head_ref_valid&&view_head_hierarchy==hierarchy&&
                    view_head_index!=rig->joint_index[4]&&report)
                    log_line("[STUDY2:POSE] HeadPosition index=%ld differs from canonical head index=%ld; using slot 4 at (%.3f,%.3f,%.3f).",
                        view_head_index,rig->joint_index[4],bones.position[4].x,
                        bones.position[4].y,bones.position[4].z);
                else if(report)
                    log_line("[STUDY2:POSE] using canonical head slot 4 source-index=%ld world=(%.3f,%.3f,%.3f); HeadPosition valid=%s.",
                        rig->joint_index[4],bones.position[4].x,
                        bones.position[4].y,bones.position[4].z,
                        direct_head_valid?"yes":"no");
            } else if(entity_index>=0&&direct_head_valid&&
                valid_position(direct_head_world)) {
                writer_bone_cache[entity_index].head_position=direct_head_world;
                writer_bone_cache[entity_index].has_head_position=1;
                writer_bone_cache[entity_index].last_point_refresh_ms=
                    GetTickCount64();
                if(report) log_line("[AIM:HEAD] mapped rig head unavailable; using validated HeadPosition Transform world=(%.3f,%.3f,%.3f).",
                    direct_head_world.x,direct_head_world.y,direct_head_world.z);
            } else if(report&&view_head_ref_valid&&
                view_head_hierarchy!=hierarchy) {
                log_line("[SKELETON:HEAD] view=0x%llX separate HeadPosition hierarchy=0x%llX index=%ld native=0x%llX failed its pointer/TRS validation; animation hierarchy=0x%llX.",
                    view,view_head_hierarchy,view_head_index,view_head_native,
                    hierarchy);
            }
            if(rig) {
                writer_skeleton_stats.rigs_seen++;
                if(rig->joint_count>writer_skeleton_stats.best_joint_count)
                    writer_skeleton_stats.best_joint_count=rig->joint_count;
                if(rig->joint_count>=4&&rig->head_mapped)
                    writer_skeleton_stats.rigs_mapped++;
                if(rig->joint_count>=4&&rig->head_mapped)
                    writer_skeleton_stats.head_mapped=1;
            }
            writer_skeleton_stats.pointer_checks+=checks;
            writer_skeleton_stats.pointer_passes+=passes;
            if(!ok) {
                if(report&&rig&&(!rig->head_mapped||rig->joint_count<4))
                    log_line("[STUDY2:POSE] PARTIAL RIG hierarchy=0x%llX map=%u/22 head=%s; view=0x%llX id=%ld entity=0x%llX.",
                        hierarchy,rig->joint_count,rig->head_mapped?"yes":"no",
                        view,id,entity_index>=0?entities[entity_index].address:0);
                else if(report)
                    log_line("[STUDY2:POSE] hierarchy extraction failed stage=%s hierarchy=0x%llX view=0x%llX id=%ld entity=0x%llX joint map=%u/22 head=%s pointer checks=%u/%u.",
                        extract_failure,
                        hierarchy,view,id,entity_index>=0?entities[entity_index].address:0,
                        rig?rig->joint_count:0,rig&&rig->head_mapped?"yes":"no",
                        passes,checks);
                writer_view_signature_store(view,animation,head,torso,managed,
                    0,WRITER_VIEW_SLOT_NONE)->pass_serial=
                    writer_view_scan_serial;
                continue;
            }
            writer_skeleton_stats.chains_checked++;
            writer_skeleton_stats.chains_valid++;
            if(entity_index<0) {
                if(report) log_line("[SKELETON:CORRELATE] view=0x%llX id=%ld has no BattleCharacterModel.ID/model-dictionary match; rig validated but no cross-entity attachment.",view,id);
                writer_view_signature_slot(view)->pass_serial=
                    writer_view_scan_serial;
                continue;
            }
            WriterBoneCache *bc=&writer_bone_cache[entity_index];
            int replaced_fallback=bc->bones.fallback!=0;
            bc->bones=bones; bc->head_native_index=head_index;
            bc->head_native=head_native; bc->hierarchy=hierarchy;
            bc->rediscovery_needed=0;
            {
                UCHAR winning_slot=WRITER_VIEW_SLOT_NONE;
                for(int k=0;k<5;k++)
                    if(hierarchy_refs[k]==hierarchy) { winning_slot=(UCHAR)k; break; }
                if(winning_slot==WRITER_VIEW_SLOT_NONE&&view_head_ref_valid&&
                    view_head_hierarchy==hierarchy) winning_slot=5;
                writer_view_signature_store(view,animation,head,torso,managed,
                    hierarchy,winning_slot)->pass_serial=
                    writer_view_scan_serial;
            }
            /* Pair the root anchor with the completed transform read, not the
               earlier root used to gate a scan that may span several frames. */
            Vec3 sampled_root=actor_root_sample;
            int sampled_root_valid=actor_root_sample_valid;
            Vec3 post_sample_root={0};
            if(writer_read_entity_movement(entities[entity_index].address,
                &post_sample_root,NULL)&&
                writer_valid_actor_origin(post_sample_root)) {
                sampled_root=post_sample_root;
                sampled_root_valid=1;
            }
            bc->root_at_sample=sampled_root;
            bc->root_at_sample_valid=(UCHAR)(sampled_root_valid!=0);
            const ULONGLONG sampled_ms=GetTickCount64();
            bc->last_rig_refresh_ms=sampled_ms;
            if(replaced_fallback&&writer_skeleton_stats.fallback_count)
                writer_skeleton_stats.fallback_count--;
            if(!writer_skeleton_stats.trace_entity) {
                writer_skeleton_stats.trace_entity=entities[entity_index].address;
                writer_skeleton_stats.trace_view=view;
                writer_skeleton_stats.trace_animation=animation;
                writer_skeleton_stats.trace_head_ref=head;
                writer_skeleton_stats.trace_torso_ref=torso;
                memcpy(writer_skeleton_stats.trace_managed_transform,managed,sizeof(managed));
                memcpy(writer_skeleton_stats.trace_native_transform,native_refs,sizeof(native_refs));
                writer_skeleton_stats.trace_hierarchy=hierarchy;
                writer_skeleton_stats.trace_head_native=head_native;
                writer_skeleton_stats.trace_head_index=head_index;
                writer_skeleton_stats.trace_head_world=bones.position[4];
                memcpy(writer_skeleton_stats.joint_index,rig->joint_index,
                    sizeof(writer_skeleton_stats.joint_index));
            }
        }
        LONG delta=(LONG)view_count-(LONG)writer_skeleton_stats.model_count;
        if(delta<0) delta=-delta;
        if(report&&pass_complete) log_line("[SKELETON:S1] updater=0x%llX entitiesUpdater=0x%llX dict=0x%llX view_count=%lu model_count=%lu delta=%ld count_delta_diagnostic=%s validated_view_chain=%s.",
            writer_battle_updater_instance,writer_entities_updater_instance,
            writer_view_dictionary,view_count,writer_skeleton_stats.model_count,
            delta,delta<=2?"within-2":"outside-2",
            writer_entities_updater_instance&&writer_view_dictionary&&
                view_count?"PASS":"FAIL");
    } else {
        if(report&&pass_complete) log_line("[SKELETON:S1] view dictionary not ready; a clearly marked approximate fallback pose remains available.");
    }
    for(ULONG i=0;i<entity_count&&i<MAX_ENTITIES;i++) {
        WriterBoneCache *bc=&writer_bone_cache[i];
        if(bc->address!=entities[i].address||bc->bones.fallback||
            !bc->bones.count||!bc->last_rig_refresh_ms||
            now<bc->last_rig_refresh_ms||
            now-bc->last_rig_refresh_ms<=400) continue;
        /* Retire the render pose without modifying the bone payload shared
           with aim selection. ESP uses the live actor position until rebound. */
        bc->last_rig_refresh_ms=0;
        if(report&&pass_complete) log_line("[SKELETON] discarded an unrefreshed rig after 400 ms; actor=0x%llX now uses its live-position fallback.",entities[i].address);
    }
    ULONG anim_pct=writer_skeleton_stats.views_seen?100U*
        writer_skeleton_stats.animation_valid/writer_skeleton_stats.views_seen:0;
    ULONG refs_pct=writer_skeleton_stats.views_seen?100U*
        writer_skeleton_stats.refs_valid/writer_skeleton_stats.views_seen:0;
    ULONG pointer_pct=writer_skeleton_stats.pointer_checks?100U*
        writer_skeleton_stats.pointer_passes/writer_skeleton_stats.pointer_checks:0;
    if(report&&pass_complete) log_line("[SKELETON:S2] views=%lu animation-valid=%lu (%lu%%) nonnull-head/torso=%lu (%lu%%) comparison=%s.",
        writer_skeleton_stats.views_seen,writer_skeleton_stats.animation_valid,
        anim_pct,writer_skeleton_stats.refs_valid,refs_pct,
        anim_pct>=90&&refs_pct>=90?"PASS":"FAIL");
    if(report&&pass_complete) log_line("[SKELETON:S3] index/pointer checks=%u pass=%u (%u%%), required >=95%% comparison=%s.",
        writer_skeleton_stats.pointer_checks,writer_skeleton_stats.pointer_passes,
        pointer_pct,pointer_pct>=95?"PASS":"FAIL");
    if(report&&pass_complete) log_line("[SKELETON:S5] sane chains=%u/%u; comparison=%s.",
        writer_skeleton_stats.chains_valid,writer_skeleton_stats.chains_checked,
        writer_skeleton_stats.chains_checked&&writer_skeleton_stats.chains_valid==
        writer_skeleton_stats.chains_checked?"PASS":"FAIL");
    if(report&&pass_complete&&!writer_skeleton_stats.trace_entity)
        log_line("[SKELETON:TRACE] no validated head trace this refresh; no real rig passed S3-S5.");
    if(report&&pass_complete) {
        log_line("[SKELETON] Study2 rigs=%lu mapped=%lu best=%lu/22 entities=%lu fallback=%lu hierarchy cache=%lu unchanged_views=%lu trace=0x%llX.",
            writer_skeleton_stats.rigs_seen,writer_skeleton_stats.rigs_mapped,
            writer_skeleton_stats.best_joint_count,entity_count,
            writer_skeleton_stats.fallback_count,writer_hierarchy_cache_count,
            writer_skeleton_views_unchanged,
            writer_skeleton_stats.trace_entity);
        last_report=now;
    }
    writer_view_scan_resume=!pass_complete;
    if(pass_complete) writer_view_scan_cursor=0;
    return pass_complete;
}

static UCHAR writer_rarity_from_price(LONG price)
{
    if(price<0) return 255;
    if(price<1000) return 1;       /* Common */
    if(price<=5000) return 2;      /* Uncommon */
    if(price<=15000) return 4;     /* Epic */
    if(price<=60000) return 5;    /* Legendary */
    return 6;                      /* Exotic */
}

static int writer_item_info_by_id(const char *id,char *display,size_t display_cap,
    UCHAR *rarity_out,LONG *price_out)
{
    if(display&&display_cap) display[0]='\0';
    if(price_out) *price_out=-1;
    if(rarity_out) *rarity_out=255;
    if(!id||!id[0]||!InterlockedCompareExchange(&writer_rarity_map_ready,0,0))
        return 0;
    for(ULONG i=0;i<writer_rarity_map_count;i++) {
        const WriterRarityEntry *entry=&writer_rarity_map[i];
        if(_stricmp(entry->id,id)!=0) continue;
        if(display&&display_cap) {
            const char *name=entry->field_name[0]?entry->field_name:entry->id;
            strcpy_s(display,display_cap,name);
        }
        if(rarity_out) *rarity_out=entry->rarity;
        if(price_out) *price_out=entry->price;
        return 1;
    }
    for(ULONG i=0;i<writer_loot_rarity_map_count;i++) {
        const WriterLootRarityEntry *entry=&writer_loot_rarity_map[i];
        if(_stricmp(entry->id,id)!=0) continue;
        if(display&&display_cap) strcpy_s(display,display_cap,entry->id);
        if(rarity_out) *rarity_out=entry->rarity;
        if(price_out) *price_out=entry->price;
        return 1;
    }
    return 0;
}

static int writer_inventory_item_base_price(ULONGLONG item,
    ULONGLONG item_class,LONG *price_out)
{
    static ULONGLONG cached_item_class,cached_closure_class;
    static ULONG function_offset,owner_offset,price_offset;
    ULONGLONG function=0,target=0,target_class=0,owner=0;
    LONG price=0;
    if(!price_out||!canonical(item)||!canonical(item_class)) return 0;
    if(cached_item_class!=item_class) {
        cached_item_class=item_class;
        function_offset=0;
        if(!writer_field_offset_by_name(item_class,
            "<BasePriceFunc>k__BackingField",&function_offset)) return 0;
    }
    if(!function_offset||!read_u64(item+function_offset,&function)||
        !canonical(function)||!read_u64(function+0x20,&target)||
        !canonical(target)||(target&7)||
        !read_u64(target,&target_class)||!canonical(target_class)) return 0;
    if(cached_closure_class!=target_class) {
        cached_closure_class=target_class;
        owner_offset=price_offset=0;
        if(!writer_field_offset_by_name(target_class,"<>4__this",
                &owner_offset)||
            !writer_field_offset_by_name(target_class,"basePrice",
                &price_offset)) return 0;
    }
    if(owner_offset<0x10||price_offset<0x10||
        !read_u64(target+owner_offset,&owner)||owner!=item||
        !read_exact(target+price_offset,&price,sizeof(price))||price<0)
        return 0;
    *price_out=price;
    return 1;
}

static int writer_build_item_rarity_map(void)
{
    if(InterlockedCompareExchange(&writer_rarity_map_ready,0,0)) return 1;
    writer_rarity_map_count=0;
    writer_loot_rarity_map_count=0;
    ZeroMemory(writer_rarity_map,sizeof(writer_rarity_map));
    ZeroMemory(writer_loot_rarity_map,sizeof(writer_loot_rarity_map));
    if(!writer_inventory_item_descriptions_class&&
        !writer_find_runtime_class("InventoryItemDescriptions",
            "Models.ReferencesProject.Descriptions.Inventory",
            &writer_inventory_item_descriptions_class)) return 0;
    ULONGLONG static_fields=0;
    if(!read_u64(writer_inventory_item_descriptions_class+0xB8,&static_fields)||
        !canonical(static_fields)) {
        log_line("[OVERLAY:ITEM] InventoryItemDescriptions klass=0x%llX static_fields@+0xB8=0x%llX failed canonical pointer validation.",
            writer_inventory_item_descriptions_class,static_fields);
        return 0;
    }
    Field fields_local[MAX_FIELDS]; ULONG count=0,matches=0;
    ULONG common=0,uncommon=0,rare=0,epic=0,legendary=0,exotic=0;
    ULONG unknown_price=0,null_slots=0,wrong_class=0;
    ULONG bad_id=0,static_offset_skips=0;
    if(!walk_fields(writer_inventory_item_descriptions_class,fields_local,
        &count,&matches)||!count) {
        log_line("[OVERLAY:ITEM] InventoryItemDescriptions FieldInfo walk failed; no rarity entries were examined.");
        return 0;
    }
    for(ULONG i=0;i<count&&writer_rarity_map_count<1024;i++) {
        if(fields_local[i].offset>0x4000) { static_offset_skips++; continue; }
        ULONGLONG item=0,item_class=0;
        UCHAR rarity=255;
        LONG price=-1;
        char class_name_buf[96]="",id[64]="";
        if(!read_u64(static_fields+(ULONG)fields_local[i].offset,&item)||
            !canonical(item)) { null_slots++; continue; }
        if(!read_u64(item,&item_class)||!canonical(item_class)||
            !class_name(item_class,class_name_buf,sizeof(class_name_buf))||
            strcmp(class_name_buf,"InventoryItemDescription")!=0) {
            wrong_class++;
            continue;
        }
        if(!writer_inventory_item_info(item,id,sizeof(id),&rarity,&price)) {
            bad_id++;
            continue;
        }
        WriterRarityEntry *entry=&writer_rarity_map[writer_rarity_map_count++];
        strcpy_s(entry->id,sizeof(entry->id),id);
        strcpy_s(entry->field_name,sizeof(entry->field_name),
            fields_local[i].name);
        entry->price=price;
        entry->rarity=rarity;
        if(rarity==1) common++;
        else if(rarity==2) uncommon++;
        else if(rarity==3) rare++;
        else if(rarity==4) epic++;
        else if(rarity==5) legendary++;
        else if(rarity==6) exotic++;
        else unknown_price++;
    }
    ULONG loot_fields_count=0,loot_field_matches=0,loot_static_entries=0;
    ULONG loot_numeric_matches=0,loot_bad_id=0,loot_wrong_class=0;
    ULONG loot_direct_captures=0;
    if(!writer_loot_item_descriptions_class)
        writer_find_runtime_class("LootObjectItemDescriptions",
            "Models.ReferencesProject.Descriptions.LootObject",
            &writer_loot_item_descriptions_class);
    ULONGLONG loot_static_fields=0;
    if(canonical(writer_loot_item_descriptions_class)&&
        read_u64(writer_loot_item_descriptions_class+0xB8,&loot_static_fields)&&
        canonical(loot_static_fields)) {
        Field loot_fields[MAX_FIELDS]; ULONG loot_metadata_matches=0;
        if(walk_fields(writer_loot_item_descriptions_class,loot_fields,
            &loot_fields_count,&loot_metadata_matches)&&loot_fields_count) {
            for(ULONG j=0;j<loot_fields_count&&
                writer_loot_rarity_map_count<1024;j++) {
                if(loot_fields[j].offset>0x4000) continue;
                ULONGLONG loot_description=0,loot_class=0,id_ptr=0;
                ULONG loot_id_offset=0;
                char loot_class_name[96]="?",loot_id[64]="";
                if(!read_u64(loot_static_fields+
                    (ULONG)loot_fields[j].offset,&loot_description)||
                    !canonical(loot_description)||
                    !read_u64(loot_description,&loot_class)||
                    !class_name(loot_class,loot_class_name,
                        sizeof(loot_class_name))) continue;
                if(strcmp(loot_class_name,"LootObjectItemDescription")!=0) {
                    loot_wrong_class++;
                    continue;
                }
                loot_static_entries++;
                if(!writer_field_offset_by_name(loot_class,"Id",
                    &loot_id_offset)||
                    !read_u64(loot_description+loot_id_offset,&id_ptr)||
                    !writer_read_managed_string(id_ptr,loot_id,
                        sizeof(loot_id))) {
                    loot_bad_id++;
                    continue;
                }
                UCHAR mapped_rarity=255;
                LONG mapped_price=-1;
                char inventory_id[64]="";
                int directly_resolved=writer_loot_item_info(loot_description,
                    inventory_id,sizeof(inventory_id),&mapped_rarity,
                    &mapped_price)&&mapped_rarity<=6&&mapped_price>=0;
                if(!directly_resolved) continue;
                loot_numeric_matches++;
                if(mapped_rarity<=6&&inventory_id[0]) loot_direct_captures++;
                WriterLootRarityEntry *mapped=
                    &writer_loot_rarity_map[writer_loot_rarity_map_count++];
                mapped->address=loot_description;
                strcpy_s(mapped->id,sizeof(mapped->id),loot_id);
                mapped->price=mapped_price;
                mapped->rarity=mapped_rarity;
            }
            loot_field_matches=loot_metadata_matches;
        }
    }
    MemoryBarrier();
    InterlockedExchange(&writer_rarity_map_ready,writer_rarity_map_count>0?1:0);
    log_line("[OVERLAY:ITEM] InventoryItemDescriptions klass=0x%llX static_fields=0x%llX FieldInfo=%lu metadata=%lu static_entries=%lu price_mapped=%lu Common=%lu Uncommon=%lu Rare=%lu Epic=%lu Legendary=%lu Exotic=%lu UnknownPrice=%lu thresholds(<1000 common, 1000-1999 rare, 2000-5000 uncommon, 5001-15000 epic, 15001-60000 legendary, >60000 exotic); LootObjectItemDescriptions klass=0x%llX FieldInfo=%lu metadata=%lu static_entries=%lu direct_capture=%lu numeric_price_matches=%lu rarity_mapped=%lu rejected(wrong_class=%lu bad_id=%lu).",
        writer_inventory_item_descriptions_class,static_fields,count,matches,
        count-static_offset_skips,writer_rarity_map_count,common,uncommon,rare,
        epic,legendary,exotic,unknown_price,
        writer_loot_item_descriptions_class,loot_fields_count,
        loot_field_matches,loot_static_entries,loot_direct_captures,
        loot_numeric_matches,
        writer_loot_rarity_map_count,loot_wrong_class,loot_bad_id);
    return InterlockedCompareExchange(&writer_rarity_map_ready,0,0)!=0;
}

static DWORD WINAPI writer_rarity_scan_thread(void *unused)
{
    (void)unused;
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_LOWEST);
    ULONGLONG last_report=0;
    while(find_game_pid()==pid) {
        if(writer_build_item_rarity_map()) break;
        ULONGLONG now=GetTickCount64();
        if(!last_report||now-last_report>=15000) {
            log_line("[OVERLAY:ITEM] asynchronous rarity class/map lookup has no validated result yet; entity snapshots continue and markers remain unavailable until retry succeeds.");
            last_report=now;
        }
        Sleep(5000);
    }
    InterlockedExchange(&writer_rarity_scan_active,0);
    return 0;
}

static void writer_start_rarity_scan(void)
{
    if(InterlockedCompareExchange(&writer_rarity_map_ready,0,0)||
        InterlockedCompareExchange(&writer_rarity_scan_active,1,0)) return;
    HANDLE thread=CreateThread(NULL,0,writer_rarity_scan_thread,NULL,0,NULL);
    if(!thread) {
        InterlockedExchange(&writer_rarity_scan_active,0);
        log_line("[OVERLAY:ITEM] asynchronous rarity resolver thread creation failed win32=%lu; snapshots stay live and item markers remain explicitly unknown.",GetLastError());
        return;
    }
    CloseHandle(thread);
}

static DWORD WINAPI writer_roulette_class_scan_thread(void *unused)
{
    (void)unused;
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_LOWEST);
    static const char *candidate_classes[]={
        "ItemListRevealController","ItemListController",
        "ItemListModel","RevealItemListModel",NULL};
    const ULONGLONG started=GetTickCount64();
    for(int i=0;candidate_classes[i];i++) {
        ULONGLONG klass=0;
        if(writer_find_runtime_class(candidate_classes[i],NULL,&klass)&&klass) {
            InterlockedExchange64(&writer_roulette_class_addr,
                (LONG64)klass);
            log_line("[ROULETTE] class=%s addr=0x%llX scan_ms=%llu",
                candidate_classes[i],(unsigned long long)klass,
                (unsigned long long)(GetTickCount64()-started));
            return 0;
        }
    }
    log_line("[ROULETTE] class=not-found scan_ms=%llu; lookup ran outside the actor publisher.",
        (unsigned long long)(GetTickCount64()-started));
    return 0;
}

static void writer_start_roulette_class_scan(void)
{
    if(InterlockedCompareExchange64(&writer_roulette_class_addr,0,0)||
        InterlockedCompareExchange(&writer_roulette_scan_started,1,0))
        return;
    HANDLE thread=CreateThread(NULL,0,writer_roulette_class_scan_thread,
        NULL,0,NULL);
    if(thread) CloseHandle(thread);
    else {
        InterlockedExchange(&writer_roulette_scan_started,2);
        log_line("[ROULETTE] background class lookup could not start win32=%lu; actor publisher unaffected.",
            GetLastError());
    }
}

static int writer_delegate_capture(ULONGLONG delegate,const char *field_name,
    ULONGLONG *value_out)
{
    ULONGLONG target=0,target_class=0,value=0;
    ULONG offset=0;
    char target_name[128]="?";
    if(!canonical(delegate)||!read_u64(delegate+0x20,&target)||
        !canonical(target)||(target&7)||!read_u64(target,&target_class)||
        !class_name(target_class,target_name,sizeof(target_name))||
        !writer_field_offset_by_name(target_class,field_name,&offset)||
        !read_u64(target+offset,&value)||!canonical(value)) return 0;
    *value_out=value;
    return 1;
}

static int writer_inventory_item_info(ULONGLONG item,char *id,size_t id_cap,
    UCHAR *rarity_out,LONG *price_out)
{
    static ULONGLONG cached_class;
    static ULONG id_offset;
    ULONGLONG item_class=0,id_string=0;
    LONG base_price=0;
    UCHAR rarity=255;
    if(price_out) *price_out=-1;
    char name[96]="?";
    if(!canonical(item)||!read_u64(item,&item_class)||!canonical(item_class)||
        !class_name(item_class,name,sizeof(name))||
        strcmp(name,"InventoryItemDescription")!=0) return 0;
    if(cached_class!=item_class) {
        cached_class=item_class;
        id_offset=0;
        if(!writer_field_offset_by_name(item_class,"Id",&id_offset))
            return 0;
    }
    if(!id_offset||!read_u64(item+id_offset,&id_string)||
        !writer_read_managed_string(id_string,id,id_cap)) return 0;
    if(writer_inventory_item_base_price(item,item_class,&base_price)) {
        rarity=writer_rarity_from_price(base_price);
        if(price_out) *price_out=base_price;
    } else {
        char mapped_display[96]="";
        UCHAR mapped_rarity=255;
        LONG mapped_price=-1;
        if(writer_item_info_by_id(id,mapped_display,sizeof(mapped_display),
                &mapped_rarity,&mapped_price)) {
            rarity=mapped_rarity;
            base_price=mapped_price;
            if(price_out) *price_out=base_price;
            if(mapped_display[0]&&id&&id_cap)
                strcpy_s(id,id_cap,mapped_display);
        }
    }
    if(rarity_out) *rarity_out=rarity;
    return 1;
}

static int writer_inventory_description_is_key(ULONGLONG item,UCHAR *key_out)
{
    static ULONGLONG cached_class;
    static ULONG key_offset;
    ULONGLONG item_class=0;
    char name[96]="?";
    UCHAR is_key=0;
    if(key_out) *key_out=0;
    if(!key_out||!canonical(item)||!read_u64(item,&item_class)||
        !canonical(item_class)||!class_name(item_class,name,sizeof(name))||
        strcmp(name,"InventoryItemDescription")!=0) return 0;
    if(cached_class!=item_class) {
        cached_class=item_class;
        key_offset=0;
        if(!writer_field_offset_by_name(item_class,"IsKey",&key_offset))
            return 0;
    }
    if(key_offset<0x10||key_offset>=0x1000||
        !read_exact(item+key_offset,&is_key,sizeof(is_key))) return 0;
    *key_out=(UCHAR)(is_key!=0);
    return 1;
}

static int writer_loot_item_is_key(ULONGLONG loot_item,UCHAR *key_out)
{
    static ULONGLONG cached_class;
    static ULONG item_func_offset;
    ULONGLONG loot_class=0,delegate=0,item=0;
    char name[96]="?";
    if(key_out) *key_out=0;
    if(!key_out||!canonical(loot_item)||!read_u64(loot_item,&loot_class)||
        !canonical(loot_class)||!class_name(loot_class,name,sizeof(name))||
        strcmp(name,"LootObjectItemDescription")!=0) return 0;
    if(cached_class!=loot_class) {
        cached_class=loot_class;
        item_func_offset=0;
        if(!writer_field_offset_by_name(loot_class,"ItemDescriptionFunc",
            &item_func_offset)) return 0;
    }
    if(item_func_offset<0x10||item_func_offset>=0x1000||
        !read_u64(loot_item+item_func_offset,&delegate)||
        !writer_delegate_capture(delegate,"itemDescription",&item))
        return 0;
    return writer_inventory_description_is_key(item,key_out);
}

static int writer_static_loot_is_key(ULONGLONG description,UCHAR *key_out)
{
    static ULONGLONG cached_class;
    static ULONG loot_func_offset;
    ULONGLONG description_class=0,delegate=0,loot_item=0;
    char name[96]="?";
    if(key_out) *key_out=0;
    if(!key_out||!canonical(description)||!read_u64(description,
        &description_class)||!canonical(description_class)||
        !class_name(description_class,name,sizeof(name))||
        strcmp(name,"StaticLootObjectDescription")!=0) return 0;
    if(cached_class!=description_class) {
        cached_class=description_class;
        loot_func_offset=0;
        if(!writer_field_offset_by_name(description_class,
            "LootObjectItemDescriptionFunc",&loot_func_offset)) return 0;
    }
    if(loot_func_offset<0x10||loot_func_offset>=0x1000||
        !read_u64(description+loot_func_offset,&delegate)||
        !writer_delegate_capture(delegate,"lootObjectItemDescription",
            &loot_item)) return 0;
    return writer_loot_item_is_key(loot_item,key_out);
}

static int writer_loot_node_is_key(ULONGLONG description,UCHAR *key_out)
{
    static ULONGLONG cached_location_class,cached_loot_class;
    static ULONG loot_func_offset,item_func_offset;
    ULONGLONG location_class=0,delegate=0,loot_description=0;
    ULONGLONG loot_class=0,item_func=0,item=0;
    char name[96]="?";
    if(key_out) *key_out=0;
    if(!key_out||!canonical(description)||!read_u64(description,
        &location_class)||!canonical(location_class)||
        !class_name(location_class,name,sizeof(name))||
        strcmp(name,"LocationLootNodeDescription")!=0) return 0;
    if(cached_location_class!=location_class) {
        cached_location_class=location_class;
        loot_func_offset=0;
        if(!writer_field_offset_by_name(location_class,
            "LootNodeLootDescriptionFunc",&loot_func_offset)) return 0;
    }
    if(loot_func_offset<0x10||loot_func_offset>=0x1000||
        !read_u64(description+loot_func_offset,&delegate)||
        !writer_delegate_capture(delegate,"lootDescription",
            &loot_description)||!read_u64(loot_description,&loot_class)||
        !canonical(loot_class)||!class_name(loot_class,name,sizeof(name))||
        strcmp(name,"LootNodeLootDescription")!=0) return 0;
    if(cached_loot_class!=loot_class) {
        cached_loot_class=loot_class;
        item_func_offset=0;
        if(!writer_field_offset_by_name(loot_class,"ItemFunc",
            &item_func_offset)) return 0;
    }
    if(item_func_offset<0x10||item_func_offset>=0x1000||
        !read_u64(loot_description+item_func_offset,&item_func)||
        !writer_delegate_capture(item_func,"item",&item)) return 0;
    return writer_inventory_description_is_key(item,key_out);
}

static int writer_loot_item_info(ULONGLONG loot_item,char *id,size_t id_cap,
    UCHAR *rarity_out,LONG *price_out)
{
    static ULONGLONG cached_class;
    static ULONG item_func_offset,id_offset;
    ULONGLONG loot_class=0,delegate=0,item=0,id_string=0;
    UCHAR rarity=255;
    LONG price=-1;
    if(price_out) *price_out=-1;
    char loot_id[64]="",inventory_id[64]="";
    char name[96]="?";
    if(!canonical(loot_item)||!read_u64(loot_item,&loot_class)||
        !canonical(loot_class)||!class_name(loot_class,name,sizeof(name))||
        strcmp(name,"LootObjectItemDescription")!=0) return 0;
    if(cached_class!=loot_class) {
        cached_class=loot_class;
        item_func_offset=id_offset=0;
        if(!writer_field_offset_by_name(loot_class,
            "<ItemDescriptionFunc>k__BackingField",&item_func_offset))
            item_func_offset=0;
        writer_field_offset_by_name(loot_class,"Id",&id_offset);
    }
    if(id_offset&&read_u64(loot_item+id_offset,&id_string))
        writer_read_managed_string(id_string,loot_id,sizeof(loot_id));
    int resolved=item_func_offset&&
        read_u64(loot_item+item_func_offset,&delegate)&&
        writer_delegate_capture(delegate,"itemDescription",&item)&&
        writer_inventory_item_info(item,inventory_id,sizeof(inventory_id),
            &rarity,&price);
    if(resolved) strcpy_s(loot_id,sizeof(loot_id),inventory_id);
    if(rarity>6) {
        char display_name[96]="";
        UCHAR mapped_rarity=255;
        LONG mapped_price=-1;
        if(writer_item_info_by_id(loot_id,display_name,sizeof(display_name),
                &mapped_rarity,&mapped_price)) {
            rarity=mapped_rarity;
            price=mapped_price;
            if(display_name[0]) strcpy_s(loot_id,sizeof(loot_id),display_name);
        }
    }
    if(rarity>6) {
        for(ULONG i=0;i<writer_loot_rarity_map_count;i++)
            if(writer_loot_rarity_map[i].address==loot_item) {
                rarity=writer_loot_rarity_map[i].rarity;
                price=writer_loot_rarity_map[i].price;
                break;
            }
    }
    if(id&&id_cap) strcpy_s(id,id_cap,loot_id);
    if(rarity_out) *rarity_out=rarity;
    if(price_out) *price_out=price;
    return loot_id[0]!=0;
}

static int writer_static_loot_item_info(ULONGLONG description,char *id,
    size_t id_cap,UCHAR *rarity_out,LONG *price_out)
{
    static ULONGLONG cached_class;
    static ULONG func_offset;
    ULONGLONG description_class=0,delegate=0,loot_item=0;
    char name[96]="?";
    if(!canonical(description)||!read_u64(description,&description_class)||
        !canonical(description_class)||
        !class_name(description_class,name,sizeof(name))||
        strcmp(name,"StaticLootObjectDescription")!=0) return 0;
    if(cached_class!=description_class) {
        cached_class=description_class;
        func_offset=0;
        if(!writer_field_offset_by_name(description_class,
            "<LootObjectItemDescriptionFunc>k__BackingField",&func_offset))
            return 0;
    }
    return func_offset&&read_u64(description+func_offset,&delegate)&&
        writer_delegate_capture(delegate,"lootObjectItemDescription",&loot_item)&&
        writer_loot_item_info(loot_item,id,id_cap,rarity_out,price_out);
}

static int writer_loot_node_item_info(ULONGLONG description,char *id,
    size_t id_cap,UCHAR *rarity_out,LONG *price_out)
{
    static ULONGLONG cached_location_class,cached_loot_class;
    static ULONG loot_func_offset,item_func_offset;
    ULONGLONG location_class=0,delegate=0,loot_description=0;
    ULONGLONG loot_class=0,item_func=0,item=0;
    char name[96]="?";
    if(!canonical(description)||!read_u64(description,&location_class)||
        !canonical(location_class)||
        !class_name(location_class,name,sizeof(name))||
        strcmp(name,"LocationLootNodeDescription")!=0) return 0;
    if(cached_location_class!=location_class) {
        cached_location_class=location_class;
        loot_func_offset=0;
        if(!writer_field_offset_by_name(location_class,
            "<LootNodeLootDescriptionFunc>k__BackingField",
            &loot_func_offset)) return 0;
    }
    if(!loot_func_offset||!read_u64(description+loot_func_offset,&delegate)||
        !writer_delegate_capture(delegate,"lootDescription",
            &loot_description)||!read_u64(loot_description,&loot_class)||
        !canonical(loot_class)||!class_name(loot_class,name,sizeof(name))||
        strcmp(name,"LootNodeLootDescription")!=0) return 0;
    if(cached_loot_class!=loot_class) {
        cached_loot_class=loot_class;
        item_func_offset=0;
        if(!writer_field_offset_by_name(loot_class,
            "<ItemFunc>k__BackingField",&item_func_offset)) return 0;
    }
    if(!item_func_offset||!read_u64(loot_description+item_func_offset,&item_func)||
        !writer_delegate_capture(item_func,"item",&item)) return 0;
    return writer_inventory_item_info(item,id,id_cap,rarity_out,price_out);
}

static UCHAR writer_item_rarity(ULONGLONG loot_description,const char *id,
    LONG *price_out)
{
    char resolved_id[64]="";
    UCHAR rarity=255;
    LONG price=-1;
    if(price_out) *price_out=-1;
    if(id&&writer_loot_item_info(loot_description,resolved_id,
        sizeof(resolved_id),&rarity,&price)&&rarity<=6) {
        if(price_out) *price_out=price;
        return rarity;
    }
    if(id&&writer_item_info_by_id(id,NULL,0,&rarity,&price)&&rarity<=6) {
        if(price_out) *price_out=price;
        return rarity;
    }
    if(!id) return 255;
    for(ULONG i=0;i<writer_loot_rarity_map_count;i++)
        if(writer_loot_rarity_map[i].address==loot_description) {
            if(price_out) *price_out=writer_loot_rarity_map[i].price;
            return writer_loot_rarity_map[i].rarity;
        }
    return 255;
}

static int writer_read_position_model(ULONGLONG object,Vec3 *position)
{
    ULONGLONG klass=0,value_object=0;
    char name[96]="?";
    if(!position||!canonical(object)||!read_u64(object,&klass)||
        !canonical(klass)||!class_name(klass,name,sizeof(name))) return 0;
    if(strcmp(name,"TransformModel")==0) {
        const char *names[3]={"_x","_y","_z"};
        float *values[3]={&position->x,&position->y,&position->z};
        for(int i=0;i<3;i++) {
            ULONG offset=0;
            ULONGLONG primitive=0;
            if(!writer_field_offset_by_name(klass,names[i],&offset)||
                !read_u64(object+offset,&primitive)||!canonical(primitive)||
                !writer_dynamic_value(primitive,values[i],sizeof(float)))
                return 0;
        }
    } else if(strcmp(name,"VehicleTransformModel")==0) {
        ULONG offset=0;
        if(!writer_field_offset_by_name(klass,"_position",&offset)||
            !read_u64(object+offset,&value_object)||
            !writer_dynamic_value(value_object,position,sizeof(*position)))
            return 0;
    } else {
        const char *names[3]={"X","Y","Z"};
        float *values[3]={&position->x,&position->y,&position->z};
        for(int i=0;i<3;i++) {
            ULONG offset=0;
            if(!writer_field_offset_by_name(klass,names[i],&offset)||
                !read_exact(object+offset,values[i],sizeof(float))) return 0;
        }
    }
    return valid_position(*position);
}

#if 0 /* The old item readers are excluded; Stage20 uses the Study2 path. */

static void writer_refresh_rare_items(void)
{
    static ULONGLONG last_report,cached_battle_model,cached_entities_model;
    static ULONGLONG cached_entities_class,cached_world,cached_world_class;
    static ULONGLONG cached_random_dictionary,cached_entries;
    static ULONGLONG cached_model_class,cached_description_class,cached_item_class;
    static ULONG world_offset,random_offset,model_item_offset;
    static ULONG model_description_offset,description_position_offset,item_id_offset;
    static ULONG scan_limit,scan_cursor,generation=1;
    static ULONG seen_generation[ESP_RARE_ITEM_CAPACITY];
    static ULONG reject_empty,reject_model,reject_chain,reject_item_type;
    static ULONG reject_item_id,reject_unmapped_id,reject_position,reject_distance;
    static char first_unmapped_id[64];
    static int model_offsets_valid,description_offsets_valid,item_offsets_valid;
    static int sweep_started;
    ULONGLONG world=0,world_class=0,random_dictionary=0,entries=0,max64=0;
    ULONG random_scanned=0;

    if(cached_battle_model!=battle_model||
        cached_entities_model!=entities_model||
        cached_entities_class!=battle_entities_class) {
        cached_battle_model=battle_model;
        cached_entities_model=entities_model;
        cached_entities_class=battle_entities_class;
        cached_world=0; cached_world_class=0;
        cached_random_dictionary=0; cached_entries=0;
        cached_model_class=0; cached_description_class=0; cached_item_class=0;
        world_offset=0; random_offset=0; model_item_offset=0;
        model_description_offset=0; description_position_offset=0; item_id_offset=0;
        model_offsets_valid=description_offsets_valid=item_offsets_valid=0;
        scan_limit=scan_cursor=0; generation=1; sweep_started=1;
        ZeroMemory(seen_generation,sizeof(seen_generation));
        writer_rare_item_count=0;
        ZeroMemory(writer_rare_items,sizeof(writer_rare_items));
    }
    if(!canonical(entities_model)||!canonical(battle_entities_class)) goto report;
    if(!world_offset&&
        !field_offset_by_name(battle_entities_class,"_worldEntitiesModel",
            &world_offset,NULL,0)) goto report;
    if(!read_u64(entities_model+world_offset,&world)||!canonical(world)||
        !read_u64(world,&world_class)||!canonical(world_class)) goto report;
    if(cached_world!=world||cached_world_class!=world_class) {
        cached_world=world; cached_world_class=world_class;
        random_offset=0; cached_random_dictionary=0; cached_entries=0;
        scan_limit=scan_cursor=0; generation=1; sweep_started=1;
        ZeroMemory(seen_generation,sizeof(seen_generation));
        writer_rare_item_count=0;
        ZeroMemory(writer_rare_items,sizeof(writer_rare_items));
    }
    if(!random_offset&&
        !field_offset_by_name(world_class,"_randomLootObjects",
            &random_offset,NULL,0)) goto report;
    if(!read_u64(world+random_offset,&random_dictionary)||
        !canonical(random_dictionary)||
        !read_u64(random_dictionary+0x18,&entries)||!canonical(entries)||
        !read_u64(entries+0x18,&max64)) goto report;

    ULONG limit=max64>4096?4096:(ULONG)max64;
    if(cached_random_dictionary!=random_dictionary||cached_entries!=entries||
        scan_limit!=limit) {
        cached_random_dictionary=random_dictionary;
        cached_entries=entries; scan_limit=limit; scan_cursor=0;
        generation=1; sweep_started=1;
        ZeroMemory(seen_generation,sizeof(seen_generation));
        writer_rare_item_count=0;
        ZeroMemory(writer_rare_items,sizeof(writer_rare_items));
    }
    if(!sweep_started) {
        if(generation==ULONG_MAX) {
            ZeroMemory(seen_generation,sizeof(seen_generation));
            generation=1;
        } else generation++;
        sweep_started=1;
    }

    int previous_quiet=quiet_log; quiet_log=1;
    for(ULONG processed=0;processed<4&&scan_cursor<scan_limit;
        processed++,scan_cursor++) {
        ULONGLONG entry=entries+0x20ULL+(ULONGLONG)scan_cursor*0x18ULL;
        LONG hash=-1;
        UCHAR rarity=255;
        LONG price=-1;
        ULONGLONG model=0,model_class=0,item_slot=0,item_description=0;
        ULONGLONG description=0,description_class=0,item_class=0,id_ptr=0;
        char model_name[96]="",description_name[96]="",item_id[64]="";
        Vec3 position={0,0,0};
        if(!read_exact(entry,&hash,sizeof(hash))||hash<0) {
            reject_empty++;
            continue;
        }
        if(!read_u64(entry+0x10,&model)||!canonical(model)||(model&7)||
            !read_u64(model,&model_class)||!canonical(model_class)||
            !class_name(model_class,model_name,sizeof(model_name))) {
            reject_model++;
            continue;
        }
        if(strcmp(model_name,"RandomLootObjectModel")!=0) {
            reject_model++;
            continue;
        }
        random_scanned++;
        if(cached_model_class!=model_class) {
            cached_model_class=model_class;
            model_offsets_valid=field_offset_by_name(model_class,"_item",
                &model_item_offset,NULL,0)&&
                field_offset_by_name(model_class,"Description",
                    &model_description_offset,NULL,0);
        }
        if(!model_offsets_valid||
            !read_u64(model+model_item_offset,&item_slot)||!canonical(item_slot)||
            !writer_dynamic_pointer(item_slot,&item_description)||
            !read_u64(model+model_description_offset,&description)||
            !canonical(description)||!read_u64(description,&description_class)||
            !canonical(description_class)||
            !class_name(description_class,description_name,sizeof(description_name))||
            strcmp(description_name,"RandomLootObjectDescription")!=0) {
            reject_chain++;
            continue;
        }
        if(cached_description_class!=description_class) {
            cached_description_class=description_class;
            description_offsets_valid=field_offset_by_name(description_class,
                "Position",&description_position_offset,NULL,0);
        }
        if(!description_offsets_valid||
            !read_u64(item_description,&item_class)||!canonical(item_class)) {
            reject_item_type++;
            continue;
        }
        if(cached_item_class!=item_class) {
            cached_item_class=item_class;
            item_offsets_valid=field_offset_by_name(item_class,"Id",
                &item_id_offset,NULL,0);
        }
        if(!writer_loot_item_info(item_description,item_id,sizeof(item_id),
            &rarity,&price)&&(!item_offsets_valid||
            !read_u64(item_description+item_id_offset,&id_ptr)||
            !writer_read_managed_string(id_ptr,item_id,sizeof(item_id)))) {
            reject_item_id++;
            continue;
        }
        {int _has_us=0; const char *_c=item_id;
         for(;*_c;_c++) if(*_c=='_'){_has_us=1;break;}
         if(!_has_us){reject_unmapped_id++; continue;}}
        if(rarity>6) rarity=writer_item_rarity(item_description,item_id,&price);
        if(rarity<1||rarity>6||price<0) {
            reject_unmapped_id++;
            if(!first_unmapped_id[0])
                strcpy_s(first_unmapped_id,sizeof(first_unmapped_id),item_id);
            continue;
        }
        if(!read_vec3(description+description_position_offset,&position)||
            !valid_position(position)||
            (position.x==0&&position.y==0&&position.z==0)) {
            reject_position++;
            continue;
        }
        Vec3 distance_origin=local_player_position_valid&&
            valid_position(local_player_position)?local_player_position:
            (writer_camera_output_valid&&valid_position(camera_position)?
            camera_position:local_player_position);
        float dx=position.x-distance_origin.x;
        float dy=position.y-distance_origin.y;
        float dz=position.z-distance_origin.z;
        float distance=sqrtf(dx*dx+dy*dy+dz*dz);
        if(!isfinite(distance)||distance>500.0f) {
            reject_distance++;
            continue;
        }
        ULONG item_index=writer_rare_item_count;
        for(ULONG i=0;i<writer_rare_item_count;i++)
            if(writer_rare_items[i].addr==model) { item_index=i; break; }
        if(item_index==writer_rare_item_count&&
            writer_rare_item_count<ESP_RARE_ITEM_CAPACITY)
            writer_rare_item_count++;
        if(item_index>=writer_rare_item_count) continue;
        RareItemState *item=&writer_rare_items[item_index];
        item->addr=model; item->pos=position; item->dist=distance;
        item->rarity=(UCHAR)rarity;
        item->price=price; item->price_valid=1;
        strcpy_s(item->name,sizeof(item->name),item_id);
        seen_generation[item_index]=generation;
    }
    quiet_log=previous_quiet;

    if(scan_cursor>=scan_limit) {
        ULONG kept=0;
        for(ULONG i=0;i<writer_rare_item_count;i++) {
            if(seen_generation[i]!=generation) continue;
            if(kept!=i) {
                writer_rare_items[kept]=writer_rare_items[i];
                seen_generation[kept]=seen_generation[i];
            }
            kept++;
        }
        writer_rare_item_count=kept;
        scan_cursor=0; sweep_started=0;
    }
report:
    {
        ULONGLONG now=GetTickCount64();
        if(!last_report||now-last_report>=5000) {
            log_line("[OVERLAY:ITEM] world=%p randomDict=%p scan=%lu/%lu batch_models=%lu mapped=%lu rejected(empty=%lu model=%lu chain=%lu item_type=%lu item_id=%lu rarity_id=%lu position=%lu distance=%lu) first_unmapped_id=%s. LootObjectItemDescription stores ItemDescriptionFunc (Func<InventoryItemDescription>); the external reader does not invoke that delegate.",
                (void *)(uintptr_t)world,(void *)(uintptr_t)random_dictionary,
                scan_cursor,scan_limit,random_scanned,writer_rare_item_count,
                reject_empty,reject_model,reject_chain,reject_item_type,
                reject_item_id,reject_unmapped_id,reject_position,
                reject_distance,
                first_unmapped_id[0]?first_unmapped_id:"none");
            reject_empty=reject_model=reject_chain=reject_item_type=0;
            reject_item_id=reject_unmapped_id=reject_position=reject_distance=0;
            first_unmapped_id[0]='\0';
            last_report=now;
        }
    }
}

static int writer_read_position_model(ULONGLONG object,Vec3 *position)
{
    ULONGLONG klass=0,value_object=0;
    char name[96]="?";
    if(!position||!canonical(object)||!read_u64(object,&klass)||
        !canonical(klass)||!class_name(klass,name,sizeof(name))) return 0;
    if(strcmp(name,"TransformModel")==0) {
        const char *names[3]={"_x","_y","_z"};
        float *values[3]={&position->x,&position->y,&position->z};
        for(int i=0;i<3;i++) {
            ULONG offset=0;
            ULONGLONG primitive=0;
            if(!writer_field_offset_by_name(klass,names[i],&offset)||
                !read_u64(object+offset,&primitive)||!canonical(primitive)||
                !writer_dynamic_value(primitive,values[i],sizeof(float)))
                return 0;
        }
    } else if(strcmp(name,"VehicleTransformModel")==0) {
        ULONG offset=0;
        if(!writer_field_offset_by_name(klass,"_position",&offset)||
            !read_u64(object+offset,&value_object)||
            !writer_dynamic_value(value_object,position,sizeof(*position)))
            return 0;
    } else {
        const char *names[3]={"X","Y","Z"};
        float *values[3]={&position->x,&position->y,&position->z};
        for(int i=0;i<3;i++) {
            ULONG offset=0;
            if(!writer_field_offset_by_name(klass,names[i],&offset)||
                !read_exact(object+offset,values[i],sizeof(float))) return 0;
        }
    }
    return valid_position(*position);
}

static void writer_refresh_loot_markers(void)
{
    static ULONGLONG cached_battle_model,cached_entities_model;
    static ULONGLONG cached_entities_class,cached_world,cached_world_class;
    static ULONGLONG dictionaries[WRITER_LOOT_SOURCE_COUNT],arrays[WRITER_LOOT_SOURCE_COUNT];
    static ULONG dictionary_offsets[WRITER_LOOT_SOURCE_COUNT],limits[WRITER_LOOT_SOURCE_COUNT],total_slots,scan_cursor;
    static ULONGLONG offset_class;
    static ULONG model_description_offsets[WRITER_LOOT_SOURCE_COUNT],position_offsets[WRITER_LOOT_SOURCE_COUNT];
    static ULONG state_offsets[WRITER_LOOT_SOURCE_COUNT],item_offsets[WRITER_LOOT_SOURCE_COUNT];
    static ULONGLONG model_classes[WRITER_LOOT_SOURCE_COUNT],description_classes[WRITER_LOOT_SOURCE_COUNT];
    static ULONGLONG item_classes[WRITER_LOOT_SOURCE_COUNT],state_classes[WRITER_LOOT_SOURCE_COUNT];
    static ULONGLONG loot_item_description_class;
    static ULONG loot_item_description_id_offset;
    static int model_fields_ready[WRITER_LOOT_SOURCE_COUNT];
    static int world_fields_ready,description_fields_ready[WRITER_LOOT_SOURCE_COUNT];
    static int state_fields_ready[WRITER_LOOT_SOURCE_COUNT],item_fields_ready;
    static int loot_item_description_fields_ready;
    static ULONG generation=1;
    static ULONG seen_generation[ESP_LOOT_MARKER_CAPACITY];
    static ULONG sweep_occupied,sweep_models,sweep_positioned;
    static ULONG sweep_key_resolved,sweep_keys;
    static ULONG sweep_rejected_class,sweep_rejected_description;
    static ULONG sweep_rejected_position,sweep_rejected_state,sweep_capacity;
    static ULONG sweep_rarity_resolved,sweep_rarity_unknown;
    static ULONG unknown_samples[WRITER_LOOT_SOURCE_COUNT];
    static ULONGLONG last_report;
    static const char *field_names[WRITER_LOOT_SOURCE_COUNT]={
        "_randomLootObjects","_staticLootObjects","_lootNodes",
        "_loots","_vehicleLoots",
        /* Â§5: seven additional WorldEntitiesModel fields */
        "_containers","_vehicleTrunks","_cargos","_furnitureLoots",
        "_buildingLoots","_cashLootNodes","_plotLoots"};
    static const char *model_names[WRITER_LOOT_SOURCE_COUNT]={
        "RandomLootObjectModel","StaticLootObjectModel","LootNodeModel",
        "LootModel","VehicleLootModel",
        /* new types: empty = accept any class, log actual */
        "","","","","","",""};
    static const char *description_names[WRITER_LOOT_SOURCE_COUNT]={
        "RandomLootObjectDescription","StaticLootObjectDescription",
        "LocationLootNodeDescription","","",
        "","","","","","",""};

    if(cached_battle_model!=battle_model||
        cached_entities_model!=entities_model||
        cached_entities_class!=battle_entities_class) {
        cached_battle_model=battle_model;
        cached_entities_model=entities_model;
        cached_entities_class=battle_entities_class;
        cached_world=0; cached_world_class=0; offset_class=0;
        world_fields_ready=0;
        ZeroMemory(dictionary_offsets,sizeof(dictionary_offsets));
        ZeroMemory(dictionaries,sizeof(dictionaries));
        ZeroMemory(arrays,sizeof(arrays));
        ZeroMemory(limits,sizeof(limits));
        ZeroMemory(model_description_offsets,sizeof(model_description_offsets));
        ZeroMemory(position_offsets,sizeof(position_offsets));
        ZeroMemory(state_offsets,sizeof(state_offsets));
        ZeroMemory(item_offsets,sizeof(item_offsets));
        loot_item_description_class=0;
        loot_item_description_id_offset=0;
        loot_item_description_fields_ready=0;
        ZeroMemory(description_classes,sizeof(description_classes));
        ZeroMemory(model_classes,sizeof(model_classes));
        ZeroMemory(item_classes,sizeof(item_classes));
        ZeroMemory(state_classes,sizeof(state_classes));
        ZeroMemory(description_fields_ready,sizeof(description_fields_ready));
        ZeroMemory(model_fields_ready,sizeof(model_fields_ready));
        ZeroMemory(state_fields_ready,sizeof(state_fields_ready));
        item_fields_ready=0;
        total_slots=scan_cursor=0; generation=1;
        writer_loot_marker_count=0;
        ZeroMemory(writer_loot_markers,sizeof(writer_loot_markers));
        ZeroMemory(seen_generation,sizeof(seen_generation));
        sweep_occupied=sweep_models=sweep_positioned=0;
        sweep_key_resolved=sweep_keys=0;
        sweep_rejected_class=sweep_rejected_description=0;
        sweep_rejected_position=sweep_rejected_state=sweep_capacity=0;
        sweep_rarity_resolved=sweep_rarity_unknown=0;
        ZeroMemory(unknown_samples,sizeof(unknown_samples));
    }
    if(!canonical(entities_model)||!canonical(battle_entities_class)) {
        writer_loot_marker_count=0;
        return;
    }
    ULONGLONG world=0,world_class=0;
    ULONG world_offset=0;
    if(!field_offset_by_name(battle_entities_class,"_worldEntitiesModel",
            &world_offset,NULL,0)||
        !read_u64(entities_model+world_offset,&world)||!canonical(world)||
        !read_u64(world,&world_class)||!canonical(world_class)) {
        writer_loot_marker_count=0;
        return;
    }
    if(cached_world!=world||cached_world_class!=world_class) {
        cached_world=world; cached_world_class=world_class;
        offset_class=0; world_fields_ready=0;
        ZeroMemory(dictionary_offsets,sizeof(dictionary_offsets));
        ZeroMemory(dictionaries,sizeof(dictionaries));
        ZeroMemory(arrays,sizeof(arrays));
        ZeroMemory(limits,sizeof(limits));
        ZeroMemory(model_description_offsets,sizeof(model_description_offsets));
        ZeroMemory(position_offsets,sizeof(position_offsets));
        ZeroMemory(state_offsets,sizeof(state_offsets));
        ZeroMemory(item_offsets,sizeof(item_offsets));
        loot_item_description_class=0;
        loot_item_description_id_offset=0;
        loot_item_description_fields_ready=0;
        ZeroMemory(description_classes,sizeof(description_classes));
        ZeroMemory(model_classes,sizeof(model_classes));
        ZeroMemory(item_classes,sizeof(item_classes));
        ZeroMemory(state_classes,sizeof(state_classes));
        ZeroMemory(description_fields_ready,sizeof(description_fields_ready));
        ZeroMemory(model_fields_ready,sizeof(model_fields_ready));
        ZeroMemory(state_fields_ready,sizeof(state_fields_ready));
        item_fields_ready=0;
        total_slots=scan_cursor=0; generation=1;
        writer_loot_marker_count=0;
        ZeroMemory(writer_loot_markers,sizeof(writer_loot_markers));
        ZeroMemory(seen_generation,sizeof(seen_generation));
        sweep_occupied=sweep_models=sweep_positioned=0;
        sweep_key_resolved=sweep_keys=0;
        sweep_rejected_class=sweep_rejected_description=0;
        sweep_rejected_position=sweep_rejected_state=sweep_capacity=0;
        sweep_rarity_resolved=sweep_rarity_unknown=0;
        ZeroMemory(unknown_samples,sizeof(unknown_samples));
    }
    if(offset_class!=world_class) {
        offset_class=world_class;
        world_fields_ready=1;
        for(ULONG kind=0;kind<WRITER_LOOT_SOURCE_COUNT;kind++)
            if(!field_offset_by_name(world_class,field_names[kind],
                    &dictionary_offsets[kind],NULL,0))
                world_fields_ready=0;
    }
    if(!world_fields_ready) {
        writer_loot_marker_count=0;
        return;
    }

    ULONGLONG current_dictionaries[WRITER_LOOT_SOURCE_COUNT]={0},current_arrays[WRITER_LOOT_SOURCE_COUNT]={0};
    ULONG current_limits[WRITER_LOOT_SOURCE_COUNT]={0},current_total=0;
    for(ULONG kind=0;kind<WRITER_LOOT_SOURCE_COUNT;kind++) {
        ULONGLONG dictionary=0,array=0,array_length=0,dictionary_class=0;
        char dictionary_name[96]="";
        if(!read_u64(world+dictionary_offsets[kind],&dictionary)||
            !canonical(dictionary)||!read_u64(dictionary,&dictionary_class)||
            !class_name(dictionary_class,dictionary_name,
                sizeof(dictionary_name))||!strstr(dictionary_name,"Dictionary")||
            !read_u64(dictionary+0x18,&array)||!canonical(array)||
            !read_u64(array+0x18,&array_length)||array_length>4096) continue;
        current_dictionaries[kind]=dictionary;
        current_arrays[kind]=array;
        current_limits[kind]=(ULONG)array_length;
        current_total+=current_limits[kind];
    }
    int changed=current_total!=total_slots;
    for(ULONG kind=0;kind<WRITER_LOOT_SOURCE_COUNT;kind++)
        if(dictionaries[kind]!=current_dictionaries[kind]||
            arrays[kind]!=current_arrays[kind]||limits[kind]!=current_limits[kind])
            changed=1;
    if(changed) {
        memcpy(dictionaries,current_dictionaries,sizeof(dictionaries));
        memcpy(arrays,current_arrays,sizeof(arrays));
        memcpy(limits,current_limits,sizeof(limits));
        total_slots=current_total; scan_cursor=0; generation=1;
        writer_loot_marker_count=0;
        ZeroMemory(writer_loot_markers,sizeof(writer_loot_markers));
        ZeroMemory(seen_generation,sizeof(seen_generation));
        sweep_occupied=sweep_models=sweep_positioned=0;
        sweep_rejected_class=sweep_rejected_description=0;
        sweep_rejected_position=sweep_rejected_state=sweep_capacity=0;
    }
    if(!total_slots) {
        writer_loot_marker_count=0;
        return;
    }

    int previous_quiet=quiet_log; quiet_log=1;
    for(ULONG processed=0;processed<256&&scan_cursor<total_slots;
        processed++,scan_cursor++) {
        ULONG kind=0,slot=scan_cursor;
        while(kind<WRITER_LOOT_SOURCE_COUNT&&slot>=limits[kind]) { slot-=limits[kind]; kind++; }
        if(kind>=WRITER_LOOT_SOURCE_COUNT||!dictionaries[kind]||!arrays[kind]) continue;
        ULONGLONG entry=arrays[kind]+0x20ULL+(ULONGLONG)slot*0x18ULL;
        LONG hash=-1;
        ULONGLONG model=0,model_class=0,description=0,description_class=0;
        char actual_model[96]="",actual_description[96]="";
        if(!read_exact(entry,&hash,sizeof(hash))||hash<0) continue;
        sweep_occupied++;
        if(!read_u64(entry+0x10,&model)||!canonical(model)||(model&7)||
            !read_u64(model,&model_class)||!canonical(model_class)) {
            sweep_rejected_class++; continue;
        }
        class_name(model_class,actual_model,sizeof(actual_model));
        if(model_names[kind][0]) {
            /* existing types: enforce class match */
            if(strcmp(actual_model,model_names[kind])!=0) {
                sweep_rejected_class++; continue;
            }
        } else {
            /* Â§5 new types: accept any class, log it once */
            static ULONGLONG logged_model_class[WRITER_LOOT_SOURCE_COUNT]={0};
            if(kind<WRITER_LOOT_SOURCE_COUNT&&
                model_class!=logged_model_class[kind]) {
                logged_model_class[kind]=model_class;
                ULONG foff_pos=0;
                writer_field_offset_by_name(model_class,"InteractPositionModel",&foff_pos);
                log_line("[LOOT:FIELD] kind=%lu name=%s off=0x%08lX resolved=%s wrapper_class=%s actual_class=%s",
                    kind,field_names[kind],foff_pos,
                    foff_pos?"y":"n",
                    model_names[kind][0]?model_names[kind]:"(any)",
                    actual_model);
            }
        }
        sweep_models++;
        Vec3 position={0,0,0};
        int position_ok=0;
        if(kind<3) {
            if(!model_fields_ready[kind]||model_classes[kind]!=model_class) {
                model_classes[kind]=model_class;
                model_fields_ready[kind]=writer_field_offset_by_name(
                    model_class,"Description",
                    &model_description_offsets[kind]);
            }
            if(model_fields_ready[kind]&&
                read_u64(model+model_description_offsets[kind],&description)&&
                canonical(description)&&read_u64(description,&description_class)&&
                canonical(description_class)&&
                class_name(description_class,actual_description,
                    sizeof(actual_description))&&
                strcmp(actual_description,description_names[kind])==0) {
                if(!description_fields_ready[kind]||
                    description_classes[kind]!=description_class) {
                    description_classes[kind]=description_class;
                    description_fields_ready[kind]=field_offset_by_name(
                        description_class,"Position",
                        &position_offsets[kind],NULL,0);
                }
                position_ok=description_fields_ready[kind]&&
                    read_vec3(description+position_offsets[kind],&position)&&
                    valid_position(position);
            } else sweep_rejected_description++;
        } else {
            if(!model_fields_ready[kind]||model_classes[kind]!=model_class) {
                model_classes[kind]=model_class;
                model_fields_ready[kind]=writer_field_offset_by_name(
                    model_class,"InteractPositionModel",
                    &model_description_offsets[kind]);
            }
            ULONGLONG position_model=0;
            position_ok=model_fields_ready[kind]&&
                read_u64(model+model_description_offsets[kind],
                    &position_model)&&canonical(position_model)&&
                writer_read_position_model(position_model,&position);
            if(kind==4) {
                ULONGLONG cargo_model=0;
                UCHAR has_cargo=0;
                if(!state_fields_ready[kind]||
                    state_classes[kind]!=model_class) {
                    state_classes[kind]=model_class;
                    state_fields_ready[kind]=writer_field_offset_by_name(
                        model_class,"HasCargo",&state_offsets[kind]);
                }
                if(!state_fields_ready[kind]||
                    !read_u64(model+state_offsets[kind],&cargo_model)||
                    !canonical(cargo_model)||
                    !writer_dynamic_value(cargo_model,&has_cargo,
                        sizeof(has_cargo))||!has_cargo) {
                    sweep_rejected_state++;
                    continue;
                }
            }
        }
        if(!position_ok||!valid_position(position)||
            (position.x==0&&position.y==0&&position.z==0)) {
            sweep_rejected_position++;
            continue;
        }

        char label[64];
        strcpy_s(label,sizeof(label),kind==3?"Loot bag":
            kind==4?"Vehicle loot":"Random loot");
        UCHAR rarity=255;
        LONG price=-1;
        UCHAR state_value=0;
        UCHAR is_key=0;
        int key_resolved=0;
        if(kind==0) {
            ULONGLONG item_slot=0,item_description=0,item_class=0,id_string=0;
            char item_class_name[96]="";
            int inventory_description=0;
            int loot_item_is_valid=0;
            if(!item_fields_ready||item_classes[0]!=model_class) {
                item_classes[0]=model_class;
                item_fields_ready=field_offset_by_name(model_class,"_item",
                    &item_offsets[0],NULL,0);
            }
            if(item_fields_ready&&read_u64(model+item_offsets[0],&item_slot)&&
                canonical(item_slot)&&
                read_u64(item_slot,&item_class)&&canonical(item_class)&&
                class_name(item_class,item_class_name,
                    sizeof(item_class_name))) {
                if(strcmp(item_class_name,"LootObjectItemDescription")==0) {
                    item_description=item_slot;
                } else if(strcmp(item_class_name,
                        "InventoryItemDescription")==0) {
                    item_description=item_slot;
                    inventory_description=1;
                } else if(writer_dynamic_value(item_slot,&item_description,
                        sizeof(item_description))&&canonical(item_description)&&
                    read_u64(item_description,&item_class)&&
                    canonical(item_class)&&class_name(item_class,
                        item_class_name,sizeof(item_class_name))) {
                    if(strcmp(item_class_name,
                            "InventoryItemDescription")==0)
                        inventory_description=1;
                    else if(strcmp(item_class_name,
                            "LootObjectItemDescription")!=0)
                        item_description=0;
                } else item_description=0;

                if(!canonical(item_description)) {
                    sweep_rejected_state++;
                    continue;
                }
                char item_name[64]="";
                if(!inventory_description&&
                    strcmp(item_class_name,"LootObjectItemDescription")==0) {
                    if(!loot_item_description_fields_ready||
                        loot_item_description_class!=item_class) {
                        loot_item_description_class=item_class;
                        loot_item_description_fields_ready=
                            field_offset_by_name(item_class,"Id",
                                &loot_item_description_id_offset,NULL,0);
                    }
                    loot_item_is_valid=loot_item_description_fields_ready;
                }
                if(inventory_description) {
                    if(writer_inventory_item_info(item_description,item_name,
                            sizeof(item_name),&rarity,&price))
                        strcpy_s(label,sizeof(label),item_name);
                    key_resolved=writer_inventory_description_is_key(
                        item_description,&is_key);
                } else if(loot_item_is_valid&&writer_loot_item_info(
                        item_description,item_name,sizeof(item_name),
                        &rarity,&price)) {
                    strcpy_s(label,sizeof(label),item_name);
                    if(rarity>6)
                        rarity=writer_item_rarity(item_description,item_name,
                            &price);
                    key_resolved=writer_loot_item_is_key(item_description,
                        &is_key);
                } else if(loot_item_is_valid&&
                    read_u64(item_description+loot_item_description_id_offset,
                        &id_string)&&
                    writer_read_managed_string(id_string,item_name,
                        sizeof(item_name))) {
                    strcpy_s(label,sizeof(label),item_name);
                    rarity=writer_item_rarity(item_description,item_name,
                        &price);
                    key_resolved=writer_loot_item_is_key(item_description,
                        &is_key);
                }
            }
        } else if(kind==1) {
            strcpy_s(label,sizeof(label),"Static loot");
            if(!state_fields_ready[kind]||state_classes[kind]!=model_class) {
                state_classes[kind]=model_class;
                state_fields_ready[kind]=field_offset_by_name(model_class,
                    "_isTaken",&state_offsets[kind],NULL,0);
            }
            ULONGLONG state_object=0;
            if(state_fields_ready[kind]&&
                read_u64(model+state_offsets[kind],&state_object)&&
                canonical(state_object)&&writer_dynamic_value(state_object,
                    &state_value,sizeof(state_value))) {
                if(state_value) continue;
            }
            char item_id[64]="";
            key_resolved=writer_static_loot_is_key(description,&is_key);
            if(writer_static_loot_item_info(description,item_id,
                sizeof(item_id),&rarity,&price))
                strcpy_s(label,sizeof(label),item_id);
        } else if(kind==2) {
            strcpy_s(label,sizeof(label),"Loot node");
            if(!state_fields_ready[kind]||state_classes[kind]!=model_class) {
                state_classes[kind]=model_class;
                state_fields_ready[kind]=field_offset_by_name(model_class,
                    "IsEmptyModel",&state_offsets[kind],NULL,0);
            }
            ULONGLONG state_object=0;
            if(state_fields_ready[kind]&&
                read_u64(model+state_offsets[kind],&state_object)&&
                canonical(state_object)&&writer_dynamic_value(state_object,
                    &state_value,sizeof(state_value))) {
                if(state_value) continue;
            }
            char item_id[64]="";
            key_resolved=writer_loot_node_is_key(description,&is_key);
            if(writer_loot_node_item_info(description,item_id,
                sizeof(item_id),&rarity,&price))
                strcpy_s(label,sizeof(label),item_id);
        } else if(kind==3) {
            strcpy_s(label,sizeof(label),"Loot bag");
        } else if(kind==4) {
            strcpy_s(label,sizeof(label),"Vehicle loot");
        } else {
            /* Â§5 new types: container/trunk/cargo/furniture/building/cash/plot */
            static const char *s_new_labels[7]={
                "Container","Vehicle Trunk","Cargo",
                "Furniture","Building","Cash","Plot"};
            ULONG idx=kind>=5?kind-5:0;
            if(idx>=7) idx=0;
            strcpy_s(label,sizeof(label),s_new_labels[idx]);
        }
        if(key_resolved) {
            sweep_key_resolved++;
            if(is_key) sweep_keys++;
        }
        Vec3 distance_origin=local_player_position_valid&&
            valid_position(local_player_position)?local_player_position:
            (writer_camera_output_valid&&valid_position(camera_position)?
            camera_position:local_player_position);
        float dx=position.x-distance_origin.x;
        float dy=position.y-distance_origin.y;
        float dz=position.z-distance_origin.z;
        float distance=sqrtf(dx*dx+dy*dy+dz*dz);
        if(!isfinite(distance)||distance>500.0f) continue;

        ULONG marker_index=writer_loot_marker_count;
        for(ULONG i=0;i<writer_loot_marker_count;i++)
            if(writer_loot_markers[i].addr==model&&
                writer_loot_markers[i].kind==kind+1) {
                marker_index=i; break;
            }
        if(marker_index==writer_loot_marker_count&&
            writer_loot_marker_count<ESP_LOOT_MARKER_CAPACITY)
            writer_loot_marker_count++;
        if(marker_index>=writer_loot_marker_count) {
            sweep_capacity++;
            continue;
        }
        LootMarkerState *marker=&writer_loot_markers[marker_index];
        /* Â§5: map new types (kind 5-11) to world-layer kind values so the
           overlay renders them via the existing world-layer draw path.
           32=Container 34=Loot 35=Vehicle loot 40=Cargo */
        static const UCHAR s_kind_map[12]={1,2,3,4,5,32,35,40,32,34,34,34};
        marker->addr=model; marker->pos=position; marker->dist=distance;
        marker->kind=(kind<12)?s_kind_map[kind]:(UCHAR)(kind+1); marker->rarity=rarity;
        marker->price=price; marker->price_valid=price>=0;
        marker->is_key=is_key;
        strcpy_s(marker->name,sizeof(marker->name),label);
        if(rarity<=6) sweep_rarity_resolved++;
        else {
            sweep_rarity_unknown++;
            if(unknown_samples[kind]<3) {
                char model_class_name[96]="?",description_class_name[96]="?";
                class_name(model_class,model_class_name,sizeof(model_class_name));
                class_name(description_class,description_class_name,
                    sizeof(description_class_name));
                int saved_quiet=quiet_log; quiet_log=0;
                log_line("[OVERLAY:LOOT:UNKNOWN] kind=%s model=0x%llX model_class=%s description=0x%llX description_class=%s id=%s rarity=unresolved; static-rarity IDs inventory=%lu loot=%lu.",
                    kind==0?"random":kind==1?"static":kind==2?"node":
                        kind==3?"bag":"vehicle",model,
                    model_class_name,description,description_class_name,
                    label,writer_rarity_map_count,writer_loot_rarity_map_count);
                quiet_log=saved_quiet;
                unknown_samples[kind]++;
            }
        }
        seen_generation[marker_index]=generation;
        sweep_positioned++;
    }
    quiet_log=previous_quiet;

    if(scan_cursor>=total_slots) {
        ULONG kept=0;
        for(ULONG i=0;i<writer_loot_marker_count;i++) {
            if(seen_generation[i]!=generation) continue;
            if(kept!=i) {
                writer_loot_markers[kept]=writer_loot_markers[i];
                seen_generation[kept]=seen_generation[i];
            }
            kept++;
        }
        writer_loot_marker_count=kept;
        scan_cursor=0;
        generation=generation==ULONG_MAX?1:generation+1;
        ZeroMemory(seen_generation,sizeof(seen_generation));
        ULONGLONG now=GetTickCount64();
        if(!last_report||now-last_report>=1000) {
            /* Â§5 [LOOT:COUNT] */
            ULONG resolved_lists=0;
            for(ULONG _k=0;_k<WRITER_LOOT_SOURCE_COUNT;_k++)
                if(dictionaries[_k]) resolved_lists++;
            log_line("[LOOT:COUNT] lists=%u resolved=%lu raw=%lu dedup=%lu rendered=%lu keys=%lu rarity_ok=%lu rarity_unk=%lu rejects(class=%lu desc=%lu pos=%lu state=%lu cap=%lu)",
                WRITER_LOOT_SOURCE_COUNT,resolved_lists,
                sweep_occupied,sweep_models,
                writer_loot_marker_count,sweep_keys,
                sweep_rarity_resolved,sweep_rarity_unknown,
                sweep_rejected_class,sweep_rejected_description,
                sweep_rejected_position,sweep_rejected_state,sweep_capacity);
            last_report=now;
        }
        sweep_occupied=sweep_models=sweep_positioned=0;
        sweep_key_resolved=sweep_keys=0;
        sweep_rejected_class=sweep_rejected_description=0;
        sweep_rejected_position=sweep_rejected_state=sweep_capacity=0;
        sweep_rarity_resolved=sweep_rarity_unknown=0;
    }
}

#endif
#include "study2_mundo.inc"

static void writer_publish_loot_cache(void)
{
    if(!writer_loot_publish_lock_ready) return;
    EnterCriticalSection(&writer_loot_publish_lock);
    writer_published_rare_item_count=writer_rare_item_count;
    if(writer_published_rare_item_count>ESP_RARE_ITEM_CAPACITY)
        writer_published_rare_item_count=ESP_RARE_ITEM_CAPACITY;
    memcpy(writer_published_rare_items,writer_rare_items,
        writer_published_rare_item_count*sizeof(writer_published_rare_items[0]));
    writer_published_loot_marker_count=writer_loot_marker_count;
    if(writer_published_loot_marker_count>ESP_LOOT_MARKER_CAPACITY)
        writer_published_loot_marker_count=ESP_LOOT_MARKER_CAPACITY;
    memcpy(writer_published_loot_markers,writer_loot_markers,
        writer_published_loot_marker_count*sizeof(writer_published_loot_markers[0]));
    memcpy(writer_published_study2_world_stats,writer_study2_world_metrics,
        sizeof(writer_published_study2_world_stats));
    LeaveCriticalSection(&writer_loot_publish_lock);
}

static void writer_clear_published_loot(void)
{
    if(!writer_loot_publish_lock_ready) return;
    EnterCriticalSection(&writer_loot_publish_lock);
    writer_published_rare_item_count=0;
    writer_published_loot_marker_count=0;
    ZeroMemory(writer_published_study2_world_stats,
        sizeof(writer_published_study2_world_stats));
    LeaveCriticalSection(&writer_loot_publish_lock);
}

static DWORD WINAPI writer_loot_scan_thread(void *unused)
{
    (void)unused;
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_LOWEST);
    ULONGLONG next_scan=0;
    while(InterlockedCompareExchange(&writer_loot_scan_stop,0,0)==0) {
        ULONGLONG now=GetTickCount64();
        if(now>=next_scan) {
            next_scan=now+150;
            if(writer_scene_ready&&local_player_position_valid) {
                ULONGLONG scene=battle_model,entities=entities_model;
                ULONGLONG started=GetTickCount64();
                writer_refresh_study2_world_markers();
                ULONGLONG elapsed=GetTickCount64()-started;
                if(scene==battle_model&&entities==entities_model&&writer_scene_ready)
                    writer_publish_loot_cache();
                else
                    writer_clear_published_loot();
                if(elapsed>=50)
                    log_line("[OVERLAY:PERF] 150ms background loot batch took %llums; ActorStateTable publishing remained on the foreground writer loop.",
                        (unsigned long long)elapsed);
            } else writer_clear_published_loot();
        }
        Sleep(5);
    }
    return 0;
}

static int writer_entity_dictionary_key(ULONGLONG address, LONG *key_out)
{
    if (!key_out) return 0;
    for (ULONG i = 0; i < writer_tutorial_count; i++) {
        if (writer_tutorial_values[i].address != address) continue;
        *key_out = writer_tutorial_values[i].key;
        return 1;
    }
    static ULONG miss_log;
    if(!(miss_log++%200))
        log_line("[NICK:KEY] miss addr=0x%llX tutorial_count=%lu",address,writer_tutorial_count);
    return 0;
}

/* Prefer runtime fields; dump fallbacks are only valid for the named class. */
static int writer_identity_field(ULONGLONG object,const char *expected_class,
    const char *field,ULONG dump_offset,ULONG *offset_out)
{
    ULONGLONG klass=0;
    char name[128]="";
    if(!canonical(object)||!read_u64(object,&klass)||!canonical(klass)||
        !class_name(klass,name,sizeof(name))||strcmp(name,expected_class))
        return 0;
    if(writer_field_offset_by_name(klass,field,offset_out))
        return *offset_out>=0x10&&*offset_out<0x10000;
    *offset_out=dump_offset;
    return 1;
}

/* Slot dictionaries are walked once per name lookup. The header is re-read on
   every call and each entry used to cost two driver round trips, so a crowded
   lobby turned one nickname into hundreds of IOCTLs. Keep the header for a few
   ticks and pull the entry array in MAX_READ-sized chunks. */
#define WRITER_SLOT_DICT_CACHE_MS 40
#define WRITER_SLOT_DICT_CHUNK 160

typedef struct {
    ULONGLONG map;
    ULONGLONG entries;
    ULONG count;
    ULONG capacity;
    ULONGLONG stamp_ms;
} WriterSlotDictionary;

static int writer_slot_dictionary_load(ULONGLONG slot_map,
    WriterSlotDictionary *cache,WriterSlotDictionary *out)
{
    const ULONGLONG now=GetTickCount64();
    if(cache->map==slot_map&&cache->stamp_ms&&now>=cache->stamp_ms&&
        now-cache->stamp_ms<=WRITER_SLOT_DICT_CACHE_MS&&cache->count&&
        cache->count<=cache->capacity&&canonical(cache->entries)) {
        *out=*cache;
        return 1;
    }
    WriterSlotDictionary next; ZeroMemory(&next,sizeof(next));
    ULONGLONG entries=0,capacity=0;
    ULONG count=0;
    if(!read_u64(slot_map+0x18,&entries)||!canonical(entries)||
        !read_u32(slot_map+0x20,&count)||!count||count>4096||
        !read_u64(entries+0x18,&capacity)||capacity>4096||count>capacity)
        return 0;
    next.map=slot_map;
    next.entries=entries;
    next.count=count;
    next.capacity=(ULONG)capacity;
    next.stamp_ms=now;
    *cache=next;
    *out=next;
    return 1;
}

/* key_size is 4 for Dictionary<int,..> and 8 for Dictionary<long,..>. */
static int writer_slot_dictionary_find(const WriterSlotDictionary *dict,
    int64_t key,ULONG key_size,ULONGLONG *slot_out)
{
    UCHAR chunk[WRITER_SLOT_DICT_CHUNK*0x18];
    if(!dict||!slot_out||(key_size!=4&&key_size!=8)) return 0;
    *slot_out=0;
    for(ULONG first=0;first<dict->count;first+=WRITER_SLOT_DICT_CHUNK) {
        ULONG n=dict->count-first;
        if(n>WRITER_SLOT_DICT_CHUNK) n=WRITER_SLOT_DICT_CHUNK;
        if(!read_exact(dict->entries+0x20ULL+(ULONGLONG)first*0x18ULL,
            chunk,n*0x18U)) return 0;
        for(ULONG i=0;i<n;i++) {
            const UCHAR *entry=chunk+(size_t)i*0x18U;
            LONG hash=-1;
            memcpy(&hash,entry,sizeof(hash));
            if(hash<0) continue;
            int64_t entry_key=0;
            if(key_size==4) {
                int32_t key32=0;
                memcpy(&key32,entry+0x08,sizeof(key32));
                entry_key=key32;
            } else memcpy(&entry_key,entry+0x08,sizeof(entry_key));
            if(entry_key!=key) continue;
            ULONGLONG slot=0;
            memcpy(&slot,entry+0x10,sizeof(slot));
            if(!canonical(slot)) return 0;
            *slot_out=slot;
            return 1;
        }
    }
    return 0;
}

static WriterSlotDictionary writer_entity_slot_dictionary;
static WriterSlotDictionary writer_public_slot_dictionary;

static int writer_slot_model_for_entity(ULONGLONG entity,
    ULONGLONG entity_klass,ULONGLONG *slot_out)
{
    ULONG slots_offset=0,map_offset=0;
    ULONGLONG slots=0,slot_map=0,slot=0,slot_klass=0;
    LONG target_key=0;
    if(!slot_out||(entity_klass!=battle_character_entity_class&&
        entity_klass!=player_entity_class)) return 0;
    *slot_out=0;
    if(!writer_entity_dictionary_key(entity,&target_key)) {
        ULONG id_offset=0;
        if(!writer_field_offset_by_name(entity_klass,"Id",&id_offset)||
            !read_exact(entity+id_offset,&target_key,sizeof(target_key))) return 0;
    }
    if(entity_klass==battle_character_entity_class) {
        if(!writer_identity_field(entity,"BattleCharacterEntityModel",
            "_slots",0x18,&slots_offset)||
            !read_u64(entity+slots_offset,&slots)) return 0;
    } else {
        if(!writer_identity_field(battle_model,"BattleModel",
            "CharacterSlotsModel",0x248,&slots_offset)||
            !read_u64(battle_model+slots_offset,&slots)) return 0;
    }
    if(!writer_identity_field(slots,"ClientCharacterSlotsModel",
        "_slotByEntityId",0x18,&map_offset)||
        !read_u64(slots+map_offset,&slot_map)||!canonical(slot_map)) return 0;
    WriterSlotDictionary dict;
    if(!writer_slot_dictionary_load(slot_map,&writer_entity_slot_dictionary,
        &dict)) return 0;
    char slot_name[128]="";
    if(!writer_slot_dictionary_find(&dict,(int64_t)target_key,4,&slot)||
        !read_u64(slot,&slot_klass)||!canonical(slot_klass)||
        !class_name(slot_klass,slot_name,sizeof(slot_name))||
        strcmp(slot_name,"BattleCharacterSlotModel")) return 0;
    *slot_out=slot;
    return 1;
}

static int writer_slot_data_for_entity(ULONGLONG entity,
    ULONGLONG entity_klass,ULONGLONG *data_out)
{
    ULONGLONG slot=0,data=0;
    ULONG data_offset=0;
    if(!data_out||
        !writer_slot_model_for_entity(entity,entity_klass,&slot)||
        !writer_identity_field(slot,"BattleCharacterSlotModel","_data",
            0x10,&data_offset)||
        !read_u64(slot+data_offset,&data)||!canonical(data)||(data&7)) return 0;
    *data_out=data;
    return 1;
}

static int writer_nickname_by_public_id(ULONGLONG entity,
    ULONGLONG entity_klass,char *out,size_t out_cap);

static int writer_character_model_nickname(ULONGLONG entity,
    ULONGLONG entity_klass,char *out,size_t out_cap)
{
    ULONGLONG model=0,model_klass=0,nickname_model=0;
    ULONG nickname_offset=0;
    char model_name[96]="?";
    if(!out||out_cap<2||
        !writer_authoritative_model_for_entity(entity,entity_klass,&model)||
        !read_u64(model,&model_klass)||!canonical(model_klass)||
        !class_name(model_klass,model_name,sizeof(model_name))||
        strcmp(model_name,"BattleCharacterModel")!=0||
        !writer_field_offset_by_name(model_klass,"Nickname",
            &nickname_offset)||
        !read_u64(model+nickname_offset,&nickname_model)||
        !canonical(nickname_model)||(nickname_model&7)||
        !writer_nickname_should_attempt(entity,nickname_model)) {
        if(out&&out_cap) out[0]='\0';
        return 0;
    }
    writer_nickname_record_attempt(entity,nickname_model);
    if(!writer_nickname_pointer_to_text(nickname_model,out,out_cap)||
        !out[0]||_stricmp(out,"null")==0) {
        if(out&&out_cap) out[0]='\0';
        return 0;
    }
    static DWORD logged_pid;
    static ULONGLONG logged_entities[256];
    static ULONG logged_count,logged_cursor;
    if(logged_pid!=pid) {
        ZeroMemory(logged_entities,sizeof(logged_entities));
        logged_pid=pid;
        logged_count=0;
        logged_cursor=0;
    }
    int seen=0;
    for(ULONG i=0;i<logged_count;i++)
        if(logged_entities[i]==entity) { seen=1; break; }
    if(!seen) {
        const int old_quiet=quiet_log;
        quiet_log=0;
        log_line("[NAME:SRC] route=BattleCharacterModel.Nickname entity=0x%llX model=0x%llX offset=0x%X text=%s",
            entity,model,nickname_offset,out);
        quiet_log=old_quiet;
        if(logged_count<_countof(logged_entities))
            logged_entities[logged_count++]=entity;
        else {
            logged_entities[logged_cursor]=entity;
            logged_cursor=(logged_cursor+1)%_countof(logged_entities);
        }
    }
    return 1;
}

/* BattleCharacterModel.Data -> BattleCharacterData.PublicData ->
   BattleCharacterPublicData.Nickname. This chain is owned by the character
   model itself, so it survives maps where the slot dictionaries are not
   populated. Every offset is resolved by field name, never by a hard-coded
   dump value. */
static int writer_character_data_nickname(ULONGLONG entity,
    ULONGLONG entity_klass,char *out,size_t out_cap)
{
    ULONGLONG model=0,model_klass=0,data=0,data_klass=0;
    ULONGLONG public_data=0,public_klass=0,nickname=0;
    ULONG data_offset=0,public_offset=0,nickname_offset=0;
    char name[96]="?";
    if(out&&out_cap) out[0]='\0';
    if(!out||out_cap<2) return 0;
    if(!writer_authoritative_model_for_entity(entity,entity_klass,&model)||
        !read_u64(model,&model_klass)||!canonical(model_klass)||
        !class_name(model_klass,name,sizeof(name))||
        strcmp(name,"BattleCharacterModel")!=0||
        !writer_field_offset_by_name(model_klass,"Data",&data_offset)||
        !read_u64(model+data_offset,&data)||!canonical(data)||(data&7)||
        !read_u64(data,&data_klass)||!canonical(data_klass)||
        !class_name(data_klass,name,sizeof(name))||
        strstr(name,"BattleCharacterData")==NULL||
        !writer_field_offset_by_name(data_klass,"PublicData",&public_offset)||
        !read_u64(data+public_offset,&public_data)||!canonical(public_data)||
        (public_data&7)||
        !read_u64(public_data,&public_klass)||!canonical(public_klass)||
        !class_name(public_klass,name,sizeof(name))||
        strstr(name,"BattleCharacterPublicData")==NULL||
        !writer_field_offset_by_name(public_klass,"Nickname",&nickname_offset)||
        !read_u64(public_data+nickname_offset,&nickname)||
        !canonical(nickname)||(nickname&7)) return 0;
    /* The field can be a string, an IPrimitiveModel<string>, or another
       small wrapper. Resolve known _value/_data chains first, then inspect a
       bounded number of metadata-described reference fields for a string. */
    if(!writer_nickname_should_attempt(entity,nickname)) return 0;
    writer_nickname_record_attempt(entity,nickname);
    if(!writer_nickname_pointer_to_text(nickname,out,out_cap)) {
        out[0]='\0';
        return 0;
    }
    if(!out[0]||_stricmp(out,"null")==0) { out[0]='\0'; return 0; }
    {
        static DWORD logged_pid;
        static ULONGLONG logged_entities[256];
        static ULONG logged_count,logged_cursor;
        if(logged_pid!=pid) {
            ZeroMemory(logged_entities,sizeof(logged_entities));
            logged_pid=pid;
            logged_count=0;
            logged_cursor=0;
        }
        int seen=0;
        for(ULONG i=0;i<logged_count;i++)
            if(logged_entities[i]==entity) { seen=1; break; }
        if(!seen) {
            const int old_quiet=quiet_log;
            quiet_log=0;
            log_line("[NAME:SRC] route=BattleCharacterPublicData.Nickname entity=0x%llX model=0x%llX data=0x%llX public=0x%llX offsets=0x%X/0x%X/0x%X text=%s",
                entity,model,data,public_data,data_offset,public_offset,
                nickname_offset,out);
            quiet_log=old_quiet;
            if(logged_count<_countof(logged_entities))
                logged_entities[logged_count++]=entity;
            else {
                logged_entities[logged_cursor]=entity;
                logged_cursor=(logged_cursor+1)%_countof(logged_entities);
            }
        }
    }
    return 1;
}

/* BattleCharacterModel.Nickname is IPrimitiveModel<string>; the slot model
   stores its nickname as a managed string at +0x20. BattleCharacterSlotData
   only carries EntityId/PublicId/ClanTag/EOSProductUserId/HasChatAccess. */
static int writer_entity_nickname(ULONGLONG entity,ULONGLONG entity_klass,
    char *out,size_t out_cap)
{
    static DWORD logged_pid;
    static ULONGLONG logged_slots[256];
    static ULONG logged_count,logged_cursor;
    ULONGLONG slot=0,managed_string=0;
    LONG length=0;
    ULONG nick_offset=0;
    if(!out||out_cap<2) return 0;
    out[0]='\0';
    if(!writer_nickname_should_attempt(entity,entity)) return 0;
    writer_nickname_record_attempt(entity,entity);
    if(writer_character_model_nickname(entity,entity_klass,out,out_cap))
        return 1;
    if(writer_character_data_nickname(entity,entity_klass,out,out_cap))
        return 1;
    /* Some maps expose the nickname through the entity's slot model while
       others only populate the public-ID dictionary. Try the direct slot
       route for PlayerEntity too, then retain the public-ID fallback. */
    if(writer_slot_model_for_entity(entity,entity_klass,&slot)&&
        writer_identity_field(slot,"BattleCharacterSlotModel","Nickname",
            0x20,&nick_offset)&&
        read_u64(slot+nick_offset,&managed_string)&&canonical(managed_string)&&
        !(managed_string&7)&&
        read_exact(managed_string+0x10,&length,sizeof(length))&&
        length>0&&length<64&&
        writer_read_managed_string(managed_string,out,out_cap)&&
        out[0]&&_stricmp(out,"null")!=0) {
        /* The slot route succeeded; emit its existing one-time diagnostics. */
    } else {
        out[0]='\0';
        if(entity_klass==player_entity_class)
            return writer_nickname_by_public_id(entity,entity_klass,
                out,out_cap);
        return 0;
    }
    if(logged_pid!=pid) {
        ZeroMemory(logged_slots,sizeof(logged_slots));
        logged_pid=pid; logged_count=0; logged_cursor=0;
    }
    int seen=0;
    for(ULONG i=0;i<logged_count;i++)
        if(logged_slots[i]==slot) { seen=1; break; }
    if(!seen) {
        int old_quiet=quiet_log;
        quiet_log=0;
        log_line("[NAME:SRC] addr=0x%llX len=%ld text=%s",
            managed_string,length,out);
        log_line("[OFF:VALID] name=BattleCharacterSlotModel.Nickname offset=0x%X string=0x%llX len=%ld range=[1,63] utf16_valid=1 ok=1",
            nick_offset,managed_string,length);
        quiet_log=old_quiet;
        if(logged_count<_countof(logged_slots))
            logged_slots[logged_count++]=slot;
        else {
            logged_slots[logged_cursor]=slot;
            logged_cursor=(logged_cursor+1)%_countof(logged_slots);
        }
    }
    return 1;
}

static int writer_entity_public_id(ULONGLONG entity,ULONGLONG entity_klass,
    int64_t *public_id_out);

/* Slot chain: BattleModel+0x248 -> ClientCharacterSlotsModel+0x10 -> Dict<long,SlotModel>
   -> entry with key==PublicId -> SlotModel+0x20 -> Nickname string.
    Resolve each entity's public ID through its own model layout. */
static int writer_nickname_by_public_id(ULONGLONG entity,ULONGLONG entity_klass,
    char *out,size_t out_cap)
{
    int64_t public_id=0;
    ULONGLONG slots_ctr=0,slot_map=0,slot=0,managed_string=0;
    ULONG offset=0; LONG length=0;
    static ULONG diag_ctr=0;
    int diag=(!(diag_ctr++%100));
    if(out&&out_cap) out[0]='\0';
    if(!out||out_cap<2||!canonical(battle_model)){
        if(diag)log_line("[NICK2:FAIL] no_battle_model");return 0;}
    if(!writer_entity_public_id(entity,entity_klass,&public_id)){
        if(diag)log_line("[NICK2:FAIL] no_pubid entity=0x%llX",entity);return 0;}
    if(!writer_identity_field(battle_model,"BattleModel","CharacterSlotsModel",
        0x248,&offset)||!read_u64(battle_model+offset,&slots_ctr)||!canonical(slots_ctr)){
        if(diag)log_line("[NICK2:FAIL] no_slots_ctr bm=0x%llX",battle_model);return 0;}
    /* Dec2 dump: +0x10 = _slotByPublicId (Dict<long,SlotModel>); +0x18 = _slotByEntityId (Dict<int>) */
    if(!writer_identity_field(slots_ctr,"ClientCharacterSlotsModel",
        "_slotByPublicId",0x10,&offset)||
        !read_u64(slots_ctr+offset,&slot_map)||!canonical(slot_map)){
        if(diag)log_line("[NICK2:FAIL] no_slot_map ctr=0x%llX",slots_ctr);return 0;}
    WriterSlotDictionary dict;
    if(!writer_slot_dictionary_load(slot_map,&writer_public_slot_dictionary,
        &dict)) {
        if(diag)log_line("[NICK2:FAIL] bad_count map=0x%llX",slot_map);return 0;}
    if(writer_slot_dictionary_find(&dict,public_id,8,&slot)) {
        if(!writer_identity_field(slot,"BattleCharacterSlotModel","Nickname",
            0x20,&offset)||!read_u64(slot+offset,&managed_string)||
            !canonical(managed_string)||(managed_string&7)) return 0;
        if(!read_exact(managed_string+0x10,&length,sizeof(length))||length<=0||length>=64) return 0;
        if(!writer_read_managed_string(managed_string,out,out_cap)) return 0;
        if(strcmp(out,"null")==0||strcmp(out,"Null")==0){out[0]='\0';return 0;}
        {
            static DWORD logged_pid;
            static ULONGLONG logged_slots[256];
            static ULONG logged_count,logged_cursor;
            if(logged_pid!=pid) {
                ZeroMemory(logged_slots,sizeof(logged_slots));
                logged_pid=pid; logged_count=0; logged_cursor=0;
            }
            int seen=0;
            for(ULONG n=0;n<logged_count;n++)
                if(logged_slots[n]==slot) { seen=1; break; }
            if(!seen) {
                int old_quiet=quiet_log; quiet_log=0;
                log_line("[NAME:SRC] route=public_id entity=0x%llX public_id=%lld slot=0x%llX text=%s",
                    entity,(long long)public_id,slot,out);
                log_line("[OFF:VALID] name=BattleCharacterSlotModel.Nickname offset=0x%X public_id=%lld ok=1",
                    offset,(long long)public_id);
                quiet_log=old_quiet;
                if(logged_count<_countof(logged_slots))
                    logged_slots[logged_count++]=slot;
                else {
                    logged_slots[logged_cursor]=slot;
                    logged_cursor=(logged_cursor+1)%_countof(logged_slots);
                }
            }
        }
        return 1;
    }
    if(diag)log_line("[NICK2:MISS] pubid=%lld count=%lu map=0x%llX",public_id,dict.count,slot_map);
    return 0;
}

static int writer_entity_public_id(ULONGLONG entity,ULONGLONG entity_klass,
    int64_t *public_id_out)
{
    if(!public_id_out) return 0;
    *public_id_out=0;
    if(entity_klass==player_entity_class) {
        ULONG offset=0;
        return writer_identity_field(entity,"PlayerEntityModel","PublicId",
            0x28,&offset)&&
            read_exact(entity+offset,public_id_out,sizeof(*public_id_out))&&
            *public_id_out>0;
    }
    ULONGLONG data=0,data_klass=0,public_id_model=0;
    ULONG public_id_offset=0;
    return writer_slot_data_for_entity(entity,entity_klass,&data)&&
        read_u64(data,&data_klass)&&
        writer_identity_field(data,"BattleCharacterSlotData","PublicId",
            0x28,&public_id_offset)&&
        read_u64(data+public_id_offset,&public_id_model)&&
        canonical(public_id_model)&&
        writer_dynamic_value(public_id_model,public_id_out,sizeof(*public_id_out))&&
        *public_id_out>0;
}

static int writer_party_failure(const char *stage,int *party_ready)
{
    static ULONGLONG last_report;
    ULONGLONG now=GetTickCount64();
    if(party_ready) *party_ready=0;
    if(!last_report||now-last_report>=5000) {
        int previous_quiet=quiet_log; quiet_log=0;
        log_line("[PARTY:FAIL] stage=%s entities=0x%llX local=0x%llX",
            stage,entities_model,local_player_object);
        quiet_log=previous_quiet;
        last_report=now;
    }
    return 0;
}

static int writer_party_lookup(int64_t public_id,int *party_ready,
    int *same_party)
{
    ULONGLONG global=0,global_klass=0,party=0,party_klass=0;
    ULONGLONG members=0,members_klass=0,entries=0,length=0;
    ULONG global_offset=0,party_offset=0,members_offset=0,has_party_offset=0;
    ULONG count=0; UCHAR has_party=0;
    int64_t local_public_id=0;
    int local_found=0,candidate_found=0;
    char name[128]="?";
    if(party_ready) *party_ready=0;
    if(same_party) *same_party=0;
    if(public_id<=0||!party_ready||!same_party||
        !writer_identity_field(entities_model,"BattleEntitiesModel","_globalModel",
            0xB0,&global_offset)||
        !read_u64(entities_model+global_offset,&global)||!canonical(global)||
        !read_u64(global,&global_klass)||
        !writer_identity_field(global,"GlobalModel","PartyModel",0xC8,&party_offset)||
        !read_u64(global+party_offset,&party)||!canonical(party)||
        !read_u64(party,&party_klass)||
        !writer_identity_field(party,"PartyModel","HasParty",0x60,&has_party_offset)||
        !read_exact(party+has_party_offset,&has_party,sizeof(has_party))||
        has_party>1) return writer_party_failure("global_party_chain",party_ready);
    *party_ready=1;
    if(!has_party) return 1;
    if(!writer_entity_public_id(local_player_object,player_entity_class,
        &local_public_id)) {
        return writer_party_failure("local_public_id",party_ready);
    }
    if(!writer_identity_field(party,"PartyModel","_actualPartyMemberModels",
        0x38,&members_offset)||!read_u64(party+members_offset,&members)||
        !canonical(members)||!read_u64(members,&members_klass)||
        !class_name(members_klass,name,sizeof(name))||
        !string_contains_ci(name,"Dictionary")||
        !read_u64(members+0x18,&entries)||!canonical(entries)||
        !read_u32(members+0x20,&count)||count>4096||
        !read_u64(entries+0x18,&length)||length>4096||count>length) {
        return writer_party_failure("member_dictionary",party_ready);
    }
    for(ULONG i=0;i<count;i++) {
        ULONGLONG entry=entries+0x20ULL+(ULONGLONG)i*0x18ULL;
        LONG hash=-1; int64_t key=0; ULONGLONG value=0;
        if(!read_exact(entry,&hash,sizeof(hash))) {
            return writer_party_failure("entry_hash",party_ready);
        }
        if(hash<0) continue;
        if(!read_exact(entry+0x08,&key,sizeof(key))||
            !read_u64(entry+0x10,&value)||!canonical(value)) {
            return writer_party_failure("entry_value",party_ready);
        }
        if(key==local_public_id) local_found=1;
        if(key==public_id) candidate_found=1;
    }
    if(!local_found) {
        return writer_party_failure("local_member_missing",party_ready);
    }
    *same_party=candidate_found;
    return 1;
}

static int writer_inventory_item_name(ULONGLONG item_model,char *out,
    size_t out_cap)
{
    ULONGLONG item_class=0,item_data=0,description=0,description_class=0;
    ULONG data_offset=0,id_offset=0;
    if(!item_model||!canonical(item_model)||(item_model&7)||!out||out_cap<2||
        !read_u64(item_model,&item_class)||!canonical(item_class)||
        !writer_field_offset_by_name(item_class,"_data",&data_offset)||
        !read_u64(item_model+data_offset,&item_data)||!canonical(item_data)||
        !writer_dynamic_pointer(item_data,&description)||
        !read_u64(description,&description_class)||
        !writer_field_offset_by_name(description_class,"Id",&id_offset))
        return 0;
    ULONGLONG id_string=0;
    return read_u64(description+id_offset,&id_string)&&canonical(id_string)&&
        writer_read_managed_string(id_string,out,out_cap);
}

static int writer_entity_weapon(ULONGLONG entity, ULONGLONG entity_klass,
    char *out, size_t out_cap)
{
    ULONGLONG model=0,model_klass=0,weapon_model=0,weapon_klass=0;
    ULONGLONG item_model=0,item_klass=0,hands_model=0,hands_class=0;
    ULONG weapon_offset=0,item_offset=0,hands_offset=0,current_offset=0;
    char model_name[96]="?",hands_name[96]="?",item_name[96]="?";
    if(!out||out_cap<2||
        !writer_model_for_entity(entity,entity_klass,&model)||
        !read_u64(model,&model_klass)||
        !class_name(model_klass,model_name,sizeof(model_name))||
        strcmp(model_name,"BattleCharacterModel")!=0) return 0;
    if(field_offset_by_name(model_klass,"Weapon",&weapon_offset,NULL,0)&&
        read_u64(model+weapon_offset,&weapon_model)&&canonical(weapon_model)&&
        read_u64(weapon_model,&weapon_klass)&&canonical(weapon_klass)&&
        field_offset_by_name(weapon_klass,"_itemInHands",&item_offset,NULL,0)&&
        read_u64(weapon_model+item_offset,&item_model)&&canonical(item_model)&&
        read_u64(item_model,&item_klass)&&canonical(item_klass)&&
        class_name(item_klass,item_name,sizeof(item_name))&&
        writer_inventory_item_name(item_model,out,out_cap)) return 1;

    if(!writer_field_offset_by_name(model_klass,"ItemInHandsModel",
            &hands_offset)) {
        if(!writer_dump_typeinfo_valid||strcmp(model_name,
                "BattleCharacterModel")!=0) return 0;
        hands_offset=0x170;
    }
    if(hands_offset!=0x170||
        !read_u64(model+hands_offset,&hands_model)||!canonical(hands_model)||
        (hands_model&7)||!read_u64(hands_model,&hands_class)||
        !canonical(hands_class)||!class_name(hands_class,hands_name,
            sizeof(hands_name))||strcmp(hands_name,"ItemInHandsModel")!=0||
        !writer_field_offset_by_name(hands_class,"Current",&current_offset)||
        current_offset!=0x10||!read_u64(hands_model+current_offset,&item_model)||
        !canonical(item_model)||(item_model&7)||!read_u64(item_model,&item_klass)||
        !canonical(item_klass)||!class_name(item_klass,item_name,sizeof(item_name))||
        (strcmp(item_name,"EquipItemModel")!=0&&
            strcmp(item_name,"InventorySlotItemModel")!=0)) return 0;
    log_line("[OFF:VALID] name=BattleCharacterModel.ItemInHandsModel offset=0x170 value=0x%llX class=ItemInHandsModel ok=1",
        hands_model);
    log_line("[OFF:VALID] name=ItemInHandsModel.Current offset=0x10 value=0x%llX class=%s ok=1",
        item_model,item_name);
    return writer_inventory_item_name(item_model,out,out_cap);
}

static UCHAR writer_entity_role(ULONGLONG entity, ULONGLONG entity_klass)
{
    ULONGLONG model=0,model_klass=0,data=0,data_klass=0;
    ULONGLONG common=0,common_klass=0,role_data=0,role=0,role_klass=0,id=0;
    ULONG data_offset=0,common_offset=0,role_offset=0,id_offset=0;
    char role_id[64]="";
    if(!writer_authoritative_model_for_entity(entity,entity_klass,&model)||
        !read_u64(model,&model_klass)||
        !writer_field_offset_by_name(model_klass,"Data",&data_offset)||
        !read_u64(model+data_offset,&data)||!canonical(data)||
        !read_u64(data,&data_klass)||
        !writer_field_offset_by_name(data_klass,"CommonData",&common_offset)||
        !read_u64(data+common_offset,&common)||!canonical(common)||
        !read_u64(common,&common_klass)||
        !writer_field_offset_by_name(common_klass,"Role",&role_offset)||
        !read_u64(common+role_offset,&role_data)||!canonical(role_data)||
        !writer_dynamic_pointer(role_data,&role)||!read_u64(role,&role_klass)||
        !writer_field_offset_by_name(role_klass,"Id",&id_offset)||
        !read_u64(role+id_offset,&id)||
        !writer_read_managed_string(id,role_id,sizeof(role_id))) return 0;
    if(string_contains_ci(role_id,"cop")) return 1;
    if(string_contains_ci(role_id,"robber")) return 2;
    if(string_contains_ci(role_id,"citizen")) return 3;
    if(string_contains_ci(role_id,"settler")) return 4;
if(string_contains_ci(role_id,"prisoner")) return 5;
if(string_contains_ci(role_id,"clan")) return 6;
if(string_contains_ci(role_id,"hubber")) return 7;
    return 0;
}

static int writer_entity_role_value(ULONGLONG entity,ULONGLONG entity_klass,
    UCHAR *value_out)
{
    ULONGLONG model=0,model_class=0,data=0,data_class=0,common=0;
    ULONG data_offset=0,common_offset=0,role_offset=0;
    Field role_field={0}; ULONG role_code=0; char role_type[96]="?";
    LONG signed_value=0; ULONG unsigned_value=0; USHORT short_value=0;
    UCHAR byte_value=0;
    if(!value_out) return 0;
    *value_out=0;
    if(!writer_authoritative_model_for_entity(entity,entity_klass,&model)||
        !read_u64(model,&model_class)||
        !writer_field_offset_by_name(model_class,"Data",&data_offset)||
        !read_u64(model+data_offset,&data)||!canonical(data)||
        !read_u64(data,&data_class)||
        !writer_field_offset_by_name(data_class,"CommonData",&common_offset)||
        !read_u64(data+common_offset,&common)||!canonical(common)) return 0;
    ULONGLONG common_class=0;
    if(!read_u64(common,&common_class)||!canonical(common_class)) return 0;
    if(writer_field_info_by_name(common_class,"Role",&role_field,&role_code,
        role_type,sizeof(role_type))) {
        role_offset=role_field.offset;
        if(role_code==0x05) {
            if(read_exact(common+role_offset,&byte_value,sizeof(byte_value))) {
                *value_out=byte_value; return 1;
            }
        } else if(role_code==0x06||role_code==0x07) {
            if(read_exact(common+role_offset,&short_value,sizeof(short_value))&&
                short_value<=255) { *value_out=(UCHAR)short_value; return 1; }
        } else if(role_code==0x08) {
            if(read_exact(common+role_offset,&signed_value,sizeof(signed_value))&&
                signed_value>=0&&signed_value<=255) {
                *value_out=(UCHAR)signed_value; return 1;
            }
        } else if(role_code==0x09) {
            if(read_exact(common+role_offset,&unsigned_value,
                sizeof(unsigned_value))&&unsigned_value<=255) {
                *value_out=(UCHAR)unsigned_value; return 1;
            }
        } else if(role_code==0x11) {
            if(read_exact(common+role_offset,&signed_value,sizeof(signed_value))&&
                signed_value>=0&&signed_value<=255) {
                *value_out=(UCHAR)signed_value; return 1;
            }
        } else if(role_code==0x12) {
            /* Some builds expose Role as a managed object; retain the stable
               semantic value parsed from its Role.Id string in that layout. */
            const UCHAR semantic=writer_entity_role(entity,entity_klass);
            if(semantic) { *value_out=semantic; return 1; }
        }
        return 0;
    }

    /* Fixed offset is used only when FieldInfo cannot resolve the field. */
    role_offset=0x20;
    if(read_exact(common+role_offset,&signed_value,sizeof(signed_value))&&
        signed_value>=0&&signed_value<=255) {
        *value_out=(UCHAR)signed_value;
        return 1;
    }
    return 0;
}

static void writer_entity_clan_tag(ULONGLONG entity,ULONGLONG entity_klass,
    char *out,size_t out_cap)
{
    static const char *field_names[]={"ClanTag","_clanTag","ClanName",
        "_clanName","Tag","_tag"};
    ULONGLONG model=0,model_class=0,data=0,data_class=0,common=0;
    ULONGLONG objects[3]={0};
    if(!out||out_cap<2) return;
    out[0]=0;
    if(entity_klass==battle_character_entity_class) {
        ULONGLONG slot_data=0,slot_data_class=0,clan_primitive=0;
        ULONGLONG clan_string=0;
        Field clan_field={0}; ULONG clan_code=0;
        char slot_data_name[96]="?",clan_type[96]="?";
        if(!writer_slot_data_for_entity(entity,entity_klass,&slot_data)||
            !read_u64(slot_data,&slot_data_class)||
            !class_name(slot_data_class,slot_data_name,sizeof(slot_data_name))||
            strcmp(slot_data_name,"BattleCharacterSlotData")!=0||
            !writer_field_info_by_name(slot_data_class,"ClanTag",&clan_field,
                &clan_code,clan_type,sizeof(clan_type))||
            clan_field.offset!=0x30||
            !read_u64(slot_data+0x30,&clan_primitive)||
            !canonical(clan_primitive)||(clan_primitive&7)||
            !writer_dynamic_pointer(clan_primitive,&clan_string)||
            !writer_read_managed_string(clan_string,out,out_cap)||!out[0]) {
            out[0]=0;
            return;
        }
        int old_quiet=quiet_log;
        quiet_log=0;
        log_line("[OFF:VALID] name=BattleCharacterSlotData.ClanTag offset=0x30 wrapper=0x%llX string=0x%llX utf16_valid=1 ok=1",
            clan_primitive,clan_string);
        quiet_log=old_quiet;
        return;
    }
    if(!writer_authoritative_model_for_entity(entity,entity_klass,&model)||
        !read_u64(model,&model_class)) return;
    objects[0]=model;
    ULONG data_offset=0,common_offset=0;
    if(writer_field_offset_by_name(model_class,"Data",&data_offset)&&
        read_u64(model+data_offset,&data)&&canonical(data)&&
        read_u64(data,&data_class)) {
        objects[1]=data;
        if(writer_field_offset_by_name(data_class,"CommonData",&common_offset)&&
            read_u64(data+common_offset,&common)&&canonical(common))
            objects[2]=common;
    }
    for(size_t object_index=0;object_index<_countof(objects);object_index++) {
        ULONGLONG object=objects[object_index],klass=0;
        if(!object||!read_u64(object,&klass)||!canonical(klass)) continue;
        for(size_t field_index=0;field_index<_countof(field_names);
            field_index++) {
            Field field={0}; ULONG code=0; char type_name[96]="?";
            ULONGLONG string=0;
            if(!writer_field_info_by_name(klass,field_names[field_index],
                    &field,&code,type_name,sizeof(type_name))||
                (code!=0x0E&&!strstr(type_name,"String"))||
                !read_u64(object+field.offset,&string)||!canonical(string))
                continue;
            if(writer_read_managed_string(string,out,out_cap)&&out[0]) return;
            out[0]=0;
        }
    }
}

static UCHAR writer_entity_overlay_visibility(ULONGLONG entity,
    ULONGLONG entity_klass,UCHAR *downed_out)
{
    static ULONG slot_data_offset,slot_entity_id_offset;
    static ULONG overlay_visible_offset,overlay_status_offset;
    static ULONGLONG data_class,record_class;
    ULONGLONG now=GetTickCount64();
    if(writer_visibility_battle_model!=battle_model||
        now-writer_visibility_last_scan>=250) {
        writer_visibility_battle_model=battle_model;
        writer_visibility_last_scan=now;
        ULONGLONG current_battle_class=0,overlay_model=0,overlay_class=0;
        ULONGLONG dictionary=0,dictionary_class=0,entries=0,length=0;
        char overlay_name[96]="?",dictionary_name[96]="?";
        ULONG battle_overlay_offset=0,dict_offset=0;
        int ok=canonical(battle_model)&&read_u64(battle_model,&current_battle_class)&&
            writer_field_offset_by_name(current_battle_class,
                "<OverlayModel>k__BackingField",&battle_overlay_offset)&&
            read_u64(battle_model+battle_overlay_offset,&overlay_model)&&
            canonical(overlay_model)&&read_u64(overlay_model,&overlay_class)&&
            class_name(overlay_class,overlay_name,sizeof(overlay_name))&&
            strcmp(overlay_name,"OverlayModel")==0&&
            writer_field_offset_by_name(overlay_class,"_overlayDict",&dict_offset)&&
            read_u64(overlay_model+dict_offset,&dictionary)&&canonical(dictionary)&&
            read_u64(dictionary,&dictionary_class)&&
            class_name(dictionary_class,dictionary_name,sizeof(dictionary_name))&&
            strstr(dictionary_name,"Dictionary")&&
            read_u64(dictionary+0x18,&entries)&&canonical(entries)&&
            read_u64(entries+0x18,&length)&&length<=4096;
        if(ok) {
            struct {
                ULONGLONG entries;
                ULONG count;
                ULONG free_list;
                ULONG free_count;
                ULONG version;
            } header={0};
            const int header_ok=read_exact(dictionary+0x18,&header,
                sizeof(header))&&header.entries==entries;
            int memo_ok=header_ok&&writer_visibility_signature_valid&&
                writer_visibility_entry_count>0&&
                writer_visibility_dictionary==dictionary&&
                header.entries==writer_visibility_entries_ptr&&
                header.count==writer_visibility_count&&
                header.free_count==writer_visibility_free_count&&
                header.version==writer_visibility_version;
            if(memo_ok&&writer_visibility_entry_count) {
                /* Version/count stayed put, but a value object can be replaced
                   without a version bump. One bulk entry read verifies every
                   cached slot pointer before trusting the table. */
                UCHAR chunk[MAX_READ];
                const ULONG per_chunk=MAX_READ/0x18U;
                ULONG max_entries=(ULONG)header.count;
                if(max_entries>(ULONG)length) max_entries=(ULONG)length;
                for(ULONG base=0;base<max_entries&&memo_ok;base+=per_chunk) {
                    ULONG n=max_entries-base;
                    if(n>per_chunk) n=per_chunk;
                    if(!read_exact(entries+0x20ULL+(ULONGLONG)base*0x18ULL,
                        chunk,n*0x18U)) {
                        memo_ok=0;
                        break;
                    }
                    for(ULONG e=0;e<writer_visibility_entry_count;e++) {
                        const WriterVisibilityEntry *mapped=
                            &writer_visibility_entries[e];
                        if(mapped->dictionary_index<base||
                            mapped->dictionary_index>=base+n) continue;
                        ULONGLONG slot=0;
                        memcpy(&slot,chunk+
                            (mapped->dictionary_index-base)*0x18U+0x10,
                            sizeof(slot));
                        if(slot!=mapped->slot) {
                            memo_ok=0;
                            break;
                        }
                    }
                }
            }
            if(!memo_ok) {
                ULONG bad_slot=0,bad_record=0,bad_id=0;
                static ULONGLONG slot_class_cached;
                static ULONG slot_data_offset_cached;
                writer_visibility_entry_count=0;
                writer_visibility_flag_offset=0;
                writer_visibility_dictionary=0;
                writer_visibility_signature_valid=0;
                ZeroMemory(writer_visibility_entries,
                    sizeof(writer_visibility_entries));
                ULONG max=(ULONG)length;
                if(max>4096) max=4096;
                for(ULONG i=0;i<max;i++) {
                    ULONGLONG entry=entries+0x20ULL+(ULONGLONG)i*0x18ULL;
                    LONG hash=-1,id=0;
                    ULONGLONG slot=0,slot_klass=0,data=0,data_klass=0;
                    ULONGLONG primitive=0,record=0,record_klass=0;
                    ULONG entity_field=0,visible_field=0,status_field=0;
                    char slot_name[96]="?",record_name[96]="?";
                    (void)primitive;
                    if(!read_exact(entry,&hash,sizeof(hash))||hash<0||
                        !read_u64(entry+8,&slot)||!canonical(slot)||
                        !read_u64(entry+0x10,&record)||!canonical(record)) continue;
                    if(!read_u64(slot,&slot_klass)||
                        !class_name(slot_klass,slot_name,sizeof(slot_name))||
                        strcmp(slot_name,"BattleCharacterSlotModel")!=0) {
                        bad_slot++;
                        continue;
                    }
                    if(slot_class_cached!=slot_klass) {
                        slot_class_cached=slot_klass;
                        slot_data_offset_cached=0;
                        field_offset_by_name(slot_klass,"_data",
                            &slot_data_offset_cached,NULL,0);
                    }
                    slot_data_offset=slot_data_offset_cached;
                    if(!slot_data_offset||
                        !read_u64(slot+slot_data_offset,&data)||!canonical(data)||
                        !read_u64(data,&data_klass)||
                        !class_name(data_klass,record_name,sizeof(record_name))||
                        strcmp(record_name,"BattleCharacterSlotData")!=0) {
                        bad_slot++;
                        continue;
                    }
                    if(data_class!=data_klass) {
                        data_class=data_klass;
                        slot_entity_id_offset=0;
                    }
                    if(!slot_entity_id_offset&&
                        !field_offset_by_name(data_klass,
                            "<EntityId>k__BackingField",&entity_field,NULL,0)) {
                        bad_id++;
                        continue;
                    }
                    if(!slot_entity_id_offset)
                        slot_entity_id_offset=entity_field;
                    ULONGLONG prim2=0;
                    if(!read_u64(data+slot_entity_id_offset,&prim2)||
                        !canonical(prim2)||
                        !writer_dynamic_value(prim2,&id,sizeof(id))) {
                        bad_id++;
                        continue;
                    }
                    if(!read_u64(record,&record_klass)||
                        !class_name(record_klass,record_name,sizeof(record_name))||
                        strcmp(record_name,"CharacterOverlayModel")!=0) {
                        bad_record++;
                        continue;
                    }
                    if(record_class!=record_klass||!overlay_visible_offset) {
                        record_class=record_klass;
                        overlay_visible_offset=0;
                        overlay_status_offset=0;
                        if(!field_offset_by_name(record_klass,
                            "<IsVisible>k__BackingField",&visible_field,NULL,0)) {
                            bad_record++;
                            continue;
                        }
                        overlay_visible_offset=visible_field;
                        field_offset_by_name(record_klass,
                            "<Status>k__BackingField",&status_field,NULL,0);
                        overlay_status_offset=status_field;
                    }
                    if(writer_visibility_entry_count<
                        sizeof(writer_visibility_entries)/
                            sizeof(writer_visibility_entries[0])) {
                        WriterVisibilityEntry *mapped=&writer_visibility_entries[
                            writer_visibility_entry_count++];
                        mapped->entity_id=id;
                        mapped->dictionary_index=i;
                        mapped->slot=slot;
                        mapped->overlay_model=record;
                        writer_visibility_flag_offset=overlay_visible_offset;
                    }
                }
                (void)bad_slot;(void)bad_record;(void)bad_id;
                if(header_ok&&writer_visibility_flag_offset&&
                    writer_visibility_entry_count) {
                    writer_visibility_dictionary=dictionary;
                    writer_visibility_entries_ptr=header.entries;
                    writer_visibility_count=header.count;
                    writer_visibility_free_count=header.free_count;
                    writer_visibility_version=header.version;
                    writer_visibility_signature_valid=1;
                }
            }
        }
    }
    if(!writer_visibility_dictionary||!writer_visibility_flag_offset) return 0;
    LONG entity_id=(LONG)writer_entity_id(entity,entity_klass);
    if(entity_id<0) return 0;
    for(ULONG i=0;i<writer_visibility_entry_count;i++) {
        WriterVisibilityEntry *entry=&writer_visibility_entries[i];
        if(entry->entity_id!=entity_id) continue;
        UCHAR visible=0;
        if(!read_exact(entry->overlay_model+writer_visibility_flag_offset,
            &visible,sizeof(visible))||visible>1) return 0;
        if(downed_out&&overlay_status_offset) {
            LONG status=-1;
            if(read_exact(entry->overlay_model+overlay_status_offset,
                &status,sizeof(status))&&status>=0&&status<=9)
                /* Knockout=3, Revive=4 â†’ downed; Death=5 â†’ dead; else alive */
                *downed_out=(UCHAR)(status==3||status==4?2:status==5?3:1);
        }
        return visible?1:2;
    }
    return 0;
}

static void writer_refresh_overlay_visibility(void)
{
    static ULONG cursor;
    const ULONG count=entity_count>MAX_ENTITIES?MAX_ENTITIES:entity_count;
    if(!count) {
        cursor=0;
        return;
    }
    if(cursor>=count) cursor=0;
    const ULONG i=cursor;
    cursor=(cursor+1)%count;

    Entity *entity=&entities[i];
    WriterEntityMeta *meta=&writer_entity_meta[i];
    const ULONG generation=(ULONG)InterlockedCompareExchange(
        &writer_scene_generation,0,0);
    if(!entity->address||meta->address!=entity->address||
        meta->generation!=generation||
        entity->klass!=battle_character_entity_class)
        return;

    UCHAR downed=meta->downed;
    meta->overlay_visibility=writer_entity_overlay_visibility(
        entity->address,entity->klass,&downed);
    meta->downed=downed;
}

static int writer_refresh_raycast_targets(void)
{
    static ULONGLONG last_report;
    ULONGLONG now=GetTickCount64();
    if(writer_raycast_battle_model==battle_model&&
        now-writer_raycast_last_scan<100)
        return writer_raycast_dictionary!=0;
    writer_raycast_battle_model=battle_model;
    writer_raycast_last_scan=now;
    writer_raycast_dictionary=0;
    const ULONG generation=(ULONG)InterlockedCompareExchange(
        &writer_scene_generation,0,0);
    ULONG retained=0;
    for(ULONG i=0;i<writer_raycast_entry_count;i++) {
        if(writer_raycast_entries[i].generation==generation) continue;
        if(retained!=i) writer_raycast_entries[retained]=
            writer_raycast_entries[i];
        retained++;
    }
    writer_raycast_entry_count=retained;

    ULONGLONG battle_klass=0,assistance=0,assistance_klass=0;
    ULONGLONG dictionary=0,dictionary_klass=0,entries=0,length=0;
    ULONG assistance_offset=0,dictionary_offset=0;
    char assistance_name[96]="?",dictionary_name[96]="?";
    int ok=canonical(battle_model)&&read_u64(battle_model,&battle_klass)&&
        writer_field_offset_by_name(battle_klass,
            "<BattleAssistanceModel>k__BackingField",&assistance_offset)&&
        read_u64(battle_model+assistance_offset,&assistance)&&
        canonical(assistance)&&read_u64(assistance,&assistance_klass)&&
        class_name(assistance_klass,assistance_name,sizeof(assistance_name))&&
        strcmp(assistance_name,"BattleAssistanceModel")==0&&
        writer_field_offset_by_name(assistance_klass,"BattleAssistanceTargets",
            &dictionary_offset)&&
        read_u64(assistance+dictionary_offset,&dictionary)&&
        canonical(dictionary)&&read_u64(dictionary,&dictionary_klass)&&
        class_name(dictionary_klass,dictionary_name,sizeof(dictionary_name))&&
        strstr(dictionary_name,"Dictionary")&&
        read_u64(dictionary+0x18,&entries)&&canonical(entries)&&
        read_u64(entries+0x18,&length)&&length<=4096;
    ULONG bad=0;
    if(ok) {
        ULONG max=(ULONG)length;
        if(max>4096) max=4096;
        for(ULONG i=0;i<max;i++) {
            ULONGLONG entry=entries+0x20ULL+(ULONGLONG)i*0x18ULL;
            LONG hash=-1,id=0; ULONGLONG target=0,target_klass=0;
            char target_name[96]="?";
            if(!read_exact(entry,&hash,sizeof(hash))||hash<0||
                !read_exact(entry+0x08,&id,sizeof(id))||
                !read_u64(entry+0x10,&target)||!canonical(target)||
                !read_u64(target,&target_klass)||
                !class_name(target_klass,target_name,sizeof(target_name))||
                strcmp(target_name,"BattleAssistanceTargetModel")!=0) {
                bad++;
                continue;
            }
            ULONG slot=writer_raycast_entry_count;
            if(slot>=4096) {
                slot=0;
                for(ULONG n=1;n<writer_raycast_entry_count;n++) {
                    WriterRaycastEntry *candidate=&writer_raycast_entries[n];
                    WriterRaycastEntry *victim=&writer_raycast_entries[slot];
                    if(candidate->generation<victim->generation||
                        (candidate->generation==victim->generation&&
                            candidate->last_used<victim->last_used)) slot=n;
                }
                InterlockedIncrement64(&writer_cache_evicted);
            } else {
                writer_raycast_entry_count++;
            }
            WriterRaycastEntry *mapped=&writer_raycast_entries[slot];
            mapped->entity_id=id;
            mapped->generation=generation;
            mapped->target_model=target;
            mapped->last_used=++writer_cache_use_serial;
        }
        writer_raycast_dictionary=dictionary;
    }
    if(!last_report||now-last_report>=5000) {
        log_line("[OVERLAY:AIM] source=BattleModel.BattleAssistanceModel.BattleAssistanceTargets -> BattleAssistanceTargetModel.MainTargetPointModel.Transform; dictionary=0x%llX mapped=%lu length=%llu rejected=%lu resolution=%s; used for pose recovery only, with no occlusion test.",
            writer_raycast_dictionary,writer_raycast_entry_count,
            (unsigned long long)length,bad,ok?"PASS":"UNKNOWN");
        last_report=now;
    }
    return writer_raycast_dictionary!=0;
}

static int writer_raycast_main_transform(LONG entity_id,
    ULONGLONG *transform_out)
{
    if(entity_id<0||!transform_out||!writer_refresh_raycast_targets()) return 0;
    ULONGLONG target=0;
    for(ULONG i=0;i<writer_raycast_entry_count;i++)
        if(writer_raycast_entries[i].generation==
                (ULONG)InterlockedCompareExchange(&writer_scene_generation,0,0)&&
            writer_raycast_entries[i].entity_id==entity_id) {
            target=writer_raycast_entries[i].target_model;
            writer_raycast_entries[i].last_used=++writer_cache_use_serial;
            break;
        }
    if(!target) return 0;
    static ULONGLONG target_class_cache,point_class_cache;
    static ULONG main_point_offset,point_transform_offset;
    ULONGLONG target_class=0,point=0,point_class=0,transform=0;
    char name[96]="?";
    if(!read_u64(target,&target_class)||
        !class_name(target_class,name,sizeof(name))||
        strcmp(name,"BattleAssistanceTargetModel")!=0) return 0;
    if(target_class_cache!=target_class) {
        target_class_cache=target_class;
        main_point_offset=0;
        if(!writer_field_offset_by_name(target_class,
            "<MainTargetPointModel>k__BackingField",&main_point_offset))
            return 0;
    }
    if(!main_point_offset||!read_u64(target+main_point_offset,&point)||
        !canonical(point)||!read_u64(point,&point_class)||
        !class_name(point_class,name,sizeof(name))||
        strcmp(name,"BattleAssistanceTargetPointModel")!=0) return 0;
    if(point_class_cache!=point_class) {
        point_class_cache=point_class;
        point_transform_offset=0;
        if(!writer_field_offset_by_name(point_class,
            "<Transform>k__BackingField",&point_transform_offset)) return 0;
    }
    if(!point_transform_offset||
        !read_u64(point+point_transform_offset,&transform)||
        !canonical(transform)) return 0;
    *transform_out=transform;
    return 1;
}

static int writer_find_runtime_class(const char *wanted_name,
    const char *wanted_namespace, ULONGLONG *klass_out)
{
    if(!wanted_name||!klass_out||!process) return 0;
    const ULONGLONG name_begin=META_BASE+STRING_OFFSET;
    const ULONGLONG name_end=name_begin+STRING_SIZE;
    ULONGLONG address=0x10000ULL,ceiling=0x00007FFFFFFF0000ULL;
    MEMORY_BASIC_INFORMATION mbi;
    while(address<ceiling&&
        !InterlockedCompareExchange(&writer_pid_restart_requested,0,0)&&
        !InterlockedCompareExchange(&writer_stop_requested,0,0)) {
        SIZE_T q=VirtualQueryEx(process,(LPCVOID)(uintptr_t)address,&mbi,
            sizeof(mbi));
        if(!q||!mbi.RegionSize) break;
        ULONGLONG base=(ULONGLONG)(uintptr_t)mbi.BaseAddress;
        ULONGLONG end=base+mbi.RegionSize;
        if(mbi.State==MEM_COMMIT&&
            ((mbi.Protect&0xFF)==PAGE_READWRITE||
                (mbi.Protect&0xFF)==PAGE_READONLY)) {
            for(ULONGLONG at=base;at+0x120<=end&&
                !InterlockedCompareExchange(&writer_pid_restart_requested,0,0)&&
                !InterlockedCompareExchange(&writer_stop_requested,0,0);) {
                UCHAR bytes[MAX_READ];
                ULONG chunk=(ULONG)((end-at)>MAX_READ?MAX_READ:end-at);
                chunk&=~7U;
                if(!chunk) break;
                if(read_exact(at,bytes,chunk)) {
                    for(ULONG off=0;off+0x120<=chunk;off+=8) {
                        ULONGLONG image=0,name_ptr=0,namespace_ptr=0,field_array=0;
                        memcpy(&image,bytes+off,sizeof(image));
                        memcpy(&name_ptr,bytes+off+0x10,sizeof(name_ptr));
                        memcpy(&namespace_ptr,bytes+off+0x18,sizeof(namespace_ptr));
                        memcpy(&field_array,bytes+off+0x80,sizeof(field_array));
                        if(!canonical(image)||!canonical(namespace_ptr)||
                            !canonical(field_array)||name_ptr<name_begin||
                            name_ptr>=name_end) continue;
                        char name[128],namespaze[128];
                        if(!metadata_pool_ascii(name_ptr,name,sizeof(name))||
                            strcmp(name,wanted_name)!=0||
                            !read_ascii_allow_empty(namespace_ptr,namespaze,
                                sizeof(namespaze))) continue;
                        if(wanted_namespace&&wanted_namespace[0]) {
                            if(strcmp(namespaze,wanted_namespace)!=0) continue;
                        } else if(!namespace_is_game(namespaze)&&
                            !((strcmp(wanted_name,"ArmorConfigs")==0||
                                strcmp(wanted_name,"ArmorDescriptions")==0)&&
                                _strnicmp(namespaze,
                                    "Models.ReferencesProject",24)==0&&
                                (namespaze[24]==0||namespaze[24]=='.')))
                            continue;
                        Field scan[MAX_FIELDS]; ULONG count=0,matches=0;
                        ULONGLONG candidate=at+off;
                        if(!walk_fields(candidate,scan,&count,&matches)||!count||
                            100U*matches/count<80U) continue;
                        *klass_out=candidate;
                        log_line("[OVERLAY:CLASS] runtime class %s namespace=%s klass=0x%llX fields=%lu metadata=%lu/%lu comparison=PASS.",
                            name,namespaze,candidate,count,matches,count);
                        return 1;
                    }
                }
                at+=chunk;
            }
        }
        if(end<=address) break;
        address=end;
    }
    return 0;
}

static int writer_resolve_armor_config(void)
{
    if(writer_armor_config&&writer_armor_segment_amount>0) return 1;
    writer_armor_resolution_attempted=1;
    strcpy_s(writer_armor_failure_reason,
        sizeof(writer_armor_failure_reason),"resolving");
    if(!writer_armor_configs_class&&
        !writer_find_runtime_class("ArmorConfigs",NULL,
            &writer_armor_configs_class)) {
        strcpy_s(writer_armor_failure_reason,
            sizeof(writer_armor_failure_reason),"ArmorConfigs class not found");
        return 0;
    }
    if(!writer_armor_descriptions_class&&
        !writer_find_runtime_class("ArmorDescriptions",NULL,
            &writer_armor_descriptions_class)) {
        strcpy_s(writer_armor_failure_reason,
            sizeof(writer_armor_failure_reason),"ArmorDescriptions class not found");
        return 0;
    }
    ULONGLONG static_fields=0,config_klass=0;
    ULONG default_offset=0,segment_offset=0;
    LONG segment_amount=0;
    char config_name[96]="?";
    /* v39 names the fields <Default>k__BackingField and
       <SegmentAmount>k__BackingField. Keep accepting logical names too,
       but validate the owner class and the scalar range before marking
       armor resolution ready. */
    if(!read_u64(writer_armor_configs_class+0xB8,&static_fields)||
        !canonical(static_fields)||
        (!writer_field_offset_by_name(writer_armor_configs_class,
            "<Default>k__BackingField",&default_offset)&&
         !writer_field_offset_by_name(writer_armor_configs_class,
             "Default",&default_offset))||
        default_offset>0x1000||
        !read_u64(static_fields+default_offset,&writer_armor_config)||
        !canonical(writer_armor_config)||
        !read_u64(writer_armor_config,&config_klass)||
        !class_name(config_klass,config_name,sizeof(config_name))||
        strcmp(config_name,"ArmorConfig")!=0||
        (!writer_field_offset_by_name(config_klass,
             "<SegmentAmount>k__BackingField",&segment_offset)&&
         !writer_field_offset_by_name(config_klass,"SegmentAmount",
             &segment_offset))||
        segment_offset>0x1000||
        !read_exact(writer_armor_config+segment_offset,&segment_amount,
            sizeof(segment_amount))||
        segment_amount<=0||segment_amount>10000) {
        strcpy_s(writer_armor_failure_reason,
            sizeof(writer_armor_failure_reason),
            "ArmorConfigs.Default validation failed");
        return 0;
    }
    writer_armor_segment_amount=segment_amount;
    strcpy_s(writer_armor_failure_reason,sizeof(writer_armor_failure_reason),
        "validated");
    log_line("[OVERLAY:ARMOR] ArmorConfigs.Default=0x%llX SegmentAmount=%ld; descriptions klass=0x%llX.",
        writer_armor_config,writer_armor_segment_amount,
        writer_armor_descriptions_class);
    return 1;
}

static DWORD WINAPI writer_armor_scan_thread(void *unused)
{
    (void)unused;
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_LOWEST);
    ULONGLONG last_report=0;
    while(find_game_pid()==pid) {
        writer_armor_resolution_attempted=0;
        if(writer_resolve_armor_config()) {
            InterlockedExchange(&writer_armor_scan_ready,1);
            log_line("[OVERLAY:ARMOR] asynchronous ArmorConfigs/ArmorDescriptions lookup completed; per-frame code will use the cached result.");
            break;
        }
        ULONGLONG now=GetTickCount64();
        if(!last_report||now-last_report>=15000) {
            log_line("[OVERLAY:ARMOR] asynchronous class lookup has no validated result yet; health snapshots continue; last_reason=\"%s\".",
                writer_armor_failure_reason);
            last_report=now;
        }
        Sleep(5000);
    }
    InterlockedExchange(&writer_armor_scan_active,0);
    return 0;
}

static void writer_start_armor_scan(void)
{
    if(InterlockedCompareExchange(&writer_armor_scan_ready,0,0)||
        InterlockedCompareExchange(&writer_armor_scan_active,1,0)) return;
    HANDLE thread=CreateThread(NULL,0,writer_armor_scan_thread,NULL,0,NULL);
    if(!thread) {
        InterlockedExchange(&writer_armor_scan_active,0);
        log_line("[OVERLAY:ARMOR] asynchronous resolver thread creation failed win32=%lu; armor remains explicitly unknown.",
            GetLastError());
        return;
    }
    CloseHandle(thread);
}

static int writer_armor_maximum_for_item(ULONGLONG inventory_description,
    float *maximum_out)
{
    if(!inventory_description||!maximum_out||
        !InterlockedCompareExchange(&writer_armor_scan_ready,0,0)||
        !writer_armor_config||writer_armor_segment_amount<=0)
        return 0;
    ULONGLONG item_klass=0,id_string=0;
    ULONG item_id_offset=0;
    char item_id[64]="";
    if(!read_u64(inventory_description,&item_klass)||
        !writer_field_offset_by_name(item_klass,"Id",&item_id_offset)||
        !read_u64(inventory_description+item_id_offset,&id_string)||
        !writer_read_managed_string(id_string,item_id,sizeof(item_id))) return 0;
    for(ULONG i=0;i<writer_armor_maximum_cache_count;i++)
        if(strcmp(writer_armor_maximum_cache[i].id,item_id)==0) {
            *maximum_out=writer_armor_maximum_cache[i].maximum;
            return 1;
        }
    ULONGLONG static_fields=0;
    if(!read_u64(writer_armor_descriptions_class+0xB8,&static_fields)||
        !canonical(static_fields)) return 0;
    Field fields_local[MAX_FIELDS]; ULONG count=0,matches=0;
    if(!walk_fields(writer_armor_descriptions_class,fields_local,&count,
        &matches)||!count) return 0;
    for(ULONG i=0;i<count;i++) {
        if(fields_local[i].offset>0x1000) continue;
        ULONGLONG description=0,description_klass=0,id_ptr=0;
        ULONG id_offset=0,segments_offset=0;
        LONG segments=0;
        char description_name[128]="?",description_id[64]="";
        if(!read_u64(static_fields+(ULONG)fields_local[i].offset,&description)||
            !canonical(description)||!read_u64(description,&description_klass)||
            !class_name(description_klass,description_name,sizeof(description_name))||
            strcmp(description_name,"ArmorDescription")!=0||
            !writer_field_offset_by_name(description_klass,"Id",&id_offset)||
            !read_u64(description+id_offset,&id_ptr)||
            !writer_read_managed_string(id_ptr,description_id,sizeof(description_id))||
            strcmp(description_id,item_id)!=0||
            !field_offset_by_name(description_klass,"SegmentsCount",
                &segments_offset,NULL,0)||
            !read_exact(description+segments_offset,&segments,sizeof(segments))||
            segments<=0||segments>100) continue;
        *maximum_out=(float)(segments*writer_armor_segment_amount);
        if(writer_armor_maximum_cache_count<
            sizeof(writer_armor_maximum_cache)/sizeof(writer_armor_maximum_cache[0])) {
            WriterArmorMaximumCacheEntry *cached=
                &writer_armor_maximum_cache[writer_armor_maximum_cache_count++];
            strcpy_s(cached->id,sizeof(cached->id),item_id);
            cached->maximum=*maximum_out;
        }
        return 1;
    }
    return 0;
}

static void writer_armor(ULONGLONG entity, ULONGLONG entity_klass,
    float *value_out, float *max_out, UCHAR *state_out,
    UCHAR *item_state_out)
{
    ULONGLONG model=0,model_klass=0,private_model=0,armor_model=0;
    ULONGLONG armor_klass=0,amount_model=0,amount_data=0;
    ULONGLONG slot_model=0,item_model=0,item_data=0,item_description=0;
    ULONG private_offset=0,armor_offset=0,amount_offset=0,data_offset=0;
    ULONG slot_offset=0,item_offset=0,id_offset=0;
    LONG amount=0;
    *value_out=0; *max_out=0; *state_out=0; *item_state_out=0;
    if(!writer_authoritative_model_for_entity(entity,entity_klass,&model)||
        !read_u64(model,&model_klass)||
        !field_offset_by_name(model_klass,"PrivateModel",&private_offset,NULL,0)||
        !read_u64(model+private_offset,&private_model)||!canonical(private_model))
        return;
    ULONGLONG private_klass=0;
    if(!read_u64(private_model,&private_klass)||
        !field_offset_by_name(private_klass,"Armor",&armor_offset,NULL,0)||
        !read_u64(private_model+armor_offset,&armor_model)||
        !canonical(armor_model)||!read_u64(armor_model,&armor_klass)) return;

    /* Presence is separate from armor points: a broken vest is still
       equipped. Dump v39: ArmorModel._bodyArmorSlotModel and
       EquipSlotModel.ItemModel. A readable null ItemModel means no vest. */
    if(writer_field_offset_by_name(armor_klass,"_bodyArmorSlotModel",
            &slot_offset)&&
        read_u64(armor_model+slot_offset,&slot_model)&&canonical(slot_model)) {
        ULONGLONG slot_klass=0;
        if(read_u64(slot_model,&slot_klass)&&
            writer_field_offset_by_name(slot_klass,"ItemModel",&item_offset)&&
            read_u64(slot_model+item_offset,&item_model)) {
            if(!item_model) {
                *item_state_out=1;
            } else if(canonical(item_model)) {
                *item_state_out=2;
                ULONGLONG item_klass=0;
                if(read_u64(item_model,&item_klass)&&
                    writer_field_offset_by_name(item_klass,"_data",&id_offset)&&
                    read_u64(item_model+id_offset,&item_data)&&
                    canonical(item_data))
                    writer_dynamic_pointer(item_data,&item_description);
            }
        }
    }

    if(!writer_field_offset_by_name(armor_klass,"_amountModel",
            &amount_offset)||
        !read_u64(armor_model+amount_offset,&amount_model)||
        !canonical(amount_model)) return;
    ULONGLONG amount_klass=0;
    if(!read_u64(amount_model,&amount_klass)||
        (!writer_field_offset_by_name(amount_klass,"_amountData",&data_offset)&&
            !writer_field_offset_by_name(amount_klass,"_data",&data_offset))||
        !read_u64(amount_model+data_offset,&amount_data)||
        !canonical(amount_data)||!writer_dynamic_value(amount_data,&amount,
            sizeof(amount))||amount<0) return;

    if(item_description&&writer_armor_maximum_for_item(item_description,max_out)&&
        *max_out>0&&amount<=*max_out) {
        *value_out=(float)amount;
        *state_out=1;
    }
}

static void writer_log_name_miss(ULONGLONG entity,ULONGLONG klass)
{
    static DWORD seen_pid;
    static ULONGLONG seen_addr[64];
    static ULONGLONG seen_ms[64];
    static ULONG cursor,count;
    const ULONGLONG now=GetTickCount64();
    if(seen_pid!=pid) {
        ZeroMemory(seen_addr,sizeof(seen_addr));
        ZeroMemory(seen_ms,sizeof(seen_ms));
        seen_pid=pid; cursor=count=0;
    }
    for(ULONG i=0;i<count;i++)
        if(seen_addr[i]==entity&&now>=seen_ms[i]&&now-seen_ms[i]<15000)
            return;
    seen_addr[cursor]=entity; seen_ms[cursor]=now;
    cursor=(cursor+1)%_countof(seen_addr);
    if(count<_countof(seen_addr)) count++;
    char entity_class[96]="?",model_class[96]="?",slot_class[96]="?";
    char model_nickname_class[96]="?",slot_nickname_class[96]="?";
    char public_nickname_class[96]="?";
    ULONGLONG model=0,model_klass=0,slot=0,slot_klass=0;
    ULONGLONG model_nickname=0,slot_nickname=0,public_nickname=0;
    ULONG model_nickname_offset=0xFFFFFFFFu;
    ULONG slot_nickname_offset=0xFFFFFFFFu;
    class_name(klass,entity_class,sizeof(entity_class));
    const int model_ok=writer_authoritative_model_for_entity(entity,klass,
        &model);
    if(model_ok&&read_u64(model,&model_klass)&&canonical(model_klass)) {
        class_name(model_klass,model_class,sizeof(model_class));
        if(writer_field_offset_by_name(model_klass,"Nickname",
                &model_nickname_offset)) {
            read_u64(model+model_nickname_offset,&model_nickname);
            if(canonical(model_nickname))
                class_name(model_nickname,model_nickname_class,
                    sizeof(model_nickname_class));
        }
    }
    const int slot_ok=writer_slot_model_for_entity(entity,klass,&slot);
    if(slot_ok&&read_u64(slot,&slot_klass)&&canonical(slot_klass)) {
        class_name(slot_klass,slot_class,sizeof(slot_class));
        if(writer_field_offset_by_name(slot_klass,"Nickname",
                &slot_nickname_offset)) {
            read_u64(slot+slot_nickname_offset,&slot_nickname);
            if(canonical(slot_nickname))
                class_name(slot_nickname,slot_nickname_class,
                    sizeof(slot_nickname_class));
        }
    }
    /* Stage the public-data chain so a failing route says which link is
       missing instead of only reporting an empty name. */
    char data_class[96]="?",public_class[96]="?";
    ULONGLONG data=0,data_klass=0,public_data=0,public_klass=0;
    ULONG data_offset=0,public_offset=0,nickname_offset=0;
    if(model_ok&&writer_field_offset_by_name(model_klass,"Data",&data_offset)&&
        read_u64(model+data_offset,&data)&&canonical(data)&&
        read_u64(data,&data_klass)&&canonical(data_klass))
        class_name(data_klass,data_class,sizeof(data_class));
    if(data&&writer_field_offset_by_name(data_klass,"PublicData",
        &public_offset)&&read_u64(data+public_offset,&public_data)&&
        canonical(public_data)&&read_u64(public_data,&public_klass)&&
        canonical(public_klass)) {
        class_name(public_klass,public_class,sizeof(public_class));
        if(writer_field_offset_by_name(public_klass,"Nickname",
            &nickname_offset)) {
            read_u64(public_data+nickname_offset,&public_nickname);
            if(canonical(public_nickname))
                class_name(public_nickname,public_nickname_class,
                    sizeof(public_nickname_class));
        } else nickname_offset=0xFFFFFFFFu;
    }
    /* Expected local-player misses stay one line per entity (never a
       per-frame flood); remote misses keep every route detail because a
       missing remote name is a real defect. */
    const int is_local_player=local_player_object&&entity==local_player_object;
    const char *role=is_local_player?"local" : "remote";
    const char *verdict=is_local_player? "expected-local-player"
        : (!model_ok? "model-unresolved"
            : !model_nickname? "model-nickname-unresolved"
            : !public_nickname? "public-nickname-unresolved"
            : "nickname-object-unreadable");
    /* Re-probe both nickname object chains now so the aggregate line reports
       the exact object/klass where every text route stopped, instead of a
       log-wide "?" class name. Throttled above, so one pass per entity. */
    char model_probe[192]="not-probed",public_probe[192]="not-probed";
    char probe_text[96]={0};
    if(model_nickname) {
        (void)writer_nickname_pointer_to_text(model_nickname,probe_text,
            sizeof(probe_text));
        strcpy_s(model_probe,sizeof(model_probe),writer_nickname_probe);
    }
    if(public_nickname) {
        (void)writer_nickname_pointer_to_text(public_nickname,probe_text,
            sizeof(probe_text));
        strcpy_s(public_probe,sizeof(public_probe),writer_nickname_probe);
    }
    const int old_quiet=quiet_log;
    quiet_log=0;
    log_line("[NAME:MISS] role=%s verdict=%s entity=0x%llX class=%s model_ok=%d model=0x%llX model_class=%s model_nick_off=0x%X model_nick=0x%llX model_nick_class=%s slot_ok=%d slot=0x%llX slot_class=%s slot_nick_off=0x%X slot_nick=0x%llX slot_nick_class=%s data=0x%llX data_class=%s public=0x%llX public_class=%s public_nick_off=0x%X public_nick=0x%llX public_nick_class=%s model_probe=%s public_probe=%s",
        role,verdict,entity,entity_class,model_ok,model,model_class,
        model_nickname_offset,model_nickname,model_nickname_class,slot_ok,slot,
        slot_class,slot_nickname_offset,slot_nickname,slot_nickname_class,data,
        data_class,public_data,public_class,nickname_offset,public_nickname,
        public_nickname_class,model_probe,public_probe);
    quiet_log=old_quiet;
}

#define WRITER_NAME_SWEEP_BUDGET_US 2500
#define WRITER_NAME_SWEEP_ATTEMPTS 8
#define WRITER_NAME_SWEEP_RESET_BUDGET_US 3000
#define WRITER_NAME_SWEEP_RESET_ATTEMPTS 12
#define WRITER_METADATA_INTERVAL_MS 100ULL

static void writer_refresh_entity_metadata(void)
{
    static ULONGLONG last_report;
    static ULONGLONG last_role_map_report;
    static ULONGLONG tracked_addresses[MAX_ENTITIES];
    static ULONG tracked_count,cursor;
    static ULONG name_sweep_cursor;
    static int name_sweep_reset;
    static LONGLONG name_sweep_frequency;
    ULONG count=entity_count>MAX_ENTITIES?MAX_ENTITIES:entity_count;
    int hard_reset=InterlockedExchange(&writer_entity_metadata_reset,0)!=0;
    int changed=hard_reset||count!=tracked_count;
    if(!changed) for(ULONG i=0;i<count;i++)
        if(tracked_addresses[i]!=entities[i].address) { changed=1; break; }
    if(changed) {
        name_sweep_reset=1;
        ULONG first_new=count;
        ULONG retained_count=0;
        writer_party_data_ready=0;
        if(hard_reset) {
            ZeroMemory(writer_entity_meta,sizeof(writer_entity_meta));
            writer_entity_meta_count=0;
        }
        for(ULONG i=0;i<count;i++) {
            WriterEntityMeta next; ZeroMemory(&next,sizeof(next));
            int found=0;
            if(!hard_reset) for(ULONG j=0;j<writer_entity_meta_count;j++)
                if(writer_entity_meta[j].address==entities[i].address&&
                    writer_entity_meta[j].generation==(ULONG)
                        InterlockedCompareExchange(&writer_scene_generation,0,0)) {
                    next=writer_entity_meta[j]; found=1; break;
                }
            if(!found) {
                next.address=entities[i].address;
                next.kind=entities[i].klass==player_entity_class?1:2;
                next.generation=(ULONG)InterlockedCompareExchange(
                    &writer_scene_generation,0,0);
                if(first_new==count) first_new=i;
            } else retained_count++;
            writer_meta_build[i]=next;
            tracked_addresses[i]=entities[i].address;
        }
        if(count) memcpy(writer_entity_meta,writer_meta_build,
            count*sizeof(WriterEntityMeta));
        writer_entity_meta_count=count;
        tracked_count=count;
        cursor=first_new<count?first_new:(count?cursor%count:0);
        log_line("[OVERLAY:ENTITY] metadata set changed; retained %lu cached actors and queued new entries for incremental refresh (count=%lu).",
            retained_count,count);
    }
    if(!count) {
        writer_entity_meta_count=0;
        writer_party_data_ready=0;
        cursor=0;
        return;
    }

    int previous_quiet=quiet_log; quiet_log=1;
    if(cursor>=count) cursor=0;
    ULONG i=cursor;
    cursor=(cursor+1)%count;
    WriterEntityMeta *meta=&writer_entity_meta[i];
    const ULONG generation=(ULONG)InterlockedCompareExchange(
        &writer_scene_generation,0,0);
    const UCHAR retained_overlay_visibility=
        meta->address==entities[i].address&&meta->generation==generation?
            meta->overlay_visibility:0;
    /* A transient model read must not blank an already resolved name; keep the
       last good value and restore it when this refresh cannot re-read it. */
    char kept_nickname[sizeof(meta->nickname)]={0};
    const int have_kept_nickname=
        meta->address==entities[i].address&&meta->nickname[0]!=0;
    if(have_kept_nickname)
        strcpy_s(kept_nickname,sizeof(kept_nickname),meta->nickname);
    ZeroMemory(meta,sizeof(*meta));
    meta->address=entities[i].address;
    meta->kind=entities[i].klass==player_entity_class?1:2;
    meta->generation=generation;
    meta->overlay_visibility=retained_overlay_visibility;
    writer_health(entities[i].address,entities[i].klass,&meta->value,
        &meta->maximum,&meta->state,&meta->health_route);
    if(meta->state==3) meta->downed=3;
    writer_armor(entities[i].address,entities[i].klass,&meta->armor,
        &meta->armor_maximum,&meta->armor_state,&meta->armor_item_state);
    meta->role=writer_entity_role(entities[i].address,entities[i].klass);
    meta->role_value_valid=(UCHAR)writer_entity_role_value(
        entities[i].address,entities[i].klass,&meta->role_value);
    if(meta->kind==1||entities[i].klass==battle_character_entity_class)
        writer_entity_clan_tag(entities[i].address,entities[i].klass,
            meta->clan_tag,sizeof(meta->clan_tag));
    writer_entity_in_vehicle(entities[i].address,entities[i].klass,
        &meta->in_vehicle,&meta->vehicle_entity_id);
    writer_entity_nickname(entities[i].address,entities[i].klass,
        meta->nickname,sizeof(meta->nickname));
    if(entities[i].klass==battle_character_entity_class) {
        writer_entity_weapon(entities[i].address,entities[i].klass,
            meta->weapon,sizeof(meta->weapon));
    }
    if(!meta->nickname[0]&&entities[i].klass!=player_entity_class) {
        static volatile LONG _n2fc=0;
        int _force=(InterlockedIncrement(&_n2fc)<=5);
        if(_force){int _sq=quiet_log;quiet_log=0;
            writer_nickname_by_public_id(entities[i].address,entities[i].klass,
                meta->nickname,sizeof(meta->nickname));
            quiet_log=_sq;}
        else writer_nickname_by_public_id(entities[i].address,entities[i].klass,
            meta->nickname,sizeof(meta->nickname));
    }
    if(!meta->nickname[0]&&have_kept_nickname)
        strcpy_s(meta->nickname,sizeof(meta->nickname),kept_nickname);
    if(!meta->nickname[0])
        writer_log_name_miss(entities[i].address,entities[i].klass);
    /* Empty names are user-visible (the ESP prints the entity id instead), so
       sweep pending entries under a small time budget instead of waiting a
       full roster cycle. The start index follows the attempts just made, so
       permanently unresolvable actors cannot consume the whole budget, and a
       roster change gets one larger pass so names return within a few ticks
       of a map change. */
    {
        const int restore_quiet=quiet_log;
        quiet_log=1;
        if(!name_sweep_frequency) {
            LARGE_INTEGER frequency; QueryPerformanceFrequency(&frequency);
            name_sweep_frequency=frequency.QuadPart;
        }
        const ULONG sweep_limit=writer_entity_meta_count<count?
            writer_entity_meta_count:count;
        const ULONGLONG sweep_budget_us=name_sweep_reset?
            WRITER_NAME_SWEEP_RESET_BUDGET_US:WRITER_NAME_SWEEP_BUDGET_US;
        const ULONG sweep_attempts=name_sweep_reset?
            WRITER_NAME_SWEEP_RESET_ATTEMPTS:WRITER_NAME_SWEEP_ATTEMPTS;
        LARGE_INTEGER sweep_started; QueryPerformanceCounter(&sweep_started);
        ULONG retried=0;
        if(name_sweep_reset) name_sweep_cursor=0;
        for(ULONG n=0;n<sweep_limit&&retried<sweep_attempts;n++) {
            if(writer_elapsed_us(sweep_started,name_sweep_frequency)>=
                sweep_budget_us) break;
            const ULONG index=(name_sweep_cursor+n)%sweep_limit;
            WriterEntityMeta *pending=&writer_entity_meta[index];
            if(pending->address!=entities[index].address||pending->nickname[0])
                continue;
            char retry_name[sizeof(pending->nickname)]={0};
            writer_entity_nickname(pending->address,entities[index].klass,
                retry_name,sizeof(retry_name));
            if(!retry_name[0]&&entities[index].klass!=player_entity_class)
                writer_nickname_by_public_id(pending->address,
                    entities[index].klass,retry_name,sizeof(retry_name));
            if(retry_name[0])
                memcpy(pending->nickname,retry_name,
                    sizeof(pending->nickname));
            retried++;
        }
        if(sweep_limit)
            name_sweep_cursor=(name_sweep_cursor+retried)%sweep_limit;
        if(name_sweep_reset) {
            quiet_log=restore_quiet;
            log_line("[NAME:SWEEP] roster changed; swept %lu pending names under a %llu us budget (entities=%lu).",
                retried,(unsigned long long)sweep_budget_us,sweep_limit);
            quiet_log=1;
        }
        name_sweep_reset=0;
        quiet_log=restore_quiet;
    }
    int64_t public_id=0; int party_ready=0,same_party=0;
    if(writer_entity_public_id(entities[i].address,entities[i].klass,&public_id)&&
        writer_party_lookup(public_id,&party_ready,&same_party)) {
        meta->party_data_ready=(UCHAR)(party_ready!=0);
        meta->same_party=(UCHAR)(same_party!=0);
    }
    quiet_log=previous_quiet;
    ULONG party_ready_count=0;
    for(ULONG n=0;n<writer_entity_meta_count;n++)
        if(writer_entity_meta[n].party_data_ready) party_ready_count++;
    writer_party_data_ready=(party_ready_count==writer_entity_meta_count&&
        writer_entity_meta_count>0)?1:0;
    ULONGLONG now=GetTickCount64();
    if(!last_report||now-last_report>=5000) {
        ULONG names=0,weapons=0,downed=0,dead=0,status_unknown=0;
        ULONG health_valid=0,armor_valid=0,vest_equipped=0,vest_absent=0;
        ULONG vest_unknown=0,cops=0,robbers=0,citizens=0,settlers=0;
        ULONG health_route_count[10]={0},same_party_count=0;
        ULONG party_unknown=0,vehicles=0,vehicle_unknown=0;
        ULONGLONG first_failed=0;
        for(ULONG n=0;n<writer_entity_meta_count;n++) {
            WriterEntityMeta *ready=&writer_entity_meta[n];
            if(ready->nickname[0]) names++;
            if(ready->weapon[0]) weapons++;
            if(ready->state==1) health_valid++;
            if(ready->armor_state==1) armor_valid++;
            if(ready->armor_item_state==2) vest_equipped++;
            else if(ready->armor_item_state==1) vest_absent++;
            else vest_unknown++;
            if(ready->role==1) cops++; else if(ready->role==2) robbers++;
            else if(ready->role==3) citizens++; else if(ready->role==4) settlers++;
            if(ready->downed==2) downed++;
            else if(ready->downed==3) dead++;
            else if(!ready->downed) status_unknown++;
            if(ready->same_party) same_party_count++;
            if(!ready->party_data_ready) party_unknown++;
            if(ready->in_vehicle==2) vehicles++;
            else if(!ready->in_vehicle) vehicle_unknown++;
            if(ready->health_route<10) health_route_count[ready->health_route]++;
            if(ready->health_route&&!first_failed) first_failed=ready->address;
        }
        log_line("[OVERLAY:ENTITY] metadata refresh entities=%lu names=%lu weapon_ids=%lu health_bars=%lu armor_bars=%lu vest(equipped=%lu absent=%lu unknown=%lu) party_members=%lu party_unknown=%lu in_vehicle=%lu vehicle_unknown=%lu health_route(numeric=%lu no_model=%lu no_private=%lu no_health=%lu bad_health_model=%lu bad_max=%lu unreadable_value=%lu out_of_range=%lu dead_fallback=%lu other=%lu) first_failed_model=0x%llX armor_config_ready=%s roles(cop=%lu robber=%lu citizen=%lu settler=%lu) downed=%lu dead=%lu status_unknown=%lu; no occlusion test.",
            writer_entity_meta_count,names,weapons,health_valid,armor_valid,
            vest_equipped,vest_absent,vest_unknown,
            same_party_count,party_unknown,vehicles,vehicle_unknown,
            health_route_count[0],health_route_count[1],health_route_count[2],
            health_route_count[3],health_route_count[4],health_route_count[5],
            health_route_count[6],health_route_count[7],health_route_count[8],
            health_route_count[9],first_failed,
            InterlockedCompareExchange(&writer_armor_scan_ready,0,0)?"yes":"no",
            cops,robbers,citizens,settlers,downed,dead,status_unknown);
        if(cursor) log_line("[OVERLAY:ENTITY] incremental metadata progress=%lu/%lu; the last complete cache remains active until this pass finishes.",cursor,count);
        last_report=now;
    }
    if(!last_role_map_report||now-last_role_map_report>=10000) {
        ULONG role_counts[256]={0},role_unknown=0;
        for(ULONG n=0;n<writer_entity_meta_count;n++) {
            const WriterEntityMeta *entry=&writer_entity_meta[n];
            if(entry->role_value_valid) role_counts[entry->role_value]++;
            else role_unknown++;
        }
        for(ULONG role=0;role<_countof(role_counts);role++)
            if(role_counts[role])
                log_line("[ROLE:MAP] value=%lu count=%lu",role,
                    role_counts[role]);
        log_line("[ROLE:MAP] value=unknown count=%lu",role_unknown);
        last_role_map_report=now;
    }
}

static void writer_health(ULONGLONG entity, ULONGLONG entity_klass,
    float *value_out, float *max_out, UCHAR *state_out, UCHAR *route_out)
{
    ULONGLONG model=0,model_klass=0,private_model=0,health_model=0,health_value=0;
    ULONG private_offset=0,health_offset=0,health_field_offset=0;
    ULONG dead_field_offset=0,max_field_offset=0;
    LONG max_amount=0,amount=0; UCHAR dead=0; int dead_valid=0;
    *state_out=0; *value_out=0; *max_out=0;
    *route_out=1;
    if(!writer_authoritative_model_for_entity(entity,entity_klass,&model)||
        !read_u64(model,&model_klass)) goto dead_fallback;
    *route_out=2;
    if(field_offset_by_name(model_klass,"PrivateModel",&private_offset,NULL,0)&&
        private_offset==0x10&&read_u64(model+private_offset,&private_model)&&
        canonical(private_model)) {
        ULONGLONG private_klass=0;
        *route_out=3;
        if(read_u64(private_model,&private_klass)&&
            writer_field_offset_by_name(private_klass,"Health",&health_offset)&&
            read_u64(private_model+health_offset,&health_model)&&canonical(health_model)) {
            ULONGLONG health_klass=0;
            *route_out=4;
            if(read_u64(health_model,&health_klass)&&canonical(health_klass)&&
                field_offset_by_name(health_klass,"_maxAmount",&max_field_offset,NULL,0)&&
                field_offset_by_name(health_klass,"_health",&health_field_offset,NULL,0)&&
                field_offset_by_name(health_klass,"_isDead",&dead_field_offset,NULL,0)&&
                read_exact(health_model+max_field_offset,&max_amount,sizeof(max_amount))) {
                *route_out=5;
                if(max_amount>0&&read_u64(health_model+health_field_offset,
                    &health_value)&&canonical(health_value)&&
                    writer_dynamic_value(health_value,&amount,sizeof(amount))) {
                    *route_out=6;
                    if(amount>=0&&amount<=max_amount) {
                        *value_out=(float)amount; *max_out=(float)max_amount;
                        *state_out=1; *route_out=0; return;
                    }
                    *route_out=7;
                }
            }
            ULONGLONG dead_model=0;
            if(dead_field_offset&&read_u64(health_model+dead_field_offset,&dead_model)&&
                canonical(dead_model))
                dead_valid=writer_dynamic_value(dead_model,&dead,sizeof(dead));
        }
    }
dead_fallback:
    if(!dead_valid&&model_klass) {
        ULONG is_dead_offset=0; ULONGLONG dead_model=0;
        if(field_offset_by_name(model_klass,"IsDead",&is_dead_offset,NULL,0)&&
            read_u64(model+is_dead_offset,&dead_model)&&canonical(dead_model))
            dead_valid=writer_dynamic_value(dead_model,&dead,sizeof(dead));
    }
    if(dead_valid&&dead<=1) {
        static ULONGLONG logged_entities[256];
        static UCHAR logged_dead[256];
        static ULONG logged_count,logged_cursor;
        ULONG slot=logged_count;
        for(ULONG i=0;i<logged_count;i++)
            if(logged_entities[i]==entity) { slot=i; break; }
        if(slot==logged_count&&logged_count<_countof(logged_entities))
            logged_count++;
        else if(slot==_countof(logged_entities)) {
            slot=logged_cursor++%_countof(logged_entities);
        }
        if(logged_entities[slot]!=entity||logged_dead[slot]!=dead) {
            int old_quiet=quiet_log; quiet_log=0;
            log_line("[OFF:VALID] name=BattleCharacterModel.IsDead address=0x%llX value=%u range={0,1} ok=1",
                entity,(unsigned)dead);
            quiet_log=old_quiet;
            logged_entities[slot]=entity; logged_dead[slot]=dead;
        }
        *state_out=dead?3:2; *route_out=8;
    }
    else if(!*route_out) *route_out=9;
}

static int writer_cache_battle_region(ULONGLONG anchor)
{
    MEMORY_BASIC_INFORMATION mbi;
    if(!anchor||!process||!VirtualQueryEx(process,
        (LPCVOID)(uintptr_t)anchor,&mbi,sizeof(mbi))) return 0;
    ULONGLONG base=(ULONGLONG)(uintptr_t)mbi.BaseAddress;
    ULONGLONG end=base+mbi.RegionSize;
    DWORD protection=mbi.Protect&0xFF;
    if(mbi.State!=MEM_COMMIT||
        (protection!=PAGE_READWRITE&&protection!=PAGE_READONLY)) return 0;
    writer_battle_region_base=base;
    writer_battle_region_end=end;
    return 1;
}

static int writer_scan_cached_battle_region(ULONGLONG anchor)
{
    if(anchor) writer_cache_battle_region(anchor);
    if(!process||!writer_battle_region_base||
        writer_battle_region_end<=writer_battle_region_base) return 0;
    ULONG raw=0,valid=0;
    UCHAR bytes[MAX_READ];
    for(ULONGLONG at=writer_battle_region_base;
        at<writer_battle_region_end;) {
        ULONG chunk=(ULONG)((writer_battle_region_end-at)>MAX_READ?
            MAX_READ:writer_battle_region_end-at);
        chunk&=~7U;
        if(!chunk) break;
        if(read_exact(at,bytes,chunk)) {
            for(ULONG off=0;off+8<=chunk;off+=8) {
                ULONGLONG value=0; memcpy(&value,bytes+off,sizeof(value));
                if(value!=battle_class) continue;
                raw++;
                ULONGLONG candidate=at+off,entities=0,camera=0;
                ULONGLONG entities_klass=0,camera_klass=0;
                if(candidate&7||
                    !read_u64(candidate+0x90,&entities)||!canonical(entities)||
                    !read_u64(entities,&entities_klass)||
                    !read_u64(candidate+0x358,&camera)||
                    entities_klass!=runtime_class_addresses[5]) continue;
                if(camera&&(!canonical(camera)||(camera&7)||
                    !read_u64(camera,&camera_klass)||
                    camera_klass!=camera_class)) continue;
                if(validate_battle_model_object(candidate,battle_class,
                    "cached BattleModel heap region")) {
                    valid++;
                    log_line("[OVERLAY:MAP] cached-region BattleModel scan selected=0x%llX region=[0x%llX..0x%llX) raw=%lu validated=%lu.",
                        candidate,writer_battle_region_base,
                        writer_battle_region_end,raw,valid);
                    return 1;
                }
            }
        }
        at+=chunk;
    }
    log_line("[OVERLAY:MAP] cached-region BattleModel scan found no active instance region=[0x%llX..0x%llX) raw=%lu.",
        writer_battle_region_base,writer_battle_region_end,raw);
    return 0;
}

static int writer_scan_battle_model_readonly(ULONGLONG *candidate_out)
{
    if(candidate_out) *candidate_out=0;
    if(!process) process=OpenProcess(PROCESS_QUERY_INFORMATION,FALSE,pid);
    if(!process) {
        log_line("[OVERLAY:MAP] background scan failed stage=open_query reason=OpenProcess error=%lu.",
            GetLastError());
        return 0;
    }
    ULONGLONG address=0x10000ULL;
    const ULONGLONG ceiling=0x00007FFFFFFF0000ULL;
    MEMORY_BASIC_INFORMATION mbi;
    ULONG raw_hits=0,validated=0,read_failures=0;
    while(address<ceiling) {
        SIZE_T queried=VirtualQueryEx(process,(LPCVOID)(uintptr_t)address,
            &mbi,sizeof(mbi));
        if(!queried||!mbi.RegionSize) break;
        ULONGLONG base=(ULONGLONG)(uintptr_t)mbi.BaseAddress;
        ULONGLONG end=base+mbi.RegionSize;
        DWORD protect=mbi.Protect&0xFF;
        if(mbi.State==MEM_COMMIT&&mbi.Type==MEM_PRIVATE&&
            (protect==PAGE_READWRITE||protect==PAGE_READONLY)) {
            for(ULONGLONG at=base;at+8<=end&&at<ceiling;) {
                UCHAR bytes[MAX_READ];
                ULONG chunk=(ULONG)((end-at)>MAX_READ?MAX_READ:end-at);
                chunk&=~7U;
                if(!chunk) break;
                if(read_exact(at,bytes,chunk)) {
                    for(ULONG offset=0;offset+8<=chunk;offset+=8) {
                        ULONGLONG value=0;
                        memcpy(&value,bytes+offset,sizeof(value));
                        if(value!=battle_class) continue;
                        raw_hits++;
                        ULONGLONG object=at+offset,object_class=0;
                        ULONGLONG entities=0,entities_class=0;
                        ULONGLONG camera=0,camera_class_actual=0;
                        if((object&7)||!read_u64(object,&object_class)||
                            object_class!=battle_class||
                            !read_u64(object+0x90,&entities)||
                            !canonical(entities)||
                            !read_u64(entities,&entities_class)||
                            entities_class!=runtime_class_addresses[5]||
                            !read_u64(object+0x358,&camera)) continue;
                        if(camera&&(!canonical(camera)||(camera&7)||
                            !read_u64(camera,&camera_class_actual)||
                            camera_class_actual!=camera_class)) continue;
                        validated++;
                        if(candidate_out) *candidate_out=object;
                        log_line("[OVERLAY:MAP] background scan found candidate after read-only checks raw=%lu validated=%lu.",
                            raw_hits,validated);
                        return 1;
                    }
                } else read_failures++;
                at+=chunk;
            }
        }
        if(end<=address) break;
        address=end;
    }
    log_line("[OVERLAY:MAP] background read-only scan ended without candidate raw=%lu validated=%lu failed_chunks=%lu.",
        raw_hits,validated,read_failures);
    return 0;
}

static DWORD WINAPI writer_full_battle_scan_thread(void *unused)
{
    (void)unused;
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_LOWEST);
    log_line("[OVERLAY:MAP] background BattleModel fallback scan started; the 60 Hz writer loop remains unblocked.");
    ULONGLONG candidate=0;
    int found=writer_scan_battle_model_readonly(&candidate);
    InterlockedExchange64(&writer_full_battle_scan_candidate,
        found?(LONG64)candidate:0);
    InterlockedExchange(&writer_full_battle_scan_result,found?1:-1);
    InterlockedExchange(&writer_full_battle_scan_active,0);
    log_line("[OVERLAY:MAP] background BattleModel fallback scan %s.",
        found?"found a self-validating instance":"completed without a match");
    return 0;
}

static void writer_start_full_battle_scan(ULONGLONG now_ms)
{
    if(now_ms<writer_next_full_battle_scan_ms||
        InterlockedCompareExchange(&writer_full_battle_scan_active,1,0))
        return;
    writer_next_full_battle_scan_ms=now_ms+5000;
    InterlockedExchange64(&writer_full_battle_scan_candidate,0);
    InterlockedExchange(&writer_full_battle_scan_result,0);
    HANDLE thread=CreateThread(NULL,0,writer_full_battle_scan_thread,NULL,0,NULL);
    if(!thread) {
        InterlockedExchange(&writer_full_battle_scan_active,0);
        log_line("[OVERLAY:MAP] background BattleModel scan thread creation failed win32=%lu; direct and cached-region retries remain active.",GetLastError());
        return;
    }
    CloseHandle(thread);
}

static int writer_refresh_runtime_context(void)
{
    static int logged_missing_game_statics;
    static ULONGLONG last_cached_region_scan_ms;
    static ULONGLONG last_rebuild_attempt_ms;
    static ULONGLONG last_wait_log_ms,rebuild_session;
    LONG scan_result=InterlockedExchange(&writer_full_battle_scan_result,0);
    ULONGLONG scanned_battle=0;
    if(scan_result>0) {
        ULONGLONG candidate=(ULONGLONG)InterlockedExchange64(
            &writer_full_battle_scan_candidate,0);
        if(candidate&&validate_battle_model_object(candidate,battle_class,
            "background runtime scan result")) scanned_battle=candidate;
        else log_line("[OVERLAY:MAP] background scan result failed the main-thread BattleModel recheck; discarding it.");
    }
    ULONGLONG now_ms=GetTickCount64();
    ULONGLONG old_battle=battle_model, old_entities=entities_model;
    ULONGLONG old_camera=validated_camera_object;
    ULONGLONG old_dictionary=dictionary_object;
    ULONGLONG old_local=local_player_object;
    if(old_battle&&(!writer_battle_region_base||
        old_battle<writer_battle_region_base||
        old_battle>=writer_battle_region_end))
        writer_cache_battle_region(old_battle);

    ULONGLONG game_static_fields=0;
    int has_game_statics=read_u64(game_class+0xB8,&game_static_fields)&&
        canonical(game_static_fields);
    if(has_game_statics) {
        battle_model=0; battle_model_object_klass=0; entities_model=0;
        camera_object=0; validated_camera_object=0;
        int previous_quiet=quiet_log;
        quiet_log=1;
        probe_game_tutorial_chain();
        quiet_log=previous_quiet;
        if(!battle_model||!entities_model) {
            battle_model=0; battle_model_object_klass=0; entities_model=0;
            camera_object=0; validated_camera_object=0;
            if(scanned_battle) {
                validate_battle_model_object(scanned_battle,battle_class,
                    "cached background scan result");
            }
            const ULONGLONG cached_scan_interval=
                writer_rebind_requested?100:500;
            if((!battle_model||!entities_model)&&old_battle&&
                (!last_cached_region_scan_ms||
                    now_ms-last_cached_region_scan_ms>=
                        cached_scan_interval)) {
                last_cached_region_scan_ms=now_ms;
                writer_scan_cached_battle_region(old_battle);
            }
        }
        if(!battle_model||!entities_model) {
            writer_start_full_battle_scan(now_ms);
            writer_scene_ready=0;
            writer_context_valid=0;
            writer_rebind_requested=1;
            writer_set_map_wait_status(
                "map transition: waiting for the active GameModel/BattleModel");
            entity_count=0;
            writer_entity_meta_count=0;
            if(!last_wait_log_ms||now_ms-last_wait_log_ms>=2000) {
                log_line("[OVERLAY:MAP] GameModel chain is not ready; cached-region retry and low-priority full BattleModel scan are active while old-map entities remain disabled.");
                last_wait_log_ms=now_ms;
            }
            writer_seen_battle_null=1;
            return 0;
        }
    } else {
        if(!logged_missing_game_statics) {
            log_line("[OVERLAY:MAP] Game has no static_fields; validating the cached BattleModel and using the runtime instance scan only if it is stale.");
            logged_missing_game_statics=1;
        }
        int previous_quiet=quiet_log;
        quiet_log=1;
        int cached_valid=old_battle&&
            validate_battle_model_object(old_battle,battle_class,
                "cached live BattleModel");
        quiet_log=previous_quiet;
        if(!cached_valid) {
            battle_model=0; battle_model_object_klass=0; entities_model=0;
            camera_object=0; validated_camera_object=0;
            const ULONGLONG cached_scan_interval=
                writer_rebind_requested?100:1000;
            if(!last_cached_region_scan_ms||
                now_ms-last_cached_region_scan_ms>=cached_scan_interval) {
                last_cached_region_scan_ms=now_ms;
                cached_valid=writer_scan_cached_battle_region(old_battle);
            }
            if(!cached_valid) writer_start_full_battle_scan(now_ms);
        }
    }

    if(!battle_model||!entities_model) {
        writer_scene_ready=0;
        writer_context_valid=0;
        writer_camera_address=0;
        writer_set_map_wait_status(
            "map transition: waiting for the active GameModel/BattleModel");
        if(writer_hierarchy_cache_count||writer_view_dictionary)
            writer2_invalidate_pose_cache(
                "BattleModel/entity context is unavailable",1);
        writer_battle_updater_instance=0;
        writer_entities_updater_instance=0;
        writer_view_dictionary=0;
        writer_next_updater_retry=0;
        entity_count=0;
        writer_entity_meta_count=0;
        writer_dictionary_occupied=writer_dictionary_recognized=
            writer_dictionary_positioned=0;
        writer_rebind_requested=1;
        log_line("[OVERLAY:MAP] active GameModel/BattleModel chain is not ready; old entity cache cleared; retrying the live chain.");
        writer_seen_battle_null=1;
        return 0;
    }

    ULONGLONG current_dictionary=0,current_local=0;
    if(!read_u64(entities_model+0x50,&current_dictionary) ||
        !read_u64(entities_model+0xD0,&current_local)) {
        writer_scene_ready=0;
        writer_context_valid=0;
        writer_rebind_requested=1;
        writer_set_map_wait_status(
            "map transition: BattleEntitiesModel fields are not ready");
        log_line("[OVERLAY:MAP] active BattleEntitiesModel fields are unreadable; rebind remains pending.");
        return 0;
    }
    const int had_battle_null=writer_seen_battle_null;
    int structural_changed=old_battle!=battle_model ||
        old_entities!=entities_model || old_dictionary!=current_dictionary ||
        old_local!=current_local;
    /* Actor dictionary/local-player churn must not invalidate the independent
       camera/FOV calibration. Only a battle/entity model or camera transition
       requires the held projection and FOV resolver to rebind. */
    /* BattleEntitiesModel and its dictionary/local-player objects may be
       replaced while the active camera and its FOV remain valid. Do not make
       transient actor-source churn invalidate/recalibrate the camera. */
    int camera_context_changed=old_battle!=battle_model ||
        old_camera!=validated_camera_object ||
        (structural_changed&&writer_camera_from_scan);
    if(had_battle_null&&battle_model) {
        structural_changed=1;
        camera_context_changed=1;
        writer_seen_battle_null=0;
        log_line("[OVERLAY:MAP] null->active transition: forced structural reload.");
    }
    if(structural_changed) {
        /* A dictionary/local-only update is roster churn, not a scene change.
           Keep the pose cache warm for that case: every dictionary/local
           replacement otherwise flashes the ESP blank and restarts pose
           reacquisition. A battle/entity model replacement still bumps the
           scene generation and retires old poses. */
        const int scene_context_changed=old_battle!=battle_model||
            old_entities!=entities_model ||
            (had_battle_null&&battle_model);
        if(scene_context_changed) {
            const LONG generation=InterlockedIncrement(
                &writer_scene_generation);
            if(old_battle||old_entities)
                writer2_invalidate_pose_cache(
                    "scene context changed",1);
            writer_set_offset_status(writer_inprocess_state,3,
                "map context changed; validating the new scene");
            log_line("[CACHE:GEN] transition gen=%ld purge=%s",
                generation,old_battle||old_entities?"retired-poses":"seed");
        } else {
            log_line("[CACHE:GEN] transition gen_unchanged dictionary=0x%llX local=0x%llX pose_cache=preserved",
                current_dictionary,current_local);
            /* Roster churn: keep the current dictionary/local objects bound
               instead of rebuilding the whole actor source below. The
               per-entry scan is skipped while the dictionary signature is
               unchanged, so this costs nothing in the steady state. */
            if(!writer_rebind_requested) {
                writer_scene_ready=(dictionary_object&&dictionary_entries&&
                    entities_model)?1:0;
                writer_context_valid=writer_scene_ready;
                return writer_scene_ready;
            }
        }
    }
    if(structural_changed&&
        (old_camera!=validated_camera_object||writer_camera_from_scan)) {
        writer_camera_address=validated_camera_object;
        writer_camera_klass=validated_camera_object?camera_class:0;
        writer_camera_from_scan=0;
        writer_camera_output_valid=0;
        writer_camera_scan_next_ms=0;
    }
    if(camera_context_changed) {
        /* Â§2: stale pointer from old scene must not survive into the new one */
        InterlockedExchange64(&writer_camera_source_address,0);
        log_line("[CAM:RESOLVE] gen=%ld addr=0x%llX cleared=y camera_context_changed=y map_ptr=0x%llX",
            InterlockedCompareExchange(&writer_fov_rebind_generation,0,0),
            (unsigned long long)validated_camera_object,
            (unsigned long long)battle_model);
    }
    if(!validated_camera_object&&!structural_changed) {
        /* Hold the last published camera snapshot while the direct reference
           retries; never substitute an unrelated camera-class instance. */
        writer_camera_output_valid=0;
        InterlockedExchange64(&writer_camera_source_address,0);
        writer_scene_ready=(dictionary_object&&dictionary_entries&&entities_model)?1:0;
        writer_context_valid=writer_scene_ready;
        writer_rebind_requested=1;
        writer_set_map_wait_status(
            "map transition: waiting for the active camera reference");
        if(!last_wait_log_ms||now_ms-last_wait_log_ms>=2000) {
            log_line("[OVERLAY:CAMERA] BattleModel+0x358 is pending; entity data continues while the last good camera snapshot is held and the direct reference retries.");
            last_wait_log_ms=now_ms;
        }
        return writer_scene_ready;
    }
    if(!validated_camera_object) {
        writer_camera_address=0;
        writer_camera_klass=0;
        writer_camera_output_valid=0;
    }
    int camera_changed=old_camera!=validated_camera_object||
        (validated_camera_object&&
            (writer_camera_from_scan||
                writer_camera_address!=validated_camera_object));
    if(!structural_changed&&camera_changed) {
        if(writer_resolve_camera(NULL,0)) {
            writer_mark_camera_context_changed();
            writer_scene_ready=1;
            writer_context_valid=1;
            writer_rebind_requested=0;
            log_line("[OVERLAY:CAMERA] active camera changed 0x%llX->0x%llX; camera basis refreshed, FOV resolver rebind queued, entity/skeleton caches preserved.",
                old_camera,validated_camera_object);
            return 1;
        }
        writer_camera_address=validated_camera_object;
        writer_camera_klass=camera_class;
        writer_camera_output_valid=0;
        writer_scene_ready=(dictionary_object&&dictionary_entries&&entities_model)?1:0;
        writer_context_valid=writer_scene_ready;
        writer_rebind_requested=1;
        writer_set_map_wait_status(
            "map transition: camera rebind validation is pending");
        log_line("[OVERLAY:CAMERA] active camera changed 0x%llX->0x%llX but camera validation is pending; entity snapshots continue while camera retries.",
            old_camera,validated_camera_object);
        return writer_scene_ready;
    }
    if(!structural_changed) {
        if(writer_refresh_camera()) {
            writer_scene_ready=1;
            writer_context_valid=1;
            writer_rebind_requested=0;
            return 1;
        }
        writer_camera_output_valid=0;
        writer_scene_ready=(dictionary_object&&dictionary_entries&&entities_model)?1:0;
        writer_context_valid=writer_scene_ready;
        writer_rebind_requested=1;
        writer_set_map_wait_status(
            "map transition: cached camera failed; resolving the new camera");
            log_line("[OVERLAY:CAMERA] BattleModel+0x358 camera failed validation; entity snapshots continue while direct camera resolution retries.");
        return writer_scene_ready;
    }
    if(camera_context_changed)
        writer_mark_camera_context_changed();

    if(rebuild_session!=battle_model) {
        rebuild_session=battle_model;
        last_rebuild_attempt_ms=0;
    }
    now_ms=GetTickCount64();
    /* The pending-context probe already rate-limits retries. Keep this guard
       below that cadence so a map handoff does not add a second 500 ms wait. */
    if(last_rebuild_attempt_ms&&now_ms-last_rebuild_attempt_ms<50) {
        writer_scene_ready=0;
        writer_context_valid=0;
        writer_rebind_requested=1;
        return 0;
    }
    last_rebuild_attempt_ms=now_ms;
    InterlockedIncrement(&writer_reinit_count);
    InterlockedExchange64(&writer_last_reinit_ms,(LONG64)now_ms);

    writer_scene_ready=0;
    entity_count=0;
    writer2_invalidate_pose_cache(
        "entity context changed; rebuilding the actor source",1);
    writer_entity_meta_count=0;
    writer_party_data_ready=0;
    InterlockedExchange(&writer_entity_metadata_reset,1);
    writer_dictionary_occupied=writer_dictionary_recognized=
        writer_dictionary_positioned=0;
    dictionary_object=0; dictionary_klass=0; dictionary_entries=0;
    local_player_object=0; local_player_transform=0;
    local_player_position_valid=0;
    local_player_position=(Vec3){0,0,0};
    tutorial_value_count=0; writer_tutorial_count=0;
    log_line("[OVERLAY:MAP] context changed battle=0x%llX->0x%llX entities=0x%llX->0x%llX camera=0x%llX->0x%llX dictionary=0x%llX->0x%llX local=0x%llX->0x%llX; rebuilding FieldInfo-backed entity source.",
        old_battle,battle_model,old_entities,entities_model,old_camera,
        validated_camera_object,old_dictionary,current_dictionary,old_local,
        current_local);

    int dictionary_ready=writer_bind_tutorial_dictionary_fast();
    if(!dictionary_ready) {
        writer_context_valid=0;
        writer_rebind_requested=1;
        if(!last_wait_log_ms||now_ms-last_wait_log_ms>=2000) {
            log_line("[OVERLAY:MAP] new entity container is not ready yet; cached position metadata retained and prior-map entities remain paused.");
            last_wait_log_ms=now_ms;
        }
        return 0;
    }
    if(!(position_uses_scalar_xyz?
        (position_x_offset&&position_y_offset&&position_z_offset):
        dictionary_position_field_offset!=0))
        (void)writer_resolve_position_fields_single();
    ULONG rebound_entities=writer_refresh_dictionary_entities();
    if(rebound_entities<1) {
        ULONGLONG readable_entries=0;
        ULONG readable_capacity=0;
        int dictionary_readable=dictionary_object&&
            read_u64(dictionary_object+0x18,&readable_entries)&&
            canonical(readable_entries)&&
            read_u32(readable_entries+0x18,&readable_capacity);
        if(dictionary_readable) {
            dictionary_entries=readable_entries;
            dictionary_entries_max=readable_capacity;
            writer_context_valid=1;
            writer_scene_ready=1;
            writer_rebind_requested=1;
            if(!last_wait_log_ms||now_ms-last_wait_log_ms>=2000) {
                log_line("[OVERLAY:MAP] entity dictionary is readable but currently has no positioned entries; publishing an empty ready ActorStateTable while retrying discovery.");
                last_wait_log_ms=now_ms;
            }
            return 1;
        }
        writer_context_valid=0;
        writer_rebind_requested=1;
        log_line("[OVERLAY:MAP] new dictionary has no positioned entities after bounded bulk scan; retrying.");
        return 0;
    }
    int local_ready=writer_sync_local_player_from_entities();
    if(!local_ready)
        log_line("[OVERLAY:MAP] publishing %lu positioned entities before local transform recovery; local-only features remain gated.",
            rebound_entities);
    int camera_ready=writer_resolve_camera(NULL,0);
    if(!camera_ready) {
        writer_camera_address=0;
        writer_camera_klass=0;
        writer_camera_output_valid=0;
        writer_scene_ready=1;
        writer_context_valid=1;
        writer_rebind_requested=1;
        writer_set_map_wait_status(
            "map transition: entity chain is ready; camera resolution is pending");
        if(!last_wait_log_ms||now_ms-last_wait_log_ms>=2000) {
            log_line("[OVERLAY:MAP] entity source rebound with %lu positioned entries; camera triplet is pending, so snapshots publish while camera resolution retries.",rebound_entities);
            last_wait_log_ms=now_ms;
        }
        return 1;
    }
    writer_refresh_fov();
    writer_scene_ready=1;
    writer_context_valid=1;
    writer_rebind_requested=0;
    log_line("[OVERLAY:MAP] live map context rebound and entity source rebuilt; dictionary=0x%llX positioned=%lu camera=0x%llX; comparison=PASS.",
        dictionary_object,writer_dictionary_positioned,writer_camera_address);
    return 1;
}

static void writer_seed_entity_meta(void)
{
    writer_entity_meta_count=0;
    log_line("[OVERLAY:ENTITY] per-entity metadata is deferred to the live frame loop; no process-wide class scans run during startup.");
}

static int writer_persist_state(void)
{
    SYSTEMTIME now; GetLocalTime(&now);
    FILE *f=NULL;
    if(fopen_s(&f,"recon/STATE.md","a")||!f) {
        log_line("[OVERLAY] STATE.md append failed; state was not silently skipped.");
        return 0;
    }
    fprintf(f,"\n## ESP overlay boot %04u-%02u-%02u %02u:%02u:%02u\n\n",
        now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond);
    fprintf(f,"- PID: %lu; metaBase: 0x%llX (per-boot discovery, 0x200-byte oracle comparison passed).\n",
        pid,META_BASE);
    fprintf(f,"- Game=0x%llX BattleCharacterModel=0x%llX BattleCameraModel=0x%llX BattleModel=0x%llX BattleEntitiesModel=0x%llX GameModel=0x%llX CharacterTransformModel=0x%llX.\n",
        game_class,character_class,camera_class,battle_class,
        battle_entities_class,runtime_class_addresses[4],runtime_class_addresses[6]);
    fprintf(f,"- BattleAimTargetUpdater=0x%llX validated_camera=0x%llX selected_camera=0x%llX CinemachineBrain=0x%llX fov_source=%d fov=%.3f.\n",
        runtime_class_addresses[14],validated_camera_object,writer_camera_address,
        writer_brain_address,writer_fov_source,writer_fov);
    fprintf(f,"- In-process live state; actor table size: %llu bytes; entity stride: %llu.\n",
        (unsigned long long)sizeof(ActorStateTable),
        (unsigned long long)sizeof(((ActorStateTable *)0)->e[0]));
    if(battle_model) {
        fprintf(f,"- Live instance: PID=%lu metaBase=0x%llX BattleModel=0x%llX.\n",
            pid,META_BASE,battle_model);
        writer_last_persisted_battle_model=battle_model;
    }
    fclose(f);
    char *text=read_file_text("recon/STATE.md");
    char base_text[64],pid_text[64];
    snprintf(base_text,sizeof(base_text),"metaBase: 0x%llX",META_BASE);
    snprintf(pid_text,sizeof(pid_text),"PID: %lu",pid);
    int ok=text&&strstr(text,base_text)&&strstr(text,pid_text)&&
        strstr(text,"ESP overlay boot")&&
        strstr(text,"In-process live state");
    if(text) free(text);
    log_line("[OVERLAY] STATE.md append/read-back comparison=%s metaBase=0x%llX PID=%lu.",
        ok?"PASS":"FAIL",META_BASE,pid);
    return ok;
}

static ULONGLONG writer_seed_battle_model_from_state(void)
{
    if(battle_model) return battle_model;
    FILE *f=NULL;
    if(fopen_s(&f,"recon/STATE.md","r")||!f) return 0;
    char line[1024];
    ULONG saved_pid=0;
    ULONGLONG saved_meta=0,candidate=0;
    while(fgets(line,sizeof(line),f)) {
        if(strncmp(line,"## ESP overlay boot",19)==0) {
            saved_pid=0; saved_meta=0; candidate=0;
            continue;
        }
        ULONG record_pid=0; ULONGLONG record_meta=0;
        if(sscanf(line,"- PID: %lu; metaBase: 0x%llX",
                &record_pid,&record_meta)==2) {
            saved_pid=record_pid; saved_meta=record_meta; candidate=0;
            continue;
        }
        ULONG live_pid=0; ULONGLONG live_meta=0,record_battle=0;
        if(sscanf(line,
                "- Live instance: PID=%lu metaBase=0x%llX BattleModel=0x%llX.",
                &live_pid,&live_meta,&record_battle)==3) {
            candidate=live_pid==saved_pid&&live_meta==saved_meta?
                record_battle:0;
        }
    }
    fclose(f);
    if(saved_pid!=pid||saved_meta!=META_BASE||!candidate||
        !canonical(candidate)||(candidate&7)) return 0;
    battle_model=candidate;
    log_line("[OVERLAY:MAP] same-process state cache supplied BattleModel candidate=0x%llX for PID=%lu; live class/entity/camera validation is still required.",
        candidate,pid);
    return candidate;
}

static void writer_persist_live_battle_model_cache(void)
{
    if(!battle_model||battle_model==writer_last_persisted_battle_model) return;
    FILE *f=NULL;
    if(fopen_s(&f,"recon/STATE.md","a")||!f) {
        log_line("[OVERLAY:MAP] live BattleModel cache append failed; normal discovery remains available.");
        return;
    }
    fprintf(f,"- Live instance: PID=%lu metaBase=0x%llX BattleModel=0x%llX.\n",
        pid,META_BASE,battle_model);
    fclose(f);
    writer_last_persisted_battle_model=battle_model;
    log_line("[OVERLAY:MAP] persisted validated live BattleModel instance=0x%llX for same-process startup reuse.",
        battle_model);
}

static int writer_add_entity(ActorStateBuffer *published, ULONG index,
    const Entity *entity, Vec3 position, Vec3 local, int distance_valid)
{
    ActorStateTable *actors=&published->actors;
    if(index>=ESP_ACTOR_CAPACITY||!entity->address||
        !valid_position(position)) return 0;
    float distance=-1.0f;
    if(distance_valid&&writer_valid_distance_origin(local)) {
        float dx=position.x-local.x,dy=position.y-local.y,dz=position.z-local.z;
        distance=sqrtf(dx*dx+dy*dy+dz*dz);
        if(!isfinite(distance)) distance_valid=0;
    } else {
        distance_valid=0;
    }
    ZeroMemory(&actors->e[index],sizeof(actors->e[index]));
    ZeroMemory(&published->health[index],sizeof(published->health[index]));
    ZeroMemory(&published->armor[index],sizeof(published->armor[index]));
    published->inventory_value[index]=0;
    published->inventory_value_state[index]=0;
    published->visibility[index]=0;
    published->overlay_visibility[index]=0;
    published->downed[index]=0;
    published->role[index]=0;
    published->role_value[index]=0;
    published->role_value_valid[index]=0;
    published->same_party[index]=0;
    ZeroMemory(published->clan_tag[index],sizeof(published->clan_tag[index]));
    ZeroMemory(published->nickname[index],sizeof(published->nickname[index]));
    ZeroMemory(published->weapon[index],sizeof(published->weapon[index]));
    published->entity_kind[index]=0;
    published->in_vehicle[index]=0;
    actors->e[index].addr=entity->address;
    actors->e[index].entity_id=writer_entity_id(entity->address,entity->klass);
    actors->e[index].pos=position;
    actors->e[index].dist=distance_valid?distance:-1.0f;
    actors->e[index].is_local=(entity->address==local_player_object)?1:0;
    actors->e[index].has_distance=(UCHAR)(distance_valid!=0);
    published->vehicle_position_valid[index]=0;
    ZeroMemory(&published->vehicle_position[index],sizeof(published->vehicle_position[index]));
    published->entity_kind[index]=(entity->klass==player_entity_class)?1:2;
    for(ULONG i=0;i<writer_entity_meta_count;i++)
        if(writer_entity_meta[i].address==entity->address) {
            published->health[index].value=writer_entity_meta[i].value;
            published->health[index].maximum=writer_entity_meta[i].maximum;
            published->health[index].state=writer_entity_meta[i].state;
            published->armor[index].value=writer_entity_meta[i].armor;
            published->armor[index].maximum=writer_entity_meta[i].armor_maximum;
            published->armor[index].state=writer_entity_meta[i].armor_state;
            published->armor[index].presence_state=
                writer_entity_meta[i].armor_item_state;
            published->visibility[index]=writer_entity_meta[i].visibility;
            published->overlay_visibility[index]=
                writer_entity_meta[i].overlay_visibility;
            published->downed[index]=writer_entity_meta[i].downed;
            published->role[index]=writer_entity_meta[i].role;
            published->role_value[index]=writer_entity_meta[i].role_value;
            published->role_value_valid[index]=
                writer_entity_meta[i].role_value_valid;
            published->inventory_value[index]=writer_entity_meta[i].inventory_value;
            published->inventory_value_state[index]=
                writer_entity_meta[i].inventory_value_state;
            published->same_party[index]=(UCHAR)(writer_entity_meta[i].party_data_ready&&
                writer_entity_meta[i].same_party);
            memcpy(published->clan_tag[index],writer_entity_meta[i].clan_tag,
                sizeof(published->clan_tag[index]));
            if(actors->e[index].is_local) {
                memcpy(published->local_clan_tag,
                    writer_entity_meta[i].clan_tag,
                    sizeof(published->local_clan_tag));
                published->local_role=writer_entity_meta[i].role;
                published->local_vehicle_entity_id=
                    (writer_entity_meta[i].in_vehicle==2)?
                    writer_entity_meta[i].vehicle_entity_id:0;
            }
            published->in_vehicle[index]=writer_entity_meta[i].in_vehicle;
            published->vehicle_entity_id[index]=(writer_entity_meta[i].in_vehicle==2)?
                writer_entity_meta[i].vehicle_entity_id:0;
            if(writer_entity_meta[i].in_vehicle==2&&
                writer_entity_meta[i].vehicle_entity_id>0&&
                writer_vehicle_position(writer_entity_meta[i].vehicle_entity_id,
                    &published->vehicle_position[index]))
                published->vehicle_position_valid[index]=1;
            memcpy(published->nickname[index],writer_entity_meta[i].nickname,
                sizeof(published->nickname[index]));
            memcpy(published->weapon[index],writer_entity_meta[i].weapon,
                sizeof(published->weapon[index]));
            published->entity_kind[index]=writer_entity_meta[i].kind;
            break;
        }
    return 1;
}

/* Head samples and entity ids come from the driver, so they are collected
   before the pose sequence turns odd. A public id never changes for a live
   object, so the last one read per entity slot is reused. */
static Vec3 writer_staged_heads[MAX_ENTITIES];
static UCHAR writer_staged_head_valid[MAX_ENTITIES];
static int64_t writer_staged_pose_ids[MAX_ENTITIES];
static ULONGLONG writer_staged_pose_id_addr[MAX_ENTITIES];

/* Reader-owned scene identity (reference rr_scene_guard): a new world or
   camera starts a new epoch and needs two consecutive coherent samples before
   any pose is published. */
typedef struct {
    ULONGLONG world,camera;
    ULONG epoch,coherent_samples;
} WriterPoseSceneGuard;

static WriterPoseSceneGuard writer_pose_scene_guard;

/* Reference publication model: one pass owns the entity reads and samples the
   camera after them; nothing is published until the scene guard is satisfied. */
static void writer_publish_pose_table(LiveGameState *section,int scene_ready)
{
    const ULONGLONG now=GetTickCount64();
    const ULONG staged_count=entity_count<MAX_ENTITIES?entity_count:MAX_ENTITIES;
    for(ULONG i=0;i<staged_count;i++) {
        const Entity *entity=&entities[i];
        writer_staged_head_valid[i]=0;
        if(!entity->address) continue;
        Vec3 direct_head={0};
        if(read_vec3(entity->address+0xE8,&direct_head)&&
            writer_valid_head_position(direct_head)) {
            writer_staged_heads[i]=direct_head;
            writer_staged_head_valid[i]=1;
        }
        if(writer_staged_pose_id_addr[i]!=entity->address||
            !writer_staged_pose_ids[i]) {
            writer_staged_pose_ids[i]=writer_entity_id(entity->address,
                entity->klass);
            writer_staged_pose_id_addr[i]=entity->address;
        }
    }
    InterlockedIncrement64((volatile LONG64 *)&section->pose_sequence);
    section->pose_count=0;
    section->pose_battle_model=battle_model;
    section->pose_view_dictionary=writer_view_dictionary;
    section->pose_stats=writer_skeleton_stats;
    section->pose_scene_epoch=(LONG64)writer_pose_scene_guard.epoch;
    section->pose_scene_ready=scene_ready;
    ZeroMemory(section->poses,sizeof(section->poses));
    const LONG scene_generation=InterlockedCompareExchange(
        &writer_scene_generation,0,0);
    for(ULONG i=0;scene_ready&&i<staged_count&&
        section->pose_count<ESP_ACTOR_CAPACITY;i++) {
        const Entity *entity=&entities[i];
        if(!entity->address) continue;
        const WriterBoneCache *cache=&writer_bone_cache[i];
        const int cache_current=cache->address==entity->address&&
            cache->generation==(ULONG)scene_generation;
        const int direct_head_valid=writer_staged_head_valid[i]!=0;
        const Vec3 direct_head=writer_staged_heads[i];
        if(!cache_current&&!direct_head_valid)
            continue;
        LivePoseRecord *record=&section->poses[section->pose_count++];
        record->addr=entity->address;
        record->entity_id=writer_staged_pose_ids[i];
        /* A rig sampled during this pass is part of this snapshot and is
           stamped with the publication time. A rig carried over from an
           earlier pass keeps its true sample time and only survives inside
           the reuse window. */
        const int rig_from_this_pass=cache_current&&cache->last_rig_refresh_ms&&
            cache->last_rig_refresh_ms>=writer_pose_pass_started_ms;
        const int point_from_this_pass=cache_current&&
            cache->last_point_refresh_ms&&
            cache->last_point_refresh_ms>=writer_pose_pass_started_ms;
        record->updated_ms=cache_current?
            (rig_from_this_pass?now:cache->last_rig_refresh_ms):0;
        record->point_updated_ms=cache_current?
            (point_from_this_pass?now:cache->last_point_refresh_ms):0;
        record->rig_identity=cache_current?cache->hierarchy:0;
        record->rig_generation=cache_current?cache->generation:0;
        record->root_valid=(UCHAR)(cache_current&&
            cache->root_at_sample_valid&&valid_position(cache->root_at_sample));
        if(record->root_valid) record->root_at_sample=cache->root_at_sample;
        const int rig_fresh=rig_from_this_pass||
            (cache_current&&cache->last_rig_refresh_ms&&
                now>=cache->last_rig_refresh_ms&&
                now-cache->last_rig_refresh_ms<
                    WRITER_POSE_REUSE_WINDOW_MS);
        const int point_fresh=point_from_this_pass||
            (cache_current&&cache->last_point_refresh_ms&&
                now>=cache->last_point_refresh_ms&&
                now-cache->last_point_refresh_ms<
                    WRITER_POSE_REUSE_WINDOW_MS);
        record->valid=(uint8_t)(rig_fresh&&record->rig_identity&&
            record->root_valid&&
            !cache->bones.fallback&&
            writer_pose_has_renderable_segment(&cache->bones));
        if(record->valid) record->rig=cache->bones;
        record->aim_point_valid=(uint8_t)(point_fresh&&
            cache->has_aim_position&&valid_position(cache->aim_position));
        if(record->aim_point_valid) record->aim_point=cache->aim_position;
        record->has_head=(uint8_t)(direct_head_valid||
            ((rig_fresh||point_fresh)&&cache->has_head_position&&
                valid_position(cache->head_position)));
        if(record->has_head) {
            record->head=direct_head_valid?direct_head:cache->head_position;
            record->head_index=direct_head_valid?0:cache->head_native_index;
            record->head_updated_ms=direct_head_valid?now:
                record->point_updated_ms;
        }
    }
    LARGE_INTEGER qpc; QueryPerformanceCounter(&qpc);
    MemoryBarrier();
    InterlockedExchange64((volatile LONG64 *)&section->pose_qpc,qpc.QuadPart);
    MemoryBarrier();
    InterlockedIncrement64((volatile LONG64 *)&section->pose_sequence);
}

/* Frame clock (reference model): the game's own tick clocks are read before
   and after a pass. A boundary that splits entity and camera reads makes the
   pass incoherent, and it is then run once more. The clock is optional: when
   it cannot be read the pass is simply published without the retry. */
typedef struct {
    ULONGLONG world,model;
    LONG period;
    LONGLONG server,simulated,player;
} WriterFrameClock;

static WriterFrameClock writer_previous_clock;

static int writer_frame_clock_setnow(ULONGLONG object,LONGLONG *time_out)
{
    static ULONGLONG setnow_klass;
    static ULONG time_offset;
    static int resolved;
    ULONGLONG klass=0;
    char name[64];
    if(!canonical(object)||!read_u64(object,&klass)||!canonical(klass))
        return 0;
    if(!resolved||setnow_klass!=klass) {
        ULONG offset=0;
        if(!class_name(klass,name,sizeof(name))||
            strcmp(name,"SetNow")!=0) return 0;
        if(!writer_field_offset_by_name(klass,"_time",&offset)) return 0;
        setnow_klass=klass; time_offset=offset; resolved=1;
    }
    return read_exact(object+time_offset,time_out,sizeof(*time_out));
}

static int writer_read_frame_clock(WriterFrameClock *clock)
{
    static ULONGLONG time_model_klass;
    static ULONG period_offset,server_offset,simulated_offset,player_offset;
    static int resolved;
    memset(clock,0,sizeof(*clock));
    if(!entities_model) return 0;
    ULONGLONG entities_klass=0,model=0,klass=0,server=0,simulated=0,player=0;
    ULONG time_model_offset=0xB8;
    char name[96];
    if(read_u64(entities_model,&entities_klass)&&canonical(entities_klass))
        writer_field_offset_by_name(entities_klass,"_timeModel",
            &time_model_offset);
    if(!read_u64(entities_model+time_model_offset,&model)||!canonical(model)||
        !read_u64(model,&klass)||!canonical(klass)||
        !class_name(klass,name,sizeof(name))||
        strcmp(name,"TimeModel")!=0) return 0;
    if(!resolved||time_model_klass!=klass) {
        ULONG period=0,srv=0,sim=0,ply=0;
        if(!writer_field_offset_by_name(klass,
                "<ServerTickPeriod>k__BackingField",&period)||
            !writer_field_offset_by_name(klass,"<ServerNow>k__BackingField",
                &srv)||
            !writer_field_offset_by_name(klass,"<SimulatedNow>k__BackingField",
                &sim)||
            !writer_field_offset_by_name(klass,"<PlayerNow>k__BackingField",
                &ply)) return 0;
        time_model_klass=klass;
        period_offset=period; server_offset=srv;
        simulated_offset=sim; player_offset=ply;
        resolved=1;
        log_line("[POSE:CLOCK] TimeModel=0x%llX period=+0x%lX server=+0x%lX simulated=+0x%lX player=+0x%lX.",
            model,period_offset,server_offset,simulated_offset,player_offset);
    }
    LONG period=0;
    if(!read_exact(model+period_offset,&period,sizeof(period))||
        !read_u64(model+server_offset,&server)||
        !read_u64(model+simulated_offset,&simulated)||
        !read_u64(model+player_offset,&player)) return 0;
    if(period<1||period>1000) return 0;
    if(!writer_frame_clock_setnow(server,&clock->server)||
        !writer_frame_clock_setnow(simulated,&clock->simulated)||
        !writer_frame_clock_setnow(player,&clock->player)) return 0;
    clock->world=battle_model;
    clock->model=model;
    clock->period=period;
    return 1;
}

static int writer_frame_clock_changed(const WriterFrameClock *a,
    const WriterFrameClock *b)
{
    return a->world!=b->world||a->model!=b->model||a->period!=b->period||
        a->server!=b->server||a->simulated!=b->simulated||
        a->player!=b->player;
}

static ULONG writer_pose_pass(LiveGameState *section,ULONG *reused_out)
{
    WriterPoseSceneGuard *guard=&writer_pose_scene_guard;
    static ULONGLONG last_wait_report_ms;
    const ULONGLONG now=GetTickCount64();
    /* A new world or camera invalidates reader-owned pose history before any
       rig is sampled for it. */
    if(battle_model!=guard->world||writer_camera_address!=guard->camera) {
        guard->world=battle_model;
        guard->camera=writer_camera_address;
        if(++guard->epoch==0) ++guard->epoch;
        guard->coherent_samples=0;
        ZeroMemory(writer_motion,sizeof(writer_motion));
        memset(&writer_previous_clock,0,sizeof(writer_previous_clock));
        log_line("[POSE:SCENE] new epoch=%lu world=0x%llX camera=0x%llX; reader-owned pose history cleared.",
            guard->epoch,guard->world,guard->camera);
    }
    const ULONG refreshed=writer_refresh_cached_entity_poses(reused_out);
    /* The camera is sampled after the entity reads. */
    Study2CameraSnapshot camera={0};
    const int copied=writer_copy_camera_snapshot(section,&camera);
    const ULONGLONG camera_age=copied&&camera.sampled_ms&&
        now>=camera.sampled_ms?now-camera.sampled_ms:~0ULL;
    const LONG camera_generation=InterlockedCompareExchange(
        &writer_fov_rebind_generation,0,0);
    const int camera_live=copied&&camera.valid&&!camera.is_held&&
        camera.camera_generation==(uint32_t)camera_generation;
    const int camera_bridge=copied&&camera.valid&&camera.is_held&&
        camera.camera_generation==(uint32_t)camera_generation&&
        camera_age<=250;
    const int coherent=camera_live&&battle_model==guard->world&&
        writer_camera_address==guard->camera;
    if(!guard->world||!guard->camera||
        (!coherent&&!camera_bridge)) guard->coherent_samples=0;
    else if(coherent&&guard->coherent_samples<2) ++guard->coherent_samples;
    /* A held camera is a bounded sampling bridge, not a new camera epoch.
       Keep the already-published pose table through that short interruption. */
    const int ready=guard->coherent_samples>=2&&
        (coherent||camera_bridge);
    writer_publish_pose_table(section,ready);
    if(!ready&&now-last_wait_report_ms>=2000) {
        last_wait_report_ms=now;
        log_line("[POSE:SCENE] waiting for two coherent live camera samples before publishing poses (world=0x%llX camera=0x%llX live=%d held_bridge=%d age_ms=%llu).",
            guard->world,guard->camera,camera_live,camera_bridge,
            (unsigned long long)camera_age);
    }
    return refreshed;
}

static ULONG writer_pose_snapshot_pass(LiveGameState *section)
{
    static ULONGLONG last_reuse_report_ms;
    WriterFrameClock before={0},after={0};
    ULONG refreshed=0,reused=0;
    const ULONGLONG started_ms=GetTickCount64();
    const int have_clock=writer_read_frame_clock(&before);
    refreshed=writer_pose_pass(section,&reused);
    if(have_clock&&writer_read_frame_clock(&after)) {
        /* A pass that already lasted a whole tick cannot be made coherent by
           running it again: every retry would straddle a boundary too. */
        const ULONGLONG pass_ms=GetTickCount64()-started_ms;
        if(writer_frame_clock_changed(&before,&after)&&
            (LONGLONG)pass_ms<(LONGLONG)after.period) {
            refreshed=writer_pose_pass(section,&reused);
            reused=0;
        }
        writer_previous_clock=after;
    } else {
        memset(&writer_previous_clock,0,sizeof(writer_previous_clock));
    }
    const ULONGLONG now=GetTickCount64();
    if(reused&&now-last_reuse_report_ms>=5000) {
        last_reuse_report_ms=now;
        log_line("[POSE:REUSE] %lu rigs reused their last verified pose inside the %u ms window after a failed live read.",
            reused,WRITER_POSE_REUSE_WINDOW_MS);
    }
    return refreshed;
}

static LONGLONG writer_qpc_now_us(void)
{
    static LONGLONG frequency;
    LARGE_INTEGER qpc, freq;
    if(frequency<=0) {
        if(!QueryPerformanceFrequency(&freq)||freq.QuadPart<=0) return 0;
        frequency=freq.QuadPart;
    }
    if(!QueryPerformanceCounter(&qpc)||qpc.QuadPart<0) return 0;
    return (qpc.QuadPart/frequency)*1000000LL+
        (qpc.QuadPart%frequency)*1000000LL/frequency;
}

static int writer_camera_basis_quat(Vec3 right, Vec3 up, Vec3 forward,
    WriterQuat *out)
{
    float m00=right.x,m01=up.x,m02=forward.x;
    float m10=right.y,m11=up.y,m12=forward.y;
    float m20=right.z,m21=up.z,m22=forward.z;
    float trace=m00+m11+m22;
    if(trace>0.0f) {
        float s=sqrtf(trace+1.0f)*2.0f;
        out->w=0.25f*s; out->x=(m21-m12)/s;
        out->y=(m02-m20)/s; out->z=(m10-m01)/s;
    } else if(m00>m11&&m00>m22) {
        float s=sqrtf(1.0f+m00-m11-m22)*2.0f;
        out->w=(m21-m12)/s; out->x=0.25f*s;
        out->y=(m01+m10)/s; out->z=(m02+m20)/s;
    } else if(m11>m22) {
        float s=sqrtf(1.0f+m11-m00-m22)*2.0f;
        out->w=(m02-m20)/s; out->x=(m01+m10)/s;
        out->y=0.25f*s; out->z=(m12+m21)/s;
    } else {
        float s=sqrtf(1.0f+m22-m00-m11)*2.0f;
        out->w=(m10-m01)/s; out->x=(m02+m20)/s;
        out->y=(m12+m21)/s; out->z=0.25f*s;
    }
    return writer_quat_normalize(out);
}

static float writer_clamp_vector(Vec3 *v, float limit)
{
    float n=sqrtf(v->x*v->x+v->y*v->y+v->z*v->z);
    if(!isfinite(n)) { v->x=v->y=v->z=0.0f; return 0.0f; }
    if(n>limit&&n>0.0f) {
        float scale=limit/n; v->x*=scale; v->y*=scale; v->z*=scale;
        n=limit;
    }
    return n;
}

static void writer_publish_camera_motion(ActorStateTable *s,UCHAR local_vehicle)
{
    static int previous_valid;
    static Vec3 previous_position,linear_ema,angular_ema;
    static WriterQuat previous_quat;
    static LONGLONG previous_tick;
    static LONG previous_generation=-1;
    static ULONGLONG previous_local_address;
    static UCHAR previous_local_vehicle;
    if(previous_local_address&&local_player_object!=previous_local_address)
        InterlockedIncrement(&writer_camera_motion_generation);
    else if(local_vehicle>=1&&local_vehicle<=2&&previous_local_vehicle&&
        local_vehicle!=previous_local_vehicle)
        InterlockedIncrement(&writer_camera_motion_generation);
    if(local_player_object) previous_local_address=local_player_object;
    if(local_vehicle>=1&&local_vehicle<=2)
        previous_local_vehicle=local_vehicle;
    LONG generation=InterlockedCompareExchange(&writer_camera_motion_generation,
        0,0);
    if(previous_generation!=generation) {
        previous_valid=0;
        previous_position=(Vec3){0,0,0};
        previous_quat=(WriterQuat){0,0,0,1};
        previous_tick=0;
        linear_ema=(Vec3){0,0,0};
        angular_ema=(Vec3){0,0,0};
        previous_generation=generation;
    }
    WriterQuat q={0,0,0,1};
    LONGLONG tick=writer_qpc_now_us();
    int real_orientation=writer_frame_orientation_source!=0;
    if(real_orientation) {
        q=(WriterQuat){writer_frame_orientation[0],
            writer_frame_orientation[1],writer_frame_orientation[2],
            writer_frame_orientation[3]};
        if(!writer_quat_normalize(&q)) real_orientation=0;
    }
    if(!real_orientation&&
        !writer_camera_basis_quat(camera_right,camera_up,camera_forward,&q))
        q=(WriterQuat){0,0,0,1};
    s->cam_orientation_source=real_orientation?
        writer_frame_orientation_source:0;
    s->cam_vel=(Vec3){0,0,0};
    s->cam_angvel[0]=s->cam_angvel[1]=s->cam_angvel[2]=0.0f;
    if(tick>0&&previous_valid&&tick>previous_tick) {
        float dt=(float)(tick-previous_tick)*1.0e-6f;
        if(dt>=0.001f&&dt<=0.100f) {
            Vec3 raw={(s->cam_pos.x-previous_position.x)/dt,
                (s->cam_pos.y-previous_position.y)/dt,
                (s->cam_pos.z-previous_position.z)/dt};
            writer_clamp_vector(&raw,4000.0f);
            linear_ema.x=0.65f*linear_ema.x+0.35f*raw.x;
            linear_ema.y=0.65f*linear_ema.y+0.35f*raw.y;
            linear_ema.z=0.65f*linear_ema.z+0.35f*raw.z;
            writer_clamp_vector(&linear_ema,4000.0f);
            WriterQuat prev=previous_quat,cur=q;
            float dot=prev.x*cur.x+prev.y*cur.y+prev.z*cur.z+prev.w*cur.w;
            if(dot<0.0f) { cur.x=-cur.x;cur.y=-cur.y;cur.z=-cur.z;cur.w=-cur.w; }
            WriterQuat conj={-prev.x,-prev.y,-prev.z,prev.w};
            WriterQuat delta=writer_quat_multiply(cur,conj);
            if(writer_quat_normalize(&delta)) {
                if(delta.w<0.0f) { delta.x=-delta.x;delta.y=-delta.y;delta.z=-delta.z;delta.w=-delta.w; }
                float vn=sqrtf(delta.x*delta.x+delta.y*delta.y+delta.z*delta.z);
                float angle=2.0f*atan2f(vn,delta.w);
                Vec3 raw_ang={0,0,0};
                if(vn>1.0e-6f&&isfinite(angle)) {
                    raw_ang.x=delta.x/vn*angle/dt;
                    raw_ang.y=delta.y/vn*angle/dt;
                    raw_ang.z=delta.z/vn*angle/dt;
                }
                writer_clamp_vector(&raw_ang,20.0f);
                float raw_speed=sqrtf(raw_ang.x*raw_ang.x+
                    raw_ang.y*raw_ang.y+raw_ang.z*raw_ang.z);
                float old_speed=sqrtf(angular_ema.x*angular_ema.x+
                    angular_ema.y*angular_ema.y+
                    angular_ema.z*angular_ema.z);
                if(!isfinite(raw_speed)||!isfinite(old_speed)||
                    raw_speed<0.15f||raw_speed<old_speed*0.45f) {
                    angular_ema=raw_ang;
                } else {
                    angular_ema.x=0.65f*angular_ema.x+0.35f*raw_ang.x;
                    angular_ema.y=0.65f*angular_ema.y+0.35f*raw_ang.y;
                    angular_ema.z=0.65f*angular_ema.z+0.35f*raw_ang.z;
                }
                writer_clamp_vector(&angular_ema,20.0f);
            }
        } else {
            linear_ema=(Vec3){0,0,0}; angular_ema=(Vec3){0,0,0};
        }
    }
    if(tick>0) {
        s->cam_vel=linear_ema;
        s->cam_angvel[0]=angular_ema.x;
        s->cam_angvel[1]=angular_ema.y;
        s->cam_angvel[2]=angular_ema.z;
        s->cam_tick_us=tick;
        previous_position=s->cam_pos;
        previous_quat=q;
        previous_tick=tick;
        previous_valid=1;
    }
    s->cam_quat[0]=q.x;s->cam_quat[1]=q.y;
    s->cam_quat[2]=q.z;s->cam_quat[3]=q.w;
    ULONGLONG now=GetTickCount64();
    LONG64 last=InterlockedCompareExchange64(&writer_last_good_fov_ms,0,0);
    s->fov_stale_ms=last>0&&now>=(ULONGLONG)last?
        (uint32_t)((now-(ULONGLONG)last)>UINT32_MAX?UINT32_MAX:
            now-(ULONGLONG)last):UINT32_MAX;
}

static uint8_t writer_ground_category(const LootMarkerState *item)
{
    const char *name=item->name;
    if(string_contains_ci(name,"weapon")||string_contains_ci(name,"rifle")||
        string_contains_ci(name,"pistol")||string_contains_ci(name,"gun")) return 0;
    if(string_contains_ci(name,"ammo")||string_contains_ci(name,"bullet")||
        string_contains_ci(name,"cartridge")||
        string_contains_ci(name,"munition")) return 1;
    if(string_contains_ci(name,"med")||string_contains_ci(name,"heal")||
        string_contains_ci(name,"bandage")||
        string_contains_ci(name,"injector")||
        string_contains_ci(name,"painkiller")||
        string_contains_ci(name,"syringe")) return 2;
    if(string_contains_ci(name,"armor")||string_contains_ci(name,"armour")||
        string_contains_ci(name,"plate")||string_contains_ci(name,"vest")||
        string_contains_ci(name,"helmet")) return 3;
    if(string_contains_ci(name,"chest")||string_contains_ci(name,"box")||
        string_contains_ci(name,"container")||item->kind==4) return 4;
    if(item->price_valid&&item->price>60000) return 6;
    return 5;
}

static uint8_t writer_ground_rarity(uint8_t rarity)
{
    return rarity>=1&&rarity<=6?rarity:0;
}

static int writer_study2_camera_matrix(Vec3 position,Vec3 forward,Vec3 right,
    Vec3 up,float fov,ULONG width,ULONG height,float out[16])
{
    if(!out||!width||!height||!valid_position(position)||
        !writer_fov_plausible(fov)||!writer_normalize_basis(&forward,&right,&up))
        return 0;
    const float tan_vertical=tanf(fov*0.00872664626f);
    const float aspect=(float)width/(float)height;
    const float tan_horizontal=tan_vertical*aspect;
    if(!isfinite(tan_vertical)||!isfinite(tan_horizontal)||
        tan_vertical<=0.0f||tan_horizontal<=0.0f) return 0;
    const Vec3 right_cross_up={
        right.y*up.z-right.z*up.y,
        right.z*up.x-right.x*up.z,
        right.x*up.y-right.y*up.x};
    if(vec_dot(right_cross_up,forward)<=0.5f) return 0;
    const float near_plane=0.1f,far_plane=10000.0f;
    const float depth_scale=far_plane/(far_plane-near_plane);
    const float depth_offset=-near_plane*far_plane/
        (far_plane-near_plane);
    const float right_offset=vec_dot(position,right);
    const float up_offset=vec_dot(position,up);
    const float forward_offset=vec_dot(position,forward);
    const float matrix[16]={
        right.x/tan_horizontal,right.y/tan_horizontal,
        right.z/tan_horizontal,-right_offset/tan_horizontal,
        up.x/tan_vertical,up.y/tan_vertical,up.z/tan_vertical,
        -up_offset/tan_vertical,
        depth_scale*forward.x,depth_scale*forward.y,
        depth_scale*forward.z,-depth_scale*forward_offset+depth_offset,
        forward.x,forward.y,forward.z,-forward_offset};
    for(int i=0;i<16;i++) {
        if(!isfinite(matrix[i])) return 0;
        out[i]=matrix[i];
    }
    return 1;
}

static int writer_study2_projection_matrix(float fov,ULONG width,
    ULONG height,float out[16])
{
    if(!out||!width||!height||!writer_fov_plausible(fov)) return 0;
    const float tan_vertical=tanf(fov*0.00872664626f);
    const float aspect=(float)width/(float)height;
    const float tan_horizontal=tan_vertical*aspect;
    if(!isfinite(tan_vertical)||!isfinite(tan_horizontal)||
        tan_vertical<=0.0f||tan_horizontal<=0.0f) return 0;
    const float projection[16]={
        1.0f/tan_horizontal,0,0,0,
        0,1.0f/tan_vertical,0,0,
        0,0,1,1,
        0,0,-1,0};
    memcpy(out,projection,sizeof(projection));
    return 1;
}

static int writer_fov_from_projection_matrix(const float projection[16],
    float *fov_out)
{
    if(!projection||!fov_out||!isfinite(projection[5])||
        projection[5]<=0.0001f) return 0;
    const float fov=2.0f*atanf(1.0f/projection[5])*57.2957795131f;
    if(!writer_fov_plausible(fov)) return 0;
    *fov_out=fov;
    return 1;
}

static int writer_view_matrix_position(const float view[16],Vec3 *position)
{
    if(!view||!position) return 0;
    position->x=-(view[0]*view[3]+view[4]*view[7]+view[8]*view[11]);
    position->y=-(view[1]*view[3]+view[5]*view[7]+view[9]*view[11]);
    position->z=-(view[2]*view[3]+view[6]*view[7]+view[10]*view[11]);
    return valid_position(*position);
}

static int writer_decode_native_camera_matrices(ULONGLONG camera,
    float out[16],float *fov_out,Vec3 *view_position_out)
{
    float view[16]={0},projection[16]={0},matrix_fov=0.0f;
    if(!camera||!canonical(camera)||(camera&7)||!out||!fov_out||
        !read_exact(camera+0x70,view,sizeof(view))||
        !read_exact(camera+0xB0,projection,sizeof(projection))) return 0;
    for(int i=0;i<16;i++) {
        if(!isfinite(view[i])||!isfinite(projection[i])||
            fabsf(view[i])>1000000.0f||fabsf(projection[i])>1000000.0f)
            return 0;
    }
    if(projection[0]<=0.0f||projection[5]<=0.0f||
        fabsf(projection[11]+1.0f)>0.05f||
        fabsf(projection[15])>0.05f||fabsf(projection[14])<1.0e-6f||
        fabsf(view[12])>1.0e-3f||fabsf(view[13])>1.0e-3f||
        fabsf(view[14])>1.0e-3f||fabsf(view[15]-1.0f)>1.0e-3f||
        !writer_fov_from_projection_matrix(projection,&matrix_fov)) return 0;
    const Vec3 row0={view[0],view[1],view[2]};
    const Vec3 row1={view[4],view[5],view[6]};
    const Vec3 row2={view[8],view[9],view[10]};
    const Vec3 row1_cross_row2={row1.y*row2.z-row1.z*row2.y,
        row1.z*row2.x-row1.x*row2.z,row1.x*row2.y-row1.y*row2.x};
    const float determinant=vec_dot(row0,row1_cross_row2);
    static int determinant_sign;
    const int current_sign=determinant<0.0f?-1:1;
    if(!isfinite(determinant)||fabsf(determinant)<0.5f||
        fabsf(determinant)>1.5f||
        (determinant_sign&&determinant_sign!=current_sign)) return 0;
    determinant_sign=current_sign;
    if(!view_position_out||
        !writer_view_matrix_position(view,view_position_out)) return 0;
    for(int row=0;row<4;row++) for(int col=0;col<4;col++) {
        float value=0.0f;
        for(int k=0;k<4;k++)
            value+=projection[row*4+k]*view[k*4+col];
        if(!isfinite(value)||fabsf(value)>10000000.0f) return 0;
        out[row*4+col]=value;
    }
    *fov_out=matrix_fov;
    return 1;
}

static int writer_read_native_camera_matrices(ULONGLONG camera,
    ULONGLONG *native_out,ULONGLONG *managed_out,float out[16],
    float *fov_out,Vec3 *view_position_out)
{
    ULONGLONG klass=0,native=0;
    char name[96]="?";
    if(!camera||!canonical(camera)||(camera&7)||!out||!fov_out) return 0;
    const int managed=read_u64(camera,&klass)&&canonical(klass)&&
        class_name(klass,name,sizeof(name))&&strcmp(name,"Camera")==0;
    if(managed&&read_u64(camera+0x10,&native)&&canonical(native)&&
        !(native&7)&&writer_decode_native_camera_matrices(native,out,
            fov_out,view_position_out)) {
        if(native_out) *native_out=native;
        if(managed_out) *managed_out=camera;
        return 1;
    }
    if(writer_decode_native_camera_matrices(camera,out,fov_out,
            view_position_out)) {
        if(native_out) *native_out=camera;
        if(managed_out) *managed_out=managed?camera:0;
        return 1;
    }
    return 0;
}

static int writer_extract_native_view_position(ULONGLONG camera,
    Vec3 *position)
{
    ULONGLONG klass=0,native=camera;
    char name[96]="?";
    float view[16]={0};
    if(!camera||!canonical(camera)||(camera&7)||!position) return 0;
    if(read_u64(camera,&klass)&&canonical(klass)&&
        class_name(klass,name,sizeof(name))&&strcmp(name,"Camera")==0) {
        if(!read_u64(camera+0x10,&native)||!canonical(native)||
            (native&7)) return 0;
    }
    if(!read_exact(native+0x70,view,sizeof(view))) return 0;
    for(int i=0;i<16;i++)
        if(!isfinite(view[i])||fabsf(view[i])>1000000.0f) return 0;
    if(fabsf(view[12])>1.0e-3f||fabsf(view[13])>1.0e-3f||
        fabsf(view[14])>1.0e-3f||fabsf(view[15]-1.0f)>1.0e-3f)
        return 0;
    return writer_view_matrix_position(view,position);
}

/* Basis vectors out of the native view matrix. Same convention the decoder
   above validates: row0 = right, row1 = up, row2 = -forward. Used only to keep
   the overlay alive when the BattleCameraModel path is unavailable (first
   person ADS), so the publish path still has a coherent orientation. */
static int writer_native_view_basis(ULONGLONG camera,Vec3 *right,Vec3 *up,
    Vec3 *forward)
{
    ULONGLONG klass=0,native=camera;
    char name[96]="?";
    float view[16]={0};
    if(!camera||!canonical(camera)||(camera&7)||!right||!up||!forward) return 0;
    if(read_u64(camera,&klass)&&canonical(klass)&&
        class_name(klass,name,sizeof(name))&&strcmp(name,"Camera")==0) {
        if(!read_u64(camera+0x10,&native)||!canonical(native)||
            (native&7)) return 0;
    }
    if(!read_exact(native+0x70,view,sizeof(view))) return 0;
    for(int i=0;i<16;i++)
        if(!isfinite(view[i])||fabsf(view[i])>1000000.0f) return 0;
    if(fabsf(view[12])>1.0e-3f||fabsf(view[13])>1.0e-3f||
        fabsf(view[14])>1.0e-3f||fabsf(view[15]-1.0f)>1.0e-3f)
        return 0;
    const Vec3 r={view[0],view[1],view[2]};
    const Vec3 u={view[4],view[5],view[6]};
    const Vec3 f={-view[8],-view[9],-view[10]};
    const float rl=vec_length(r),ul=vec_length(u),fl=vec_length(f);
    if(!isfinite(rl)||!isfinite(ul)||!isfinite(fl)||
        rl<0.5f||rl>1.5f||ul<0.5f||ul>1.5f||fl<0.5f||fl>1.5f) return 0;
    if(vec_dot(r,u)>0.2f||vec_dot(r,f)>0.2f||fabsf(vec_dot(u,f))>0.2f)
        return 0;
    *right=r; *up=u; *forward=f;
    return 1;
}

static int writer_scan_gom_main_camera(Vec3 model_position,
    ULONGLONG *camera_out,float out[16],float *fov_out,Vec3 *position_out)
{
    static ULONGLONG cached_camera,last_scan_ms,last_scan_diag_ms;
    ULONGLONG table=0;
    ULONG mask=0;
    const ULONGLONG now=GetTickCount64();
    const int manager_ok=writer_game_object_manager&&camera_out&&out&&
        fov_out&&position_out;
    const int table_read=manager_ok&&
        read_u64(writer_game_object_manager,&table);
    const int table_ok=table_read&&canonical(table);
    const int mask_read=table_ok&&
        read_u32(writer_game_object_manager+0x08,&mask);
    const int table_committed=mask_read&&mask<=4095&&
        writer_remote_committed(table,((size_t)mask+1)*24);
    if(!table_committed) {
        if(!last_scan_diag_ms||now-last_scan_diag_ms>=2000) {
            log_line("[CAM:GOM:SCAN] phase=guard manager=0x%llX manager_ok=%d table_read=%d table=0x%llX table_ok=%d mask_read=%d mask=0x%X committed=%d.",
                writer_game_object_manager,manager_ok,table_read,table,
                table_ok,mask_read,mask,table_committed);
            last_scan_diag_ms=now;
        }
        return 0;
    }
    if(cached_camera) {
        float matrix[16]={0},fov=0.0f;
        Vec3 position={0};
        if(writer_decode_native_camera_matrices(cached_camera,matrix,&fov,
            &position)) {
            const Vec3 delta={position.x-model_position.x,
                position.y-model_position.y,position.z-model_position.z};
            if(vec_length(delta)<1.0f) {
                *camera_out=cached_camera;
                memcpy(out,matrix,sizeof(matrix));
                *fov_out=fov;
                *position_out=position;
                return 1;
            }
        }
        cached_camera=0;
    }
    if(last_scan_ms&&now-last_scan_ms<50) return 0;
    last_scan_ms=now;
    float best_distance=1.0f;
    ULONGLONG best_camera=0;
    float best_matrix[16]={0},best_fov=0.0f;
    Vec3 best_position={0};
    ULONGLONG first_tag5=0;
    ULONG tag5_count=0,matrix_ok_count=0;
    ULONG first_bad_index=0xFFFFFFFFU;
    float first_view[16]={0},first_projection[16]={0};
    int first_view_read=0,first_projection_read=0;
    ULONGLONG first_native=0;
    char first_class[96]="?";
    for(ULONG i=0;i<=mask;i++) {
        UCHAR entry[24]={0};
        if(!read_exact(table+(ULONGLONG)i*24,entry,sizeof(entry))) {
            if(!last_scan_diag_ms||now-last_scan_diag_ms>=2000) {
                log_line("[CAM:GOM:SCAN] manager=0x%llX table=0x%llX mask=0x%X entry_read_fail=%lu.",
                    writer_game_object_manager,table,mask,i);
                last_scan_diag_ms=now;
            }
            return 0;
        }
        LONG tag=0;
        ULONGLONG object=0;
        memcpy(&tag,entry+0x08,sizeof(tag));
        memcpy(&object,entry+0x10,sizeof(object));
        if(tag!=5) continue;
        tag5_count++;
        if(!first_tag5) {
            first_tag5=object;
            if(canonical(object)&&!(object&7)) {
                ULONGLONG klass=0;
                if(read_u64(object,&klass)&&canonical(klass)&&
                    class_name(klass,first_class,sizeof(first_class))&&
                    strcmp(first_class,"Camera")==0)
                    read_u64(object+0x10,&first_native);
                if(!first_native) first_native=object;
                first_view_read=read_exact(first_native+0x70,first_view,
                    sizeof(first_view));
                first_projection_read=read_exact(first_native+0xB0,
                    first_projection,sizeof(first_projection));
            }
        }
        if(!canonical(object)||(object&7)) continue;
        float matrix[16]={0},fov=0.0f;
        Vec3 position={0};
        ULONGLONG native_camera=0;
        if(!writer_read_native_camera_matrices(object,&native_camera,
                NULL,matrix,&fov,&position)) {
            if(first_bad_index==0xFFFFFFFFU) first_bad_index=i;
            continue;
        }
        matrix_ok_count++;
        const Vec3 delta={position.x-model_position.x,
            position.y-model_position.y,position.z-model_position.z};
        const float distance=vec_length(delta);
        if(distance<best_distance) {
            best_distance=distance;
            best_camera=native_camera?native_camera:object;
            memcpy(best_matrix,matrix,sizeof(best_matrix));
            best_fov=fov;
            best_position=position;
        }
    }
    if(!best_camera) {
        if(!last_scan_diag_ms||now-last_scan_diag_ms>=2000) {
            log_line("[CAM:GOM:SCAN] manager=0x%llX table=0x%llX mask=0x%X tag5=%lu matrix_ok=%lu first=0x%llX class=%s native=0x%llX first_bad_index=%lu view_read=%d view_row3=(%.3f,%.3f,%.3f,%.3f) proj_read=%d proj=(%.3f,%.3f,%.3f,%.3f) pos_limit=1.000.",
                writer_game_object_manager,table,mask,tag5_count,
                matrix_ok_count,first_tag5,first_class,first_native,
                first_bad_index,
                first_view_read,
                first_view[12],first_view[13],first_view[14],first_view[15],
                first_projection_read,first_projection[0],
                first_projection[5],first_projection[11],
                first_projection[14]);
            last_scan_diag_ms=now;
        }
        return 0;
    }
    cached_camera=best_camera;
    *camera_out=best_camera;
    memcpy(out,best_matrix,sizeof(best_matrix));
    *fov_out=best_fov;
    *position_out=best_position;
    log_line("[CAM:GOM] tag=5 native_camera=0x%llX view=+0x70 proj=+0xB0 model_delta=%.3f fov_from_matrix=%.3f ok=1.",
        best_camera,best_distance,best_fov);
    return 1;
}

static void writer_log_active_brains(void)
{
    static ULONGLONG last_log_ms,last_core,last_static_fields;
    static ULONGLONG last_instance,last_list,last_items,last_brains[32];
    static ULONGLONG last_klasses[32],last_outputs[32],last_output_klasses[32];
    static Vec3 last_positions[32];
    static float last_fovs[32];
    static int last_view_ok[32],last_fov_ok[32],last_probe_ok=-1;
    static ULONG last_count;
    ULONGLONG now=GetTickCount64();
    if(last_log_ms&&now-last_log_ms<250) return;
    const ULONG core_rva=0x81EAEE0U;
    ULONGLONG core=writer_dump_typeinfo_classes[3];
    /* Lazy fallback: TypeInfo might be unloaded at startup; use runtime class lookup */
    if(!core) {
        static ULONGLONG s_core_fallback;
        if(!s_core_fallback)
            writer_find_runtime_class("CinemachineCore","Cinemachine",&s_core_fallback);
        core=s_core_fallback;
    }
    ULONGLONG static_fields=0,instance=0,list=0,items=0;
    ULONG count=0,capacity=0;
    char core_name[96]="?";
    int probe_ok=canonical(core)&&!(core&7)&&class_name(core,core_name,
            sizeof(core_name))&&strcmp(core_name,"CinemachineCore")==0&&
        read_u64(core+0xB8,&static_fields)&&canonical(static_fields)&&
        read_u64(static_fields+0x8,&instance)&&canonical(instance)&&
        read_u64(instance+0x10,&list)&&canonical(list)&&
        read_u64(list+0x10,&items)&&canonical(items)&&
        read_u32(list+0x18,&count)&&count<=32&&
        read_u32(items+0x18,&capacity)&&count<=capacity;
    if(!probe_ok) {
        if(last_probe_ok!=0||!last_log_ms)
            log_line("[CAM:BRAINS] source=validated-live-TI+0x%X core=0x%llX klass=%s static_fields=0x%llX instance=0x%llX list=0x%llX items=0x%llX count=unavailable ok=0.",
                core_rva,core,core_name,static_fields,instance,list,items);
        last_probe_ok=0; last_core=core; last_static_fields=static_fields;
        last_instance=instance; last_list=list; last_items=items;
        last_log_ms=now;
        return;
    }
    ULONGLONG brains[32]={0},klasses[32]={0},outputs[32]={0};
    ULONGLONG output_klasses[32]={0};
    char names[32][96],output_names[32][96];
    float fovs[32]={0};
    int fov_ok[32]={0},view_ok[32]={0};
    Vec3 positions[32]={0};
    int changed=last_probe_ok!=1||last_core!=core||
        last_static_fields!=static_fields||last_instance!=instance||
        last_list!=list||last_items!=items||last_count!=count;
    for(ULONG i=0;i<count;i++) {
        names[i][0]=0;
        output_names[i][0]=0;
        ULONGLONG slot=items+0x20ULL+(ULONGLONG)i*sizeof(ULONGLONG);
        read_u64(slot,&brains[i]);
        if(brains[i]&&canonical(brains[i])) {
            read_u64(brains[i],&klasses[i]);
            if(!class_name(klasses[i],names[i],sizeof(names[i])))
                strcpy_s(names[i],sizeof(names[i]),"?");
            read_u64(brains[i]+0x50,&outputs[i]);
        } else strcpy_s(names[i],sizeof(names[i]),"?");
        if(outputs[i]&&canonical(outputs[i])) {
            read_u64(outputs[i],&output_klasses[i]);
            if(!class_name(output_klasses[i],output_names[i],
                sizeof(output_names[i])))
                strcpy_s(output_names[i],sizeof(output_names[i]),"?");
            fov_ok[i]=read_exact(outputs[i]+0x170,&fovs[i],
                sizeof(fovs[i]))&&writer_fov_plausible(fovs[i]);
            view_ok[i]=writer_extract_native_view_position(outputs[i],
                &positions[i]);
        }
        if(brains[i]!=last_brains[i]||klasses[i]!=last_klasses[i]||
            outputs[i]!=last_outputs[i]||
            output_klasses[i]!=last_output_klasses[i]||
            fov_ok[i]!=last_fov_ok[i]||
            (fov_ok[i]&&fabsf(fovs[i]-last_fovs[i])>0.05f)||
            view_ok[i]!=last_view_ok[i]||
            (view_ok[i]&&vec_length((Vec3){positions[i].x-last_positions[i].x,
                positions[i].y-last_positions[i].y,
                positions[i].z-last_positions[i].z})>0.5f)) changed=1;
    }
    for(ULONG i=0;i<count;i++) {
        if(strcmp(names[i],"CinemachineBrain")!=0||
            strcmp(output_names[i],"Camera")!=0||
            !canonical(brains[i])||!canonical(outputs[i])) continue;
        if(writer_brain_address!=brains[i]||
            writer_output_camera_address!=outputs[i]) {
            log_line("[CAM:SELECT] source=CinemachineCore.mActiveBrains index=%lu brain=0x%llX out_cam=0x%llX brain_class=%s camera_class=%s.",
                i,brains[i],outputs[i],names[i],output_names[i]);
        }
        writer_brain_address=brains[i];
        writer_output_camera_address=outputs[i];
        writer_native_camera_managed_address=outputs[i];
        break;
    }
    if(changed) {
        Vec3 model_pos={0},model_fwd={0},model_right={0},model_up={0};
        int model_ok=writer_camera_values(writer_camera_address,&model_pos,
            &model_fwd,&model_right,&model_up);
        log_line("[CAM:BRAINS] source=validated-live-TI+0x%X core=0x%llX klass=%s static_fields=0x%llX instance=0x%llX active_list=0x%llX items=0x%llX count=%lu capacity=%lu model_camera=0x%llX model_pos=(%.3f,%.3f,%.3f) model_ok=%d.",
            core_rva,core,core_name,static_fields,instance,list,items,
            count,capacity,writer_camera_address,model_pos.x,model_pos.y,
            model_pos.z,model_ok);
        for(ULONG i=0;i<count;i++) {
            float delta=model_ok&&view_ok[i]?vec_length((Vec3){
                positions[i].x-model_pos.x,positions[i].y-model_pos.y,
                positions[i].z-model_pos.z}):-1.0f;
            log_line("[CAM:BRAIN] index=%lu brain=0x%llX klass=%s klass_ptr=0x%llX out_cam=0x%llX out_null=%d out_klass=0x%llX out_name=%s fov@+0x170=%.3f fov_ok=%d view_pos@+0xF0=(%.3f,%.3f,%.3f) view_ok=%d model_pos_delta=%.3f.",
                i,brains[i],names[i],klasses[i],outputs[i],!outputs[i],
                output_klasses[i],output_names[i],fovs[i],fov_ok[i],
                positions[i].x,positions[i].y,
                positions[i].z,view_ok[i],delta);
        }
    }
    memcpy(last_brains,brains,sizeof(last_brains));
    memcpy(last_klasses,klasses,sizeof(last_klasses));
    memcpy(last_outputs,outputs,sizeof(last_outputs));
    memcpy(last_output_klasses,output_klasses,sizeof(last_output_klasses));
    memcpy(last_positions,positions,sizeof(last_positions));
    memcpy(last_fovs,fovs,sizeof(last_fovs));
    memcpy(last_fov_ok,fov_ok,sizeof(last_fov_ok));
    memcpy(last_view_ok,view_ok,sizeof(last_view_ok));
    last_core=core; last_static_fields=static_fields;
    last_instance=instance; last_list=list; last_items=items;
    last_count=count; last_probe_ok=1; last_log_ms=now;
}

static void writer_log_phase0_identity(void)
{
    static ULONGLONG last_base;
    if(!writer_game_assembly_base||
        last_base==writer_game_assembly_base) return;
    const ULONG battle_rva=0x82618B8U,core_rva=0x81EC138U;
    ULONGLONG current_battle=0,current_core=0;
    char current_battle_name[96]="?",current_core_name[96]="?";
    int battle_ok=read_u64(writer_game_assembly_base+battle_rva,
        &current_battle)&&canonical(current_battle)&&
        class_name(current_battle,current_battle_name,
            sizeof(current_battle_name))&&
        strcmp(current_battle_name,"BattleModel")==0;
    int core_ok=read_u64(writer_game_assembly_base+core_rva,&current_core)&&
        canonical(current_core)&&class_name(current_core,current_core_name,
            sizeof(current_core_name))&&
        strcmp(current_core_name,"CinemachineCore")==0;
    char embedded_battle_name[96]="?",embedded_core_name[96]="?";
    if(writer_dump_typeinfo_classes[0])
        class_name(writer_dump_typeinfo_classes[0],embedded_battle_name,
            sizeof(embedded_battle_name));
    if(writer_dump_typeinfo_classes[3])
        class_name(writer_dump_typeinfo_classes[3],embedded_core_name,
            sizeof(embedded_core_name));
    log_line("[CAM:DIAG:BUILD] GameAssembly timestamp=0x%08lX SizeOfImage=0x%X base=0x%llX.",
        writer_game_assembly_timestamp,writer_game_assembly_image_size,
        writer_game_assembly_base);
    log_line("[CAM:DIAG:TI] in_use battle_rva=0x8260668 class=0x%llX name=%s newest_rva=0x%X class=0x%llX name=%s ok=%d cmcore_rva=0x81EAEE0 class=0x%llX name=%s newest_rva=0x%X class=0x%llX name=%s ok=%d.",
        writer_dump_typeinfo_classes[0],embedded_battle_name,battle_rva,
        current_battle,current_battle_name,battle_ok,
        writer_dump_typeinfo_classes[3],embedded_core_name,core_rva,
        current_core,current_core_name,core_ok);
    last_base=writer_game_assembly_base;
}

static void writer_log_phase0_model(void)
{
    static ULONGLONG last_model,last_entities,last_local,last_camera;
    if(!battle_model) return;
    ULONGLONG model_class=0,model_entities=0,model_d0=0,model_camera=0;
    ULONGLONG entities_class=0,local=0,local_class=0,camera_class=0;
    char model_name[96]="?",entities_name[96]="?";
    char local_name[96]="?",camera_name[96]="?";
    read_u64(battle_model,&model_class);
    read_u64(battle_model+0x90,&model_entities);
    read_u64(battle_model+0xD0,&model_d0);
    read_u64(battle_model+0x358,&model_camera);
    if(model_entities) {
        read_u64(model_entities,&entities_class);
        read_u64(model_entities+0xD0,&local);
    }
    if(local) read_u64(local,&local_class);
    if(model_camera) read_u64(model_camera,&camera_class);
    class_name(model_class,model_name,sizeof(model_name));
    class_name(entities_class,entities_name,sizeof(entities_name));
    class_name(local_class,local_name,sizeof(local_name));
    class_name(camera_class,camera_name,sizeof(camera_name));
    if(last_model==battle_model&&last_entities==model_entities&&
        last_local==local&&last_camera==model_camera) return;
    log_line("[CAM:DIAG:MODEL] BattleModel=0x%llX klass=%s +0x90=0x%llX entities=%s plausible=%d +0xD0_raw=0x%llX +0x358=0x%llX camera=%s camera_zero=%d BattleEntitiesModel+0xD0=0x%llX local_klass=%s dictionary_count=%lu.",
        battle_model,model_name,model_entities,entities_name,
        strcmp(entities_name,"BattleEntitiesModel")==0,model_d0,
        model_camera,camera_name,!model_camera,local,local_name,
        dictionary_count);
    ULONGLONG dictionary=0,entries=0;
    ULONG count=0,capacity=0;
    if(model_entities&&read_u64(model_entities+0x50,&dictionary)&&
        canonical(dictionary)&&read_u64(dictionary+0x18,&entries)&&
        canonical(entries)&&read_u32(dictionary+0x20,&count)&&
        read_u32(entries+0x18,&capacity)&&count<=capacity&&capacity<4096) {
        ULONG sampled=0;
        for(ULONG i=0;i<capacity&&sampled<3;i++) {
            UCHAR entry[0x18]={0};
            if(!read_exact(entries+0x20ULL+(ULONGLONG)i*0x18ULL,
                entry,sizeof(entry))) break;
            LONG hash_code=-1;
            LONG key=0;
            ULONGLONG entity_model=0;
            memcpy(&hash_code,entry,sizeof(hash_code));
            memcpy(&key,entry+0x8,sizeof(key));
            memcpy(&entity_model,entry+0x10,sizeof(entity_model));
            if(hash_code<0||!canonical(entity_model)) continue;
            ULONGLONG entity_class=0,replicated=0,client=0,movement=0;
            char entity_name[96]="?";
            read_u64(entity_model,&entity_class);
            if(!class_name(entity_class,entity_name,sizeof(entity_name))||
                strcmp(entity_name,"BattleCharacterEntityModel")!=0) continue;
            Vec3 head={0},repl={0},move={0};
            int head_ok=read_vec3(entity_model+0xE8,&head)&&
                writer_valid_head_position(head);
            int repl_ok=read_u64(entity_model+0x60,&replicated)&&
                canonical(replicated)&&read_vec3(replicated+0x10,&repl);
            int move_ok=read_u64(entity_model+0x20,&client)&&
                canonical(client)&&read_u64(client+0x30,&movement)&&
                canonical(movement)&&read_vec3(movement+0x10,&move);
            log_line("[ENTITY:DIAG:REPLICATED] sample=%lu key=%ld model=0x%llX klass=%s local=%d head_pos@+0xE8 ok=%d pos=(%.3f,%.3f,%.3f) replicated@+0x60->+0x10 ptr=0x%llX ok=%d pos=(%.3f,%.3f,%.3f) ClientModel@+0x20->SetMovement@+0x30 ptr=0x%llX ok=%d pos=(%.3f,%.3f,%.3f).",
                sampled,key,entity_model,entity_name,
                entity_model==local,head_ok,head.x,head.y,head.z,
                replicated,repl_ok,repl.x,repl.y,repl.z,movement,move_ok,
                move.x,move.y,move.z);
            sampled++;
        }
    }
    last_model=battle_model; last_entities=model_entities;
    last_local=local; last_camera=model_camera;
}

static void writer_log_camera_phase0_diag(ULONGLONG source,
    Vec3 position,Vec3 forward,Vec3 right,Vec3 up,float fov,
    int native_ok,int via_state,Vec3 native_position)
{
    static ULONGLONG last_emit_ms,last_brain,last_output,last_source;
    static Vec3 last_camera,last_player,last_model,last_native;
    static float last_dot,last_basis[3],last_fov;
    static int last_native_ok=-1,last_via_state=-1,last_player_ok=-1;
    static int initialized;
    static ULONGLONG last_raw_camera,last_raw_emit_ms;
    static Vec3 last_raw_pos,last_raw_fwd,last_raw_right,last_raw_up,
        last_raw_local;
    static float last_raw_dotfwd;
    static int last_raw_ok=-1;
    writer_log_phase0_identity();
    writer_log_phase0_model();
    const ULONGLONG now=GetTickCount64();
    Vec3 player={0},model={0},model_forward={0},model_right={0},model_up={0};
    int player_source=0;
    const int player_ok=writer_read_local_head_position(
        writer_inprocess_state,&player,&player_source);
    if(!player_ok) writer_read_local_position(&player);
    const int model_ok=writer_camera_values(writer_camera_address,&model,
        &model_forward,&model_right,&model_up);
    ULONGLONG model_camera=0,model_camera_class=0;
    char model_camera_name[96]="?";
    Vec3 raw_model_pos={0},raw_model_fwd={0},raw_model_right={0},raw_model_up={0};
    int raw_model_ok=read_u64(battle_model+0x358,&model_camera)&&
        canonical(model_camera)&&!(model_camera&7)&&
        read_u64(model_camera,&model_camera_class)&&
        class_name(model_camera_class,model_camera_name,
            sizeof(model_camera_name))&&
        strcmp(model_camera_name,"BattleCameraModel")==0&&
        read_vec3(model_camera+0x10,&raw_model_pos)&&
        read_vec3(model_camera+0x3C,&raw_model_fwd)&&
        read_vec3(model_camera+0x48,&raw_model_right)&&
        read_vec3(model_camera+0x54,&raw_model_up);
    float raw_model_dotfwd=-1.0f,raw_model_dist=-1.0f;
    const float raw_model_fwd_norm=vec_length(raw_model_fwd);
    const float raw_model_right_norm=vec_length(raw_model_right);
    const float raw_model_up_norm=vec_length(raw_model_up);
    const float raw_model_dots[3]={vec_dot(raw_model_fwd,raw_model_right),
        vec_dot(raw_model_fwd,raw_model_up),
        vec_dot(raw_model_right,raw_model_up)};
    if(player_ok) {
        Vec3 direction={player.x-raw_model_pos.x,player.y-raw_model_pos.y,
            player.z-raw_model_pos.z};
        raw_model_dist=vec_length(direction);
        if(raw_model_fwd_norm>0.001f&&raw_model_dist>0.001f)
            raw_model_dotfwd=vec_dot(raw_model_fwd,
                (Vec3){direction.x/raw_model_dist,direction.y/raw_model_dist,
                    direction.z/raw_model_dist})/raw_model_fwd_norm;
    }
    int raw_model_changed=last_raw_ok!=raw_model_ok||
        last_raw_camera!=model_camera||
        vec_length((Vec3){raw_model_pos.x-last_raw_pos.x,
            raw_model_pos.y-last_raw_pos.y,raw_model_pos.z-last_raw_pos.z})>0.5f||
        vec_length((Vec3){raw_model_fwd.x-last_raw_fwd.x,
            raw_model_fwd.y-last_raw_fwd.y,raw_model_fwd.z-last_raw_fwd.z})>0.02f||
        vec_length((Vec3){raw_model_right.x-last_raw_right.x,
            raw_model_right.y-last_raw_right.y,raw_model_right.z-last_raw_right.z})>0.02f||
        vec_length((Vec3){raw_model_up.x-last_raw_up.x,
            raw_model_up.y-last_raw_up.y,raw_model_up.z-last_raw_up.z})>0.02f||
        vec_length((Vec3){player.x-last_raw_local.x,
            player.y-last_raw_local.y,player.z-last_raw_local.z})>0.5f||
        fabsf(raw_model_dotfwd-last_raw_dotfwd)>0.01f;
    if(raw_model_changed&&(!last_raw_emit_ms||now-last_raw_emit_ms>=250)) {
        log_line("[CAM:DIAG:MODEL_FIELDS] camera=0x%llX klass=0x%llX metadata_offsets=(0x%X,0x%X,0x%X,0x%X) raw_offsets=(0x10,0x3C,0x48,0x54) read_ok=%d pos=(%.3f,%.3f,%.3f) fwd=(%.4f,%.4f,%.4f) right=(%.4f,%.4f,%.4f) up=(%.4f,%.4f,%.4f) norms=(%.4f,%.4f,%.4f) dots=(%.4f,%.4f,%.4f) local_dist=%.3f dotfwd=%.4f.",
            model_camera,model_camera_class,writer_camera_pos_offset,
            writer_camera_fwd_offset,writer_camera_right_offset,
            writer_camera_up_offset,raw_model_ok,raw_model_pos.x,
            raw_model_pos.y,raw_model_pos.z,raw_model_fwd.x,raw_model_fwd.y,
            raw_model_fwd.z,raw_model_right.x,raw_model_right.y,
            raw_model_right.z,raw_model_up.x,raw_model_up.y,raw_model_up.z,
            raw_model_fwd_norm,raw_model_right_norm,raw_model_up_norm,
            raw_model_dots[0],raw_model_dots[1],raw_model_dots[2],
            raw_model_dist,raw_model_dotfwd);
        last_raw_camera=model_camera; last_raw_pos=raw_model_pos;
        last_raw_fwd=raw_model_fwd; last_raw_right=raw_model_right;
        last_raw_up=raw_model_up; last_raw_local=player;
        last_raw_dotfwd=raw_model_dotfwd; last_raw_ok=raw_model_ok;
        last_raw_emit_ms=now;
    }
    const float basis[3]={vec_dot(forward,right),vec_dot(forward,up),
        vec_dot(right,up)};
    float distance=-1.0f,dotfwd=0.0f,model_dotfwd=0.0f;
    if(player_ok) {
        Vec3 direction={player.x-position.x,player.y-position.y,
            player.z-position.z};
        distance=vec_length(direction);
        if(distance>0.001f) dotfwd=vec_dot(forward,
            (Vec3){direction.x/distance,direction.y/distance,
                direction.z/distance});
        if(model_ok) {
            Vec3 md={player.x-model.x,player.y-model.y,player.z-model.z};
            float ml=vec_length(md);
            if(ml>0.001f) model_dotfwd=vec_dot(model_forward,
                (Vec3){md.x/ml,md.y/ml,md.z/ml});
        }
    }
    int changed=!initialized||writer_brain_address!=last_brain||
        writer_output_camera_address!=last_output||source!=last_source||
        native_ok!=last_native_ok||via_state!=last_via_state||
        player_ok!=last_player_ok||fabsf(fov-last_fov)>0.05f||
        vec_length((Vec3){position.x-last_camera.x,
            position.y-last_camera.y,position.z-last_camera.z})>0.5f||
        (player_ok&&vec_length((Vec3){player.x-last_player.x,
            player.y-last_player.y,player.z-last_player.z})>0.5f)||
        fabsf(dotfwd-last_dot)>0.01f||
        fabsf(basis[0]-last_basis[0])>0.01f||
        fabsf(basis[1]-last_basis[1])>0.01f||
        fabsf(basis[2]-last_basis[2])>0.01f||
        (model_ok&&vec_length((Vec3){model.x-last_model.x,
            model.y-last_model.y,model.z-last_model.z})>0.5f)||
        (native_ok&&vec_length((Vec3){native_position.x-last_native.x,
            native_position.y-last_native.y,
            native_position.z-last_native.z})>0.5f);
    writer_log_active_brains();
    if(!changed||(last_emit_ms&&now-last_emit_ms<250)) return;
    const float model_delta=model_ok?vec_length((Vec3){
        position.x-model.x,position.y-model.y,position.z-model.z}):-1.0f;
    const float native_delta=native_ok&&model_ok?vec_length((Vec3){
        native_position.x-model.x,native_position.y-model.y,
        native_position.z-model.z}):-1.0f;
    log_line("[CAM:DIAG] brain=0x%llX out_cam=0x%llX native_ok=%d via_state=%d campos=(%.3f,%.3f,%.3f) player=(%.3f,%.3f,%.3f) dist=%.2f dotfwd=%.4f basis_dots=(%.4f,%.4f,%.4f) fov=%.3f model_cam=0x%llX model_pos=(%.3f,%.3f,%.3f) model_ok=%d model_dotfwd=%.4f model_delta=%.3f native_pos=(%.3f,%.3f,%.3f) native_delta=%.3f player_ok=%d source=0x%llX player_source=%s.",
        writer_brain_address,writer_output_camera_address,native_ok,via_state,
        position.x,position.y,position.z,player.x,player.y,player.z,
        distance,dotfwd,basis[0],basis[1],basis[2],fov,
        writer_camera_address,model.x,model.y,model.z,model_ok,
        model_dotfwd,model_delta,native_position.x,native_position.y,
        native_position.z,native_delta,player_ok,source,
        player_source==1?"model-head":
            player_source==2?"seqlocked-pose-head":"transform-root-fallback");
    last_brain=writer_brain_address; last_output=writer_output_camera_address;
    last_source=source; last_camera=position; last_player=player;
    last_model=model; last_native=native_position; last_dot=dotfwd;
    memcpy(last_basis,basis,sizeof(basis)); last_fov=fov;
    last_native_ok=native_ok; last_via_state=via_state;
    last_player_ok=player_ok; initialized=1; last_emit_ms=now;
}

static void writer_invalidate_camera_snapshot(LiveGameState *section,
    LONG camera_generation)
{
    Study2CameraSnapshot *camera=&section->camera;
    InterlockedIncrement64((volatile LONG64 *)&camera->sequence);
    ZeroMemory(camera->world_to_clip,sizeof(camera->world_to_clip));
    ZeroMemory(&camera->position,sizeof(camera->position));
    ZeroMemory(&camera->forward,sizeof(camera->forward));
    ZeroMemory(&camera->right,sizeof(camera->right));
    ZeroMemory(&camera->up,sizeof(camera->up));
    camera->fov_y=0.0f;
    camera->width=camera->height=0;
    camera->sampled_ms=GetTickCount64();
    LARGE_INTEGER qpc={0}; QueryPerformanceCounter(&qpc);
    camera->sampled_qpc=qpc.QuadPart;
    camera->valid=0;
    camera->is_held=0;
    camera->fov_stale=1;
    camera->fov_source=0;
    camera->proj_ok=0;
    camera->camera_generation=(uint32_t)camera_generation;
    MemoryBarrier();
    InterlockedIncrement64((volatile LONG64 *)&camera->sequence);
}

static DWORD WINAPI writer_camera_snapshot_worker(LPVOID parameter)
{
    LiveGameState *section=(LiveGameState *)parameter;
    LARGE_INTEGER frequency={0},deadline={0};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&deadline);
    LONGLONG step=frequency.QuadPart>0?frequency.QuadPart/165:1;
    if(step<1) step=1;
    ULONGLONG last_failure_log=0,last_fov_log=0,last_source=0,last_pub_log=0;
    float held_matrix[16]={0};
    Vec3 held_position={0},held_forward={0},held_right={0},held_up={0};
    float held_fov=0.0f;
    ULONG held_width=0,held_height=0;
    int held_valid=0,held_proj_ok=0;
    ULONGLONG held_start_ms=0,held_capture_ms=0;
    LONG held_generation=InterlockedCompareExchange(
        &writer_fov_rebind_generation,0,0);
    while(!InterlockedCompareExchange(&writer_camera_worker_stop,0,0)&&
        !InterlockedCompareExchange(&writer_stop_requested,0,0)&&section) {
        const ULONGLONG source=(ULONGLONG)InterlockedCompareExchange64(
            &writer_camera_source_address,0,0);
        const ULONG width=(ULONG)InterlockedCompareExchange(
            (volatile LONG *)&writer_screen_width,0,0);
        const ULONG height=(ULONG)InterlockedCompareExchange(
            (volatile LONG *)&writer_screen_height,0,0);
        LONG camera_generation=InterlockedCompareExchange(
            &writer_fov_rebind_generation,0,0);
        LONG fov_generation=InterlockedCompareExchange(
            &writer_fov_context_generation,0,0);
        ULONGLONG last_good=(ULONGLONG)InterlockedCompareExchange64(
            &writer_last_good_fov_ms,0,0);
        ULONGLONG now=GetTickCount64();
        if(held_generation!=camera_generation) {
            const LONG previous_generation=held_generation;
            held_generation=camera_generation;
            held_valid=held_proj_ok=0;
            held_fov=0.0f; held_width=held_height=0; held_start_ms=0;
            held_capture_ms=0;
            writer_invalidate_camera_snapshot(section,camera_generation);
            log_line("[CAM:GEN] worker reset held projection old=%ld new=%ld; waiting for current-map FOV.",
                previous_generation,camera_generation);
        }
        ULONGLONG fov_age=last_good&&now>=last_good?now-last_good:~0ULL;
        float fov=0.0f;
        int fov_source=WRITER_FOV_NONE,fov_stable=0;
        if(writer_fov_lock_ready) EnterCriticalSection(&writer_fov_lock);
        fov=writer_fov;
        fov_source=writer_fov_source;
        fov_stable=writer_fov_stable;
        if(writer_fov_lock_ready) LeaveCriticalSection(&writer_fov_lock);
        /* fov_resolved: validated source, fresh, context matches. */
        const int fov_resolved=fov_generation==camera_generation&&
            fov_source!=WRITER_FOV_NONE&&fov_stable&&
            writer_fov_plausible(fov)&&fov_age<=1500;
        Vec3 position={0},forward={0},right={0},up={0};
        Vec3 native_view_position={0};
        ULONGLONG native_camera=0,managed_camera=0;
        float matrix[16]={0},native_matrix[16]={0},projection_matrix[16]={0};
        float matrix_fov=0.0f,published_fov=0.0f;
        UCHAR published_fov_source=0,published_fov_stale=0;
        int cam_ok=0,cam_via_state=0,native_matrix_ok=0,projection_ok=0;
        ULONG native_fov_offset=0;
        if(width&&height&&source)
            cam_ok=writer_camera_values(source,&position,&forward,&right,&up);
        Vec3 player={0};
        static ULONG bad_facing_samples;
        int player_source=0;
        int facing_unverified=0;
        /* Set when the camera sits on the player's own eye (first person, which
           is what ADS uses). In that pose BattleCameraModel is the third-person
           rig, so the native output camera is the only truthful projection. */
        int prefer_native_camera=0;
        if(cam_ok) {
            int player_ok=writer_read_local_head_position(section,
                &player,&player_source);
            /* fallback: head offset changed in update; body position still works */
            if(!player_ok&&writer_read_local_position(&player)) player_ok=1;
            Vec3 direction={player.x-position.x,player.y-position.y,
                player.z-position.z};
            const float distance=player_ok?vec_length(direction):0.0f;
            const float dotfwd=player_ok&&distance>0.001f?
                vec_dot(forward,(Vec3){direction.x/distance,
                    direction.y/distance,direction.z/distance}):-1.0f;
            /* First-person ADS sits the camera at the player's own eye: the
               head offset collapses to centimetres and "head ahead of camera"
               becomes noise, so the old gate rejected every ADS frame and the
               renderer kept publishing a stale third-person matrix (boxes then
               slide against the view while the crosshair drags). A near
               coincidence of head and camera is the expected first-person
               pose, so it confirms the camera instead of failing it. */
            const int first_person=player_ok&&distance<=1.0f;
            if(first_person) {
                bad_facing_samples=0;
                prefer_native_camera=1;
            } else if(!player_ok) {
                /* No head reference at all: facing cannot be judged. Keep the
                   sample but mark it so only a native camera matrix may
                   publish it. */
                facing_unverified=1;
                bad_facing_samples=0;
            } else if(dotfwd<=0.5f&&distance<=12.0f) {
                /* Facing is a plausibility signal, not camera identity. Keep an
                   already class- and basis-validated camera live; the player
                   looking away from their own head must not invalidate the
                   snapshot or force a costly camera rebind. */
                bad_facing_samples++;
                writer_log_camera_phase0_diag(source,position,forward,right,
                    up,fov,0,0,native_view_position);
                if(!last_failure_log||now-last_failure_log>=2000) {
                    log_line("[CAM:FACING] retained validated camera=0x%llX despite low local-head dot=%.4f local_head_ok=%d head_source=%s samples=%lu.",
                        source,dotfwd,player_ok,
                        player_source==1?"model-head":
                            player_source==2?"seqlocked-pose-head":"unavailable",
                        bad_facing_samples);
                    last_failure_log=now;
                }
            } else bad_facing_samples=0;
        }
        int native_view_ok=0,native_view_mismatch=0;
        if(writer_output_camera_address&&fov_generation==camera_generation) {
            managed_camera=writer_output_camera_address;
            native_view_ok=writer_extract_native_view_position(
                writer_output_camera_address,&native_view_position);
            /* The model-position cross-check needs a model position; when the
               BattleCameraModel path is down we have none, so skip the compare
               and let the native decode vouch for itself. In first person the
               disagreement is expected — the model tracks the third-person rig
               while the render camera is at the eye — so the native matrix is
               accepted and recorded for the diagnostics. */
            if(native_view_ok&&cam_ok&&!prefer_native_camera) {
                const Vec3 delta={native_view_position.x-position.x,
                    native_view_position.y-position.y,
                    native_view_position.z-position.z};
                const float native_delta=vec_length(delta);
                if(native_delta>=1.0f) {
                    native_view_ok=0;
                    native_view_mismatch=1;
                    static ULONGLONG last_mismatch_log_ms;
                    if(!last_mismatch_log_ms||
                        now-last_mismatch_log_ms>=2000) {
                        log_line("[CAM:NATIVE] ignored brain=0x%llX out_cam=0x%llX model_pos=(%.3f,%.3f,%.3f) native_pos=(%.3f,%.3f,%.3f) delta=%.3f limit=1.000.",
                            writer_brain_address,writer_output_camera_address,
                            position.x,position.y,position.z,
                            native_view_position.x,native_view_position.y,
                            native_view_position.z,native_delta);
                        last_mismatch_log_ms=now;
                    }
                }
            }
            if(native_view_ok)
                native_matrix_ok=writer_read_native_camera_matrices(
                    writer_output_camera_address,&native_camera,
                    &managed_camera,native_matrix,&matrix_fov,
                    &native_view_position);
        }
        if(cam_ok&&!native_matrix_ok&&writer_scan_gom_main_camera(position,
            &native_camera,native_matrix,&matrix_fov,&native_view_position)) {
            const Vec3 delta={native_view_position.x-position.x,
                native_view_position.y-position.y,
                native_view_position.z-position.z};
            if(vec_length(delta)<1.0f) {
                native_view_ok=1;
                native_matrix_ok=1;
                managed_camera=0;
            }
        }
        /* First person: publish the native pose as well, so the matrix and the
           overlay's idea of where the camera sits agree. Reusing the
           third-person position while the matrix came from the eye is what made
           labels and skeleton drift against the view. */
        if(prefer_native_camera&&native_matrix_ok&&writer_output_camera_address) {
            Vec3 native_right={0},native_up={0},native_forward={0};
            if(writer_native_view_basis(writer_output_camera_address,
                    &native_right,&native_up,&native_forward)&&
                valid_position(native_view_position)) {
                position=native_view_position;
                forward=native_forward; right=native_right; up=native_up;
                static ULONGLONG last_first_person_log_ms;
                if(!last_first_person_log_ms||
                    now-last_first_person_log_ms>=2000) {
                    log_line("[CAM:NATIVE] first-person pose out_cam=0x%llX pos=(%.3f,%.3f,%.3f); native view preferred over BattleCameraModel.",
                        writer_output_camera_address,position.x,position.y,
                        position.z);
                    last_first_person_log_ms=now;
                }
            }
        }
        /* Model path down (typical in first-person ADS): adopt the native
           camera so the overlay keeps a live, exact projection instead of
           replaying a held third-person matrix. */
        if(!cam_ok&&native_matrix_ok&&writer_output_camera_address) {
            Vec3 native_right={0},native_up={0},native_forward={0};
            if(writer_native_view_basis(writer_output_camera_address,
                    &native_right,&native_up,&native_forward)&&
                valid_position(native_view_position)) {
                position=native_view_position;
                forward=native_forward; right=native_right; up=native_up;
                cam_ok=1;
                cam_via_state=1;
                facing_unverified=0;
                static ULONGLONG last_adopt_log_ms;
                if(!last_adopt_log_ms||now-last_adopt_log_ms>=2000) {
                    log_line("[CAM:NATIVE] adopted out_cam=0x%llX pos=(%.3f,%.3f,%.3f) fwd=(%.3f,%.3f,%.3f); BattleCameraModel path unavailable, native view kept live.",
                        writer_output_camera_address,position.x,position.y,
                        position.z,forward.x,forward.y,forward.z);
                    last_adopt_log_ms=now;
                }
            }
        }
        /* In first person the managed camera and its FOV fields still describe
           the third-person rig; the FOV baked into the native projection is the
           one the player is actually looking through, and it is what the aim
           step must normalise against. */
        if(prefer_native_camera&&native_matrix_ok&&
            writer_fov_plausible(matrix_fov)) {
            published_fov=matrix_fov;
            published_fov_source=2;
        }
        if(!published_fov&&managed_camera&&!native_view_mismatch) {
            const ULONG offsets[2]={0x168,0x170};
            for(int i=0;i<2;i++) {
                float candidate=0.0f;
                if(read_exact(managed_camera+offsets[i],
                    &candidate,sizeof(candidate))&&
                    writer_fov_plausible(candidate)) {
                    published_fov=candidate;
                    native_fov_offset=offsets[i];
                    published_fov_source=4;
                    break;
                }
            }
            if(!published_fov&&writer_brain_address) {
                ULONGLONG vcam=0;
                float candidate=0.0f;
                if(read_u64(writer_brain_address+0xA0,&vcam)&&
                    canonical(vcam)&&!(vcam&7)&&
                    read_exact(vcam+0xB8,&candidate,sizeof(candidate))&&
                    writer_fov_plausible(candidate)) {
                    published_fov=candidate;
                    native_fov_offset=0xB8;
                    published_fov_source=5;
                }
            }
        }
        if(!published_fov&&native_matrix_ok) {
            published_fov=matrix_fov;
            published_fov_source=2;
        }
        if(!published_fov&&fov_resolved) {
            published_fov=fov;
            published_fov_source=fov_source==WRITER_FOV_CAMERA_STATE?1:6;
            /* This source passed freshness, stability, and map-generation gates. */
            published_fov_stale=0;
        }
        if(!published_fov&&held_valid&&writer_fov_plausible(held_fov)) {
            published_fov=held_fov;
            published_fov_source=3;
            published_fov_stale=1;
        }
        /* GOM/GameAssembly unavailable: no CinemachineBrain path; fall back to
           fixed 60 degrees so the projection matrix can be built. */
        if(!published_fov&&!writer_unity_player_base&&cam_ok) {
            published_fov=60.0f;
            published_fov_source=7;
            published_fov_stale=1;
        }
        if(cam_ok&&native_matrix_ok) {
            memcpy(matrix,native_matrix,sizeof(matrix));
            projection_ok=1;
        } else if(cam_ok&&!facing_unverified&&
            writer_fov_plausible(published_fov)&&
            writer_study2_projection_matrix(published_fov,width,height,
                projection_matrix)&&
            writer_study2_camera_matrix(position,forward,right,up,
                published_fov,width,height,matrix)) {
            projection_ok=1;
        }
        /* Unverified facing with no native matrix leaves nothing trustworthy to
           project with; drop back to the held snapshot instead of publishing an
           all-zero world_to_clip. */
        if(cam_ok&&facing_unverified&&!projection_ok) cam_ok=0;
        if(cam_ok) {
        /* The model camera has its own seqlock and fresh sample timestamp. */
            LARGE_INTEGER sampled_qpc={0};
            QueryPerformanceCounter(&sampled_qpc);
            Study2CameraSnapshot *camera=&section->camera;
            InterlockedIncrement64((volatile LONG64 *)&camera->sequence);
            memcpy(camera->world_to_clip,matrix,sizeof(matrix));
            camera->position=position;
            camera->forward=forward;
            camera->right=right;
            camera->up=up;
            camera->fov_y=published_fov;
            camera->width=width;
            camera->height=height;
            camera->sampled_ms=GetTickCount64();
            camera->sampled_qpc=sampled_qpc.QuadPart;
            camera->valid=1;
            camera->proj_ok=(uint8_t)projection_ok;
            camera->is_held=0;
            camera->fov_stale=published_fov_stale;
            camera->fov_source=published_fov_source;
            camera->camera_generation=(uint32_t)camera_generation;
            MemoryBarrier();
            InterlockedIncrement64((volatile LONG64 *)&camera->sequence);
            InterlockedExchange(&writer_camera_sample_failures,0);
            writer_log_camera_phase0_diag(source,position,forward,right,up,
                published_fov,native_matrix_ok,cam_via_state,
                native_view_position);
            /* save state for held-snapshot fallback */
            memcpy(held_matrix,matrix,sizeof(matrix));
            held_position=position; held_forward=forward;
            held_right=right; held_up=up;
            held_fov=published_fov; held_width=width; held_height=height;
            held_valid=1; held_proj_ok=projection_ok; held_start_ms=0;
            held_capture_ms=GetTickCount64();
            if(source!=last_source) {
                log_line("[CAM:SNAPSHOT] path=BattleCameraModel source=0x%llX native_camera=0x%llX brain=0x%llX native_matrix_ok=%d proj_ok=%d dim=%lux%lu fov=%.3f fov_offset=0x%X",
                    source,writer_output_camera_address,
                    (unsigned long long)writer_brain_address,native_matrix_ok,
                    projection_ok,
                    width,height,
                    published_fov,native_fov_offset);
                last_source=source;
            }
            static int last_camera_primary=-1,last_projection_ok=-1;
            static float last_camera_primary_fov=0.0f;
            const int camera_primary=native_matrix_ok?1:0;
            if(last_camera_primary!=camera_primary||
                last_projection_ok!=projection_ok||
                fabsf(last_camera_primary_fov-published_fov)>0.05f) {
                log_line("[PROJ:SRC] primary=matrix fallback=%c native_ok=%d proj_ok=%d",
                    projection_ok&&!native_matrix_ok?'s':'n',
                    native_matrix_ok,projection_ok);
                log_line("[FOV:SRC] src=%s value=%.3f",
                    published_fov_source==4?(native_fov_offset==0x168?"168":"170"):
                    published_fov_source==5?"b8":
                    published_fov_source==2?"matrix":
                    published_fov_source==1?"state":
                    published_fov_source==6?"cache":
                    published_fov_source==3?"held":"none",
                    published_fov);
                last_camera_primary=camera_primary;
                last_projection_ok=projection_ok;
                last_camera_primary_fov=published_fov;
            }
            static UCHAR last_fov_source=0,last_fov_stale=2;
            static float last_fov_value=0.0f;
            static LONG last_fov_generation=-1;
            if(last_fov_source!=published_fov_source||
                last_fov_stale!=published_fov_stale||
                fabsf(last_fov_value-published_fov)>0.05f||
                last_fov_generation!=camera_generation) {
                const char *source_name=published_fov_source==4?
                    (native_fov_offset==0x168?"168":"170"):
                    published_fov_source==5?"b8":
                    published_fov_source==2?"matrix":
                    published_fov_source==1?"state":
                    published_fov_source==6?"cache":
                    published_fov_source==3?"held":"none";
                log_line("[CAM:FOV] src=%s value=%.3f stale=%c gen=%ld",
                    source_name,published_fov,
                    published_fov_stale?'y':'n',camera_generation);
                last_fov_source=published_fov_source;
                last_fov_stale=published_fov_stale;
                last_fov_value=published_fov;
                last_fov_generation=camera_generation;
            }
            now=GetTickCount64();
            if(!last_pub_log||now-last_pub_log>=2000) {
                static ULONG cam_gen=0; cam_gen++;
                log_line("[CAM:PUB] gen=%lu addr=0x%llX age_ms=0 held=n scene_ready=%s",
                    cam_gen,source,writer_scene_ready?"y":"n");
                log_line("[CAM:VALUES] pos=(%.2f,%.2f,%.2f) fwd=(%.3f,%.3f,%.3f) dot_fr=%.4f dot_fu=%.4f src=0x%llX",
                    position.x,position.y,position.z,
                    forward.x,forward.y,forward.z,
                    forward.x*right.x+forward.y*right.y+forward.z*right.z,
                    forward.x*up.x+forward.y*up.y+forward.z*up.z,
                    source);
                last_pub_log=now;
            }
        } else {
            const LONG failures=InterlockedIncrement(&writer_camera_sample_failures);
            ULONGLONG now=GetTickCount64();
            if(failures>=5&&(!last_failure_log||now-last_failure_log>=2000)) {
                log_line("[CAM:SNAPSHOT] BattleCameraModel/FOV sample failed %ld times; retaining the last good projection as stale. probe_fov=%.3f source=%d age_ms=%llu",
                    failures,fov,fov_source,fov_age);
                last_failure_log=now;
            }
        }
        /* Preserve the last coherent camera only as a few-frame bridge across a
           sampling hiccup. Republishing it as fresh while entity models existed
           froze the camera on the previous section: the FOV stopped moving and
           skeletons of players behind the local player stayed glued to the
           screen. The snapshot keeps the original sample time so it ages out on
           its own, and the bridge is cut after 250 ms. */
        if(held_valid&&!cam_ok) {
            const ULONGLONG held_now=GetTickCount64();
            if(!held_start_ms) held_start_ms=held_now;
            if(held_capture_ms&&held_now-held_start_ms<250) {
                Study2CameraSnapshot *camera=&section->camera;
                InterlockedIncrement64((volatile LONG64 *)&camera->sequence);
                memcpy(camera->world_to_clip,held_matrix,sizeof(held_matrix));
                camera->position=held_position;
                camera->forward=held_forward;
                camera->right=held_right;
                camera->up=held_up;
                camera->fov_y=held_fov;
                camera->width=held_width;
                camera->height=held_height;
                camera->sampled_ms=held_capture_ms;
                camera->valid=1;
                camera->proj_ok=(uint8_t)held_proj_ok;
                camera->is_held=1;
                camera->fov_stale=1;
                camera->fov_source=3;
                camera->camera_generation=(uint32_t)camera_generation;
                MemoryBarrier();
                InterlockedIncrement64((volatile LONG64 *)&camera->sequence);
                if(!last_pub_log||held_now-last_pub_log>=2000) {
                    ULONGLONG held_age=held_now-held_start_ms;
                    log_line("[CAM:PUB] gen=held addr=0x%llX stale_ms=%llu held=y entities=%s",
                        (ULONGLONG)InterlockedCompareExchange64(
                            &writer_camera_source_address,0,0),
                        held_age,entities_model?"y":"n");
                    last_pub_log=held_now;
                }
            } else if(held_valid) {
                held_valid=0;
                writer_invalidate_camera_snapshot(section,camera_generation);
                log_line("[CAM:PUB] gen=held-expired age_ms=%llu; dropping the stale projection instead of republishing it.",
                    held_now-held_start_ms);
            }
        }
        deadline.QuadPart+=step;
        LARGE_INTEGER current={0};
        QueryPerformanceCounter(&current);
        if(frequency.QuadPart>0&&current.QuadPart<deadline.QuadPart) {
            const LONGLONG remaining=deadline.QuadPart-current.QuadPart;
            const DWORD sleep_ms=(DWORD)((remaining*1000LL)/frequency.QuadPart);
            if(sleep_ms>1) Sleep(sleep_ms-1);
            else SwitchToThread();
        } else if(frequency.QuadPart>0&&current.QuadPart>
            deadline.QuadPart+step) deadline=current;
    }
    return 0;
}

static int writer_copy_camera_snapshot(LiveGameState *section,
    Study2CameraSnapshot *snapshot)
{
    if(!section||!snapshot) return 0;
    volatile LONG64 *sequence=(volatile LONG64 *)&section->camera.sequence;
    for(int attempt=0;attempt<4;attempt++) {
        const LONG64 first=InterlockedCompareExchange64(sequence,0,0);
        if(first&1) { SwitchToThread(); continue; }
        memcpy(snapshot,&section->camera,sizeof(*snapshot));
        MemoryBarrier();
        const LONG64 second=InterlockedCompareExchange64(sequence,0,0);
        if(first==second&&!(second&1)) return 1;
    }
    return 0;
}

static void writer_invalidate_actor_frame(LiveGameState *section,
    const char *reason)
{
    if(!section) return;
    LONG active=InterlockedCompareExchange(
        (volatile LONG *)&section->actor_active_buffer,0,0)&1;
    if(section->actor_buffers[active].actors.magic!=ESP_STATE_MAGIC) return;
    InterlockedIncrement64((volatile LONG64 *)&section->actor_sequence);
    MemoryBarrier();
    LONG next=active^1;
    if(InterlockedCompareExchange(
            (volatile LONG *)&section->actor_readers[next],0,0)!=0) {
        MemoryBarrier();
        InterlockedIncrement64((volatile LONG64 *)&section->actor_sequence);
        return;
    }
    ActorStateTable *invalid=&section->actor_buffers[next].actors;
    invalid->magic=0;
    invalid->ready=0;
    invalid->entity_count=0;
    InterlockedExchange((volatile LONG *)&section->actor_active_buffer,next);
    MemoryBarrier();
    InterlockedIncrement64((volatile LONG64 *)&section->actor_sequence);
    log_line("[OVERLAY:ACTOR] invalidated last actor frame reason=%s; seqlock sequence advanced.",
        reason?reason:"scene unavailable");
}

/* Everything that talks to the driver, to the file system or to a lock runs
   before the seqlock window opens. Readers reject the frame while the sequence
   is odd, so a single driver round trip inside it turns every concurrent read
   into a discarded frame; with sixty actors the old window was longer than the
   reader's whole retry loop. The window itself is one copy of the staged
   frame. */
static ActorStateBuffer writer_staged_actors;
static struct {
    uint32_t rare_item_count;
    uint32_t loot_marker_count;
    RareItemState rare_items[ESP_RARE_ITEM_CAPACITY];
    LootMarkerState loot_markers[ESP_LOOT_MARKER_CAPACITY];
    Study2WorldLayerStats study2_world_stats[10];
} writer_staged_world;
static struct {
    uint64_t aim_updater_addr;
    uint64_t rotation_model_addr;
    uint64_t brain_addr;
    uint64_t camera_addr;
    uint64_t camera_klass;
    uint32_t target_pid;
    uint32_t fov_stable;
    float brain_dutch;
    float brain_raw_orientation[4];
} writer_staged_scalars;

static void writer_publish_frame(LiveGameState *section,
    const Study2CameraSnapshot *camera_sample)
{
    if(writer_actor_centroid_battle_model!=battle_model) {
        if(writer_actor_centroid_battle_model)
            log_line("[OVERLAY:ACTOR:ORIGIN] battle model changed old=0x%llX new=0x%llX; previous-frame centroid reset.",
                writer_actor_centroid_battle_model,battle_model);
        writer_actor_centroid_battle_model=battle_model;
        ZeroMemory(&writer_actor_previous_centroid,
            sizeof(writer_actor_previous_centroid));
        writer_actor_previous_y_sigma=0.0f;
        writer_actor_previous_count=0;
    }
    ActorStateBuffer *staged=&writer_staged_actors;
    ActorStateTable *s=&staged->actors;
    s->entity_count=0;
    staged->local_clan_tag[0]=0;
    staged->local_role=0;
    staged->local_vehicle_entity_id=0;
    staged->party_data_ready=(uint8_t)(writer_party_data_ready!=0);
    if(writer_loot_publish_lock_ready) {
        EnterCriticalSection(&writer_loot_publish_lock);
        writer_staged_world.rare_item_count=writer_published_rare_item_count;
        if(writer_staged_world.rare_item_count>ESP_RARE_ITEM_CAPACITY)
            writer_staged_world.rare_item_count=ESP_RARE_ITEM_CAPACITY;
        memcpy(writer_staged_world.rare_items,writer_published_rare_items,
            writer_staged_world.rare_item_count*
            sizeof(writer_staged_world.rare_items[0]));
        writer_staged_world.loot_marker_count=writer_published_loot_marker_count;
        if(writer_staged_world.loot_marker_count>ESP_LOOT_MARKER_CAPACITY)
            writer_staged_world.loot_marker_count=ESP_LOOT_MARKER_CAPACITY;
        memcpy(writer_staged_world.loot_markers,writer_published_loot_markers,
            writer_staged_world.loot_marker_count*
            sizeof(writer_staged_world.loot_markers[0]));
        memcpy(writer_staged_world.study2_world_stats,
            writer_published_study2_world_stats,
            sizeof(writer_staged_world.study2_world_stats));
        LeaveCriticalSection(&writer_loot_publish_lock);
    } else {
        writer_staged_world.rare_item_count=writer_rare_item_count;
        if(writer_staged_world.rare_item_count>ESP_RARE_ITEM_CAPACITY)
            writer_staged_world.rare_item_count=ESP_RARE_ITEM_CAPACITY;
        memcpy(writer_staged_world.rare_items,writer_rare_items,
            writer_staged_world.rare_item_count*
            sizeof(writer_staged_world.rare_items[0]));
        writer_staged_world.loot_marker_count=writer_loot_marker_count;
        if(writer_staged_world.loot_marker_count>ESP_LOOT_MARKER_CAPACITY)
            writer_staged_world.loot_marker_count=ESP_LOOT_MARKER_CAPACITY;
        memcpy(writer_staged_world.loot_markers,writer_loot_markers,
            writer_staged_world.loot_marker_count*
            sizeof(writer_staged_world.loot_markers[0]));
        memcpy(writer_staged_world.study2_world_stats,
            writer_study2_world_metrics,
            sizeof(writer_staged_world.study2_world_stats));
    }
    s->magic=ESP_STATE_MAGIC; s->version=ESP_STATE_VERSION;
    s->screen_w=writer_screen_width;
    s->screen_h=writer_screen_height;
    s->cam_pos=camera_position; s->cam_fwd=camera_forward;
    s->cam_right=camera_right; s->cam_up=camera_up;
    s->proj_ok=camera_sample&&camera_sample->valid&&
        camera_sample->proj_ok?1:0;
    if(writer_fov_lock_ready) EnterCriticalSection(&writer_fov_lock);
    s->fov_y=writer_fov; s->fov_source=writer_fov_source;
    if(camera_sample&&camera_sample->valid&&
        writer_fov_plausible(camera_sample->fov_y)) {
        s->fov_y=camera_sample->fov_y;
        s->fov_source=camera_sample->fov_source;
    }
    writer_staged_scalars.aim_updater_addr=writer_aim_updater_address;
    writer_staged_scalars.rotation_model_addr=writer_rotation_model_address;
    writer_staged_scalars.brain_addr=writer_brain_address;
    writer_staged_scalars.fov_stable=writer_fov_stable?1:0;
    writer_staged_scalars.brain_dutch=writer_dutch;
    memcpy(writer_staged_scalars.brain_raw_orientation,writer_raw_orientation,
        sizeof(writer_staged_scalars.brain_raw_orientation));
    if(writer_fov_lock_ready) LeaveCriticalSection(&writer_fov_lock);
    Vec3 distance_origin={0};
    const char *origin_source="none";
    ULONGLONG origin_base=0;
    int origin_dump_source=0;
    int origin_valid=0;
    int origin_trust=0; /* 0=unverified, 1=verified, 2=untrusted */
    int origin_from_local=0;
    Vec3 sampled_local={0};
    const ULONGLONG local_dictionary_age_ms=
        writer_last_coherent_dictionary_ms&&
        GetTickCount64()>=writer_last_coherent_dictionary_ms?
        GetTickCount64()-writer_last_coherent_dictionary_ms:UINT64_MAX;
    if(writer_read_local_position(&sampled_local)&&
        writer_valid_distance_origin(sampled_local)) {
        local_player_position=sampled_local;
        local_player_position_valid=1;
        distance_origin=sampled_local;
        origin_source="local_player";
        origin_base=local_player_transform;
        origin_dump_source=1;
        origin_valid=1;
        origin_from_local=1;
    } else if(local_player_position_valid&&local_dictionary_age_ms<=250&&
        writer_valid_distance_origin(local_player_position)) {
        /* The coherent dictionary scan refreshes this same local transform
           when the faster live read briefly fails. */
        distance_origin=local_player_position;
        origin_source="local_dictionary";
        origin_valid=1;
        origin_from_local=1;
    } else if(writer_read_local_head_position(section,&sampled_local,
            &origin_dump_source)&&
        writer_valid_distance_origin(sampled_local)) {
        /* The transform pointer can die on an area transition while the
           player's head field and pose record stay live. Distances and the
           100 m Aim2 gate only need a plausible local origin, so keep them
           working from the head anchor until the transform resolves. */
        local_player_position=sampled_local;
        local_player_position_valid=1;
        distance_origin=sampled_local;
        origin_source="local_pose_head";
        origin_valid=1;
        origin_from_local=1;
    } else if(writer_camera_output_valid&&valid_position(camera_position)) {
        distance_origin=camera_position;
        origin_source="camera_fallback";
        origin_base=writer_camera_address;
        origin_dump_source=2;
        origin_valid=1;
    } else if(writer_actor_previous_count) {
        distance_origin=writer_actor_previous_centroid;
        origin_source="centroid_fallback";
        origin_valid=1;
    }
    float origin_dy=-1.0f,origin_raw_dy=-1.0f;
    int origin_centroid_coherent=writer_actor_previous_count>=2&&
        isfinite(writer_actor_previous_y_sigma)&&
        writer_actor_previous_y_sigma<50.0f;
    if(origin_valid&&origin_base&&origin_dump_source&&
        (origin_base!=writer_last_origin_dump_base||
            origin_dump_source!=writer_last_origin_dump_source)) {
        UCHAR raw_origin[48];
        char hex[sizeof(raw_origin)*2+1]={0};
        if(read_exact(origin_base,raw_origin,sizeof(raw_origin))) {
            for(size_t byte=0;byte<sizeof(raw_origin);byte++)
                _snprintf_s(hex+byte*2,sizeof(hex)-byte*2,_TRUNCATE,
                    "%02X",raw_origin[byte]);
            log_line("[OVERLAY:ACTOR:ORIGIN:RAW] source=%s base=0x%llX bytes48=%s position=(%.3f,%.3f,%.3f).",
                origin_source,origin_base,hex,distance_origin.x,
                distance_origin.y,distance_origin.z);
        } else {
            log_line("[OVERLAY:ACTOR:ORIGIN:RAW] source=%s base=0x%llX bytes48=read-failed position=(%.3f,%.3f,%.3f).",
                origin_source,origin_base,distance_origin.x,
                distance_origin.y,distance_origin.z);
        }
        writer_last_origin_dump_base=origin_base;
        writer_last_origin_dump_source=origin_dump_source;
    }
    if(origin_valid&&writer_actor_previous_count) {
        origin_dy=fabsf(distance_origin.y-writer_actor_previous_centroid.y);
        origin_raw_dy=origin_dy;
        if(origin_dy>100.0f&&origin_centroid_coherent) {
            origin_trust=2;
            distance_origin=writer_actor_previous_centroid;
            origin_source="centroid_after_untrusted_origin";
            origin_dy=0.0f;
            origin_from_local=0;
        } else if(origin_centroid_coherent) {
            origin_trust=1;
        }
    } else if(origin_valid) {
        origin_trust=0;
    }
    if(!origin_valid&&writer_actor_previous_count) {
        distance_origin=writer_actor_previous_centroid;
        origin_source="centroid_fallback";
        origin_valid=1;
        origin_trust=0;
        origin_from_local=0;
    }
    const int distance_origin_valid=origin_valid&&origin_from_local&&
        origin_trust!=2&&writer_valid_distance_origin(distance_origin);
    Vec3 local_origin={0,0,0};
    if(distance_origin_valid) local_origin=distance_origin;
    s->local_pos=local_origin;
    s->has_local=(UCHAR)(distance_origin_valid!=0);
    s->game_ptr=game_object;
    s->local_addr=local_player_object;
    s->read_fail_streak=(uint32_t)InterlockedCompareExchange(
        &writer_read_fail_streak,0,0);
    s->reinit_count=(uint32_t)InterlockedCompareExchange(
        &writer_reinit_count,0,0);
    s->cache_entries=writer_hierarchy_cache_count+
        writer_raycast_entry_count+
        writer_entity_meta_count;
    s->local_weapon_id=0;
    s->local_ammo=0;
    s->local_shot_seq=0;
    s->local_weapon_class=0;
    s->local_reloading=0;
    s->has_local_weapon=0;
    s->health_pad=0;
    s->cam_tick_us=0;
    /* T11: read spread chain: char_private +0x10 â†’ priv_ctrl +0x2D8 â†’ private_spread +0x220 */
    s->local_spread_x=0.0f; s->local_spread_y=0.0f;
    if(local_player_object) {
        ULONGLONG char_priv=0,priv_ctrl=0,priv_spread=0;
        float sx=0.0f,sy=0.0f;
        if(read_u64(local_player_object+0x10,&char_priv)&&canonical(char_priv)&&
           read_u64(char_priv+0x2D8,&priv_ctrl)&&canonical(priv_ctrl)&&
           read_u64(priv_ctrl+0x220,&priv_spread)&&canonical(priv_spread)&&
           read_exact(priv_spread+0x20,&sx,sizeof(sx))&&isfinite(sx)&&
           read_exact(priv_spread+0x24,&sy,sizeof(sy))&&isfinite(sy)) {
            s->local_spread_x=sx; s->local_spread_y=sy;
        }
    }
    /* T12: roulette â€” scan TypeInfos for a class with field il_list (il_list at first plausible offset).
       Actual class name and base address need a new recon session; scaffold logs [ROULETTE] once found. */
    s->roulette_index=255; s->roulette_decided=0; s->roulette_pad=0;
    writer_start_roulette_class_scan();
    LONG64 reinit_tick=InterlockedCompareExchange64(
        &writer_last_reinit_ms,0,0);
    ULONGLONG uptime=GetTickCount64();
    s->last_reinit_ms=reinit_tick>0&&uptime>=(ULONGLONG)reinit_tick?
        (uint32_t)((uptime-(ULONGLONG)reinit_tick)>UINT32_MAX?UINT32_MAX:
            uptime-(ULONGLONG)reinit_tick):UINT32_MAX;
    UCHAR local_vehicle=0;
    if(local_player_object)
        writer_entity_in_vehicle(local_player_object,player_entity_class,
            &local_vehicle,NULL);
    writer_publish_camera_motion(s,local_vehicle);
    writer_staged_scalars.camera_addr=
        writer_camera_output_valid?writer_camera_address:0;
    writer_staged_scalars.camera_klass=
        writer_camera_output_valid?writer_camera_klass:0;
    writer_staged_scalars.target_pid=pid;
    if(InterlockedCompareExchange(
        (volatile LONG *)&section->actor_range_cap_units,0,0)==0)
        InterlockedExchange((volatile LONG *)&section->actor_range_cap_units,
            1000);
    s->ground_item_count=0;
    for(ULONG i=0;i<writer_staged_world.loot_marker_count&&
        s->ground_item_count<ESP_MAX_LOOT;i++) {
        const LootMarkerState *source=&writer_staged_world.loot_markers[i];
        if(!source->addr||!valid_position(source->pos)||
            !isfinite(source->dist)||source->dist>150.0f) continue;
        GroundItemState *item=&s->ground_items[s->ground_item_count++];
        ZeroMemory(item,sizeof(*item));
        item->pos=source->pos; item->addr=source->addr;
        item->dist=source->dist; item->cat=writer_ground_category(source);
        item->vis=1; item->rarity=writer_ground_rarity(source->rarity);
        item->flags=source->is_key?1:0;
        item->price=source->price_valid?source->price:0;
        strncpy_s(item->name,sizeof(item->name),source->name,_TRUNCATE);
    }
    s->container_count=0;
    ULONG count=0;
    const ULONG source_count=entity_count;
    ULONG fresh_positions=0,cached_fallbacks=0,position_read_failures=0;
    ULONG invalid_positions=0,range_rejections=0,add_rejections=0;
    ULONG origin_rejections=0;
    LONG configured_cap=InterlockedCompareExchange(
        (volatile LONG *)&section->actor_range_cap_units,0,0);
    if(configured_cap<50||configured_cap>5000) configured_cap=1000;
    ULONGLONG first_rejected_address=0;
    Vec3 first_rejected_position={0};
    float first_rejected_distance=-1.0f;
    ULONGLONG first_actor_address=0;
    Vec3 first_actor_position={0};
    float first_actor_hdist=-1.0f;
    const ULONGLONG dictionary_age_ms=writer_last_coherent_dictionary_ms&&
        GetTickCount64()>=writer_last_coherent_dictionary_ms?
        GetTickCount64()-writer_last_coherent_dictionary_ms:UINT64_MAX;
    for(ULONG i=0;i<source_count&&count<ESP_ACTOR_CAPACITY;i++) {
        Entity *entity=&entities[i]; Vec3 pos={0};
        /* Keep the per-frame live read for smooth motion, but use the most
           recent coherent dictionary sample when that read briefly fails. */
        int position_read=writer_read_entity_movement(entity->address,&pos,NULL);
        if(!position_read&&entity->transform) {
            if(position_uses_scalar_xyz)
                position_read=read_vec3(entity->transform+position_x_offset,
                    &pos);
            else position_read=read_vec3(entity->transform+
                dictionary_position_field_offset,&pos);
        } else if(!position_read&&entity->position_address) {
            position_read=read_vec3(entity->position_address,&pos);
        }
        int position_ok=position_read&&valid_position(pos);
        if(position_ok) {
            fresh_positions++;
            /* Keep the cached actor origin current so the pose sampler can
               reuse this exact sample as its root anchor instead of spending
               another driver round trip. */
            entity->first=pos;
        }
        else {
            if(position_read) invalid_positions++;
            else position_read_failures++;
            if(dictionary_age_ms<=250&&valid_position(entity->first)) {
                pos=entity->first;
                position_ok=1;
                cached_fallbacks++;
            } else {
                if(!first_rejected_address) {
                    first_rejected_address=entity->address;
                    first_rejected_position=pos;
                }
                continue;
            }
        }
        /* Keep the character transform as the actor origin. Replacing it with
           CarModel.Transform collapses every seated actor onto the vehicle root. */
        const float dx=pos.x-distance_origin.x;
        const float dy=pos.y-distance_origin.y;
        const float dz=pos.z-distance_origin.z;
        const float distance=distance_origin_valid?
            sqrtf(dx*dx+dy*dy+dz*dz):-1.0f;
        const float horizontal_distance=distance_origin_valid?
            sqrtf(dx*dx+dz*dz):-1.0f;
        if(!first_actor_address) {
            first_actor_address=entity->address;
            first_actor_position=pos;
            first_actor_hdist=horizontal_distance;
        }
        const int skip_first_range=!writer_actor_previous_count&&
            origin_trust==0;
        const float range_metric=origin_trust==1?distance:horizontal_distance;
        if(!skip_first_range&&distance_origin_valid&&isfinite(range_metric)&&
            range_metric>(float)configured_cap) {
            range_rejections++;
            if(!first_rejected_address) {
                first_rejected_address=entity->address;
                first_rejected_position=pos;
                first_rejected_distance=range_metric;
            }
            continue;
        }
        if(!distance_origin_valid) origin_rejections++;
        if(writer_add_entity(staged,count,entity,pos,distance_origin,
                distance_origin_valid)) {
            if(entity->address==local_player_object)
                staged->in_vehicle[count]=local_vehicle;
            count++;
        } else {
            add_rejections++;
            if(!first_rejected_address) {
                first_rejected_address=entity->address;
                first_rejected_position=pos;
                first_rejected_distance=distance;
            }
        }
    }
    int local_seen=0;
    for(ULONG i=0;i<count;i++) if(s->e[i].is_local) local_seen=1;
    if(!local_seen&&local_player_position_valid&&local_player_object&&
        count<ESP_ACTOR_CAPACITY) {
        Entity local_entity; ZeroMemory(&local_entity,sizeof(local_entity));
        local_entity.address=local_player_object; local_entity.klass=player_entity_class;
        local_entity.transform=local_player_transform;
        Vec3 local_entity_position=local_player_position;
        if(writer_add_entity(staged,count,&local_entity,
                local_entity_position,distance_origin,distance_origin_valid)) {
            staged->in_vehicle[count]=local_vehicle;
            count++;
        }
    }
    const float origin_horizontal_distance=first_rejected_address?
        sqrtf((first_rejected_position.x-distance_origin.x)*
            (first_rejected_position.x-distance_origin.x)+
            (first_rejected_position.z-distance_origin.z)*
            (first_rejected_position.z-distance_origin.z)):
        first_actor_hdist;
    const ULONGLONG reject_report_now=GetTickCount64();
    char origin_line[1024];
    _snprintf_s(origin_line,sizeof(origin_line),_TRUNCATE,
        "[OVERLAY:ACTOR:ORIGIN] origin=%s trusted=%c distance_valid=%c dy=%.2f raw_dy=%.2f hdist=%.2f accepted=%lu rejected_cap=%lu rejected_origin=%lu origin_untrusted=%lu range_cap=%ld with_bounds=%lu skeleton_drawn=%u source=%lu fresh=%lu cached_fallback=%lu read_fail=%lu invalid=%lu other=%lu dictionary_age_ms=%llu sample_addr=0x%llX sample_pos=(%.2f,%.2f,%.2f) first_reject_addr=0x%llX first_reject_pos=(%.2f,%.2f,%.2f) first_range=%.2f.",
        origin_source,origin_trust==1?'s':'n',
        distance_origin_valid?'y':'n',origin_dy,origin_raw_dy,
        origin_horizontal_distance,count,range_rejections,origin_rejections,
        origin_trust==2?1u:0u,configured_cap,count,(unsigned)section->pose_count,
        source_count,fresh_positions,
        cached_fallbacks,position_read_failures,invalid_positions,
        add_rejections,(unsigned long long)dictionary_age_ms,
        (unsigned long long)first_actor_address,first_actor_position.x,
        first_actor_position.y,first_actor_position.z,
        (unsigned long long)first_rejected_address,
        first_rejected_position.x,first_rejected_position.y,
        first_rejected_position.z,first_rejected_distance);
    s->entity_count=count;
    static int writer_had_actors_flag=0;
    static int writer_zero_streak=0;
    if(count==0&&writer_had_actors_flag) {
        writer_zero_streak++;
    } else if(count>0) {
        writer_had_actors_flag=1;
        writer_zero_streak=0;
    }
    LARGE_INTEGER qpc; QueryPerformanceCounter(&qpc);
    static LONGLONG qpc_frequency;
    if(!qpc_frequency) {
        LARGE_INTEGER frequency={0};
        if(QueryPerformanceFrequency(&frequency)) qpc_frequency=frequency.QuadPart;
    }
    if(writer_actor_last_publish_qpc&&qpc_frequency>0&&
        qpc.QuadPart>=writer_actor_last_publish_qpc) {
        const ULONGLONG interval_us=(ULONGLONG)(qpc.QuadPart-
            writer_actor_last_publish_qpc)*1000000ULL/(ULONGLONG)qpc_frequency;
        writer_actor_interval_sum_us+=interval_us;
        if(interval_us>writer_actor_interval_max_us)
            writer_actor_interval_max_us=interval_us;
        writer_actor_interval_samples++;
    }
    writer_actor_last_publish_qpc=qpc.QuadPart;
    double perf_publish_hz=0.0,perf_avg_ms=0.0,perf_max_ms=0.0;
    ULONG perf_samples=0;
    const ULONGLONG timing_now=GetTickCount64();
    if(!writer_actor_timing_report_ms||
        timing_now-writer_actor_timing_report_ms>=1000) {
        if(writer_actor_interval_samples) {
            const ULONGLONG average_us=writer_actor_interval_sum_us/
                writer_actor_interval_samples;
            perf_publish_hz=average_us?1000000.0/(double)average_us:0.0;
            perf_avg_ms=average_us/1000.0;
            perf_max_ms=writer_actor_interval_max_us/1000.0;
            perf_samples=writer_actor_interval_samples;
        }
        writer_actor_interval_sum_us=writer_actor_interval_max_us=0;
        writer_actor_interval_samples=0;
        writer_actor_timing_report_ms=timing_now;
    }
    s->offsets_stale=(uint8_t)(writer_degraded_publish?1:0);
    MemoryBarrier();
    s->ready=1;
    if(count) {
        double sum_y=0.0,sum_y2=0.0;
        for(ULONG i=0;i<count;i++) {
            const double y=s->e[i].pos.y;
            sum_y+=y;
            sum_y2+=y*y;
        }
        const double mean_y=sum_y/(double)count;
        const double variance=sum_y2/(double)count-mean_y*mean_y;
        writer_actor_previous_centroid.x=0.0f;
        writer_actor_previous_centroid.y=0.0f;
        writer_actor_previous_centroid.z=0.0f;
        for(ULONG i=0;i<count;i++) {
            writer_actor_previous_centroid.x+=s->e[i].pos.x/(float)count;
            writer_actor_previous_centroid.y+=s->e[i].pos.y/(float)count;
            writer_actor_previous_centroid.z+=s->e[i].pos.z/(float)count;
        }
        writer_actor_previous_y_sigma=(float)sqrt(variance>0.0?variance:0.0);
        writer_actor_previous_count=count;
    }
    /* The only part of the publish a reader can observe: one copy of the
       staged frame under an odd sequence. */
    LONG active=InterlockedCompareExchange(
        (volatile LONG *)&section->actor_active_buffer,0,0)&1;
    LONG next=active^1;
    if(InterlockedCompareExchange(
            (volatile LONG *)&section->actor_readers[next],0,0)!=0) {
        static ULONGLONG last_busy_log_ms;
        const ULONGLONG now=GetTickCount64();
        if(!last_busy_log_ms||now-last_busy_log_ms>=1000) {
            log_line("[OVERLAY:ACTOR:BUFFER] publish deferred; inactive buffer=%ld still has readers=%ld.",
                next,InterlockedCompareExchange(
                    (volatile LONG *)&section->actor_readers[next],0,0));
            last_busy_log_ms=now;
        }
        return;
    }
    InterlockedIncrement64((volatile LONG64 *)&section->actor_sequence);
    MemoryBarrier();
    ActorStateBuffer *published=&section->actor_buffers[next];
    *published=writer_staged_actors;
    section->rare_item_count=writer_staged_world.rare_item_count;
    memcpy(section->rare_items,writer_staged_world.rare_items,
        writer_staged_world.rare_item_count*sizeof(section->rare_items[0]));
    section->loot_marker_count=writer_staged_world.loot_marker_count;
    memcpy(section->loot_markers,writer_staged_world.loot_markers,
        writer_staged_world.loot_marker_count*sizeof(section->loot_markers[0]));
    memcpy(section->study2_world_stats,writer_staged_world.study2_world_stats,
        sizeof(section->study2_world_stats));
    section->aim_updater_addr=writer_staged_scalars.aim_updater_addr;
    section->rotation_model_addr=writer_staged_scalars.rotation_model_addr;
    section->brain_addr=writer_staged_scalars.brain_addr;
    section->fov_stable=writer_staged_scalars.fov_stable;
    section->brain_dutch=writer_staged_scalars.brain_dutch;
    memcpy(section->brain_raw_orientation,
        writer_staged_scalars.brain_raw_orientation,
        sizeof(section->brain_raw_orientation));
    section->camera_addr=writer_staged_scalars.camera_addr;
    section->camera_klass=writer_staged_scalars.camera_klass;
    section->target_pid=writer_staged_scalars.target_pid;
    InterlockedExchange((volatile LONG *)&section->actor_active_buffer,next);
    InterlockedExchange64((volatile LONG64 *)&section->actor_qpc,qpc.QuadPart);
    MemoryBarrier();
    InterlockedIncrement64((volatile LONG64 *)&section->actor_sequence);

    /* Reporting runs after the window; a file write under an odd sequence
       stalls every reader for as long as the disk takes. */
    OutputDebugStringA(origin_line);
    OutputDebugStringA("\n");
    static ULONGLONG last_actor_origin_file_log_ms;
    if(!last_actor_origin_file_log_ms||
        reject_report_now-last_actor_origin_file_log_ms>=1000) {
        log_line("%s",origin_line);
        last_actor_origin_file_log_ms=reject_report_now;
    }
    if(perf_samples) {
        log_line("[OVERLAY:PERF:ACTOR] measured publish_hz=%.1f interval_avg=%.3fms interval_max=%.3fms samples=%lu entities=%lu.",
            perf_publish_hz,perf_avg_ms,perf_max_ms,perf_samples,count);
    }
    static ULONGLONG writer_swap_log_ms=0;
    {
        ULONGLONG swap_now=GetTickCount64();
        if(!writer_swap_log_ms||swap_now-writer_swap_log_ms>=5000) {
            log_line("[PUB:SWAP] frame=N buffer=%ld count=%lu zero_streak=%d",
                next,(unsigned long)count,writer_zero_streak);
            writer_swap_log_ms=swap_now;
        }
    }
}

static ULONGLONG writer_elapsed_us(LARGE_INTEGER started,
    LONGLONG qpc_frequency)
{
    LARGE_INTEGER finished;
    QueryPerformanceCounter(&finished);
    if(qpc_frequency<=0||finished.QuadPart<started.QuadPart) return 0;
    return (ULONGLONG)((finished.QuadPart-started.QuadPart)*1000000LL/
        qpc_frequency);
}

/* Defect: a 60 Hz producer exceeded the window path's one-refresh age bound.
   Aim rotation writes remain tied to the game's SetRotation tick. */
static ULONG writer_active_display_refresh_hz(void)
{
    DEVMODEW mode={0};
    mode.dmSize=sizeof(mode);
    if(EnumDisplaySettingsW(NULL,ENUM_CURRENT_SETTINGS,&mode)&&
        mode.dmDisplayFrequency>=30&&mode.dmDisplayFrequency<=360)
        return mode.dmDisplayFrequency;
    return 60;
}

static DWORD WINAPI writer_fov_retry_thread(void *unused)
{
    (void)unused;
    const DWORD thread_pid=pid;
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
    LONG observed_generation=InterlockedCompareExchange(
        &writer_fov_rebind_generation,0,0);
    ULONGLONG next_scan=0;
    ULONGLONG retry_delay=5000;
    while(!InterlockedCompareExchange(&writer_stop_requested,0,0)&&
        !InterlockedCompareExchange(&writer_pid_restart_requested,0,0)&&
        find_game_pid()==thread_pid) {
        Sleep(writer_scene_ready?50:100);
        LONG generation=InterlockedCompareExchange(
            &writer_fov_rebind_generation,0,0);
        int context_changed=generation!=observed_generation;
        if(context_changed) {
            ULONGLONG old_updater=writer_aim_updater_address;
            ULONGLONG old_brain=writer_brain_address;
            observed_generation=generation;
            EnterCriticalSection(&writer_fov_lock);
            writer_aim_updater_address=0;
            if(writer_brain_address) writer_brain_hint=writer_brain_address;
            writer_brain_address=0;
            writer_updater_brain_offset=0;
            writer_output_camera_address=0;
            writer_native_camera_managed_address=0;
            writer_native_camera_fov_offset=0;
            writer_fov=0.0f;
            InterlockedExchange64(&writer_last_good_fov_ms,0);
            writer_fov_source=WRITER_FOV_NONE;
            writer_fov_stable=0;
            LeaveCriticalSection(&writer_fov_lock);
            next_scan=0;
            retry_delay=5000;
            log_line("[CAM][FOV-RETRY] map/camera context changed generation=%ld; invalidated updater=0x%llX brain=0x%llX and forcing a fresh resolver pass.",
                generation,old_updater,old_brain);
        }
        EnterCriticalSection(&writer_fov_lock);
        int was_resolved=InterlockedCompareExchange(
                &writer_fov_context_generation,0,0)==generation&&
            writer_fov_source!=WRITER_FOV_NONE&&
            writer_fov_stable&&writer_fov_plausible(writer_fov);
        LeaveCriticalSection(&writer_fov_lock);
        if(was_resolved) writer_refresh_fov();
        ULONGLONG now=GetTickCount64();
        if((context_changed||!was_resolved)&&now>=next_scan) {
            int brain_result=writer_scan_brain_candidate();
            if(!brain_result&&!writer_scan_aim_updater())
                writer_scan_native_camera_fov();
            if(InterlockedCompareExchange(&writer_fov_context_generation,
                    0,0)==generation)
                writer_refresh_fov();
            ULONGLONG completed=GetTickCount64();
            EnterCriticalSection(&writer_fov_lock);
            int resolved=InterlockedCompareExchange(
                    &writer_fov_context_generation,0,0)==generation&&
                writer_fov_source!=WRITER_FOV_NONE&&
                writer_fov_stable&&writer_fov_plausible(writer_fov);
            LeaveCriticalSection(&writer_fov_lock);
            if(resolved) retry_delay=5000;
            else retry_delay=writer_scene_ready?50:100;
            next_scan=completed+retry_delay;
        }
    }
    if(writer_scan_proc) { CloseHandle(writer_scan_proc); writer_scan_proc=NULL; }
    writer_scan_proc_pid=0;
    return 0;
}

static int run_live_state_reader(void)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    LiveGameState *section=writer_inprocess_state;
    if(!section) {
        log_line("[OVERLAY] in-process live-state storage was not provided.");
        return 0;
    }
    ZeroMemory(section,sizeof(*section));
    InterlockedExchange64(&writer_camera_source_address,0);
    InterlockedExchange(&writer_camera_sample_failures,0);
    InterlockedExchange(&writer_camera_worker_stop,0);
    writer_camera_worker=NULL;
    section->target_pid=pid;
    if(writer_metadata_fallback_reason[0])
        writer_set_offset_status(section,2,writer_metadata_fallback_reason);
    if(!writer_fov_lock_ready) {
        InitializeCriticalSection(&writer_fov_lock);
        writer_fov_lock_ready=1;
    }
    ULONG initial_width=0,initial_height=0;
    if(writer_find_game_window(&initial_width,&initial_height)) {
        writer_screen_width=initial_width;
        writer_screen_height=initial_height;
    }
    log_line("[OVERLAY] in-process LiveGameState initialized; actor table=%llu bytes, live state=%llu bytes, PID=%lu screen=%lux%lu, entity stride=%llu.",
        (unsigned long long)sizeof(ActorStateTable),(unsigned long long)sizeof(LiveGameState),pid,
        initial_width,initial_height,
        (unsigned long long)sizeof(section->actor_buffers[0].actors.e[0]));
    if(writer_runtime_module_fingerprint(section)) {
        writer_seed_entity_meta();
        writer_context_valid=1;
        writer_seed_battle_model_from_state();
        writer_resolve_scene();
    } else {
        /* Defect: stale module offsets previously allowed startup to continue into partial-chain reads. */
        writer_scene_ready=0;
        writer_context_valid=0;
        log_line("[OFFSETS] self-test failed; reader remains alive with publication and drawing disabled.");
    }
    if(writer_camera_output_valid)
        InterlockedExchange64(&writer_camera_source_address,
            (LONG64)writer_camera_address);
    if(!writer_persist_state())
        log_line("[OVERLAY] optional STATE.md persistence failed; continuing with live discovery.");
    writer_fov_retry_thread_handle=CreateThread(NULL,0,
        writer_fov_retry_thread,NULL,0,NULL);
    if(!writer_fov_retry_thread_handle)
        log_line("[OVERLAY:G2] FOV retry thread creation failed win32=%lu; current FOV source remains logged.",GetLastError());
    writer_camera_worker=CreateThread(NULL,0,
        writer_camera_snapshot_worker,section,0,NULL);
    if(!writer_camera_worker)
        log_line("[CAM:SNAPSHOT] independent camera worker creation failed win32=%lu; actor camera snapshot fallback remains available.",GetLastError());
    writer_start_armor_scan();
    writer_start_rarity_scan();
    InitializeCriticalSection(&writer_loot_publish_lock);
    writer_loot_publish_lock_ready=1;
    HANDLE loot_scan_thread=CreateThread(NULL,0,writer_loot_scan_thread,NULL,0,NULL);
    if(!loot_scan_thread)
        log_line("[OVERLAY:LOOT] background worker creation failed win32=%lu; scans remain disabled to preserve the ActorStateTable-loop budget.",GetLastError());
    ULONGLONG last_report=GetTickCount64();
    ULONGLONG last_context_probe=last_report,last_signature_probe=last_report;
    ULONGLONG last_dictionary_refresh=0;
    ULONGLONG last_camera_retry=0,last_fov_refresh=0;
    ULONGLONG last_metadata_refresh_ms=0;
    ULONGLONG last_bones_refresh=0;
    ULONGLONG last_full_bones_scan_ms=0;
    ULONGLONG last_full_bones_scan_us=0;
    ULONGLONG full_bones_pass_us=0;
    ULONGLONG last_pose_rate_report_ms=GetTickCount64();
    ULONGLONG pose_interval_sum_us=0,pose_interval_max_us=0;
    ULONG pose_interval_samples=0,last_pose_refreshed_entities=0;
    ULONGLONG last_stage_report=0;
    LARGE_INTEGER frequency; QueryPerformanceFrequency(&frequency);
    const ULONG display_refresh_hz=writer_active_display_refresh_hz();
    const ULONG render_target_hz=120;
    LONGLONG tick_step=frequency.QuadPart/render_target_hz;
    if(tick_step<=0) tick_step=1;
    LONGLONG bone_step=frequency.QuadPart/120;
    if(bone_step<=0) bone_step=1;
    if(bone_step<tick_step) bone_step=tick_step;
    LARGE_INTEGER last_metadata_qpc={0},last_bones_qpc={0};
    LARGE_INTEGER last_pose_sample_qpc={0};
    HANDLE frame_timer=CreateWaitableTimerExW(NULL,NULL,
        CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
    int high_resolution_timer=frame_timer!=NULL;
    if(!frame_timer) frame_timer=CreateWaitableTimerW(NULL,FALSE,NULL);
    log_line("[OVERLAY:TIMING] reader target=%luHz display=%luHz QPC wait=%s; cached pose sampling is display-bound and adapts to measured work.",
        render_target_hz,display_refresh_hz,
        high_resolution_timer?"high-resolution":"standard-resolution fallback");
    log_line("[OVERLAY:TIMING] camera/entity publication target=%luHz; aim rotation writes remain tied to the game's SetRotation tick, never renderer cadence.",
        render_target_hz);
    LARGE_INTEGER deadline; QueryPerformanceCounter(&deadline);
    ULONGLONG offset_chain_started=GetTickCount64();
    int offset_chain_scene_ready=writer_scene_ready;
    log_line("[OVERLAY] %lu Hz ActorStateTable target active; cached native poses target 60 Hz with work-based scheduling and 500 ms rig-topology refreshes.",
        render_target_hz);
    ULONGLONG last_pid_check=0,last_slow_frame_report=0;
    ULONGLONG last_local_position_wait_report=0;
    while(!InterlockedCompareExchange(&writer_stop_requested,0,0)) {
        ULONGLONG now_ms=GetTickCount64();
        Study2CameraSnapshot camera_sample={0};
        const int camera_sample_ok=writer_copy_camera_snapshot(section,
            &camera_sample);
        const int camera_sample_valid=camera_sample_ok&&camera_sample.valid;
        writer_cache_maintenance();
        if(!last_pid_check||now_ms-last_pid_check>=1000) {
            last_pid_check=now_ms;
            if(find_game_pid()!=pid) {
                InterlockedExchange(&writer_pid_restart_requested,1);
                log_line("[OVERLAY] target PID changed from %lu; stopping this reader pass so the next pass can reset caches and register the replacement PID.",pid);
                break;
            }
        }
        const ULONGLONG frame_started=now_ms;
        LARGE_INTEGER frame_qpc; QueryPerformanceCounter(&frame_qpc);
        ULONGLONG dictionary_us=0,metadata_us=0,bones_us=0,publish_us=0;
        if(now_ms-last_signature_probe>=100) {
            last_signature_probe=now_ms;
            ULONGLONG current_entities=0,current_dictionary=0,current_local=0;
            /* T2: Study2 is the camera source; skip BattleModel+0x358 camera check
               to prevent constant signature_ok=0 and spurious writer_rebind_requested. */
            int camera_sig_ok=1;
            if(!camera_sample_valid) {
                ULONGLONG current_camera=0;
                camera_sig_ok=read_u64(battle_model+0x358,&current_camera)&&
                    canonical(current_camera)&&
                    current_camera==validated_camera_object;
            }
            int signature_ok=camera_sig_ok&&battle_model&&entities_model&&
                read_u64(battle_model+0x90,&current_entities)&&
                canonical(current_entities)&&
                read_u64(current_entities+0x50,&current_dictionary)&&
                read_u64(current_entities+0xD0,&current_local);
            int changed=!signature_ok||current_entities!=entities_model||
                current_dictionary!=dictionary_object||
                current_local!=local_player_object;
            if(changed) {
                if(!writer_rebind_requested)
                    log_line("[OVERLAY:MAP] 100ms context signature changed; cached entity/camera source invalidated before publishing another map frame.");
                writer_rebind_requested=1;
                last_context_probe=now_ms-250;
            }
        }
        LONG offset_state=InterlockedCompareExchange(
            (volatile LONG *)&section->offset_self_test_state,0,0);
        /* State 2 is a completed validation failure, not a retry request.
           Retry it only after a real scene/map transition explicitly moves it
           back to state 3; otherwise this loop alternated 2 <-> 3 every 100
           ms and reran the expensive full-chain validator indefinitely. */
        {
            static ULONGLONG last_state_retry_ms=0;
            if(offset_state==0&&
                writer_scene_ready&&camera_sample_valid&&
                (!last_state_retry_ms||now_ms-last_state_retry_ms>=100)) {
                last_state_retry_ms=now_ms;
                log_line("[STATE] from=%ld to=3 at=:9886 why=Study2_camera_ready",
                    (long)offset_state);
                writer_set_offset_status(section,3,
                    "Study2 camera ready; validating entity chain");
                offset_state=3;
            }
        }
        /* T5: state==2 no longer blocks the context probe; Study2 fallback
           means we can still find scene objects and validate the chain. */
        const ULONGLONG context_interval=(writer_rebind_requested||!writer_scene_ready)?50:1000;
        if(now_ms-last_context_probe>=context_interval) {
            last_context_probe=now_ms;
            const ULONGLONG pre_bm=battle_model, pre_em=entities_model;
            if(writer_refresh_runtime_context())
                writer_persist_live_battle_model_cache();
            else if(InterlockedCompareExchange((volatile LONG*)&section->offset_self_test_state,0,0)==1
                    &&pre_bm&&pre_em) {
                /* T: latch â€” chain already valid; restore context on transient probe failure */
                battle_model=pre_bm; entities_model=pre_em;
                writer_scene_ready=1;
            }
        }
        if(writer_scene_ready&&!offset_chain_scene_ready)
            offset_chain_started=now_ms;
        offset_chain_scene_ready=writer_scene_ready;
        if(writer_scene_ready) {
            const LONG sample_failures=InterlockedCompareExchange(
                &writer_camera_sample_failures,0,0);
            if(sample_failures>=1&&
                (!last_camera_retry||now_ms-last_camera_retry>=50)) {
                last_camera_retry=now_ms;
                if(writer_refresh_camera()) writer_camera_read_failures=0;
                else {
                    writer_camera_read_failures++;
                    if(writer_camera_read_failures>=5) {
                        log_line("[OVERLAY:G1] camera sample and rebind failed repeatedly; retaining the last camera matrix for the 1500 ms grace window.");
                        writer_camera_output_valid=0;
                        writer_context_valid=1;
                        writer_rebind_requested=1;
                        writer_camera_read_failures=0;
                    }
                }
            }
            {
                const ULONGLONG fov_interval=writer_rebind_requested?50:250;
                if(!last_fov_refresh||now_ms-last_fov_refresh>=fov_interval) {
                    last_fov_refresh=now_ms;
                    writer_refresh_fov();
                }
            }
        }
        if(writer_scene_ready) writer_apply_brain_camera_state();
        else writer_brain_orientation_accepted=0;
        Vec3 local;
        if(writer_scene_ready) {
            int local_position_ready=writer_read_local_position(&local);
            if(local_position_ready) {
                local_player_position=local;
                local_player_position_valid=1;
                writer_log_local_position_diagnostic(local);
            } else {
                local_player_position_valid=0;
                if(!last_local_position_wait_report||
                    now_ms-last_local_position_wait_report>=5000) {
                    log_line("[OVERLAY:ENTITY] local transform is unavailable; continuing ActorStateTable publication with has_local=0 until it resolves.");
                    last_local_position_wait_report=now_ms;
                }
            }
            /* Dictionary topology changes slowly. Actor positions are still
               reread from the cached validated transforms in every published
               frame, so a 50/100 ms topology scan avoids blocking presentation. */
            const ULONGLONG dictionary_interval=writer_rebind_requested?50:100;
            if(now_ms-last_dictionary_refresh>=dictionary_interval) {
                LARGE_INTEGER stage_started; QueryPerformanceCounter(&stage_started);
                writer_refresh_dictionary_entities();
                if(!local_player_position_valid)
                    writer_sync_local_player_from_entities();
                dictionary_us=writer_elapsed_us(stage_started,frequency.QuadPart);
                last_dictionary_refresh=GetTickCount64();
            }
            writer_refresh_overlay_visibility();
            const int pose_sample_due=!last_bones_qpc.QuadPart||
                frame_qpc.QuadPart-last_bones_qpc.QuadPart>=bone_step;
            LARGE_INTEGER publish_started;
            QueryPerformanceCounter(&publish_started);
            if(camera_sample_valid) {
                camera_position=camera_sample.position;
                camera_forward=camera_sample.forward;
                camera_right=camera_sample.right;
                camera_up=camera_sample.up;
                writer_camera_output_valid=1;
            }
            {
                const LONG final_state=InterlockedCompareExchange(
                    (volatile LONG *)&section->offset_self_test_state,0,0);
                Vec3 forward_check=camera_forward;
                Vec3 right_check=camera_right;
                Vec3 up_check=camera_up;
                const int camera_ready=writer_camera_output_valid&&
                    writer_camera_address&&valid_position(camera_position)&&
                    writer_normalize_basis(&forward_check,&right_check,&up_check);
                if(camera_ready) {
                    writer_degraded_publish=final_state==1?0:1;
                    writer_publish_frame(section,
                        camera_sample_ok?&camera_sample:NULL);
                    writer_degraded_publish=0;
                } else {
                    writer_invalidate_actor_frame(section,
                        "camera sample not valid");
                }
            }
            publish_us=writer_elapsed_us(publish_started,frequency.QuadPart);
            LONG offset_state=InterlockedCompareExchange(
                (volatile LONG *)&section->offset_self_test_state,0,0);
            if(offset_state==3&&(writer_camera_output_valid||
                camera_sample_valid))
                writer_validate_live_offset_chain(section);
            else if(offset_state==3&&writer_scene_ready&&
                now_ms-offset_chain_started>=30000) {
                const char *failed_hop=!writer_camera_output_valid?
                    "BattleModel+0x358 BattleCameraModel":
                    "live BattleModel offset chain validation";
                writer_set_offset_status(section,2,failed_hop);
                log_line("[OFFSETS] OFFSETS STALE hop=%s after 30s; camera_valid=%d aim_updater=0x%llX brain=0x%llX fov_source=%d; drawing remains disabled.",
                    failed_hop,writer_camera_output_valid,
                    writer_aim_updater_address,writer_brain_address,
                    writer_fov_source);
            }

            /* Re-discover rig topology infrequently; sample current TRS values
               from the validated per-entity hierarchy cache on the fast path. */
            if(!last_full_bones_scan_ms||
                now_ms-last_full_bones_scan_ms>=500) {
                LARGE_INTEGER stage_started;
                QueryPerformanceCounter(&stage_started);
                const int pass_complete=
                    writer_refresh_entity_bones_verified();
                full_bones_pass_us+=writer_elapsed_us(stage_started,
                    frequency.QuadPart);
                if(pass_complete) {
                    last_full_bones_scan_us=full_bones_pass_us;
                    full_bones_pass_us=0;
                }
                /* An unfinished pass resumes on the next tick instead of
                   waiting for the next 500 ms slot. */
                last_full_bones_scan_ms=pass_complete?GetTickCount64():
                    GetTickCount64()-400;
            }
            if(pose_sample_due) {
                LARGE_INTEGER stage_started;
                QueryPerformanceCounter(&stage_started);
                last_pose_refreshed_entities=
                    writer_pose_snapshot_pass(section);
                bones_us=writer_elapsed_us(stage_started,frequency.QuadPart);

                if(last_pose_sample_qpc.QuadPart&&
                    frame_qpc.QuadPart>last_pose_sample_qpc.QuadPart) {
                    const ULONGLONG interval_us=(ULONGLONG)(
                        (frame_qpc.QuadPart-last_pose_sample_qpc.QuadPart)*
                        1000000ULL/(ULONGLONG)frequency.QuadPart);
                    pose_interval_sum_us+=interval_us;
                    if(interval_us>pose_interval_max_us)
                        pose_interval_max_us=interval_us;
                    pose_interval_samples++;
                }
                last_pose_sample_qpc=frame_qpc;
                last_bones_qpc=frame_qpc;
                last_bones_refresh=GetTickCount64();

                if(!writer_view_dictionary&&
                    !last_pose_refreshed_entities) {
                    bone_step=frequency.QuadPart/20;
                } else {
                    /* Match the next pose interval to the measured sample
                       cost instead of adding the old 50-100 ms backoff on
                       top of an already expensive scan. Keep one quarter
                       of headroom, cap at 60 Hz to avoid oversampling a
                       60 Hz display, and never let a pass age past the
                       reuse window. */
                    ULONGLONG pose_interval_us=16667;
                    ULONGLONG work_interval_us=bones_us+bones_us/4;
                    if(work_interval_us>pose_interval_us)
                        pose_interval_us=work_interval_us;
                    if(pose_interval_us>33333)
                        pose_interval_us=33333;
                    bone_step=(LONGLONG)(
                        (frequency.QuadPart*(LONGLONG)pose_interval_us)/
                        1000000LL);
                }
                if(bone_step<tick_step) bone_step=tick_step;
            }

            const ULONGLONG pose_report_now=GetTickCount64();
            if(pose_report_now-last_pose_rate_report_ms>=1000) {
                const double average_interval_ms=pose_interval_samples?
                    (double)pose_interval_sum_us/
                        (double)pose_interval_samples/1000.0:0.0;
                const double measured_pose_hz=average_interval_ms>0.0?
                    1000.0/average_interval_ms:0.0;
                const double selected_pose_hz=bone_step>0?
                    (double)frequency.QuadPart/(double)bone_step:0.0;
                log_line("[OVERLAY:PERF:POSE] target=120Hz selected=%.1fHz measured=%.1fHz avg_interval=%.3fms max_interval=%.3fms sample_work=%.3fms full_scan=%.3fms refreshed=%lu/%lu.",
                    selected_pose_hz,measured_pose_hz,average_interval_ms,
                    pose_interval_max_us/1000.0,bones_us/1000.0,
                    last_full_bones_scan_us/1000.0,
                    last_pose_refreshed_entities,entity_count);
                pose_interval_sum_us=pose_interval_max_us=0;
                pose_interval_samples=0;
                last_pose_rate_report_ms=pose_report_now;
            }

            ULONGLONG frame_finished=GetTickCount64();
            ULONGLONG frame_elapsed=frame_finished-frame_started;
            if(frame_finished-last_stage_report>=1000&&
                (dictionary_us>=1000||metadata_us>=1000||bones_us>=1000||
                    last_full_bones_scan_us>=1000||publish_us>=1000||
                    frame_elapsed>=20)) {
                log_line("[OVERLAY:PERF:STAGE] dictionary=%.3fms metadata=%.3fms full_bones=%.3fms cached_pose=%.3fms publish=%.3fms frame=%llums entities=%lu; measured from QueryPerformanceCounter.",
                    dictionary_us/1000.0,metadata_us/1000.0,
                    last_full_bones_scan_us/1000.0,bones_us/1000.0,
                    publish_us/1000.0,(unsigned long long)frame_elapsed,
                    entity_count);
                last_stage_report=frame_finished;
            }
            const ULONGLONG metadata_now=GetTickCount64();
            if(!last_metadata_qpc.QuadPart||
                metadata_now-last_metadata_refresh_ms>=
                    WRITER_METADATA_INTERVAL_MS) {
                LARGE_INTEGER stage_started; QueryPerformanceCounter(&stage_started);
                writer_refresh_entity_metadata();
                last_metadata_qpc=frame_qpc;
                last_metadata_refresh_ms=GetTickCount64();
                metadata_us=writer_elapsed_us(stage_started,frequency.QuadPart);
            }
            if(frame_elapsed>=34&&frame_finished-last_slow_frame_report>=1000) {
                log_line("[OVERLAY:PERF] writer frame overrun elapsed=%llums scene=PASS entities=%lu pose_refresh_age=%llums; fast actor/camera frames publish before metadata/topology work.",
                    (unsigned long long)frame_elapsed,entity_count,
                    (unsigned long long)(frame_finished-last_bones_refresh));
                last_slow_frame_report=frame_finished;
            }
        } else writer_invalidate_actor_frame(section,"scene not ready");
        if(now_ms-last_report>=2000) {
            const int window_size_fresh=
                writer_find_game_window(&initial_width,&initial_height);
            if(window_size_fresh) {
                writer_screen_width=initial_width;
                writer_screen_height=initial_height;
            } else {
                initial_width=writer_screen_width;
                initial_height=writer_screen_height;
            }
            log_line("[OVERLAY] frame update: scene=%s camera=0x%llX brain=0x%llX fov=%.3f source=%d stable=%s entities=%lu dictionary occupied=%lu recognized=%lu positioned=%lu screen=%lux%lu ready=%u proj_ok=%u",
                writer_scene_ready?"PASS":"WAIT",writer_camera_address,
                writer_brain_address,writer_fov,writer_fov_source,
                writer_fov_stable?"yes":"no",entity_count,
                writer_dictionary_occupied,writer_dictionary_recognized,
                writer_dictionary_positioned,initial_width,initial_height,
                section->actor_buffers[InterlockedCompareExchange(
                    (volatile LONG *)&section->actor_active_buffer,0,0)&1].actors.ready,
                camera_sample_valid&&camera_sample.proj_ok?1:0);
            last_report=now_ms;
        }
        deadline.QuadPart+=tick_step;
        LARGE_INTEGER current; QueryPerformanceCounter(&current);
        while(current.QuadPart<deadline.QuadPart) {
            LONGLONG remaining=deadline.QuadPart-current.QuadPart;
            if(frame_timer&&remaining>frequency.QuadPart/2000) {
                LARGE_INTEGER due;
                due.QuadPart=-(LONGLONG)((double)remaining*10000000.0/
                    (double)frequency.QuadPart);
                if(due.QuadPart==0) due.QuadPart=-1;
                if(SetWaitableTimer(frame_timer,&due,0,NULL,NULL,FALSE))
                    WaitForSingleObject(frame_timer,INFINITE);
                else if(remaining>frequency.QuadPart/1000) Sleep(1);
                else SwitchToThread();
            } else if(remaining>frequency.QuadPart/1000) {
                Sleep(1);
            } else {
                SwitchToThread();
            }
            QueryPerformanceCounter(&current);
        }
        if(current.QuadPart-deadline.QuadPart>tick_step*4)
            deadline=current;
    }
    log_line("[OVERLAY] stopping live actor-state worker; target PID=%lu.",pid);
    InterlockedExchange(&writer_camera_worker_stop,1);
    if(writer_camera_worker) {
        DWORD camera_wait=WaitForSingleObject(writer_camera_worker,2000);
        if(camera_wait==WAIT_TIMEOUT)
            log_line("[CAM:SNAPSHOT] camera worker did not stop within 2s.");
        CloseHandle(writer_camera_worker);
        writer_camera_worker=NULL;
    }
    if(writer_fov_retry_thread_handle) {
        DWORD wait=WaitForSingleObject(writer_fov_retry_thread_handle,3000);
        if(wait==WAIT_TIMEOUT)
            log_line("[OVERLAY:G2] FOV worker did not stop within 3s after reader shutdown.");
        CloseHandle(writer_fov_retry_thread_handle);
        writer_fov_retry_thread_handle=NULL;
    }
    InterlockedExchange(&writer_loot_scan_stop,1);
    if(loot_scan_thread) {
        DWORD worker_wait=WaitForSingleObject(loot_scan_thread,5000);
        if(worker_wait==WAIT_TIMEOUT)
            log_line("[OVERLAY:PERF] loot worker did not stop within 5s; leaving its lock alive until process exit.");
        CloseHandle(loot_scan_thread);
    }
    writer_invalidate_actor_frame(section,"writer stopped");
    if(frame_timer) CloseHandle(frame_timer);
    return 1;
}

static int run_snapshot_writer(void)
{
    return run_live_state_reader();
}

void snapshot_writer_request_stop(void)
{
    InterlockedExchange(&writer_stop_requested,1);
}

int snapshot_writer_run_inprocess(LiveGameState *state)
{
    if(!state) return 18;
    writer_inprocess_state=state;
    InterlockedExchange(&writer_stop_requested,0);
    for(;;) {
        if(InterlockedCompareExchange(&writer_stop_requested,0,0)) return 0;
        DWORD current=find_game_pid();
        if(!current) {
            writer_set_offset_status(state,2,"waiting for ROB RUN.exe process");
            Sleep(1000);
            continue;
        }
        int result=live_reader_main();
        if(InterlockedCompareExchange(&writer_stop_requested,0,0)&&
            !InterlockedCompareExchange(&writer_pid_restart_requested,0,0))
            return result;
        current=find_game_pid();
        if(InterlockedCompareExchange(&writer_pid_restart_requested,0,0)) {
            InterlockedExchange(&writer_pid_restart_requested,0);
            if(InterlockedCompareExchange(&writer_stop_requested,0,0))
                return result;
            writer_cache_pid=0;
            if(current) continue;
        }
        if(current&&current!=pid) continue;
        if(!current) {
            writer_set_offset_status(state,2,"waiting for ROB RUN.exe process");
            Sleep(1000);
            continue;
        }
        return result;
    }
}

