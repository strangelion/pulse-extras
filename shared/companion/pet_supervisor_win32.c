#include "pet_supervisor_win32.h"
#include "pet_builtin_shared_win32.h"
#ifdef PULSE_PET_BROKER
#include "pet_render_host_win32.h"
#endif
#include "../process/image_win32.h"
#include "../process/job_win32.h"
#include "../process/metrics_win32.h"
#include <wchar.h>
#include <stdlib.h>
#include <string.h>
#include <psapi.h>

#define PATH_CAP 1024u
#define CMD_CAP 2600u
#define STOP_MAX_MS 5000u

/* 0 = none, 1 = legacy singleton, 2 = group. Group identity is worker-owned. */
static LONG live_owner = 0;
static pet_supervisor_group *active_group = NULL;
static BOOL adaptive_admission=FALSE;
static uint64_t cursor_sampled_ms=0;
static BOOL cursor_sampled=FALSE;
static POINT cursor_previous={0};
static BOOL cursor_previous_valid=FALSE;
static uint64_t cursor_moved_ms=0;
static HANDLE builtin_shared=NULL; /* worker-owned, read-only */
static void release_builtin_shared(void){
    if(builtin_shared){CloseHandle(builtin_shared);builtin_shared=NULL;}
}
static uint64_t group_charge(const pet_supervisor_group *group);
/* Private sidecars, never included in caller-owned ABI v2 storage. */
static pet_render_diag *render_views[PET_GROUP_MAX];
static BOOL builtin_offered[PET_GROUP_MAX]; /* trusted supervisor-side eligibility */
static uint64_t render_previous[PET_GROUP_MAX],render_sampled[PET_GROUP_MAX];
#ifdef PULSE_PET_BROKER
/* Exactly one active group is admitted by live_owner. Keep private broker
 * state with that native owner, not in caller-allocated v2 ABI storage.
 * The same serialized group worker owns all access and cleanup. */
/* Two lazily created, independently contained brokers. Never start an
 * additional service merely because a mailbox allocation failed. */
#define PET_BROKER_POOL_LIMIT 2u
static pet_render_host *render_hosts[PET_BROKER_POOL_LIMIT];
static BOOL render_attempted[PET_BROKER_POOL_LIMIT];
static void close_render_pool(void){
    for(unsigned i=0;i<PET_BROKER_POOL_LIMIT;i++){
        pet_render_host_close(&render_hosts[i]);
        render_attempted[i]=FALSE;
    }
}
static void retire_idle_overflow(uint64_t now){
    /* Keep the primary warm; reclaim only an empty secondary. A failed
     * service is never retried within the same session. */
    pet_render_reap result=pet_render_host_reap_idle(&render_hosts[1],now,15000u);
    if(result==PET_RENDER_REAP_CLEAN)render_attempted[1]=FALSE;
}
static BOOL broker_budget(const pet_supervisor_group *group,SIZE_T per){
    uint64_t charged=group_charge(group); /* includes pending child */
    if(charged>group->commit_budget||PET_CHILD_COMMIT_LIMIT>group->commit_budget-charged)return FALSE;
    MEMORYSTATUSEX memory={0};memory.dwLength=sizeof(memory);
    uint64_t need=PET_GROUP_MEMORY_HEADROOM+per+PET_CHILD_COMMIT_LIMIT;
    return GlobalMemoryStatusEx(&memory)&&memory.ullAvailPhys>=need&&memory.ullAvailPageFile>=need;
}
static BOOL offer_render_pool(const pet_supervisor_group *group,const wchar_t *image,wchar_t *env,
    const wchar_t *cwd,unsigned scale,pet_render_offer *offer){
    SIZE_T per=group->capture_crashes?2*PET_CHILD_COMMIT_LIMIT:PET_CHILD_COMMIT_LIMIT;
    for(unsigned i=0;i<PET_BROKER_POOL_LIMIT;i++){
        if(pet_render_host_offer_mode(render_hosts[i],offer,scale,PET_RENDER_COMPOSITION))return TRUE;
    }
    for(unsigned i=0;i<PET_BROKER_POOL_LIMIT;i++){
        if(render_attempted[i])continue;
        /* Second broker is an adaptive-mode overflow shard only. */
        if(i&&(!adaptive_admission||!pet_render_host_full(render_hosts[i-1])))return FALSE;
        if(!broker_budget(group,per))return FALSE;
        render_attempted[i]=TRUE;
        render_hosts[i]=pet_render_host_open(image,env,cwd);
        return pet_render_host_offer_mode(render_hosts[i],offer,scale,PET_RENDER_COMPOSITION);
    }
    return FALSE;
}
#endif

static void release_child(pet_supervisor *owner) {
    if (!owner || !owner->job) return;
    CloseHandle(owner->job); /* KILL_ON_JOB_CLOSE; never inherited */
    if (owner->process) CloseHandle(owner->process);
    if (owner->stop) CloseHandle(owner->stop);
    if (owner->state_slot) UnmapViewOfFile((const void *)owner->state_slot);
    if (owner->state_mapping) CloseHandle(owner->state_mapping);
    if (owner->state_event) CloseHandle(owner->state_event);
    if (owner->ready_event) CloseHandle(owner->ready_event);
    *owner = (pet_supervisor){0};
}

void pet_child_abandon(pet_supervisor *owner) {
    if (!owner || !owner->job) return;
    release_child(owner);
    InterlockedExchange(&live_owner, 0);
}

/* Strict structured DOS path and package ID. The child performs full
 * package validation and holds the actual asset handles during its lifetime.
 * The caller must supply an independently validated private asset root. */
