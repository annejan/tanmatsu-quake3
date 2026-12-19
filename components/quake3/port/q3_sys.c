// SPDX-FileCopyrightText: 2005 id Software, Inc.
// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
//
// The system layer, in place of code/sys/sys_main.c, sys_unix.c and con_*.c.
// The game code of the base game is linked in three parts (cgame, qagame,
// ui: components/q3_*); the engine asks for them as native libraries.

#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <string.h>
#include <sys/stat.h>

#include "qcommon/q_shared.h"
#include "qcommon/qcommon.h"
#include "sys/sys_local.h"

#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "q3_port.h"
#include "tpk_crashlog.h"
#include "tpk_sdlog.h"

#define install_path Q3_BASE

void  Sys_SetBinaryPath(const char* path) { (void)path; }
char* Sys_BinaryPath(void) { return install_path; }
char* Sys_BinaryPathRelative(const char* r) { (void)r; return install_path; }
void  Sys_SetDefaultInstallPath(const char* path) { (void)path; }
char* Sys_DefaultInstallPath(void) { return install_path; }
char* Sys_DefaultAppPath(void) { return install_path; }
char* Sys_DefaultHomeConfigPath(void) { return install_path; }
char* Sys_DefaultHomeDataPath(void) { return install_path; }
char* Sys_DefaultHomeStatePath(void) { return install_path; }
char* Sys_SteamPath(void) { return ""; }
char* Sys_GogPath(void) { return ""; }
char* Sys_MicrosoftStorePath(void) { return ""; }
char* Sys_Cwd(void) { return install_path; }
char* Sys_GetCurrentUser(void) { return "player"; }
char* Sys_GetClipboardData(void) { return NULL; }
char* Sys_ConsoleInput(void) { return NULL; }
void  Sys_RemovePIDFile(const char* g) { (void)g; }
void  Sys_InitPIDFile(const char* g) { (void)g; }
void  Sys_SetEnv(const char* n, const char* v) { (void)n, (void)v; }
void  Sys_GLimpSafeInit(void) {}
void  Sys_GLimpInit(void) {}
void  Sys_DisplaySystemConsole(qboolean show) { (void)show; }
void  Sys_SetErrorText(const char* t) { (void)t; }
FILE* Sys_Mkfifo(const char* p) { (void)p; return NULL; }
qboolean Sys_OpenFolderInFileManager(const char* p, qboolean c) { (void)p, (void)c; return qfalse; }
qboolean Sys_LowPhysicalMemory(void) { return qfalse; }  // qtrue: smaller textures than picmip says
cpuFeatures_t Sys_GetProcessorFeatures(void) { return 0; }
dialogResult_t Sys_Dialog(dialogType_t type, const char* message, const char* title) {
    (void)type;
    tpk_sdlog_printf("%s: %s\n", title, message);
    return DR_OK;
}
unsigned int CON_LogSize(void) { return 0; }
unsigned int CON_LogWrite(const char* in) { (void)in; return 0; }
unsigned int CON_LogRead(char* out, unsigned int size) { (void)out, (void)size; return 0; }

int Sys_Milliseconds(void) { return (int)(esp_timer_get_time() / 1000); }
void Sys_Sleep(int msec) {
    if (msec > 0) vTaskDelay(pdMS_TO_TICKS(msec) ? pdMS_TO_TICKS(msec) : 1);
}
qboolean Sys_RandomBytes(byte* string, int len) {
    esp_fill_random(string, len);
    return qtrue;
}

void Sys_Print(const char* msg) {
    // Without the colours (^1).
    char   line[512];
    size_t n = 0;
    for (; *msg && n < sizeof line - 1; msg++) {
        if (Q_IsColorString(msg)) msg++;
        else line[n++] = *msg;
    }
    line[n] = '\0';
    tpk_sdlog_printf("%s", line);
    tpk_crashlog_progress();  // a map that loads prints as it goes
}

void Sys_Init(void) {
    Cmd_AddCommand("in_restart", IN_Restart);
    Cvar_Set("arch", OS_STRING " " ARCH_STRING);
    Cvar_Set("username", Sys_GetCurrentUser());
}

void Sys_Quit(void) {
    tpk_sdlog_printf("Sys_Quit\n");
    q3_leave();
    for (;;) vTaskDelay(portMAX_DELAY);
}

void Sys_Error(const char* error, ...) {
    static char text[1024];
    va_list     ap;
    va_start(ap, error);
    Q_vsnprintf(text, sizeof text, error, ap);
    va_end(ap);
    tpk_sdlog_printf("Sys_Error: %s\n", text);
    q3_fatal(text);
    for (;;) vTaskDelay(portMAX_DELAY);
}

// --- files ------------------------------------------------------------------

const char* Sys_Basename(char* path) {
    const char* s = strrchr(path, '/');
    return s ? s + 1 : path;
}
const char* Sys_Dirname(char* path) {
    static char dir[MAX_OSPATH];
    Q_strncpyz(dir, path, sizeof dir);
    char* s = strrchr(dir, '/');
    if (s) *s = '\0';
    return dir;
}
FILE* Sys_FOpen(const char* path, const char* mode) {
    struct stat st;
    if (!stat(path, &st) && S_ISDIR(st.st_mode)) return NULL;
    return fopen(path, mode);
}
qboolean Sys_Mkdir(const char* path) { return mkdir(path, 0777) == 0 || errno == EEXIST; }

#define MAX_FOUND_FILES 0x1000

static void add(char** list, int* n, const char* name) {
    if (*n < MAX_FOUND_FILES - 1) list[(*n)++] = CopyString(name);
}

