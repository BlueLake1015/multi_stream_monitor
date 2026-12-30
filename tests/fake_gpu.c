/* Stands in for the driver of an NVIDIA GPU, so that the way through FFmpeg and the errors can be tested without one.
 * It "decodes" every picture as plain light grey. Its memory is that of the computer. The same file is built twice:
 * as nvcuda and as nvcuvid. It has only what FFmpeg needs to decode; the layouts are those of the public interface. */
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT __attribute__((visibility("default")))
#endif

enum { Ok = 0, Failed = 999 };
typedef unsigned long long Address;

static int refuse, goodPictures = -1, goodCopies = -1; /* -1: all */

EXPORT void prepareFakeGpu(int refuse_, int goodPictures_, int goodCopies_)
{
    refuse = refuse_;
    goodPictures = goodPictures_;
    goodCopies = goodCopies_;
}

/* ---- cuda ---- */

typedef struct {
    size_t srcX, srcY;
    int srcType;
    const char *srcHost;
    Address srcDevice;
    void *srcArray;
    size_t srcPitch;
    size_t dstX, dstY;
    int dstType;
    char *dstHost;
    Address dstDevice;
    void *dstArray;
    size_t dstPitch;
    size_t width, height;
} Copy;

static int context; /* something to point at */

EXPORT int cuInit(unsigned flags) { (void)flags; return Ok; }
EXPORT int cuDeviceGetCount(int *count) { *count = 1; return Ok; }
EXPORT int cuDeviceGet(int *device, int number) { *device = number; return number ? Failed : Ok; }
EXPORT int cuDeviceGetAttribute(int *value, int attribute, int device) { (void)attribute; (void)device; *value = 256; return Ok; }
EXPORT int cuCtxCreate_v2(void **result, unsigned flags, int device) { (void)flags; (void)device; *result = &context; return Ok; }
EXPORT int cuCtxPushCurrent_v2(void *c) { (void)c; return Ok; }
EXPORT int cuCtxPopCurrent_v2(void **c) { *c = &context; return Ok; }
EXPORT int cuCtxDestroy_v2(void *c) { (void)c; return Ok; }
EXPORT int cuStreamSynchronize(void *stream) { (void)stream; return Ok; }
EXPORT int cuMemAlloc_v2(Address *result, size_t size) { *result = (Address)(size_t)malloc(size); return *result ? Ok : Failed; }
EXPORT int cuMemFree_v2(Address memory) { free((void *)(size_t)memory); return Ok; }
EXPORT int cuGetErrorName(int error, const char **text) { (void)error; *text = "FAKE_GPU"; return Ok; }
EXPORT int cuGetErrorString(int error, const char **text) { (void)error; *text = "the fake GPU fails as it was told"; return Ok; }

EXPORT int cuMemcpy2DAsync_v2(const Copy *c, void *stream)
{
    const char *from = c->srcType == 1 ? c->srcHost : (const char *)(size_t)c->srcDevice;
    char *to = c->dstType == 1 ? c->dstHost : (char *)(size_t)c->dstDevice;
    size_t y;
    (void)stream;
    if (!goodCopies)
        return Failed;
    if (goodCopies > 0)
        --goodCopies;
    for (y = 0; y < c->height; ++y)
        memcpy(to + (c->dstY + y) * c->dstPitch + c->dstX, from + (c->srcY + y) * c->srcPitch + c->srcX, c->width);
    return Ok;
}
EXPORT int cuMemcpy2D_v2(const Copy *c) { return cuMemcpy2DAsync_v2(c, NULL); }

/* ---- nvcuvid ---- */

typedef struct {
    int codec, chroma;
    unsigned depth, reserved[3];
    unsigned char supported, engines;
    unsigned short formats;
    unsigned maxWidth, maxHeight, maxBlocks;
    unsigned short minWidth, minHeight;
} Capabilities;

typedef struct {
    unsigned long width, height, surfaces;
    int codec, chroma;
    unsigned long flags, depth, intraOnly, maxWidth, maxHeight, reserved;
    short area[4];
    int format, deinterlace;
    unsigned long targetWidth, targetHeight;
} Creation;

typedef struct {
    size_t pitch, height;
} Decoder;

EXPORT int cuvidGetDecoderCaps(Capabilities *c)
{
    c->supported = !refuse;
    c->engines = 1;
    c->formats = 1; /* NV12 */
    c->maxWidth = c->maxHeight = 8192;
    c->maxBlocks = 8192 * 8192 / 256;
    c->minWidth = c->minHeight = 16;
    return Ok;
}

