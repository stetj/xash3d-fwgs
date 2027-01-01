/* Optional native Steam Audio bridge; GPL-3.0-or-later.
 * Uses the official Steam Audio 4.8.1 C API (Apache-2.0).
 * No game-specific data. No link-time dependency on phonon. */
#include "sa_binaural.h"

#ifdef XASH_STEAMAUDIO
#include <phonon.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wchar.h>
typedef HMODULE sa_lib_t;
typedef FARPROC sa_symbol_t;
static sa_lib_t SA_Load(const char *path)
{
    wchar_t full[32768];
    if(path)
    {
        if(!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, full,
            (int)(sizeof(full)/sizeof(full[0]))))
            return NULL;
    }
    else
    {
        DWORD n = GetModuleFileNameW(NULL, full, (DWORD)(sizeof(full)/sizeof(full[0])));
        wchar_t *slash;
        if(!n || n >= sizeof(full)/sizeof(full[0]))
            return NULL;
        slash = wcsrchr(full, L'\\');
        if(!slash || (size_t)(slash-full)+12 >= sizeof(full)/sizeof(full[0]))
            return NULL;
        memcpy(slash+1, L"phonon.dll", sizeof(L"phonon.dll"));
    }
    return LoadLibraryExW(full, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
}
static sa_symbol_t SA_Symbol(sa_lib_t lib, const char *name, const char *decorated)
{
    sa_symbol_t address = GetProcAddress(lib, name);
    return address ? address : GetProcAddress(lib, decorated);
}
#define SA_SYMBOL(lib, name, decorated) SA_Symbol(lib, name, decorated)
#define SA_UNLOAD(lib) FreeLibrary(lib)
#else
#include <dlfcn.h>
typedef void *sa_lib_t;
typedef void *sa_symbol_t;
static sa_lib_t SA_Load(const char *path) { return path ? dlopen(path, RTLD_NOW | RTLD_LOCAL) : NULL; }
#define SA_SYMBOL(lib, name, decorated) dlsym(lib, name)
#define SA_UNLOAD(lib) dlclose(lib)
#endif

/* Explicit function pointer declarations retain the official IPLCALL ABI,
 * which is essential on Windows x86. */
static struct
{
    IPLerror (IPLCALL *contextCreate)(IPLContextSettings *, IPLContext *);
    void (IPLCALL *contextRelease)(IPLContext *);
    IPLerror (IPLCALL *hrtfCreate)(IPLContext, IPLAudioSettings *, IPLHRTFSettings *, IPLHRTF *);
    void (IPLCALL *hrtfRelease)(IPLHRTF *);
    IPLerror (IPLCALL *effectCreate)(IPLContext, IPLAudioSettings *, IPLBinauralEffectSettings *, IPLBinauralEffect *);
    void (IPLCALL *effectRelease)(IPLBinauralEffect *);
    void (IPLCALL *effectReset)(IPLBinauralEffect);
    IPLAudioEffectState (IPLCALL *effectApply)(IPLBinauralEffect, IPLBinauralEffectParams *, IPLAudioBuffer *, IPLAudioBuffer *);
} api;
static sa_lib_t library;
static IPLContext context;
static IPLHRTF hrtf;
static IPLBinauralEffect *effects;
static int effect_count;
static const char *error = "not initialized";

