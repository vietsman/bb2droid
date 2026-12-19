# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
# Product part of telephony (included by device.mk when Q20_WITH_TELEPHONY=true; lineage_classic.mk
# then also inherits common_mini_phone.mk and aosp_base_telephony.mk, which bring rild, libril,
# TeleService, Telecom and the carrier configuration). This adds the vendor RIL library and declares
# GSM/UMTS/LTE telephony. config_voice_capable and config_sms_capable: false (overlay/), true in the dev
# flavour (overlay-telephony-dev/, added by device.mk), which also switches the RIL's call control and SMS
# subsets on (ril-dev.prop, BoardConfigRil.mk) and has the voice audio path (audio/voice.prop). Dialer (with its in-call screen), Telecom and TeleService come with
# aosp_base_telephony.mk; android.software.connectionservice with handheld_core_hardware.xml.
# The APN list is LineageOS's own: common_mini_phone.mk inherits vendor/lineage/config/telephony.mk,
# whose apns-conf.xml module (vendor/lineage/prebuilt/common, Apache-2.0) installs it as
# /system/product/etc/apns-conf.xml, where TelephonyProvider reads it. Not added again here.
PRODUCT_PACKAGES += \
    libq20-ril

# Q20 IMS (devices/classic/android/ims-service): the ImsService telephony binds to for VoLTE,
# pointed at by config_ims_mmtel_package in the dev overlay (overlay-telephony-dev). Platform
# signed and privileged: /system/priv-app.
PRODUCT_PACKAGES += \
    Q20ImsService

# The IMS daemon (tools/ims-probe builds it with the NDK; install-device-tree.sh copies it to
# imsd/ when local/imsd exists). Its init service is disabled until its settings file is there.
ifneq ($(wildcard $(LOCAL_PATH)/imsd/imsd),)
PRODUCT_PACKAGES += \
    imsd
endif

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.telephony.gsm.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.gsm.xml