static BOOL package_args(const wchar_t *directory, const wchar_t *id) {
    if (!directory || !id) return FALSE;
    size_t n = 0;
    while (n < PATH_CAP && directory[n]) ++n;
    if (n < 4 || n >= PATH_CAP ||
        !((directory[0] >= L'A' && directory[0] <= L'Z') ||
          (directory[0] >= L'a' && directory[0] <= L'z')) ||
        directory[1] != L':' || directory[2] != L'\\') return FALSE;
    size_t component = 3;
    for (size_t i = 3; i <= n; ++i) {
        wchar_t ch = directory[i];
        if (ch == L'\\' || !ch) {
            if (i == component || directory[i - 1] == L'.' || directory[i - 1] == L' ') return FALSE;
            component = i + 1;
        } else if (ch < 32 || ch == L'"' || ch == L'/' || ch == L':' ||
            ch == L'*' || ch == L'?' || ch == L'<' || ch == L'>' || ch == L'|') return FALSE;
    }
    wchar_t drive[] = {directory[0], L':', L'\\', 0};
    if (GetDriveTypeW(drive) != DRIVE_FIXED) return FALSE;
    size_t len = 0;
    while (len <= 64 && id[len]) {
        wchar_t ch = id[len];
        if (!((ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') ||
              (len && (ch == L'-' || ch == L'_')))) return FALSE;
        ++len;
    }
    return len && len <= 64 && wcscmp(id, L"builtin") != 0;
}

/* Launch the same already pinned/verified image in a separate diagnostic
 * job. No broad handle inheritance, no host DbgHelp calls. The renderer
 * remains suspended until this monitor confirms debugger attachment. */
static void release_monitor(pet_crash_monitor *monitor) {
    if (!monitor) return;
    if (monitor->job) CloseHandle(monitor->job);
    if (monitor->process) CloseHandle(monitor->process);
    if (monitor->capture_event) CloseHandle(monitor->capture_event);
    *monitor = (pet_crash_monitor){0};
}

static BOOL start_monitor(pet_crash_monitor *monitor, const wchar_t *image,
    HANDLE target, wchar_t *env, const wchar_t *cwd) {
    HANDLE ready = NULL, capture_event = NULL, inherited[3] = {0}, job = NULL;
    PROCESS_INFORMATION child = {0};
    LPPROC_THREAD_ATTRIBUTE_LIST attributes = NULL;
    BOOL initialized = FALSE, success = FALSE;
    SIZE_T bytes = 0;
    wchar_t command[CMD_CAP];
    ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    capture_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    job = CreateJobObjectW(NULL, NULL);
    if (!ready || !capture_event || !job ||
        !pulse_job_configure(job, 1, PET_CHILD_COMMIT_LIMIT, PET_CHILD_COMMIT_LIMIT) ||
        !DuplicateHandle(GetCurrentProcess(), target, GetCurrentProcess(), &inherited[0],
            PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_DUP_HANDLE | SYNCHRONIZE, TRUE, 0) ||
        !DuplicateHandle(GetCurrentProcess(), ready, GetCurrentProcess(), &inherited[1],
            EVENT_MODIFY_STATE, TRUE, 0) ||
        !DuplicateHandle(GetCurrentProcess(), capture_event, GetCurrentProcess(), &inherited[2],
            EVENT_MODIFY_STATE, TRUE, 0)) goto done;
    InitializeProcThreadAttributeList(NULL, 2, 0, &bytes);
    if (!bytes || bytes > 65536) goto done;
    attributes = malloc(bytes);
    if (!attributes || !InitializeProcThreadAttributeList(attributes, 2, 0, &bytes)) goto done;
    initialized = TRUE;
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            inherited, sizeof(inherited), NULL, NULL) ||
        !UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
            &job, sizeof(job), NULL, NULL)) goto done;
    int n = swprintf(command, CMD_CAP, L"\"%ls\" --crash-watch %llu %llu %llu", image,
        (unsigned long long)(uintptr_t)inherited[0], (unsigned long long)(uintptr_t)inherited[1],
        (unsigned long long)(uintptr_t)inherited[2]);
    if (n <= 0 || n >= (int)CMD_CAP) goto done;
    STARTUPINFOEXW startup = {0};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = attributes;
    if (!CreateProcessW(image, command, NULL, NULL, TRUE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED |
        CREATE_NO_WINDOW, env, cwd, &startup.StartupInfo, &child)) goto done;
    monitor->job = job; job = NULL;
    monitor->process = child.hProcess;
    monitor->capture_event = capture_event; capture_event = NULL;
    BOOL contained = FALSE;
    if (!IsProcessInJob(child.hProcess, monitor->job, &contained)) goto done;
    if (!contained) { SetLastError(ERROR_ACCESS_DENIED); goto done; }
    DWORD previous = ResumeThread(child.hThread);
    if (previous == (DWORD)-1) goto done;
    if (previous != 1) {
        SetLastError(0x20080000u | (previous & 0xffffu));
        goto done;
    }
    HANDLE waits[] = {ready, child.hProcess};
    DWORD wait = WaitForMultipleObjects(2, waits, FALSE, 3000);
    if (wait == WAIT_OBJECT_0) {
        success = WaitForSingleObject(child.hProcess, 0) == WAIT_TIMEOUT;
        if (!success) SetLastError(ERROR_PROCESS_ABORTED);
    } else if (wait == WAIT_TIMEOUT) {
        SetLastError(ERROR_TIMEOUT);
    } else if (wait == WAIT_OBJECT_0 + 1) {
        DWORD code = 0;
        /* Private watcher startup failures use the Win32 application
         * error bit. Preserve the phase/error through cleanup. */
        if (GetExitCodeProcess(child.hProcess, &code) && (code & 0x20000000u))
            SetLastError(code);
        else
            SetLastError(ERROR_PROCESS_ABORTED);
    }
done: ;
    DWORD startup_error = success ? ERROR_SUCCESS : GetLastError();
    if (child.hThread) CloseHandle(child.hThread);
    if (initialized) DeleteProcThreadAttributeList(attributes);
    free(attributes);
    for (unsigned i = 0; i < 3; ++i) if (inherited[i]) CloseHandle(inherited[i]);
    if (ready) CloseHandle(ready);
    if (capture_event) CloseHandle(capture_event);
    if (job) CloseHandle(job);
    if (!success) SetLastError(startup_error ? startup_error : ERROR_GEN_FAILURE);
    return success;
}