static void list_filtered(const char* base, const char* sub, char* filter, char** list, int* n) {
    char path[MAX_OSPATH], name[MAX_OSPATH];
    Com_sprintf(path, sizeof path, *sub ? "%s/%s" : "%s", base, sub);
    DIR* d = opendir(path);
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        Com_sprintf(name, sizeof name, *sub ? "%s/%s" : "%s%s", *sub ? sub : "", e->d_name);
        if (e->d_type == DT_DIR && strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
            list_filtered(base, name, filter, list, n);
        }
        if (Com_FilterPath(filter, name, qfalse)) add(list, n, name);
    }
    closedir(d);
}

static int by_name(const void* a, const void* b) { return Q_stricmp(*(char* const*)a, *(char* const*)b); }

char** Sys_ListFiles(const char* directory, const char* extension, char* filter, int* numfiles, qboolean wantsubs) {
    static char* found[MAX_FOUND_FILES];
    int          n = 0;
    *numfiles = 0;
    if (filter) {
        list_filtered(directory, "", filter, found, &n);
    } else {
        if (!extension) extension = "";
        if (extension[0] == '/' && extension[1] == 0) extension = "", wantsubs = qtrue;
        const size_t el  = strlen(extension);
        DIR*         dir = opendir(directory);
        if (!dir) return NULL;
        struct dirent* e;
        while ((e = readdir(dir)) != NULL) {
            const bool sub = e->d_type == DT_DIR;
            if ((wantsubs != qfalse) != sub || !strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            const size_t l = strlen(e->d_name);
            if (el && (l < el || Q_stricmp(e->d_name + l - el, extension))) continue;
            add(found, &n, e->d_name);
        }
        closedir(dir);
    }
    if (!n) return NULL;
    qsort(found, n, sizeof found[0], by_name);
    char** out = Z_Malloc((n + 1) * sizeof *out);
    memcpy(out, found, n * sizeof *out);
    out[n]    = NULL;
    *numfiles = n;
    return out;
}
void Sys_FreeFileList(char** list) {
    if (!list) return;
    for (int i = 0; list[i]; i++) Z_Free(list[i]);
    Z_Free(list);
}

// Com_WriteCDKey() calls it; FAT has no permissions.
mode_t umask(mode_t mask) { return mask; }

// --- the game code ----------------------------------------------------------

typedef intptr_t (*syscall_t)(intptr_t, ...);
typedef intptr_t (*vm_main_t)(int, int, int, int, int, int, int, int, int, int, int, int, int);
#define MODULE(m)                                                                                        \
    extern void     dllEntry_##m(syscall_t);                                                             \
    extern intptr_t vmMain_##m(int, int, int, int, int, int, int, int, int, int, int, int, int);         \
    extern char     q3_##m##_bss_start[], q3_##m##_bss_end[], q3_##m##_data_start[], q3_##m##_data_end[];
MODULE(cgame)
MODULE(qagame)
MODULE(ui)
#undef MODULE
#define MODULE(m) \
    {#m, dllEntry_##m, vmMain_##m, q3_##m##_bss_start, q3_##m##_bss_end, q3_##m##_data_start, q3_##m##_data_end, NULL}
static struct {
    const char* name;
    void (*entry)(syscall_t);
    vm_main_t main;
    char *    bss, *bss_end, *data, *data_end;
    char*     fresh;  // .data as the app file has it, from the first load
} modules[] = {MODULE(cgame), MODULE(qagame), MODULE(ui)};

// Wrapped (-Wl,--wrap): no search on the card, the first answer is ours.
int __wrap_FS_FindVM(void** start, char* found, int size, const char* name, int dll) {
    static int dummy;
    (void)dll;
    if (*start != NULL) return -1;
    *start = &dummy;
    Q_strncpyz(found, name, size);
    return VMI_NATIVE;
}

// A library that is loaded again has its variables as at the start. The game
// counts on that: its pointers into its own memory pool are zero then.
void* Sys_LoadGameDll(const char* name, vmMainProc* entry, intptr_t (*systemcalls)(intptr_t, ...)) {
    for (int i = 0; i < 3; i++) {
        if (strcmp(name, modules[i].name)) continue;
        const size_t size = modules[i].data_end - modules[i].data;
        if (modules[i].fresh == NULL) {
            modules[i].fresh = heap_caps_malloc(size + 4, MALLOC_CAP_SPIRAM);
            if (modules[i].fresh == NULL) return NULL;
            memcpy(modules[i].fresh, modules[i].data, size);
        } else {
            memcpy(modules[i].data, modules[i].fresh, size);
        }
        memset(modules[i].bss, 0, modules[i].bss_end - modules[i].bss);
        *entry = (vmMainProc)modules[i].main;
        modules[i].entry(systemcalls);
        return &modules[i];
    }
    return NULL;
}
void     Sys_UnloadDll(void* h) { (void)h; }
// The engine refuses to write files with such a name.
qboolean Sys_DllExtension(const char* name) {
    const char* dot = strrchr(name, '.');
    return dot != NULL && !Q_stricmp(dot, DLL_EXT);
}

// --- the main loop ----------------------------------------------------------

void* q3_plat_window(void) { return NULL; }

void q3_run(const char* command_line) {
    static char line[MAX_STRING_CHARS];  // Com_ParseCommandLine() writes in it
    Q_strncpyz(line, command_line, sizeof line);
    Com_Init(line);
    NET_Init();
    for (;;) {
        tpk_crashlog_progress();
        Com_Frame();
    }
}
