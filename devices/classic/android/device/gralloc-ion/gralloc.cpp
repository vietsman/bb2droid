/*
 * Copyright (C) 2008 The Android Open Source Project
 * Copyright (c) 2011-2013, The Linux Foundation. All rights reserved.
 * Copyright The bb2droid Authors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/*
 * BlackBerry Classic (Q20) — gralloc.q20ion: ION system-heap buffers with the
 * buffer handle of the msm8960 display HAL, for the Adreno 225 user-space
 * driver. Selected with ro.hardware.gralloc=q20ion, which
 * init.classic.rc sets when androidboot.q20.gfx is adreno or sw-ion.
 *
 * It follows hardware/qcom-caf/msm8960/display/libgralloc (gpu.cpp,
 * alloc_controller.cpp, ionalloc.cpp, mapper.cpp) in what the driver can
 * observe: handle layout and flags, aligned width and height, stride padding
 * from libadreno_utils, a metadata fd, cache maintenance on unlock. It differs
 * in what the Q20 kernel offers: one ION heap (system, id 30), no IOMMU, no
 * MDP overlays, YUV formats only for buffers that no GPU, composer or encoder
 * touches (see "YUV buffers" below). Page flipping only for buffers from
 * q20fb's scan-out heaps (see "Scan-out buffers" below); framebuffer.cpp
 * copies every other buffer to q20fb.
 */

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/user.h>
#include <unistd.h>

#include <cutils/properties.h>
#include <log/log.h>

#include <hardware/gralloc.h>
#include <hardware/hardware.h>

#include "gralloc_priv.h"
#include "q20_ion.h"
#include "q20_yuv.h"

#define Q20_ALIGN(x, a) (((x) + ((a) - 1)) & ~((a) - 1))
#define Q20_METADATA_SIZE 4096

int fb_device_open(const hw_module_t* module, const char* name, hw_device_t** device);

/*****************************************************************************/
/* ION                                                                       */

static pthread_mutex_t sIonLock = PTHREAD_MUTEX_INITIALIZER;
static int sIonFd = -1;

static int ion_device()
{
    pthread_mutex_lock(&sIonLock);
    if (sIonFd < 0) {
        sIonFd = open(Q20_ION_DEVICE, O_RDONLY | O_CLOEXEC);
        if (sIonFd < 0) {
            ALOGE("cannot open %s (%s). Is q20_gpu=kgsl on the kernel command line?",
                  Q20_ION_DEVICE, strerror(errno));
        }
    }
    int fd = sIonFd;
    pthread_mutex_unlock(&sIonLock);
    return fd;
}

// CPU cache maintenance on a mapped buffer. cmd is one of Q20_ION_IOC_*_CACHES.
int q20_ion_cache_op(int bufFd, void* base, size_t size, unsigned long cmd)
{
    int ion = ion_device();
    if (ion < 0) return -ENODEV;

    struct q20_ion_fd_data imp;
    memset(&imp, 0, sizeof(imp));
    imp.fd = bufFd;
    if (ioctl(ion, Q20_ION_IOC_IMPORT, &imp) < 0) {
        int err = -errno;
        ALOGE("ION_IOC_IMPORT fd %d: %s", bufFd, strerror(errno));
        return err;
    }

    struct q20_ion_flush_data flush;
    memset(&flush, 0, sizeof(flush));
    flush.handle = imp.handle;
    flush.fd = bufFd;
    flush.vaddr = base;
    flush.offset = 0;
    flush.length = size;
    int err = 0;
    if (ioctl(ion, cmd, &flush) < 0) {
        err = -errno;
        ALOGE("ION cache op 0x%lx fd %d base %p size %zu: %s", cmd, bufFd, base, size,
              strerror(errno));
    }

    struct q20_ion_handle_data hd;
    hd.handle = imp.handle;
    ioctl(ion, Q20_ION_IOC_FREE, &hd);
    return err;
}