static pet_child_result start_child(pet_supervisor *owner, const wchar_t *approved_exe,
    const pet_child_options *options, const wchar_t *directory, const wchar_t *package_id, const wchar_t *expected_sha, const uint8_t *image_sha, pet_crash_monitor *monitor, pet_supervisor_group *group, pet_render_diag **diag_out) {
    if (!owner || !options || options->scale < PET_MIN_SCALE ||
        options->scale > PET_MAX_SCALE ||
        (options->smoke && (options->remember || options->reduced || options->topmost)))
        return PET_CHILD_INVALID;
    if (owner->job || owner->process || owner->stop || owner->state_mapping ||
        owner->state_event || owner->state_slot || owner->ready_event) return PET_CHILD_BUSY;
    if ((directory || package_id) && (options->smoke || options->remember ||
        !package_args(directory, package_id))) return PET_CHILD_INVALID;
    if (expected_sha) {
        size_t len = wcslen(expected_sha);
        if (!directory || (len != 64 && len != 193)) return PET_CHILD_INVALID;
        for (size_t i = 0; i < len; ++i) {
            if (len == 193 && i == 64) { if (expected_sha[i] != L':') return PET_CHILD_INVALID; continue; }
            wchar_t ch = expected_sha[i];
            if (!((ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'f'))) return PET_CHILD_INVALID;
        }
    }
    pet_child_result result = PET_CHILD_OS_ERROR;
    HANDLE image = INVALID_HANDLE_VALUE, job = NULL, stop = NULL;
    HANDLE mapping = NULL, event = NULL, ready = NULL;
    HANDLE inherited[8] = {0};
    HANDLE builtin_inherit=NULL;
    unsigned inherited_count=4;
    HANDLE diag_map=NULL,diag_inherit=NULL;
    pet_render_diag *diag_view=NULL;
#ifdef PULSE_PET_BROKER
    pet_render_offer render_offer={0};
#else
    (void)group;
#endif
    volatile LONG *slot = NULL;
    LPPROC_THREAD_ATTRIBUTE_LIST attributes = NULL;
    BOOL initialized = FALSE;
    PROCESS_INFORMATION child = {0};
    image = pulse_image_pin(approved_exe);
    if (image == INVALID_HANDLE_VALUE) { result = PET_CHILD_INVALID; goto cleanup; }
    if (image_sha) {
        pulse_image_result verified = pulse_image_verify(image, image_sha);
        if (verified != PULSE_IMAGE_OK) {
            result = verified == PULSE_IMAGE_MISMATCH ? PET_CHILD_UNAPPROVED_IMAGE : PET_CHILD_OS_ERROR;
            goto cleanup;
        }
        result = PET_CHILD_OS_ERROR;
    }
    job = CreateJobObjectW(NULL, NULL);
    if (!job) goto cleanup;
    /* Bound committed memory, including decoder/CRT scratch not covered
     * by the application allocator. Configure before creating the child.
     * Failure is fail-closed; never start an unbounded replacement. */
    if (!pulse_job_configure(job, 1, PET_CHILD_COMMIT_LIMIT, PET_CHILD_COMMIT_LIMIT)) {
        result = PET_CHILD_CONTAINMENT_FAILED; goto cleanup;
    }
    stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!stop || !DuplicateHandle(GetCurrentProcess(), stop, GetCurrentProcess(),
        &inherited[0], SYNCHRONIZE, TRUE, 0)) goto cleanup;
    mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
        PET_STATE_CURSOR_WORDS*sizeof(LONG), NULL);
    event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!mapping || !event) goto cleanup;
    slot = MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, PET_STATE_CURSOR_WORDS*sizeof(LONG));
    if (!slot) goto cleanup;
    InterlockedExchange(slot, 1 << 4);
    InterlockedExchange(slot+1,group?(LONG)group->count:1);
    if (!DuplicateHandle(GetCurrentProcess(), mapping, GetCurrentProcess(),
        &inherited[1], SECTION_MAP_READ, TRUE, 0) ||
        !DuplicateHandle(GetCurrentProcess(), event, GetCurrentProcess(),
        &inherited[2], SYNCHRONIZE, TRUE, 0)) goto cleanup;
    ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ready || !DuplicateHandle(GetCurrentProcess(), ready, GetCurrentProcess(),
        &inherited[3], EVENT_MODIFY_STATE, TRUE, 0)) goto cleanup;
    wchar_t cwd[PATH_CAP], env[PATH_CAP + 16] = L"SystemRoot=";
    UINT cwd_len = GetSystemDirectoryW(cwd, PATH_CAP);
    UINT root_len = GetWindowsDirectoryW(env + 11, PATH_CAP);
    if (!cwd_len || cwd_len >= PATH_CAP || !root_len || root_len >= PATH_CAP) goto cleanup;
    env[11 + root_len + 1] = 0;
#ifdef PULSE_PET_BROKER
    if(group&&image_sha&&!options->smoke){
        if(offer_render_pool(group,approved_exe,env,cwd,options->scale,&render_offer)){
            inherited[4]=render_offer.inherit[0];inherited[5]=render_offer.inherit[1];
            inherited_count=6;
        }
    }
#endif
    if(diag_out&&image_sha&&!options->smoke){
        diag_map=CreateFileMappingW(INVALID_HANDLE_VALUE,NULL,PAGE_READWRITE,0,sizeof(pet_render_diag),NULL);
        if(diag_map)diag_view=MapViewOfFile(diag_map,FILE_MAP_WRITE,0,0,sizeof(*diag_view));
        if(diag_view&&DuplicateHandle(GetCurrentProcess(),diag_map,GetCurrentProcess(),&diag_inherit,
            SECTION_MAP_READ|SECTION_MAP_WRITE,TRUE,0)){
            diag_view->magic=PET_RENDER_DIAG_MAGIC;
            inherited[inherited_count++]=diag_inherit;
        }else if(diag_view){UnmapViewOfFile(diag_view);diag_view=NULL;}
    }
    /* Only approved adaptive-group builtins participate. The pending child
     * and broker are already charged; reserve the section once, outside
     * the per-child job ceiling. Failure falls back to private artwork. */
    if(group&&adaptive_admission&&image_sha&&!directory&&!options->smoke){
        if(!builtin_shared){
            uint64_t used=group_charge(group);
            MEMORYSTATUSEX memory={0};memory.dwLength=sizeof(memory);
            const uint64_t need=PET_GROUP_MEMORY_HEADROOM+PET_CHILD_COMMIT_LIMIT+PET_ART_ATLAS_BYTES;
            if(used<=group->commit_budget&&PET_ART_ATLAS_BYTES<=group->commit_budget-used&&
               GlobalMemoryStatusEx(&memory)&&memory.ullAvailPhys>=need&&memory.ullAvailPageFile>=need)
                builtin_shared=pet_builtin_shared_create();
        }
        if(builtin_shared&&DuplicateHandle(GetCurrentProcess(),builtin_shared,GetCurrentProcess(),
            &builtin_inherit,SECTION_MAP_READ,TRUE,0))inherited[inherited_count++]=builtin_inherit;
    }
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(NULL, 2, 0, &bytes);
    if (!bytes || bytes > 65536) goto cleanup;
    attributes = malloc(bytes);
    if (!attributes || !InitializeProcThreadAttributeList(attributes, 2, 0, &bytes)) goto cleanup;
    initialized = TRUE;
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        inherited, inherited_count*sizeof(HANDLE), NULL, NULL) ||
        !UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
        &job, sizeof(job), NULL, NULL)) {
        result = PET_CHILD_CONTAINMENT_FAILED; goto cleanup;
    }

    wchar_t command[CMD_CAP];
    int written = swprintf(command, CMD_CAP, L"\"%ls\" --stop-handle %llu --scale %u%ls%ls%ls --state-map %llu --state-event %llu --ready-event %llu",
        approved_exe, (unsigned long long)(uintptr_t)inherited[0], options->scale,
        options->smoke ? L" --smoke" : (options->reduced ? L" --reduced-motion" : L""),
        options->topmost ? L" --topmost" : L"", options->remember ? L" --remember" : L"",
        (unsigned long long)(uintptr_t)inherited[1], (unsigned long long)(uintptr_t)inherited[2],
        (unsigned long long)(uintptr_t)inherited[3]);
    if (written < 0 || (unsigned)written >= CMD_CAP) { result = PET_CHILD_INVALID; goto cleanup; }
#ifdef PULSE_PET_BROKER
    if(render_offer.mapping){
        int appended=swprintf(command+written,CMD_CAP-(unsigned)written,L" --render-map %llu --render-wake %llu",
            (unsigned long long)(uintptr_t)inherited[4],(unsigned long long)(uintptr_t)inherited[5]);
        if(appended<0||(unsigned)appended>=CMD_CAP-(unsigned)written)goto cleanup;
        written+=appended;
    }