EXPORT int cuvidCreateDecoder(Decoder **result, const Creation *c)
{
    *result = refuse || c->format ? NULL : malloc(sizeof(Decoder));
    if (!*result)
        return Failed;
    (*result)->pitch = (c->targetWidth + 255) / 256 * 256;
    (*result)->height = c->targetHeight;
    return Ok;
}
EXPORT int cuvidDestroyDecoder(Decoder *d) { free(d); return Ok; }

EXPORT int cuvidDecodePicture(Decoder *d, void *picture)
{
    (void)d;
    (void)picture;
    if (!goodPictures)
        return Failed;
    if (goodPictures > 0)
        --goodPictures;
    return Ok;
}

EXPORT int cuvidMapVideoFrame64(Decoder *d, int number, Address *memory, unsigned *pitch, void *parameters)
{
    const size_t luma = d->pitch * d->height;
    unsigned char *p = malloc(luma * 3 / 2);
    (void)number;
    (void)parameters;
    if (!p)
        return Failed;
    memset(p, 200, luma);
    memset(p + luma, 128, luma / 2);
    *memory = (Address)(size_t)p;
    *pitch = (unsigned)d->pitch;
    return Ok;
}
EXPORT int cuvidUnmapVideoFrame64(Decoder *d, Address memory) { (void)d; free((void *)(size_t)memory); return Ok; }

/* FFmpeg wants these to exist and does not call them for decoding */
#define UNUSED(name) EXPORT int name(void) { return Failed; }
UNUSED(cuDriverGetVersion) UNUSED(cuDeviceGetName) UNUSED(cuDeviceComputeCapability) UNUSED(cuCtxGetCurrent) UNUSED(cuCtxSetLimit)
UNUSED(cuMemAllocPitch_v2) UNUSED(cuMemAllocManaged) UNUSED(cuMemsetD8Async) UNUSED(cuMemcpy) UNUSED(cuMemcpyAsync) UNUSED(cuMemcpyHtoD_v2)
UNUSED(cuMemcpyHtoDAsync_v2) UNUSED(cuMemcpyDtoH_v2) UNUSED(cuMemcpyDtoHAsync_v2) UNUSED(cuMemcpyDtoD_v2) UNUSED(cuMemcpyDtoDAsync_v2)
UNUSED(cuCtxGetDevice) UNUSED(cuDevicePrimaryCtxRetain) UNUSED(cuDevicePrimaryCtxRelease) UNUSED(cuDevicePrimaryCtxSetFlags)
UNUSED(cuDevicePrimaryCtxGetState) UNUSED(cuDevicePrimaryCtxReset) UNUSED(cuStreamCreate) UNUSED(cuStreamQuery) UNUSED(cuStreamDestroy_v2)
UNUSED(cuStreamAddCallback) UNUSED(cuStreamWaitEvent) UNUSED(cuEventCreate) UNUSED(cuEventDestroy_v2) UNUSED(cuEventSynchronize)
UNUSED(cuEventQuery) UNUSED(cuEventRecord) UNUSED(cuLaunchKernel) UNUSED(cuLinkCreate) UNUSED(cuLinkAddData) UNUSED(cuLinkComplete)
UNUSED(cuLinkDestroy) UNUSED(cuModuleLoadData) UNUSED(cuModuleUnload) UNUSED(cuModuleGetFunction) UNUSED(cuModuleGetGlobal)
UNUSED(cuTexObjectCreate) UNUSED(cuTexObjectDestroy) UNUSED(cuGLGetDevices_v2) UNUSED(cuGraphicsGLRegisterImage)
UNUSED(cuGraphicsUnregisterResource) UNUSED(cuGraphicsMapResources) UNUSED(cuGraphicsUnmapResources)
UNUSED(cuGraphicsSubResourceGetMappedArray) UNUSED(cuGraphicsResourceGetMappedPointer_v2) UNUSED(cuArrayCreate_v2)
UNUSED(cuArray3DCreate_v2) UNUSED(cuArrayDestroy) UNUSED(cuD3D11GetDevice) UNUSED(cuD3D11GetDevices)
UNUSED(cuGraphicsD3D11RegisterResource)
UNUSED(cuvidGetDecodeStatus) UNUSED(cuvidReconfigureDecoder) UNUSED(cuvidCtxLockCreate) UNUSED(cuvidCtxLockDestroy) UNUSED(cuvidCtxLock)
UNUSED(cuvidCtxUnlock) UNUSED(cuvidCreateVideoSource) UNUSED(cuvidCreateVideoSourceW) UNUSED(cuvidDestroyVideoSource)
UNUSED(cuvidSetVideoSourceState) UNUSED(cuvidGetVideoSourceState) UNUSED(cuvidGetSourceVideoFormat) UNUSED(cuvidGetSourceAudioFormat)
UNUSED(cuvidCreateVideoParser) UNUSED(cuvidParseVideoData) UNUSED(cuvidDestroyVideoParser)