// quiet: a failure is expected (the scan-out heaps of a kernel that has none, or all in use).
static int ion_alloc_mapped(size_t size, bool cached, int* outFd, void** outBase,
                            unsigned int heapMask = Q20_ION_HEAP(Q20_ION_SYSTEM_HEAP_ID),
                            bool quiet = false)
{
    int ion = ion_device();
    if (ion < 0) return -ENODEV;

    struct q20_ion_allocation_data alloc;
    memset(&alloc, 0, sizeof(alloc));
    alloc.len = size;
    alloc.align = PAGE_SIZE;
    alloc.heap_mask = heapMask;
    alloc.flags = cached ? Q20_ION_FLAG_CACHED : 0;
    if (ioctl(ion, Q20_ION_IOC_ALLOC, &alloc) < 0) {
        int err = -errno;
        if (!quiet)
            ALOGE("ION_IOC_ALLOC %zu bytes from heaps 0x%x: %s", size, heapMask, strerror(errno));
        return err;
    }

    struct q20_ion_handle_data hd;
    hd.handle = alloc.handle;

    struct q20_ion_fd_data map;
    memset(&map, 0, sizeof(map));
    map.handle = alloc.handle;
    if (ioctl(ion, Q20_ION_IOC_MAP, &map) < 0) {
        int err = -errno;
        ALOGE("ION_IOC_MAP: %s", strerror(errno));
        ioctl(ion, Q20_ION_IOC_FREE, &hd);
        return err;
    }

    void* base = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, map.fd, 0);
    if (base == MAP_FAILED) {
        int err = -errno;
        ALOGE("mmap of a new ION buffer (%zu bytes): %s", size, strerror(errno));
        close(map.fd);
        ioctl(ion, Q20_ION_IOC_FREE, &hd);
        return err;
    }

    // Nothing of an earlier owner may show through, and the GPU must not read
    // lines that only exist in the CPU cache.
    memset(base, 0, size);
    if (cached) q20_ion_cache_op(map.fd, base, size, Q20_ION_IOC_CLEAN_INV_CACHES);

    // The fd keeps the buffer alive.
    ioctl(ion, Q20_ION_IOC_FREE, &hd);

    *outFd = map.fd;
    *outBase = base;
    return 0;
}

/*****************************************************************************/
/* Sizes                                                                     */

typedef int (*compute_padding_fn)(int width, int bpp, int surface_tile_height,
                                  int raster_mode, int padding_threshold);
static pthread_once_t sPaddingOnce = PTHREAD_ONCE_INIT;
static compute_padding_fn sComputePadding = nullptr;

static void load_padding()
{
    if (!property_get_bool("debug.q20.gralloc.adreno_padding", true)) {
        ALOGI("stride: multiples of 32 pixels (debug.q20.gralloc.adreno_padding=0)");
        return;
    }
    // Same lookup as AdrenoMemInfo in the msm8960 display HAL.
    void* lib = dlopen("libadreno_utils.so", RTLD_NOW);
    if (lib) sComputePadding = (compute_padding_fn)dlsym(lib, "compute_surface_padding");
    ALOGI("stride: %s", sComputePadding
            ? "32-pixel multiples, then compute_surface_padding() of libadreno_utils.so"
            : "multiples of 32 pixels (libadreno_utils.so not usable)");
}

static int q20_stride(int width, int format)
{
    int stride = Q20_ALIGN(width, 32);
    int bpp = 0;
    switch (format) {
        case HAL_PIXEL_FORMAT_RGBA_8888:
        case HAL_PIXEL_FORMAT_RGBX_8888:
        case HAL_PIXEL_FORMAT_BGRA_8888: bpp = 4; break;
        case HAL_PIXEL_FORMAT_RGB_888:   bpp = 3; break;
        case HAL_PIXEL_FORMAT_RGB_565:   bpp = 2; break;
        case HAL_PIXEL_FORMAT_BLOB:      return width;
        default: return stride;
    }
    pthread_once(&sPaddingOnce, load_padding);
    if (sComputePadding) {
        // The function expects a multiple of 32 and returns the padded stride.
        int padded = sComputePadding(stride, bpp, 1 /* linear */, 0 /* raster mode */, 512);
        if (padded >= stride && padded <= stride + 4096) stride = padded;
    }
    return stride;
}

static ssize_t q20_size(int width, int height, int format, int* alignedw, int* alignedh)
{
    *alignedw = q20_stride(width, format);
    *alignedh = Q20_ALIGN(height, 32);
    switch (format) {
        case HAL_PIXEL_FORMAT_RGBA_8888:
        case HAL_PIXEL_FORMAT_RGBX_8888:
        case HAL_PIXEL_FORMAT_BGRA_8888:
            return (ssize_t)*alignedw * *alignedh * 4;
        case HAL_PIXEL_FORMAT_RGB_888:
            return (ssize_t)*alignedw * *alignedh * 3;
        case HAL_PIXEL_FORMAT_RGB_565:
            return (ssize_t)*alignedw * *alignedh * 2;
        case HAL_PIXEL_FORMAT_BLOB:
            if (height != 1) return -EINVAL;
            *alignedw = width;
            *alignedh = 1;
            return width;
        default:
            return -EINVAL;
    }
}