#define SA_LOAD(field, symbol, size) do { \
    /* memcpy avoids incompatible function pointer conversion warnings. */ \
    sa_symbol_t address; \
    if(!(address = SA_SYMBOL(library, #symbol, "_" #symbol "@" #size))) { error = "Missing " #symbol; goto fail; } \
    memcpy(&api.field, &address, sizeof(api.field)); \
} while(0)

void SA_Close(void)
{
    if(effects)
    {
        for(int i=0; i<effect_count; ++i)
            if(effects[i]) api.effectRelease(&effects[i]);
        free(effects);
    }
    effects = NULL;
    effect_count = 0;
    if(hrtf) api.hrtfRelease(&hrtf);
    if(context) api.contextRelease(&context);
    if(library) SA_UNLOAD(library);
    library = NULL;
    memset(&api, 0, sizeof(api));
}

const char *SA_Error(void) { return error; }

int SA_Open(const char *path, int rate, int voices)
{
    IPLContextSettings cs = {0};
    IPLAudioSettings as = {rate, SA_FRAME};
    IPLHRTFSettings hs = {0};
    IPLBinauralEffectSettings bs = {0};
    SA_Close();
    if(rate != 44100 || voices < 1 || voices > 1024)
    {
        error = "unsupported mix rate or voice count";
        return 0;
    }
    library = SA_Load(path);
    if(!library)
    {
        error = "phonon.dll could not be loaded (place the x86 SDK DLL beside xash3d.exe)";
        return 0;
    }
    SA_LOAD(contextCreate, iplContextCreate, 8);
    SA_LOAD(contextRelease, iplContextRelease, 4);
    SA_LOAD(hrtfCreate, iplHRTFCreate, 16);
    SA_LOAD(hrtfRelease, iplHRTFRelease, 4);
    SA_LOAD(effectCreate, iplBinauralEffectCreate, 16);
    SA_LOAD(effectRelease, iplBinauralEffectRelease, 4);
    SA_LOAD(effectReset, iplBinauralEffectReset, 4);
    SA_LOAD(effectApply, iplBinauralEffectApply, 16);
    cs.version = STEAMAUDIO_VERSION;
    cs.simdLevel = IPL_SIMDLEVEL_AVX2;
    error = "Steam Audio context creation failed";
    if(api.contextCreate(&cs, &context) != IPL_STATUS_SUCCESS) goto fail;
    hs.type = IPL_HRTFTYPE_DEFAULT;
    hs.volume = 1.0f;
    hs.normType = IPL_HRTFNORMTYPE_RMS;
    error = "Steam Audio HRTF creation failed";
    if(api.hrtfCreate(context, &as, &hs, &hrtf) != IPL_STATUS_SUCCESS) goto fail;
    bs.hrtf = hrtf;
    error = "Steam Audio effect allocation failed";
    effects = calloc((size_t)voices, sizeof(*effects));
    if(!effects) goto fail;
    effect_count = voices;
    for(int i=0; i<voices; ++i)
        if(api.effectCreate(context, &as, &bs, &effects[i]) != IPL_STATUS_SUCCESS) goto fail;
    error = "ready";
    return 1;
fail:
    SA_Close();
    return 0;
}

void SA_Reset(int voice)
{
    if(effects && voice >= 0 && voice < effect_count)
        api.effectReset(effects[voice]);
}

int SA_Apply(int voice, const float dir[3], float input[SA_FRAME],
    float left[SA_FRAME], float right[SA_FRAME])
{
    float *in_data[] = {input};
    float *out_data[] = {left, right};
    IPLAudioBuffer in = {1, SA_FRAME, in_data};
    IPLAudioBuffer out = {2, SA_FRAME, out_data};
    IPLBinauralEffectParams bp = {0};
    if(!effects || voice < 0 || voice >= effect_count) return 0;
    bp.direction.x = dir[0];
    bp.direction.y = dir[1];
    bp.direction.z = dir[2];
    bp.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
    bp.spatialBlend = 1.0f;
    bp.hrtf = hrtf;
    return api.effectApply(effects[voice], &bp, &in, &out) == IPL_AUDIOEFFECTSTATE_TAILREMAINING;
}


#else
int SA_Open(const char *path, int rate, int voices) { (void)path; (void)rate; (void)voices; return 0; }
void SA_Close(void) {}
const char *SA_Error(void) { return "built without Steam Audio SDK headers"; }
void SA_Reset(int voice) { (void)voice; }
int SA_Apply(int voice, const float direction[3], float input[SA_FRAME], float left[SA_FRAME], float right[SA_FRAME])
{ (void)voice; (void)direction; (void)input; (void)left; (void)right; return 0; }
#endif
