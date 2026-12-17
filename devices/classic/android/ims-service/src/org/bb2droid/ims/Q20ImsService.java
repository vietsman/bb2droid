// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors
//
// The Android side of this device's IMS stack: an ImsService that reports what imsd
// (tools/ims-probe) says over its control socket and places its calls. The IMS data call and SIP
// are imsd's; this app is the bridge telephony talks to.
//
// Registration: imsd's "registration state=" is reported to the framework
// (ImsRegistrationImplBase): registered over LTE, registering, or deregistered with its reason.
// The poll runs every two seconds, also when no request is made, so a registration that comes or
// goes is noticed. Nothing is reported twice.
//
// Calls: one at a time (imsd's limit). An incoming call (state=incoming) is given to the feature
// with notifyIncomingCall; an outgoing one is a Q20CallSession the framework creates, whose
// commands (dial, answer, reject, hangup, hold, resume, mute, DTMF) go to imsd, and whose states
// (alerting, active, held, ended) are reported to the framework's listener.

package org.bb2droid.ims;

import android.os.SystemProperties;
import android.telephony.ims.ImsCallProfile;
import android.telephony.ims.ImsReasonInfo;
import android.telephony.ims.ImsService;
import android.telephony.ims.feature.ImsFeature;
import android.telephony.ims.feature.MmTelFeature;
import android.telephony.ims.stub.ImsFeatureConfiguration;
import android.telephony.ims.stub.ImsRegistrationImplBase;

import java.io.IOException;
import java.util.HashSet;
import java.util.Set;

public final class Q20ImsService extends ImsService {

    /** The imsd control socket: a property so a test or a phone can point it elsewhere. */
    static final String SOCKET_PROPERTY = "vendor.q20.ims.socket";
    static final String SOCKET_DEFAULT = "/dev/socket/imsd";
    private static final int POLL_MS = 2000;

    private final Object lock = new Object();
    private ImsdClient client;                 // null while imsd cannot be reached
    private final ImsdClient.State state = new ImsdClient.State();
    private String reportedRegistration;      // the registration last told to the framework (poll thread)
    private Registration registration;
    private Q20MmTelFeature mmtel;
    private final PcmBridge pcm = new PcmBridge();
    private Q20CallSession call;              // the one call, as imsd numbers it

    @Override
    public void onCreate() {
        super.onCreate();
        registration = new Registration();
        mmtel = new Q20MmTelFeature(this);
        Thread poll = new Thread(this::pollLoop, "imsd-poll");
        poll.setDaemon(true);
        poll.start();
    }

    @Override
    public MmTelFeature createMmTelFeature(int slotId) {
        return slotId == 0 ? mmtel : null;
    }

    @Override
    public ImsFeatureConfiguration querySupportedImsFeatures() {
        Set<ImsFeatureConfiguration.FeatureSlotPair> features = new HashSet<>();
        features.add(new ImsFeatureConfiguration.FeatureSlotPair(0, ImsFeature.FEATURE_MMTEL));
        return new ImsFeatureConfiguration(features);
    }

    @Override
    public ImsRegistrationImplBase getRegistration(int slotId) {
        return slotId == 0 ? registration : null;
    }

    /** The registration state reported to telephony (its binder). */
    private static final class Registration extends ImsRegistrationImplBase {
    }

    // The session of the call being set up or up (one at a time): the poller updates it from
    // imsd's call line.
    void setCall(Q20CallSession session) {
        synchronized (lock) {
            call = session;
        }
    }

    // The audio bridge of a call: the PCM socket to imsd and Android's audio devices.
    void pcmStart() {
        pcm.start();
    }

    void pcmStop() {
        pcm.stop();
    }

    boolean isRegistered() {
        synchronized (lock) {
            return state.registered();
        }
    }

    boolean isEmergency(String number) {
        String list;
        synchronized (lock) {
            list = state.emergency;
        }
        if (number == null || list == null || list.equals("none"))
            return false;
        for (String n : list.split(",")) {
            if (n.equals(number))
                return true;
        }
        return false;
    }

    /** One command to imsd; the answer line ("ok ..." or "error ..."), or a local error. */
    String command(String line) {
        synchronized (lock) {
            if (client == null)
                return "error cmd=local reason=not_connected";
            try {
                return client.command(line, null);
            } catch (IOException e) {
                closeClient();
                return "error cmd=local reason=" + e.getMessage();
            }
        }
    }

    private void closeClient() {
        if (client != null) {
            try {
                client.close();
            } catch (IOException ignored) {
                // the connection is gone either way
            }
            client = null;
        }
    }

    private void pollLoop() {
        for (;;) {
            try {
                pollOnce();
            } catch (IOException e) {
                synchronized (lock) {
                    closeClient();
                }
            }
            try {
                Thread.sleep(POLL_MS);
            } catch (InterruptedException e) {
                return;
            }
        }
    }

    private void pollOnce() throws IOException {
        String reg, reason;
        synchronized (lock) {
            if (client == null)
                client = new ImsdClient(new ImsdSocket(SystemProperties.get(SOCKET_PROPERTY, SOCKET_DEFAULT)));
            state.callPresent = false;
            client.command("status", state::parse);
            reg = state.registration;
            reason = state.registrationReason;
        }
        if (!reg.equals(reportedRegistration))
            reportRegistration(reg, reason);
        handleCall();
    }

    // Outside the lock: the framework may call back into us from these binders.
    private void reportRegistration(String reg, String reason) {
        reportedRegistration = reg;
        if (reg.equals("registered")) {
            registration.onRegistered(ImsRegistrationImplBase.REGISTRATION_TECH_LTE);
        } else if (reg.equals("registering")) {
            registration.onRegistering(ImsRegistrationImplBase.REGISTRATION_TECH_LTE);
        } else {
            registration.onDeregistered(new ImsReasonInfo(ImsReasonInfo.CODE_LOCAL_NOT_REGISTERED, 0, reason));
        }
        mmtel.capabilitiesChanged();
    }

    // The call line of the last status: a known call's state, an incoming call to the feature, or
    // the end of the call when the line is gone (imsd sends no line once the call is over).
    private void handleCall() {
        int id;
        String imsdState, number;
        boolean present;
        Q20CallSession current;
        synchronized (lock) {
            id = state.callId;
            imsdState = state.callState;
            number = state.callNumber;
            present = state.callPresent;
            current = call;
        }
        if (!present) {
            if (current != null) {
                current.endedByDaemon(new ImsReasonInfo(ImsReasonInfo.CODE_LOCAL_CALL_TERMINATED, 0));
                synchronized (lock) {
                    if (call == current)
                        call = null;
                }
            }
            return;
        }
        if (current != null && current.id() == id) {
            current.update(imsdState, number);
        } else if (current == null && imsdState.equals("incoming")) {
            Q20CallSession made = new Q20CallSession(this, profileFor(number), id);
            synchronized (lock) {
                call = made;
            }
            mmtel.incomingCall(made);
        }
    }

    private static ImsCallProfile profileFor(String number) {
        ImsCallProfile profile = new ImsCallProfile(ImsCallProfile.SERVICE_TYPE_NORMAL,
                ImsCallProfile.CALL_TYPE_VOICE);
        if (number != null && !number.isEmpty())
            profile.setCallExtra(ImsCallProfile.EXTRA_OI, number);
        return profile;
    }
}
