// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors
//
// The MMTEL feature of Q20ImsService: voice over LTE while imsd is registered, and the calls.
// One slot (0), the only SIM the Classic has.

package org.bb2droid.ims;

import android.os.Bundle;
import android.telephony.TelephonyManager;
import android.telephony.ims.ImsCallProfile;
import android.telephony.ims.feature.CapabilityChangeRequest;
import android.telephony.ims.feature.ImsFeature;
import android.telephony.ims.feature.MmTelFeature;
import android.telephony.ims.stub.ImsCallSessionImplBase;

import java.util.HashSet;
import java.util.Set;

public final class Q20MmTelFeature extends MmTelFeature {

    private final Q20ImsService service;
    private final Set<Integer> enabled = new HashSet<>();   // capability types the framework enabled

    Q20MmTelFeature(Q20ImsService service) {
        this.service = service;
    }

    @Override
    public void onFeatureReady() {
        setFeatureState(ImsFeature.STATE_READY);
        capabilitiesChanged();
    }

    @Override
    public void onFeatureRemoved() {
    }

    @Override
    public boolean queryCapabilityConfiguration(int capability, int radioTech) {
        return capability == MmTelCapabilities.CAPABILITY_TYPE_VOICE && service.isRegistered();
    }

    @Override
    public void changeEnabledCapabilities(CapabilityChangeRequest request, CapabilityCallbackProxy proxy) {
        for (CapabilityChangeRequest.CapabilityPair pair : request.getCapabilitiesToEnable())
            enabled.add(pair.getCapability());
        for (CapabilityChangeRequest.CapabilityPair pair : request.getCapabilitiesToDisable())
            enabled.remove(pair.getCapability());
        capabilitiesChanged();
    }

    /** Voice is offered while imsd is registered (the framework asks again per capability). */
    void capabilitiesChanged() {
        MmTelCapabilities capabilities = new MmTelCapabilities();
        if (service.isRegistered())
            capabilities.addCapabilities(MmTelCapabilities.CAPABILITY_TYPE_VOICE);
        notifyCapabilitiesStatusChanged(capabilities);
    }

    @Override
    public ImsCallProfile createCallProfile(int callServiceType, int callType) {
        return new ImsCallProfile(callServiceType, callType);
    }

    @Override
    public ImsCallSessionImplBase createCallSession(ImsCallProfile profile) {
        Q20CallSession imsCall = new Q20CallSession(service, profile);
        service.setCall(imsCall);       // so the poller's call line updates reach it
        return imsCall;
    }

    @Override
    public int shouldProcessCall(String[] numbers) {
        TelephonyManager tm = mContext == null ? null : mContext.getSystemService(TelephonyManager.class);
        if (numbers != null && tm != null) {
            for (String number : numbers) {
                // The platform's emergency number database (the modem's list included).
                if (number != null && tm.isEmergencyNumber(number))
                    return PROCESS_CALL_CSFB;   // the modem's circuit-switched voice places emergency calls
            }
        }
        return PROCESS_CALL_IMS;
    }

    void incomingCall(Q20CallSession incoming) {
        notifyIncomingCall(incoming, new Bundle());
    }
}