/*****************************************************************************/
/* YUV buffers                                                               */

/*
 * The camera HAL (camera.q20) writes YUV_420_888 outputs with the CPU, and the
 * apps that read them (ImageReader, the camera service's preview callbacks)
 * read them with the CPU. Those buffers are allocated here, in three layouts:
 *   YCbCr_420_888, YCrCb_420_SP (NV21)  Y plane w x h, stride w; then V and U
 *       interleaved, (h + 1) / 2 lines of stride w. NV21 needs exactly this:
 *       the old camera API copies w * h * 3 / 2 bytes of preview callback.
 *   YV12  Android's definition: Y stride ALIGN(w, 16), chroma stride
 *       ALIGN(y stride / 2, 16), V plane before U.
 * Any GPU, composer, framebuffer or video-encoder usage is refused for them
 * (-EINVAL, as before): the Adreno 225 driver has not been shown to import
 * YUV buffers of this gralloc, so video and display paths stay as they were.
 * lock_ycbcr() gives the plane layout; the mapper passes it on.
 */
static_assert(Q20_FMT_YCBCR_420_888 == HAL_PIXEL_FORMAT_YCbCr_420_888, "q20_yuv.h format values");
static_assert(Q20_FMT_NV21 == HAL_PIXEL_FORMAT_YCrCb_420_SP, "q20_yuv.h format values");
static_assert(Q20_FMT_YV12 == HAL_PIXEL_FORMAT_YV12, "q20_yuv.h format values");

#define Q20_YUV_REFUSED_USAGE (GRALLOC_USAGE_HW_TEXTURE | GRALLOC_USAGE_HW_RENDER | \
                               GRALLOC_USAGE_HW_COMPOSER | GRALLOC_USAGE_HW_FB | \
                               GRALLOC_USAGE_HW_VIDEO_ENCODER)

/*****************************************************************************/
/* Scan-out buffers                                                          */

/*
 * SurfaceFlinger's client target (usage HW_FB) is what fb_post() gets. From the system heap its
 * pages lie anywhere and fb_post() has to copy 2 MiB into fb0 for every frame. From one of q20fb's
 * scan-out heaps the buffer is one physical block and fb_post() only tells MDP where it is
 * (Q20FB_IOC_FLIP). The handle shows the difference the way the msm8960 HAL does: no
 * PRIV_FLAGS_NONCONTIGUOUS_MEM. The mapping is write-combined, not cached: only the GPU writes
 * these pixels and only MDP reads them, so there is no CPU cache to keep in step.
 *
 * debug.q20.fb.flip  -1 (default): on when androidboot.q20.gfx=adreno
 *                     0: never (every frame is copied)
 *                     1: always (also with a CPU renderer; fb_post() then cleans nothing, so only
 *                        for testing)
 */
static pthread_once_t sScanoutOnce = PTHREAD_ONCE_INIT;
static bool sScanout = false;
static bool sScanoutMissLogged = false;

static void load_scanout()
{
    int v = property_get_int32("debug.q20.fb.flip", -1);
    if (v < 0) {
        char gfx[PROPERTY_VALUE_MAX];
        property_get("ro.boot.q20.gfx", gfx, "");
        v = !strcmp(gfx, "adreno");
    }
    sScanout = v != 0;
    ALOGI("client target buffers: %s (debug.q20.fb.flip)",
          sScanout ? "q20fb scan-out heaps when the kernel has them, else the system heap"
                   : "ION system heap, copied to fb0");
}

/*****************************************************************************/
/* Allocation                                                                */

