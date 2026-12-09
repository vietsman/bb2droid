# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
#
# BlackBerry Classic (Q20): Q20WebView, the system WebView (package com.android.webview) of
# external/chromium-webview with a few instructions changed: Chromium's GPU information context
# may fall back to OpenGL ES 2.0 on the Adreno 225 (without it every WebView draws in software and
# shows no video), and WebGL, WebGL 2 and WebGPU are always off for web pages, so that page
# scripts cannot reach the GPU driver. patch-webview.py explains the changes.
#
# The module is the stock one (external/chromium-webview/Android.mk, module webview) with another
# input: the same partition, signing key ($(DEFAULT_SYSTEM_DEV_CERTIFICATE): the AOSP test key
# for dev, the own releasekey for standard), libraries and JNI handling. It replaces that module
# (LOCAL_OVERRIDES_PACKAGES), so only one com.android.webview is installed, at
# /product/app/Q20WebView/Q20WebView.apk.
#
# patch-webview.py runs during the build. It checks the stock APK against the SHA-256 it was
# written for and stops the build on any other input; after a WebView update the change has to be
# found again (see the head of patch-webview.py). Its result is unsigned; the prebuilt rules of
# the build sign it and keep the stored library page-aligned.
# Test: python3 -I devices/classic/android/device/webview/hosttest/test_patch_webview.py

LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)

LOCAL_MODULE := Q20WebView
LOCAL_MODULE_CLASS := APPS
LOCAL_PRODUCT_MODULE := true
LOCAL_MULTILIB := both
LOCAL_CERTIFICATE := $(DEFAULT_SYSTEM_DEV_CERTIFICATE)
LOCAL_OVERRIDES_PACKAGES := webview
LOCAL_REQUIRED_MODULES := \
    libwebviewchromium_loader \
    libwebviewchromium_plat_support
LOCAL_MODULE_TARGET_ARCH := arm
LOCAL_PREBUILT_JNI_LIBS_arm := @lib/armeabi-v7a/libwebviewchromium.so
LOCAL_ENFORCE_USES_LIBRARIES := false

q20_webview_input := external/chromium-webview/prebuilt/arm/webview.apk
q20_webview_result := $(call local-intermediates-dir)/webview-es2-fallback.apk
LOCAL_PREBUILT_MODULE_FILE := $(q20_webview_result)

$(q20_webview_result): PRIVATE_TOOL := $(LOCAL_PATH)/patch-webview.py
$(q20_webview_result): PRIVATE_INPUT := $(q20_webview_input)
$(q20_webview_result): $(LOCAL_PATH)/patch-webview.py $(q20_webview_input)
	@echo "Q20 WebView: $(PRIVATE_INPUT) -> $@"
	$(hide) mkdir -p $(dir $@)
	$(hide) python3 -I $(PRIVATE_TOOL) patch $(PRIVATE_INPUT) $@

include $(BUILD_PREBUILT)

q20_webview_input :=
q20_webview_result :=