#endif
    if(diag_inherit){
        int appended=swprintf(command+written,CMD_CAP-(unsigned)written,L" --render-diag %llu",
            (unsigned long long)(uintptr_t)diag_inherit);
        if(appended<0||(unsigned)appended>=CMD_CAP-(unsigned)written)goto cleanup;
        written+=appended;
    }
    if(builtin_inherit){
        int appended=swprintf(command+written,CMD_CAP-(unsigned)written,L" --builtin-atlas-v1 %llu",
            (unsigned long long)(uintptr_t)builtin_inherit);
        if(appended<0||(unsigned)appended>=CMD_CAP-(unsigned)written)goto cleanup;
        written+=appended;
    }
    if(group&&adaptive_admission&&image_sha&&!options->smoke){
        int appended=swprintf(command+written,CMD_CAP-(unsigned)written,L" --state-policy-v3");
        if(appended<0||(unsigned)appended>=CMD_CAP-(unsigned)written)goto cleanup;
        written+=appended;
    }
    if (directory) {
        size_t remaining = CMD_CAP - (unsigned)written;
        int appended = swprintf(command + written, remaining, L" --package \"%ls\" %ls", directory, package_id);
        if (appended < 0 || (size_t)appended >= remaining) { result = PET_CHILD_INVALID; goto cleanup; }
        written += appended;
    }
    if (expected_sha) {
        size_t remaining = CMD_CAP - (unsigned)written;
        int appended = swprintf(command + written, remaining, L" %ls %ls", wcslen(expected_sha) == 193 ? L"--expected-fingerprint" : L"--expected-sha256", expected_sha);
        if (appended < 0 || (size_t)appended >= remaining) { result = PET_CHILD_INVALID; goto cleanup; }
    }
    /* No inherited PATH, credentials or loader variables. Use system cwd;
     * the approved installation directory still must be trusted by caller. */
    STARTUPINFOEXW startup = {0};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = attributes;
    if (!CreateProcessW(approved_exe, command, NULL, NULL, TRUE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT |
        CREATE_SUSPENDED | CREATE_NO_WINDOW, env, cwd, &startup.StartupInfo, &child)) {
        result = PET_CHILD_CONTAINMENT_FAILED; goto cleanup;
    }
    /* Job-list assignment is atomic with creation, unlike assigning after
     * spawn. Never resume if the kernel did not confirm containment. */
    BOOL contained = FALSE;
    if (!IsProcessInJob(child.hProcess, job, &contained)) {
        result = PET_CHILD_CONTAINMENT_FAILED; goto cleanup;
    }
    if (!contained) {
        SetLastError(ERROR_ACCESS_DENIED);
        result = PET_CHILD_CONTAINMENT_FAILED; goto cleanup;
    }
    if (monitor && (!image_sha || !start_monitor(monitor, approved_exe, child.hProcess, env, cwd))) {
        if (!image_sha) SetLastError(ERROR_INVALID_PARAMETER);
        result = PET_CHILD_CONTAINMENT_FAILED; goto cleanup;
    }
    /* DebugActiveProcess may temporarily hold its own suspension while
     * delivering initial debug events. Release only the one suspension
     * that we own (CREATE_SUSPENDED), never loop ResumeThread. The
     * debugger releases its own suspension as events are continued.
     * Normal unmonitored launches still require exactly one.
     * A renderer is not ready until the separate ready event is observed. */
#ifdef PULSE_PET_BROKER
    if(render_offer.mapping){
        /* Child already waits on this auto-reset event for state changes.
         * A broker wake cannot fabricate a reaction: the read-only state
         * generation is checked independently by the owner loop. */
        render_offer.notify=event;
        (void)pet_render_host_register(&render_offer,child.hProcess);
    }
#endif
    DWORD previous = ResumeThread(child.hThread);
    if (previous == (DWORD)-1) {
        result = PET_CHILD_CONTAINMENT_FAILED; goto cleanup;
    }
    if (previous != 1 && !(monitor && previous == 2)) {
        /* Application-defined phase 7 records unexpected suspend count.
         * ResumeThread does not set last-error on a successful call. */
        SetLastError(0x20070000u | (previous & 0xffffu));
        result = PET_CHILD_CONTAINMENT_FAILED; goto cleanup;
    }
    owner->job = job; owner->process = child.hProcess; owner->stop = stop;
    owner->state_mapping = mapping; owner->state_event = event;
    owner->ready_event = ready; ready = NULL;
    owner->state_slot = slot; owner->generation = 1; owner->reaction = PET_STATE_IDLE;
    job = NULL; child.hProcess = NULL; stop = NULL;
    mapping = NULL; event = NULL; slot = NULL;
    if(diag_out){
        if(group)builtin_offered[diag_out-render_views]=builtin_inherit!=NULL;
        *diag_out=diag_view;diag_view=NULL;
    }
    result = PET_CHILD_OK;
cleanup: ;
    DWORD launch_error = result == PET_CHILD_OK ? ERROR_SUCCESS : GetLastError();
    if (child.hProcess) {
        if (monitor && monitor->job) (void)TerminateJobObject(monitor->job, 2);
        TerminateProcess(child.hProcess, 1);
        BOOL target_done = WaitForSingleObject(child.hProcess, STOP_MAX_MS) == WAIT_OBJECT_0;
        BOOL monitor_done = !monitor || !monitor->process ||
            WaitForSingleObject(monitor->process, STOP_MAX_MS) == WAIT_OBJECT_0;
        if (target_done && monitor_done) {
            release_monitor(monitor);
            CloseHandle(child.hProcess);
        } else {
            /* Never claim a failed creation is gone on an ambiguous wait.
             * The group keeps this reservation and owned handles to reap. */
            owner->job = job; job = NULL;
            owner->process = child.hProcess;
            owner->stop = stop; stop = NULL;
        }
    }
    if (child.hThread) CloseHandle(child.hThread);
    if (initialized) DeleteProcThreadAttributeList(attributes);
    free(attributes);
    for (unsigned i = 0; i < 4; ++i) if (inherited[i]) CloseHandle(inherited[i]);
    if(diag_inherit)CloseHandle(diag_inherit);
    if(builtin_inherit)CloseHandle(builtin_inherit);
    if(diag_view)UnmapViewOfFile(diag_view);
    if(diag_map)CloseHandle(diag_map);
#ifdef PULSE_PET_BROKER
    pet_render_offer_close(&render_offer);
#endif
    if (slot) UnmapViewOfFile((const void *)slot);
    if (mapping) CloseHandle(mapping);
    if (event) CloseHandle(event);
    if (ready) CloseHandle(ready);
    if (stop) CloseHandle(stop);
    if (job) CloseHandle(job);
    if (image != INVALID_HANDLE_VALUE) CloseHandle(image);
    if (result != PET_CHILD_OK) SetLastError(launch_error ? launch_error : ERROR_GEN_FAILURE);
    return result;
}