static int gralloc_alloc(alloc_device_t* /*dev*/, int w, int h, int format, int usage,
                         buffer_handle_t* pHandle, int* pStride)
{
    if (!pHandle || !pStride || w <= 0 || h <= 0)
        return -EINVAL;

    int grallocFormat = format;
    if (format == HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED)
        grallocFormat = HAL_PIXEL_FORMAT_RGBA_8888;

    int alignedw = 0, alignedh = 0;
    ssize_t want;
    if (q20_yuv_format(grallocFormat)) {
        if (usage & Q20_YUV_REFUSED_USAGE) {
            ALOGE("alloc %dx%d format 0x%x usage 0x%x: YUV buffers only for the CPU "
                  "(no GPU, composer or encoder use)", w, h, format, usage);
            return -EINVAL;
        }
        want = (ssize_t)q20_yuv_size(w, h, grallocFormat, &alignedw);
        alignedh = h;
    } else {
        want = q20_size(w, h, grallocFormat, &alignedw, &alignedh);
    }
    if (want <= 0) {
        ALOGE("alloc %dx%d format 0x%x usage 0x%x: format not supported by gralloc.q20ion",
              w, h, format, usage);
        return -EINVAL;
    }
    size_t size = Q20_ALIGN((size_t)want, (size_t)PAGE_SIZE);
    const bool cached = !(usage & Q20_GRALLOC_USAGE_PRIVATE_UNCACHED);

    int fd = -1, efd = -1;
    void* base = nullptr;
    void* ebase = nullptr;
    int err = -ENODEV;
    bool scanout = false;
    if (usage & GRALLOC_USAGE_HW_FB) {
        pthread_once(&sScanoutOnce, load_scanout);
        if (sScanout && size <= Q20_ION_SCANOUT_HEAP_BYTES) {
            err = ion_alloc_mapped(size, false, &fd, &base, Q20_ION_SCANOUT_HEAPS, true);
            scanout = err == 0;
            if (err && !sScanoutMissLogged) {
                sScanoutMissLogged = true;
                ALOGW("alloc %dx%d usage 0x%x: no scan-out buffer (%s). System heap; fb_post "
                      "copies this buffer. Is board_q20_display.flip=<n> on the kernel command "
                      "line, and n large enough?", w, h, usage, strerror(-err));
            }
        }
    }
    if (!scanout) err = ion_alloc_mapped(size, cached, &fd, &base);
    if (err) return err;
    err = ion_alloc_mapped(Q20_METADATA_SIZE, true, &efd, &ebase);
    if (err) {
        munmap(base, size);
        close(fd);
        return err;
    }

    int flags = private_handle_t::PRIV_FLAGS_USES_ION;
    if (!scanout) flags |= private_handle_t::PRIV_FLAGS_NONCONTIGUOUS_MEM;
    if (cached && !scanout) flags |= private_handle_t::PRIV_FLAGS_CACHED;
    if (usage & GRALLOC_USAGE_HW_COMPOSER) flags |= private_handle_t::PRIV_FLAGS_HW_COMPOSER;
    if (usage & GRALLOC_USAGE_HW_TEXTURE) flags |= private_handle_t::PRIV_FLAGS_HW_TEXTURE;
    if (usage & (GRALLOC_USAGE_HW_VIDEO_ENCODER | GRALLOC_USAGE_HW_CAMERA_WRITE |
                 GRALLOC_USAGE_HW_RENDER | GRALLOC_USAGE_HW_FB))
        flags |= private_handle_t::PRIV_FLAGS_NON_CPU_WRITER;

    private_handle_t* hnd = new private_handle_t(fd, size, flags, BUFFER_TYPE_UI,
            grallocFormat, alignedw, alignedh, efd, 0, (int)(uintptr_t)ebase);
    hnd->offset = 0;
    hnd->base = (int)(uintptr_t)base;
    hnd->gpuaddr = 0;
    if (scanout)
        ALOGI("alloc %dx%d (aligned %dx%d, %zu bytes) usage 0x%x: scan-out buffer, fd %d",
              w, h, alignedw, alignedh, size, usage, fd);

    *pHandle = hnd;
    *pStride = alignedw;
    return 0;
}

static void unmap_handle(private_handle_t* hnd)
{
    if (hnd->base) {
        if (munmap((void*)(uintptr_t)hnd->base, hnd->size) < 0)
            ALOGE("munmap buffer: %s", strerror(errno));
        hnd->base = 0;
    }
    if (hnd->base_metadata) {
        if (munmap((void*)(uintptr_t)hnd->base_metadata, Q20_METADATA_SIZE) < 0)
            ALOGE("munmap metadata: %s", strerror(errno));
        hnd->base_metadata = 0;
    }
}

static int gralloc_free(alloc_device_t* /*dev*/, buffer_handle_t handle)
{
    if (private_handle_t::validate(handle) < 0)
        return -EINVAL;
    private_handle_t* hnd = const_cast<private_handle_t*>(
            reinterpret_cast<private_handle_t const*>(handle));
    unmap_handle(hnd);
    close(hnd->fd);
    if (hnd->fd_metadata >= 0) close(hnd->fd_metadata);
    delete hnd;
    return 0;
}

