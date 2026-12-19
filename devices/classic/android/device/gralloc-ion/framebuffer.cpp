/*
 * Copyright (C) 2008 The Android Open Source Project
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
 * BlackBerry Classic (Q20) — framebuffer HAL of gralloc.q20ion.
 *
 * Same job as ../gralloc/framebuffer.cpp (gralloc.classic): the composer
 * service (HWC2OnFbAdapter) hands over SurfaceFlinger's client target and
 * fb_post() copies it to the single q20fb buffer, exchanging red and blue
 * when the kernel buffer has blue in byte 0. What differs:
 *
 *  - The source is an ION buffer with the msm8960 handle. Its stride is the
 *    aligned width in the handle (736 pixels or more for a 720-pixel target).
 *  - The GPU wrote the frame, so the CPU cache is cleaned and invalidated over
 *    the buffer before it is read (debug.q20.fb.inv=0 turns that off).
 *
 * Properties, read once when the device is opened:
 *   debug.q20.fb.swap   -1 (default): exchange red and blue iff red.offset != 0
 *                        0: never, 1: always
 *   debug.q20.fb.fps    vsync rate handed to SurfaceFlinger, 10..60, default 30
 *   debug.q20.fb.inv    1 (default): clean and invalidate the CPU cache before copying
 *   debug.q20.fb.push   2 (default): after the copy ask q20fb to send the frame to the panel and
 *                          return (Q20FB_IOC_PUSH, asynchronous); before the next copy wait until
 *                          it has left (Q20FB_IOC_WAIT), because MDP reads fb0 for the 13 ms the
 *                          transfer takes
 *                        1: the same, but fb_post() returns only when the frame has been sent
 *                        0: no ioctl; the kernel's timer carries fb0 to the panel (10 Hz)
 *                       A kernel without the ioctls (ENOTTY) or five failed frames in a row switch
 *                       it off until the composer service restarts.
 *
 *   debug.q20.fb.flip   -1 (default): 1 when androidboot.q20.gfx=adreno, else 0
 *                        1: an ION buffer (gralloc.cpp) is not copied: Q20FB_IOC_FLIP makes MDP
 *                          read it in place; with q20_display_iommu=on on the kernel command
 *                          line even a scattered system-heap buffer. The ioctl returns when the
 *                          frame before it has left the panel link, so the buffer that frame
 *                          showed is free again by the time SurfaceFlinger draws the next one.
 *                          A buffer the kernel refuses with EINVAL is copied as described above.
 *                        0: always copy
 *                       ENOTTY (a kernel without the ioctl, or board_q20_display.flip=0) switches
 *                       it off until the composer service restarts.
 *
 * The ioctls are those of board-q20-display.c in the kernel (kernel/msm8960/patches,
 * 0036 for push and wait, 0044 for flip).
 */

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/user.h>
#include <time.h>
#include <unistd.h>

#include <cutils/properties.h>
#include <log/log.h>

#include <hardware/gralloc.h>
#include <hardware/hardware.h>

#include <linux/fb.h>

#include "gralloc_priv.h"
#include "q20_ion.h"

int q20_ion_cache_op(int bufFd, void* base, size_t size, unsigned long cmd);

// board-q20-display.c: the argument of PUSH is the flags word itself.
#define Q20FB_IOC_PUSH   _IO('Q', 0x20)
#define Q20FB_IOC_WAIT   _IO('Q', 0x21)
#define Q20FB_PUSH_ASYNC 1
struct q20fb_flip {
    int32_t fd;         // ION buffer; -1: back to fb0
    uint32_t stride;    // bytes per row
    uint32_t flags;
    uint32_t reserved;
};
#define Q20FB_IOC_FLIP   _IOW('Q', 0x22, struct q20fb_flip)
#define Q20FB_FLIP_SYNC  1

struct fb_context_t {
    framebuffer_device_t device;
    bool swapRedBlue;
    bool invalidate;
    int push;            // 0 off, 1 synchronous, 2 asynchronous
    int pushFailRun;
    bool flip;           // try Q20FB_IOC_FLIP for ION buffers
    int flipFailRun;
    uint32_t flipRefused;   // buffers the kernel refused with EINVAL (copied)
    uint32_t posts;
    uint64_t waitUs, copyUs, pushUs;   // since the last statistics line
    uint64_t flipUs;
    uint32_t statPosts, statFlips;
};

static uint64_t nowUs()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return uint64_t(ts.tv_sec) * 1000000u + ts.tv_nsec / 1000;
}