pet_child_result pet_child_start(pet_supervisor *owner, const wchar_t *approved_exe,
    const pet_child_options *options) {
    if (!owner || !options || options->scale < PET_MIN_SCALE ||
        options->scale > PET_MAX_SCALE ||
        (options->smoke && (options->remember || options->reduced || options->topmost)))
        return PET_CHILD_INVALID;
    if (owner->job || owner->process || owner->stop || owner->state_mapping ||
        owner->state_event || owner->state_slot || owner->ready_event) return PET_CHILD_BUSY;
    if (InterlockedCompareExchange(&live_owner, 1, 0) != 0) return PET_CHILD_BUSY;
    pet_child_result result = start_child(owner, approved_exe, options, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    if (result != PET_CHILD_OK) {
        /* Preserve legacy last-resort cleanup semantics. Group callers use
         * start_child directly and retain ambiguous termination ownership. */
        if (owner->job) release_child(owner);
        InterlockedExchange(&live_owner, 0);
    }
    return result;
}

pet_child_result pet_child_publish(pet_supervisor *owner, unsigned reaction) {
    if (!owner || !owner->job || !owner->process || !owner->state_slot ||
        !owner->state_event || reaction > PET_STATE_INPUT_RESTORE) return PET_CHILD_INVALID;
    DWORD status = WaitForSingleObject(owner->process, 0);
    if (status == WAIT_OBJECT_0) return PET_CHILD_INVALID;
    if (status != WAIT_TIMEOUT) return PET_CHILD_OS_ERROR;
    if (reaction == owner->reaction && reaction < PET_STATE_INPUT_PASS) return PET_CHILD_OK;
    if (owner->generation >= PET_STATE_MAX_GENERATION) return PET_CHILD_INVALID;
    if (reaction >= PET_STATE_HIDE) {
        /* First frame or preceding visibility command must be acknowledged.
         * A caller must never retry an unconfirmed command blindly. */
        if (!owner->ready_event || WaitForSingleObject(owner->ready_event, 0) != WAIT_OBJECT_0)
            return PET_CHILD_BUSY;
        if (!ResetEvent(owner->ready_event)) return PET_CHILD_OS_ERROR;
    }
    ++owner->generation;
    InterlockedExchange(owner->state_slot, (LONG)((owner->generation << 4) | reaction));
    /* On signaling failure, the state may already be visible. Caller must
     * treat the channel as failed, stop it, and never retry blindly. */
    if (!SetEvent(owner->state_event)) return PET_CHILD_OS_ERROR;
    owner->reaction = reaction;
    return PET_CHILD_OK;
}

pet_child_result pet_child_status(const pet_supervisor *owner, BOOL *running, DWORD *exit_code) {
    if (!owner || !owner->job || !owner->process || !running || !exit_code)
        return PET_CHILD_INVALID;
    DWORD state = WaitForSingleObject(owner->process, 0);
    if (state == WAIT_TIMEOUT) { *running = TRUE; *exit_code = 0; return PET_CHILD_OK; }
    if (state != WAIT_OBJECT_0 || !GetExitCodeProcess(owner->process, exit_code))
        return PET_CHILD_OS_ERROR;
    *running = FALSE;
    return PET_CHILD_OK;
}

pet_child_result pet_child_stop(pet_supervisor *owner, DWORD grace_ms,
    BOOL *forced, DWORD *exit_code) {
    if (!owner || !owner->job || !owner->process || !owner->stop ||
        !forced || !exit_code || grace_ms > STOP_MAX_MS) return PET_CHILD_INVALID;
    BOOL killed = FALSE;
    DWORD state = WaitForSingleObject(owner->process, 0);
    if (state == WAIT_TIMEOUT) {
        if (!SetEvent(owner->stop)) return PET_CHILD_OS_ERROR;
        state = WaitForSingleObject(owner->process, grace_ms);
        if (state == WAIT_TIMEOUT) {
            if (!TerminateJobObject(owner->job, 1)) return PET_CHILD_CONTAINMENT_FAILED;
            killed = TRUE;
            state = WaitForSingleObject(owner->process, STOP_MAX_MS);
        }
    }
    if (state == WAIT_TIMEOUT) return PET_CHILD_TIMEOUT;
    if (state != WAIT_OBJECT_0 || !GetExitCodeProcess(owner->process, exit_code))
        return PET_CHILD_OS_ERROR;
    *forced = killed;
    pet_child_abandon(owner);
    return PET_CHILD_OK;
}

/* All group operations are serialized by one worker. The native admission
 * check is a hard safety backstop, not physical memory allocation. */
static pet_group_slot *group_find(pet_supervisor_group *group, uint64_t id) {
    if (!group || group != active_group || !id) return NULL;
    for (unsigned i = 0; i < group->limit && i < PET_GROUP_MAX; ++i)
        if (group->slots[i].id == id) return &group->slots[i];
    return NULL;
}

pet_child_result pet_group_open(pet_supervisor_group *group, unsigned limit, SIZE_T commit_budget) {
    if (!group || !limit || limit > PET_GROUP_CONFIG_MAX || commit_budget < PET_CHILD_COMMIT_LIMIT)
        return PET_CHILD_INVALID;
    if (InterlockedCompareExchange(&live_owner, 2, 0) != 0) return PET_CHILD_BUSY;
    memset(group, 0, sizeof(*group));
    group->limit = limit; group->commit_budget = commit_budget; group->next_id = 1;
    adaptive_admission=FALSE;
    cursor_sampled=FALSE;cursor_sampled_ms=0;cursor_previous_valid=FALSE;cursor_moved_ms=0;
    active_group = group;
    return PET_CHILD_OK;
}

pet_child_result pet_group_crash_policy(pet_supervisor_group *group, BOOL enabled) {
    if (!group || group != active_group || group->count || (enabled != FALSE && enabled != TRUE))
        return PET_CHILD_INVALID;
    if (enabled && (adaptive_admission || group->limit > PET_CRASH_GROUP_MAX ||
        group->commit_budget < 2 * PET_CHILD_COMMIT_LIMIT)) return PET_CHILD_BUDGET_LIMIT;
    group->capture_crashes = enabled;
    return PET_CHILD_OK;
}

pet_child_result pet_group_crash_stats(pet_supervisor_group *group, uint32_t *saved, uint32_t *failed) {
    if (!group || group != active_group || !saved || !failed) return PET_CHILD_INVALID;
    *saved = group->dumps_saved;
    *failed = group->dumps_failed;
    return PET_CHILD_OK;
}

/* Keep this outside caller-allocated v2 storage. All accesses occur on
 * the serialized native owner worker. The Zig manager tracks IDs only
 * in adaptive mode; this native gate is authoritative for launches. */
pet_child_result pet_group_enable_adaptive(pet_supervisor_group *group){
    if(!group||group!=active_group||group->count||group->capture_crashes)return PET_CHILD_INVALID;
    adaptive_admission=TRUE;
    return PET_CHILD_OK;
}
static uint64_t group_charge(const pet_supervisor_group *group){
    uint64_t used=builtin_shared?PET_ART_ATLAS_BYTES:0;
#ifdef PULSE_PET_BROKER
    for(unsigned i=0;i<PET_BROKER_POOL_LIMIT;i++)if(render_hosts[i])used+=PET_CHILD_COMMIT_LIMIT;
#endif
    if(!adaptive_admission||group->capture_crashes)
        return used+(uint64_t)group->count*PET_CHILD_COMMIT_LIMIT*(group->capture_crashes?2u:1u);
    for(unsigned i=0;i<group->limit&&i<PET_GROUP_MAX;i++){
        const pet_group_slot *slot=&group->slots[i];
        if(!slot->id)continue;
        const pet_supervisor *child=&slot->child;
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info={0};
        BOOL ready=!slot->stopping&&child->job&&child->process&&child->ready_event&&
            WaitForSingleObject(child->process,0)==WAIT_TIMEOUT&&
            WaitForSingleObject(child->ready_event,0)==WAIT_OBJECT_0&&
            QueryInformationJobObject(child->job,JobObjectExtendedLimitInformation,&info,sizeof(info),NULL);
        SIZE_T peak=info.PeakProcessMemoryUsed>info.PeakJobMemoryUsed?
            info.PeakProcessMemoryUsed:info.PeakJobMemoryUsed;
        /* Telemetry alone cannot reduce charging: require an owner-issued
         * builtin section and a live ready job with a measured kernel peak.
         * Unknown, CPU and independent rendering retain the ordinary floor. */
        pet_render_diag *diag=render_views[i];
        unsigned status=diag&&diag->magic==PET_RENDER_DIAG_MAGIC?
            (unsigned)InterlockedCompareExchange(&diag->status,0,0):0;
        BOOL shared=builtin_shared&&builtin_offered[i]&&pet_render_shared_builtin_light(status);
        used+=pet_admission_charge_mode(ready,peak,shared);
    }
    return used;
}
pet_child_result pet_group_budget_usage(const pet_supervisor_group *group,uint64_t *used){
    if(!group||group!=active_group||!used||!adaptive_admission)return PET_CHILD_INVALID;
#ifdef PULSE_PET_BROKER
    retire_idle_overflow(GetTickCount64());
#endif
    /* Serialized owner publication, no new handle or wake event. Children
     * observe this hint at their next ordinary gaze sample. The reaction
     * word/generation and acknowledgment are independent. */
    for(unsigned i=0;i<PET_GROUP_MAX;i++){
        volatile LONG *slot=group->slots[i].child.state_slot;
        if(group->slots[i].id&&slot&&slot[1]!=(LONG)group->count)
            InterlockedExchange(slot+1,(LONG)group->count);
    }
    *used=group_charge(group);return PET_CHILD_OK;
}
pet_child_result pet_group_admission(const pet_supervisor_group *group,
    uint64_t available_physical, uint64_t available_commit) {
    if (!group || group != active_group) return PET_CHILD_INVALID;
    if (group->count >= group->limit) return PET_CHILD_COUNT_LIMIT;
    if (group->count >= PET_GROUP_MAX) return PET_CHILD_STORAGE_LIMIT;
    SIZE_T per_instance = group->capture_crashes ? 2 * PET_CHILD_COMMIT_LIMIT : PET_CHILD_COMMIT_LIMIT;
    uint64_t used=group_charge(group);
    if(used>group->commit_budget||per_instance>group->commit_budget-used)return PET_CHILD_BUDGET_LIMIT;
    /* This is a conservative launch guard, not a reservation or guarantee.
     * Other processes can change available memory immediately afterward. */
    const uint64_t need = PET_GROUP_MEMORY_HEADROOM + per_instance;
    if (available_physical < need || available_commit < need) return PET_CHILD_SYSTEM_MEMORY;
    return PET_CHILD_OK;
}

static pet_child_result group_start(pet_supervisor_group *group, const wchar_t *approved_exe,
    const pet_child_options *options, const wchar_t *directory, const wchar_t *package_id, const wchar_t *expected_sha, const uint8_t *image_sha, uint64_t *id) {
    if (!id) return PET_CHILD_INVALID;
    *id = 0;
    if (!group || group != active_group || !options || options->remember || (group->capture_crashes && !image_sha))
        return PET_CHILD_INVALID;
    /* Until per-instance persistence exists, reject shared registry writes. */
    MEMORYSTATUSEX memory = {0};
    memory.dwLength = sizeof(memory);
    if (!GlobalMemoryStatusEx(&memory)) return PET_CHILD_OS_ERROR;
    pet_child_result admission = pet_group_admission(group, memory.ullAvailPhys, memory.ullAvailPageFile);
    if (admission != PET_CHILD_OK) return admission;
    if (group->next_id == UINT64_MAX) return PET_CHILD_INVALID;
    for (unsigned i = 0; i < group->limit && i < PET_GROUP_MAX; ++i) {
        pet_group_slot *slot = &group->slots[i];
        if (slot->id) continue;
        builtin_offered[i]=FALSE;
        slot->id = group->next_id++;
        ++group->count;
        pet_child_result result = start_child(&slot->child, approved_exe, options, directory, package_id, expected_sha, image_sha,
            group->capture_crashes ? &group->monitors[i] : NULL, group, &render_views[i]);
        if (result != PET_CHILD_OK && !slot->child.process) {
            *slot = (pet_group_slot){0};
            --group->count;
            if(!group->count)release_builtin_shared();
            return result;
        }
        slot->stopping = result != PET_CHILD_OK;
        *id = slot->id;
        return result;
    }
    return PET_CHILD_STORAGE_LIMIT;
}

pet_child_result pet_group_start(pet_supervisor_group *group, const wchar_t *approved_exe,
    const pet_child_options *options, uint64_t *id) {
    return group_start(group, approved_exe, options, NULL, NULL, NULL, NULL, id);
}

pet_child_result pet_group_start_package(pet_supervisor_group *group, const wchar_t *approved_exe,
    const pet_child_options *options, const wchar_t *directory, const wchar_t *package_id, uint64_t *id) {
    if (!id) return PET_CHILD_INVALID;
    *id = 0;
    if (!package_args(directory, package_id) || !options || options->smoke || options->remember)
        return PET_CHILD_INVALID;
    return group_start(group, approved_exe, options, directory, package_id, NULL, NULL, id);
}

pet_child_result pet_group_start_verified_package(pet_supervisor_group *group, const wchar_t *approved_exe,
    const pet_child_options *options, const wchar_t *directory, const wchar_t *package_id,
    const wchar_t *expected_sha, uint64_t *id) {
    if (!id) return PET_CHILD_INVALID;
    *id = 0;
    if (!expected_sha || !package_args(directory, package_id) || !options || options->smoke || options->remember)
        return PET_CHILD_INVALID;
    return group_start(group, approved_exe, options, directory, package_id, expected_sha, NULL, id);
}

pet_child_result pet_group_start_approved(pet_supervisor_group *group, const wchar_t *approved_exe,
    const uint8_t image_sha[32], const pet_child_options *options, const wchar_t *directory,
    const wchar_t *package_id, const wchar_t *expected_sha, uint64_t *id) {
    if (!id) return PET_CHILD_INVALID;
    *id = 0;
    if (!image_sha || !options || ((directory || package_id || expected_sha) &&
        (!package_args(directory, package_id) || options->smoke || options->remember)))
        return PET_CHILD_INVALID;
    return group_start(group, approved_exe, options, directory, package_id, expected_sha, image_sha, id);
}

pet_child_result pet_group_publish(pet_supervisor_group *group, uint64_t id, unsigned reaction) {
    pet_group_slot *slot = group_find(group, id);
    if (!slot || slot->stopping) return PET_CHILD_INVALID;
    return pet_child_publish(&slot->child, reaction);
}

pet_child_result pet_group_status(pet_supervisor_group *group, uint64_t id, BOOL *running, DWORD *exit_code) {
    pet_group_slot *slot = group_find(group, id);
    if (!slot) return PET_CHILD_INVALID;
    return pet_child_status(&slot->child, running, exit_code);
}

pet_child_result pet_group_ready(pet_supervisor_group *group, uint64_t id, BOOL *ready) {
    pet_group_slot *slot = group_find(group, id);
    if (!slot || !ready) return PET_CHILD_INVALID;
    *ready = FALSE;
    if (slot->stopping) return PET_CHILD_OK;
    if (!slot->child.ready_event) return PET_CHILD_OS_ERROR;
    DWORD state = WaitForSingleObject(slot->child.process, 0);
    if (state == WAIT_OBJECT_0) return PET_CHILD_BUSY;
    if (state != WAIT_TIMEOUT) return PET_CHILD_OS_ERROR;
    state = WaitForSingleObject(slot->child.ready_event, 0);
    if (state != WAIT_OBJECT_0 && state != WAIT_TIMEOUT) return PET_CHILD_OS_ERROR;
    *ready = state == WAIT_OBJECT_0;
    return PET_CHILD_OK;
}

SIZE_T pet_group_storage_size(void) { return sizeof(pet_supervisor_group); }

pet_child_result pet_group_sample(pet_supervisor_group *group, uint64_t id, pet_group_metrics *out) {
    pet_group_slot *slot = group_find(group, id);
    if (!slot || !out) return PET_CHILD_INVALID;
    *out = (pet_group_metrics){0};
    HANDLE process = slot->child.process;
    if (WaitForSingleObject(process, 0) != WAIT_TIMEOUT) return PET_CHILD_BUSY;
    pulse_process_metrics sample = {0};
    if (!pulse_process_sample(process, &sample))
        return WaitForSingleObject(process, 0) == WAIT_TIMEOUT ? PET_CHILD_OS_ERROR : PET_CHILD_BUSY;
    *out = (pet_group_metrics){sample.private_bytes, sample.working_set_bytes,
        sample.cpu_ticks, sample.sample_ms, sample.handles, sample.pid};
    return PET_CHILD_OK;
}

pet_child_result pet_group_request_stop(pet_supervisor_group *group, uint64_t id) {
    pet_group_slot *slot = group_find(group, id);
    if (!slot || !slot->child.stop) return PET_CHILD_INVALID;
    slot->stopping = TRUE;
    return SetEvent(slot->child.stop) ? PET_CHILD_OK : PET_CHILD_OS_ERROR;
}

pet_child_result pet_group_force_stop(pet_supervisor_group *group, uint64_t id) {
    pet_group_slot *slot = group_find(group, id);
    if (!slot || !slot->child.job) return PET_CHILD_INVALID;
    slot->stopping = TRUE;
    pet_crash_monitor *monitor = &group->monitors[slot - group->slots];
    BOOL monitor_ok = !monitor->job || TerminateJobObject(monitor->job, 2);
    BOOL target_ok = TerminateJobObject(slot->child.job, 1);
    return monitor_ok && target_ok ? PET_CHILD_OK : PET_CHILD_CONTAINMENT_FAILED;
}

/* Serialized worker only. Faster sampling is confined to recent motion;
 * stationary samples still refresh V3 freshness every 100 ms. */
static DWORD publish_group_cursor(pet_supervisor_group *group){
    if(!adaptive_admission||!group->count)return 100u;
    uint64_t now=GetTickCount64();
    DWORD interval=cursor_moved_ms&&now>=cursor_moved_ms&&now-cursor_moved_ms<250u?32u:100u;
    if(cursor_sampled&&now>=cursor_sampled_ms&&now-cursor_sampled_ms<interval)
        return interval-(DWORD)(now-cursor_sampled_ms);
    cursor_sampled=TRUE;cursor_sampled_ms=now;
    POINT point={0};
    BOOL valid=GetPhysicalCursorPos(&point);
    if(valid&&cursor_previous_valid&&
       (point.x!=cursor_previous.x||point.y!=cursor_previous.y))cursor_moved_ms=now;
    if(valid)cursor_previous=point;
    cursor_previous_valid=valid;
    for(unsigned i=0;i<PET_GROUP_MAX;i++){
        volatile LONG *words=group->slots[i].child.state_slot;
        if(group->slots[i].id&&words)pet_state_cursor_publish(words,&point,(DWORD)now,valid);
    }
    return cursor_moved_ms&&now>=cursor_moved_ms&&now-cursor_moved_ms<250u?32u:100u;
}

pet_child_result pet_group_cursor_pump(pet_supervisor_group *group,DWORD *delay){
    if(!group||group!=active_group||!delay)return PET_CHILD_INVALID;
    *delay=publish_group_cursor(group);
    return PET_CHILD_OK;
}

pet_child_result pet_group_reap(pet_supervisor_group *group, uint64_t id, DWORD *exit_code) {
    pet_group_slot *slot = group_find(group, id);
    if (!slot || !exit_code) return PET_CHILD_INVALID;
    (void)publish_group_cursor(group);
    pet_crash_monitor *monitor = &group->monitors[slot - group->slots];
    /* Bound capture even without an explicit stop. Only owned jobs
     * may be terminated; a timeout remains an abnormal outcome. */
    if (monitor->process && monitor->capture_event &&
        WaitForSingleObject(monitor->process, 0) == WAIT_TIMEOUT) {
        DWORD signaled = WaitForSingleObject(monitor->capture_event, 0);
        if (signaled == WAIT_OBJECT_0) {
            uint64_t now = GetTickCount64();
            if (!monitor->capture_since) monitor->capture_since = now ? now : 1;
            else if (now >= monitor->capture_since && now - monitor->capture_since >= 30000u) {
                if (pet_group_force_stop(group, id) != PET_CHILD_OK) return PET_CHILD_CONTAINMENT_FAILED;
            }
        } else if (signaled != WAIT_TIMEOUT) return PET_CHILD_OS_ERROR;
    }
    BOOL running = FALSE;
    pet_child_result status = pet_child_status(&slot->child, &running, exit_code);
    if (status != PET_CHILD_OK) return status;
    if (running) return PET_CHILD_BUSY;
    if (monitor->process) {
        DWORD state = WaitForSingleObject(monitor->process, 0), code = 0;
        if (state == WAIT_TIMEOUT) return PET_CHILD_BUSY;
        if (state != WAIT_OBJECT_0 || !GetExitCodeProcess(monitor->process, &code)) return PET_CHILD_OS_ERROR;
        if (code == 10) {
            if (group->dumps_saved != UINT32_MAX) ++group->dumps_saved;
        } else if (code != 0) {
            if (group->dumps_failed != UINT32_MAX) ++group->dumps_failed;
        }
        release_monitor(monitor);
    }
    release_child(&slot->child);
    unsigned index=(unsigned)(slot-group->slots);
    if(render_views[index]){UnmapViewOfFile(render_views[index]);render_views[index]=NULL;}
    builtin_offered[index]=FALSE;
    render_previous[index]=render_sampled[index]=0;
    *slot = (pet_group_slot){0};
    --group->count;
    if(!group->count)release_builtin_shared();
#ifdef PULSE_PET_BROKER
    if(!group->count){
        close_render_pool();
    }
#endif
    return PET_CHILD_OK;
}

pet_child_result pet_group_close(pet_supervisor_group *group) {
    if (!group || group != active_group) return PET_CHILD_INVALID;
    if (group->count) return PET_CHILD_BUSY;
    release_builtin_shared();
#ifdef PULSE_PET_BROKER
    close_render_pool();
#endif
    adaptive_admission=FALSE;
    active_group = NULL;
    memset(group, 0, sizeof(*group));
    InterlockedExchange(&live_owner, 0);
    return PET_CHILD_OK;
}

/* Terminal shutdown only. Job-close requests kernel termination but is not
 * confirmed reap. Never use this path for normal capacity reclamation. */
pet_child_result pet_group_abandon(pet_supervisor_group *group) {
    if (!group || group != active_group) return PET_CHILD_INVALID;
    for (unsigned i = 0; i < PET_GROUP_MAX; ++i) {
        if (group->slots[i].id) {
            release_monitor(&group->monitors[i]);
            release_child(&group->slots[i].child);
            if(render_views[i]){UnmapViewOfFile(render_views[i]);render_views[i]=NULL;}
            builtin_offered[i]=FALSE;
            render_previous[i]=render_sampled[i]=0;
        }
    }
    group->count = 0;
    return pet_group_close(group);
}

pet_child_result pet_group_render_summary(pet_supervisor_group *group,pet_render_summary *out,void *rows,SIZE_T row_size,SIZE_T capacity){
    if(!group||group!=active_group||!out||!rows||capacity!=PET_GROUP_MAX||
       (row_size!=PET_RENDER_ROW_V1_BYTES&&row_size!=sizeof(pet_render_row)))return PET_CHILD_INVALID;
    *out=(pet_render_summary){0};
    memset(rows,0,capacity*row_size);
    uint64_t now=GetTickCount64();
    for(unsigned i=0;i<PET_GROUP_MAX;i++)if(group->slots[i].id){
        pet_render_row value={0};pet_render_row *row=&value;
        row->native_id=group->slots[i].id;row->rate_x10=UINT32_MAX;
        uint8_t *dest=(uint8_t *)rows+i*row_size;
        pet_render_diag *d=render_views[i];
        if(!d||d->magic!=PET_RENDER_DIAG_MAGIC){++out->unknown;memcpy(dest,row,row_size);continue;}
        unsigned status=(unsigned)InterlockedCompareExchange(&d->status,0,0);
        unsigned mode=status&255u,reason=(status>>8)&255u;
        switch(mode){
            case PET_RENDER_CPU:++out->cpu;break;
            case PET_RENDER_LOCAL:++out->local;break;
            case PET_RENDER_SHARED:case PET_RENDER_SHARED_LIGHT:++out->shared;break;
            default:++out->unknown;break;
        }
        if(mode==PET_RENDER_CPU)switch(reason){
            case PET_RENDER_REASON_FORCED:++out->forced;break;
            case PET_RENDER_REASON_INIT:++out->init_failed;break;
            case PET_RENDER_REASON_RUNTIME:++out->runtime_failed;break;
            case PET_RENDER_REASON_REBUILD:++out->rebuild;break;
            case PET_RENDER_REASON_INPUT:++out->input;break;
        }
        uint64_t frames=(uint64_t)InterlockedCompareExchange64(&d->frames,0,0);
        row->status=status;row->frames=frames;
        row->failure=(uint64_t)InterlockedCompareExchange64(&d->failure,0,0);
        out->frames=frames>UINT64_MAX-out->frames?UINT64_MAX:out->frames+frames;
        if(mode!=PET_RENDER_UNKNOWN&&render_sampled[i]&&now>render_sampled[i]&&
           frames>=render_previous[i]&&frames-render_previous[i]<=1000000u){
            uint64_t rate=(frames-render_previous[i])*10000u/(now-render_sampled[i]);
            if(rate<UINT32_MAX&&rate<=UINT32_MAX-out->rate_x10){
                row->rate_x10=(uint32_t)rate;out->rate_x10+=(uint32_t)rate;++out->rate_samples;
            }
        }
        render_previous[i]=frames;render_sampled[i]=now;
        memcpy(dest,row,row_size);
    }
#ifdef PULSE_PET_BROKER
    for(unsigned i=0;i<PET_BROKER_POOL_LIMIT;i++){
        pet_render_summary one={0};
        pet_render_host_summary(render_hosts[i],&one);
        out->reserved+=one.reserved;
        out->broker_active+=one.broker_active;
        out->broker_available+=one.broker_available;
        out->dispatches=one.dispatches>UINT64_MAX-out->dispatches?UINT64_MAX:out->dispatches+one.dispatches;
        out->sprites=one.sprites>UINT64_MAX-out->sprites?UINT64_MAX:out->sprites+one.sprites;
        out->hits=one.hits>UINT64_MAX-out->hits?UINT64_MAX:out->hits+one.hits;
        out->uploads=one.uploads>UINT64_MAX-out->uploads?UINT64_MAX:out->uploads+one.uploads;
    }
#endif
    return PET_CHILD_OK;
}

pet_child_result pet_group_gaze_latency(pet_supervisor_group *group,pet_gaze_latency *out){
    if(!group||group!=active_group||!out)return PET_CHILD_INVALID;
    uint64_t bins[PET_GAZE_LATENCY_BINS]={0};
    for(unsigned i=0;i<PET_GROUP_MAX;i++)if(group->slots[i].id){
        pet_render_diag *d=render_views[i];
        if(!d||d->magic!=PET_RENDER_DIAG_MAGIC)continue;
        for(unsigned j=0;j<PET_GAZE_LATENCY_BINS;j++){
            /* Aligned 32-bit diagnostic loads; no locked RMW per bucket. */
            LONG count=d->gaze_bins[j];
            if(count>0)bins[j]+=(uint32_t)count;
        }
    }
    *out=pet_gaze_latency_summary(bins);
    return PET_CHILD_OK;
}
pet_child_result pet_group_render_metrics(pet_supervisor_group *group,pet_render_metrics *out){
    if(!group||group!=active_group||!out)return PET_CHILD_INVALID;
    *out=(pet_render_metrics){0};
#ifdef PULSE_PET_BROKER
    unsigned sampled=0;
    uint32_t complete=PET_RENDER_METRICS_MEMORY|PET_RENDER_METRICS_GPU;
    for(unsigned i=0;i<PET_BROKER_POOL_LIMIT;i++){
        if(pet_render_host_availability(render_hosts[i])<0)continue;
        pet_render_metrics one={0};
        pet_render_host_metrics(render_hosts[i],&one);
        ++sampled;complete&=one.flags;
        out->private_bytes+=one.private_bytes;
        out->working_set_bytes+=one.working_set_bytes;
        out->gpu_reserved_bytes+=one.gpu_reserved_bytes;
        out->active_slots+=one.active_slots;
        out->paused_slots+=one.paused_slots;
        out->light_slots+=one.light_slots;
    }
    out->flags=sampled?complete:0;
#endif
    return PET_CHILD_OK;
}