/*****************************************************************************/
/* Mapper                                                                    */

static int gralloc_register_buffer(gralloc_module_t const* /*module*/, buffer_handle_t handle)
{
    if (private_handle_t::validate(handle) < 0)
        return -EINVAL;
    private_handle_t* hnd = const_cast<private_handle_t*>(
            reinterpret_cast<private_handle_t const*>(handle));

    // The values that came through binder belong to the allocating process.
    hnd->base = 0;
    hnd->base_metadata = 0;
    hnd->gpuaddr = 0;

    void* base = mmap(0, hnd->size, PROT_READ | PROT_WRITE, MAP_SHARED, hnd->fd, 0);
    if (base == MAP_FAILED) {
        int err = -errno;
        ALOGE("registerBuffer: mmap fd %d size %d: %s", hnd->fd, hnd->size, strerror(errno));
        return err;
    }
    hnd->base = (int)(uintptr_t)base + hnd->offset;

    if (hnd->fd_metadata >= 0) {
        void* ebase = mmap(0, Q20_METADATA_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED,
                           hnd->fd_metadata, 0);
        if (ebase == MAP_FAILED) {
            ALOGW("registerBuffer: mmap metadata fd %d: %s", hnd->fd_metadata, strerror(errno));
        } else {
            hnd->base_metadata = (int)(uintptr_t)ebase + hnd->offset_metadata;
        }
    }
    return 0;
}

static int gralloc_unregister_buffer(gralloc_module_t const* /*module*/, buffer_handle_t handle)
{
    if (private_handle_t::validate(handle) < 0)
        return -EINVAL;
    unmap_handle(const_cast<private_handle_t*>(
            reinterpret_cast<private_handle_t const*>(handle)));
    return 0;
}

static int gralloc_lock(gralloc_module_t const* /*module*/, buffer_handle_t handle, int usage,
                        int /*l*/, int /*t*/, int /*w*/, int /*h*/, void** vaddr)
{
    if (private_handle_t::validate(handle) < 0)
        return -EINVAL;
    private_handle_t* hnd = const_cast<private_handle_t*>(
            reinterpret_cast<private_handle_t const*>(handle));

    if (usage & (GRALLOC_USAGE_SW_READ_MASK | GRALLOC_USAGE_SW_WRITE_MASK)) {
        if (!hnd->base) {
            ALOGE("lock: buffer %p is not mapped in this process", handle);
            return -EINVAL;
        }
        const bool cached = hnd->flags & private_handle_t::PRIV_FLAGS_CACHED;
        // What the GPU wrote is in memory, not in this CPU's cache. Clean and
        // invalidate rather than invalidate alone: with a CPU renderer
        // (SwiftShader, gfx=sw-ion) lines that are still dirty must reach
        // memory instead of being dropped.
        if (cached && (usage & GRALLOC_USAGE_SW_READ_MASK) &&
            (hnd->flags & private_handle_t::PRIV_FLAGS_NON_CPU_WRITER)) {
            q20_ion_cache_op(hnd->fd, (void*)(uintptr_t)hnd->base, hnd->size,
                             Q20_ION_IOC_CLEAN_INV_CACHES);
        }
        if (usage & GRALLOC_USAGE_SW_WRITE_MASK)
            hnd->flags |= private_handle_t::PRIV_FLAGS_NEEDS_FLUSH;
    }
    // The passthrough mapper hands this pointer on whatever the usage was.
    if (vaddr) *vaddr = (void*)(uintptr_t)hnd->base;
    return 0;
}

static int gralloc_unlock(gralloc_module_t const* /*module*/, buffer_handle_t handle)
{
    if (private_handle_t::validate(handle) < 0)
        return -EINVAL;
    private_handle_t* hnd = const_cast<private_handle_t*>(
            reinterpret_cast<private_handle_t const*>(handle));

    if (hnd->flags & private_handle_t::PRIV_FLAGS_NEEDS_FLUSH) {
        if ((hnd->flags & private_handle_t::PRIV_FLAGS_CACHED) && hnd->base) {
            q20_ion_cache_op(hnd->fd, (void*)(uintptr_t)hnd->base, hnd->size,
                             Q20_ION_IOC_CLEAN_INV_CACHES);
        }
        hnd->flags &= ~private_handle_t::PRIV_FLAGS_NEEDS_FLUSH;
    }
    return 0;
}