// Called for a failed ioctl. ENOTTY: an older kernel, or board_q20_display.push=0.
static void pushFailed(fb_context_t* ctx, const char* what, int err)
{
    if (err == ENOTTY) {
        ALOGW("fb_post: %s: q20fb has no push ioctl (old kernel or board_q20_display.push=0). "
              "The kernel's timer refreshes the panel", what);
        ctx->push = 0;
        return;
    }
    if (++ctx->pushFailRun >= 5) {
        ALOGE("fb_post: %s failed five times in a row (%s). Pushing is off until this service "
              "restarts; the kernel's timer takes over after board_q20_display.idle_ms",
              what, strerror(err));
        ctx->push = 0;
    } else {
        ALOGW("fb_post: %s: %s", what, strerror(err));
    }
}

static int fb_setSwapInterval(struct framebuffer_device_t* dev, int interval)
{
    if (interval < dev->minSwapInterval || interval > dev->maxSwapInterval)
        return -EINVAL;
    return 0;
}

static int fb_post(struct framebuffer_device_t* dev, buffer_handle_t buffer)
{
    if (private_handle_t::validate(buffer) < 0)
        return -EINVAL;

    fb_context_t* ctx = reinterpret_cast<fb_context_t*>(dev);
    private_handle_t const* hnd = reinterpret_cast<private_handle_t const*>(buffer);
    private_module_t* m = reinterpret_cast<private_module_t*>(dev->common.module);

    const size_t width = m->info.xres;
    const size_t height = m->info.yres;
    const size_t rowBytes = width * 4;
    const size_t srcStride = size_t(hnd->width) * 4;

    bool fourBytes = hnd->format == HAL_PIXEL_FORMAT_RGBA_8888 ||
                     hnd->format == HAL_PIXEL_FORMAT_RGBX_8888 ||
                     hnd->format == HAL_PIXEL_FORMAT_BGRA_8888;
    if (!hnd->base || !fourBytes || size_t(hnd->width) < width ||
        size_t(hnd->height) < height || size_t(hnd->size) < srcStride * height) {
        ALOGE("fb_post: buffer %p is not a mapped %zux%zu 32 bpp buffer "
              "(format 0x%x, aligned %dx%d, size %d, base 0x%x)",
              buffer, width, height, hnd->format, hnd->width, hnd->height, hnd->size, hnd->base);
        return -EINVAL;
    }

    const uint64_t t0 = nowUs();
    bool flipped = false;
    if (ctx->flip && ctx->push &&
        (hnd->flags & private_handle_t::PRIV_FLAGS_USES_ION) &&
        hnd->format != HAL_PIXEL_FORMAT_BGRA_8888) {
        struct q20fb_flip f;
        f.fd = hnd->fd;
        f.stride = uint32_t(srcStride);
        f.flags = ctx->push == 1 ? Q20FB_FLIP_SYNC : 0;
        f.reserved = 0;
        if (ioctl(m->fbFd, Q20FB_IOC_FLIP, &f) == 0) {
            flipped = true;
            ctx->flipFailRun = 0;
        } else if (errno == ENOTTY) {
            ALOGW("fb_post: q20fb has no Q20FB_IOC_FLIP (older kernel or board_q20_display.flip=0). "
                  "Frames are copied");
            ctx->flip = false;
        } else if (errno == EINVAL) {
            // Not a buffer the kernel can show in place (no display IOMMU for
            // a scattered one): copy this frame, but keep flipping the others.
            if (ctx->flipRefused++ == 0)
                ALOGW("fb_post: Q20FB_IOC_FLIP refused this buffer (scattered, and no "
                      "q20_display_iommu=on?); it is copied");
        } else if (++ctx->flipFailRun >= 5) {
            ALOGE("fb_post: Q20FB_IOC_FLIP failed five times in a row (%s). Frames are copied "
                  "until this service restarts", strerror(errno));
            ctx->flip = false;
        } else {
            ALOGW("fb_post: Q20FB_IOC_FLIP fd %d stride %u: %s. This frame is copied",
                  f.fd, f.stride, strerror(errno));
        }
    }
    if (flipped) {
        const uint64_t t1 = nowUs();
        if (ctx->posts < 3 || ctx->posts == 100) {
            ALOGI("fb_post: frame %u shown in place (scan-out buffer fd %d, stride %d px, "
                  "flags 0x%x, push %d)", ctx->posts + 1, hnd->fd, hnd->width, hnd->flags,
                  ctx->push);
        }
        ctx->posts++;
        ctx->flipUs += t1 - t0;
        ctx->statFlips++;
    } else {
    // The frame before this one may still be going out, and MDP reads fb0 until it has gone.
    if (ctx->push) {
        if (ioctl(m->fbFd, Q20FB_IOC_WAIT) < 0)
            pushFailed(ctx, "Q20FB_IOC_WAIT", errno);
        else
            ctx->pushFailRun = 0;
    }
    const uint64_t t1 = nowUs();

    if (ctx->invalidate && (hnd->flags & private_handle_t::PRIV_FLAGS_CACHED)) {
        // Clean and invalidate, not invalidate alone: see gralloc_lock().
        q20_ion_cache_op(hnd->fd, (void*)(uintptr_t)hnd->base, srcStride * height,
                         Q20_ION_IOC_CLEAN_INV_CACHES);
    }

    // A BGRA source already has blue in byte 0.
    const bool swap = ctx->swapRedBlue != (hnd->format == HAL_PIXEL_FORMAT_BGRA_8888);

    const uint8_t* src = reinterpret_cast<const uint8_t*>(uintptr_t(hnd->base));
    uint8_t* dst = reinterpret_cast<uint8_t*>(m->fbBase);
    const size_t dstStride = m->finfo.line_length;

    for (size_t y = 0; y < height; y++) {
        if (swap) {
            const uint32_t* s = reinterpret_cast<const uint32_t*>(src);
            uint32_t* d = reinterpret_cast<uint32_t*>(dst);
            for (size_t x = 0; x < width; x++) {
                const uint32_t v = s[x];
                d[x] = (v & 0xff00ff00u) | ((v >> 16) & 0xffu) | ((v & 0xffu) << 16);
            }
        } else {
            memcpy(dst, src, rowBytes);
        }
        src += srcStride;
        dst += dstStride;
    }

    const uint64_t t2 = nowUs();
    if (ctx->push) {
        if (ioctl(m->fbFd, Q20FB_IOC_PUSH, ctx->push == 2 ? Q20FB_PUSH_ASYNC : 0) < 0)
            pushFailed(ctx, "Q20FB_IOC_PUSH", errno);
    }
    const uint64_t t3 = nowUs();

    // The first frames are what a boot log is searched for.
    if (ctx->posts < 3 || ctx->posts == 100) {
        ALOGI("fb_post: frame %u copied to q20fb (%s, source stride %d px, flags 0x%x, push %d)",
              ctx->posts + 1, swap ? "red and blue exchanged" : "straight copy",
              hnd->width, hnd->flags, ctx->push);
    }
    ctx->posts++;

    ctx->waitUs += t1 - t0;
    ctx->copyUs += t2 - t1;
    ctx->pushUs += t3 - t2;
    }   // copied

    // Where a frame's time goes: one line after 100 frames, then every 1000.
    if (++ctx->statPosts == (ctx->posts <= 100 ? 100u : 1000u)) {
        const uint32_t copies = ctx->statPosts - ctx->statFlips;
        ALOGI("fb_post: %u frames: %u shown in place (flip ioctl, which waits for the frame "
              "before, %llu us on average), %u copied (wait %llu us, cache + copy %llu us, "
              "push ioctl %llu us on average); push %d",
              ctx->statPosts, ctx->statFlips,
              (unsigned long long)(ctx->statFlips ? ctx->flipUs / ctx->statFlips : 0), copies,
              (unsigned long long)(copies ? ctx->waitUs / copies : 0),
              (unsigned long long)(copies ? ctx->copyUs / copies : 0),
              (unsigned long long)(copies ? ctx->pushUs / copies : 0), ctx->push);
        ctx->waitUs = ctx->copyUs = ctx->pushUs = ctx->flipUs = 0;
        ctx->statPosts = ctx->statFlips = 0;
    }
    return 0;
}

