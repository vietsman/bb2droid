<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Copyright The bb2droid Authors -->

# ims-service: Q20 IMS

The Android side of the Classic's IMS stack: an `ImsService` (package `org.bb2droid.ims`,
label **Q20 IMS**) that bridges telephony to `imsd` in `tools/ims-probe` over its control
socket. `imsd` owns the IMS data call, SIP, the registration and the call media; this app
reports what it says and sends it the framework's commands. It has no UI, no activity and no
permission of its own. Platform APIs, platform-signed, privileged.

The dev telephony flavour carries it: `telephony.mk` adds the module and the telephony overlay
points `config_ims_mmtel_package` at it. `build.sh` also makes the APK by itself.

## What it does

| Part | Source | What |
|---|---|---|
| Socket | `ImsdSocket.java` | `imsd`'s Unix socket through `LocalSocket` (path from `vendor.q20.ims.socket`, default `/dev/socket/imsd`) |
| Protocol | `ImsdClient.java` | Lines of words: a command, its one answer (`ok`/`error`), events in between; parses the state (`registration`, `datacall`, `emergency`, `call`, `audio`) |
| Service | `Q20ImsService.java` | Polls `status` every 2 s; reports `registration state=` to `ImsRegistrationImplBase` (LTE) only when it changes; tracks the one call |
| MMTEL | `Q20MmTelFeature.java` | Voice capability while registered; `shouldProcessCall` sends emergency numbers to CSFB (the modem's voice DSP, `imsd` refuses them) |
| Calls | `Q20CallSession.java` | `dial`, `answer`, `reject`, `hangup`, `hold`, `resume`, `mute`, `dtmf` to `imsd`; `alerting` -> progressing, `active` -> initiated, `held`, `ended` -> terminated |
| Sound | `PcmBridge.java` | While a call is active: listens on imsd's PCM socket (`pcm_socket=@ims-pcm` in its settings; `vendor.q20.ims.pcm_socket`, default abstract name `ims-pcm`), reads the header's rate, and moves 20 ms S16 frames between it and `AudioRecord`/`AudioTrack` in voice communication mode |

The socket contract is documented in `tools/ims-probe/README.md` ("imsd: the daemon", "The
socket").

## Building the APK

Needs the Docker image `bb2droid-android-build` and the volumes of the LineageOS source
(`bb2droid-android-src`) and of a previous Android build (`bb2droid-android-out`: the app uses
the platform framework, where `ImsService` and `MmTelFeature` live).

```sh
devices/classic/android/ims-service/build.sh
```

Output: `out/Q20ImsService.apk`, unsigned (the image build signs it with the platform key).

## Wiring it into an image

1. `PRODUCT_PACKAGES += Q20ImsService`: done in `modem/ril/telephony.mk` (a privileged app,
   `/system/priv-app`).
2. Point telephony at it: done - `config_ims_mmtel_package` = `org.bb2droid.ims` in the dev
   flavour's telephony overlay (`device/overlay-telephony-dev/.../config.xml`, beside
   `config_voice_capable`).
3. Run `imsd` as a service: the definition is `device/rootdir/etc/init.ims.rc` (socket
   `/dev/socket/imsd`, the daemon on `/dev/smdcntl2`, `rmnet1`, its settings file in
   `/data/misc/radio`), disabled until `/vendor/bin/imsd` (NDK build, `tools/ims-probe`)
   and that settings file are in the image. SELinux rules for the two ends are for when
   SELinux enforces.
4. The audio bridge: `PcmBridge.java` is the Android end, `imsd`'s PCM socket the other
    (`pcm_socket`); neither end has run on a phone. `imsd` still opens the sound card itself unless
    its settings say otherwise.

## Tests

```sh
sh devices/classic/android/ims-service/hosttest/run.sh
```

Checks the manifest, the module and the source rules, then (with a JDK) compiles `ImsdClient`
with `ClientCheck` and runs it against a scripted daemon - the protocol, the state parse and the
answers, without Android or a socket. `build.sh` compiles the Android classes against this
device's own 12L framework jar.

## What is verified, and what is not

Verified on the computer: the imsd protocol client (host test), and that every Android class
and method used exists with these signatures in this device's 12L framework build (`build.sh`
javac, `-Werror`).

Not verified: nothing of it has run on a phone. Registration, capability reporting, incoming
and outgoing calls through Telecom, and the image wiring above are untested; a phone with a
SIM with IMS provisioning and an IMS-capable network is needed for the end-to-end check.