static int gralloc_lock_ycbcr(gralloc_module_t const* module, buffer_handle_t handle, int usage,
                              int l, int t, int w, int h, struct android_ycbcr* ycbcr)
{
    if (private_handle_t::validate(handle) < 0 || !ycbcr)
        return -EINVAL;
    const private_handle_t* hnd = reinterpret_cast<private_handle_t const*>(handle);
    struct q20_yuv_planes planes;
    if (q20_yuv_layout(hnd->format, hnd->width, hnd->height, &planes) < 0)
        return -EINVAL;
    void* vaddr = nullptr;
    int err = gralloc_lock(module, handle, usage, l, t, w, h, &vaddr);
    if (err) return err;
    uint8_t* base = static_cast<uint8_t*>(vaddr);
    memset(ycbcr, 0, sizeof(*ycbcr));
    ycbcr->y = base + planes.y;
    ycbcr->cb = base + planes.cb;
    ycbcr->cr = base + planes.cr;
    ycbcr->ystride = planes.ystride;
    ycbcr->cstride = planes.cstride;
    ycbcr->chroma_step = planes.step;
    return 0;
}

static int gralloc_perform(struct gralloc_module_t const* /*module*/, int operation, ...)
{
    int res = -EINVAL;
    va_list args;
    va_start(args, operation);
    switch (operation) {
        case GRALLOC_MODULE_PERFORM_GET_STRIDE: {
            int width = va_arg(args, int);
            int format = va_arg(args, int);
            int* stride = va_arg(args, int*);
            *stride = q20_stride(width, format);
            res = 0;
        } break;
        case GRALLOC_MODULE_PERFORM_GET_CUSTOM_STRIDE_AND_HEIGHT_FROM_HANDLE: {
            private_handle_t* hnd = va_arg(args, private_handle_t*);
            int* stride = va_arg(args, int*);
            int* height = va_arg(args, int*);
            if (private_handle_t::validate(hnd) == 0) {
                *stride = hnd->width;
                *height = hnd->height;
                res = 0;
            }
        } break;
        case GRALLOC_MODULE_PERFORM_GET_CUSTOM_STRIDE_FROM_HANDLE: {
            private_handle_t* hnd = va_arg(args, private_handle_t*);
            int* stride = va_arg(args, int*);
            if (private_handle_t::validate(hnd) == 0) {
                *stride = hnd->width;
                res = 0;
            }
        } break;
        default:
            ALOGW("perform(%d) is not implemented by gralloc.q20ion", operation);
            break;
    }
    va_end(args);
    return res;
}

/*****************************************************************************/
/* Module                                                                    */

static int gralloc_close(struct hw_device_t* dev)
{
    free(dev);
    return 0;
}

static int gralloc_device_open(const hw_module_t* module, const char* name,
                               hw_device_t** device)
{
    if (!strcmp(name, GRALLOC_HARDWARE_GPU0)) {
        alloc_device_t* dev = (alloc_device_t*)calloc(1, sizeof(*dev));
        if (!dev) return -ENOMEM;
        dev->common.tag = HARDWARE_DEVICE_TAG;
        dev->common.version = 0;
        dev->common.module = const_cast<hw_module_t*>(module);
        dev->common.close = gralloc_close;
        dev->alloc = gralloc_alloc;
        dev->free = gralloc_free;
        *device = &dev->common;
        ALOGI("alloc device: ION system heap, msm8960 buffer handle (2 fds, 12 ints)");
        return 0;
    }
    return fb_device_open(module, name, device);
}

static struct hw_module_methods_t gralloc_module_methods = {
    .open = gralloc_device_open
};

struct private_module_t HAL_MODULE_INFO_SYM = {
    .base = {
        .common = {
            .tag = HARDWARE_MODULE_TAG,
            .version_major = 1,
            .version_minor = 0,
            .id = GRALLOC_HARDWARE_MODULE_ID,
            .name = "Q20 ION gralloc (msm8960 handle) + q20fb framebuffer",
            .author = "The Android Open Source Project, The Linux Foundation",
            .methods = &gralloc_module_methods
        },
        .registerBuffer = gralloc_register_buffer,
        .unregisterBuffer = gralloc_unregister_buffer,
        .lock = gralloc_lock,
        .unlock = gralloc_unlock,
        .perform = gralloc_perform,
        .lock_ycbcr = gralloc_lock_ycbcr,
    },
    .fbFd = -1,
    .fbBase = 0,
    .fbSize = 0,
    .lock = PTHREAD_MUTEX_INITIALIZER,
};