static int mapFrameBufferLocked(struct private_module_t* module)
{
    if (module->fbBase)
        return 0;

    char const* const names[] = { "/dev/graphics/fb0", "/dev/fb0", 0 };
    int fd = -1;
    const char* name = 0;
    for (int i = 0; fd < 0 && names[i]; i++) {
        name = names[i];
        fd = open(name, O_RDWR | O_CLOEXEC, 0);
    }
    if (fd < 0) {
        ALOGE("cannot open /dev/graphics/fb0 (%s). Is q20_fb=takeover on the kernel command line?",
              strerror(errno));
        return -errno;
    }

    struct fb_fix_screeninfo finfo;
    struct fb_var_screeninfo info;
    if (ioctl(fd, FBIOGET_FSCREENINFO, &finfo) == -1 ||
        ioctl(fd, FBIOGET_VSCREENINFO, &info) == -1) {
        int err = -errno;
        close(fd);
        return err;
    }

    if (info.bits_per_pixel != 32 || finfo.line_length < info.xres * 4 ||
        finfo.smem_len < finfo.line_length * info.yres) {
        ALOGE("unsupported frame buffer '%s': %ux%u, %u bpp, line %u, mem %u",
              finfo.id, info.xres, info.yres, info.bits_per_pixel,
              finfo.line_length, finfo.smem_len);
        close(fd);
        return -EINVAL;
    }

    int fps = property_get_int32("debug.q20.fb.fps", 30);
    if (fps < 10) fps = 10;
    if (fps > 60) fps = 60;

    if (int(info.width) <= 0 || int(info.height) <= 0) {
        info.width  = ((info.xres * 25.4f) / 160.0f + 0.5f);
        info.height = ((info.yres * 25.4f) / 160.0f + 0.5f);
    }
    float xdpi = (info.xres * 25.4f) / info.width;
    float ydpi = (info.yres * 25.4f) / info.height;

    ALOGI("using %s: id=%s %ux%u (virtual %ux%u) %u bpp line=%u r=%u:%u g=%u:%u b=%u:%u",
          name, finfo.id, info.xres, info.yres, info.xres_virtual, info.yres_virtual,
          info.bits_per_pixel, finfo.line_length,
          info.red.offset, info.red.length,
          info.green.offset, info.green.length,
          info.blue.offset, info.blue.length);
    ALOGI("%u x %u mm (%.1f x %.1f dpi), vsync %d Hz (debug.q20.fb.fps)",
          info.width, info.height, xdpi, ydpi, fps);

    size_t fbSize = (finfo.line_length * info.yres + (PAGE_SIZE - 1)) & ~(PAGE_SIZE - 1);
    void* vaddr = mmap(0, fbSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (vaddr == MAP_FAILED) {
        int err = -errno;
        ALOGE("Error mapping the framebuffer (%s)", strerror(errno));
        close(fd);
        return err;
    }

    module->info = info;
    module->finfo = finfo;
    module->xdpi = xdpi;
    module->ydpi = ydpi;
    module->fps = fps;
    module->fbFd = fd;
    module->fbSize = fbSize;
    module->fbBase = vaddr;   // not cleared: the kernel's picture stays until the first frame
    return 0;
}

static int fb_close(struct hw_device_t* dev)
{
    free(dev);
    return 0;
}

int fb_device_open(hw_module_t const* module, const char* name, hw_device_t** device)
{
    if (strcmp(name, GRALLOC_HARDWARE_FB0))
        return -EINVAL;

    fb_context_t* dev = (fb_context_t*)calloc(1, sizeof(*dev));
    if (!dev) return -ENOMEM;

    dev->device.common.tag = HARDWARE_DEVICE_TAG;
    dev->device.common.version = 0;
    dev->device.common.module = const_cast<hw_module_t*>(module);
    dev->device.common.close = fb_close;
    dev->device.setSwapInterval = fb_setSwapInterval;
    dev->device.post = fb_post;
    dev->device.setUpdateRect = 0;

    private_module_t* m = (private_module_t*)module;
    pthread_mutex_lock(&m->lock);
    int status = mapFrameBufferLocked(m);
    pthread_mutex_unlock(&m->lock);
    if (status < 0) {
        free(dev);
        return status;
    }

    int swap = property_get_int32("debug.q20.fb.swap", -1);
    dev->swapRedBlue = swap < 0 ? (m->info.red.offset != 0) : (swap != 0);
    dev->invalidate = property_get_bool("debug.q20.fb.inv", true);
    dev->push = property_get_int32("debug.q20.fb.push", 2);
    if (dev->push < 0 || dev->push > 2) dev->push = 2;
    int flip = property_get_int32("debug.q20.fb.flip", -1);
    if (flip < 0) {
        char gfx[PROPERTY_VALUE_MAX];
        property_get("ro.boot.q20.gfx", gfx, "");
        flip = !strcmp(gfx, "adreno");
    }
    dev->flip = flip != 0 && dev->push != 0;
    ALOGI("fb_post will %s (debug.q20.fb.flip=%d)",
          dev->flip ? "show scan-out buffers in place (Q20FB_IOC_FLIP) and copy the others"
                    : "copy every frame", flip);
    ALOGI("fb_post will %s (debug.q20.fb.swap=%d, red.offset=%u), cache invalidate %s, "
          "push %d (debug.q20.fb.push: 0 timer, 1 wait for the panel, 2 queue)",
          dev->swapRedBlue ? "exchange red and blue" : "copy bytes as they are",
          swap, m->info.red.offset, dev->invalidate ? "on" : "off", dev->push);

    const_cast<uint32_t&>(dev->device.flags) = 0;
    const_cast<uint32_t&>(dev->device.width) = m->info.xres;
    const_cast<uint32_t&>(dev->device.height) = m->info.yres;
    const_cast<int&>(dev->device.stride) = m->finfo.line_length / (m->info.bits_per_pixel >> 3);
    // What fb_post() accepts, not what the kernel buffer holds.
    const_cast<int&>(dev->device.format) = HAL_PIXEL_FORMAT_RGBA_8888;
    const_cast<float&>(dev->device.xdpi) = m->xdpi;
    const_cast<float&>(dev->device.ydpi) = m->ydpi;
    const_cast<float&>(dev->device.fps) = m->fps;
    const_cast<int&>(dev->device.minSwapInterval) = 1;
    const_cast<int&>(dev->device.maxSwapInterval) = 1;
    *device = &dev->device.common;
    return 0;
}
