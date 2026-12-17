// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors
//
// One imsd call ("call id=N"): the commands the framework sends go to imsd, the states imsd
// reports go back to the framework's ImsCallSessionListener. imsd keeps the media (it opens the
// sound card itself), so nothing here touches audio.

package org.bb2droid.ims;

import android.os.Message;
import android.os.Messenger;
import android.os.RemoteException;
import android.telephony.ims.ImsCallProfile;
import android.telephony.ims.ImsCallSessionListener;
import android.telephony.ims.ImsReasonInfo;
import android.telephony.ims.ImsStreamMediaProfile;
import android.telephony.ims.stub.ImsCallSessionImplBase;

public final class Q20CallSession extends ImsCallSessionImplBase {

    private final Q20ImsService service;
    private final ImsCallProfile profile;
    private volatile int id;                 // imsd's call id; -1 before dial is answered
    private volatile int callState = State.IDLE;
    private volatile String lastImsdState = "";
    private volatile boolean wasHeld;
    private ImsCallSessionListener listener;

    Q20CallSession(Q20ImsService service, ImsCallProfile profile) {
        this(service, profile, -1);
    }

    Q20CallSession(Q20ImsService service, ImsCallProfile profile, int id) {
        this.service = service;
        this.profile = profile;
        this.id = id;
    }

    int id() {
        return id;
    }

    @Override
    public void setListener(ImsCallSessionListener l) {
        super.setListener(l);
        listener = l;
    }

    @Override
    public String getCallId() {
        return Integer.toString(id);
    }

    @Override
    public ImsCallProfile getCallProfile() {
        return profile;
    }

    @Override
    public ImsCallProfile getLocalCallProfile() {
        return profile;
    }

    @Override
    public ImsCallProfile getRemoteCallProfile() {
        return profile;
    }

    @Override
    public int getState() {
        return callState;
    }

    @Override
    public boolean isInCall() {
        return callState > State.IDLE && callState < State.TERMINATED;
    }

    @Override
    public void start(String callee, ImsCallProfile callProfile) {
        String answer = service.command("dial number=" + callee);
        if (!answer.startsWith("ok ")) {
            callState = State.TERMINATED;
            if (listener != null)
                listener.callSessionInitiatingFailed(reason(answer));
            return;
        }
        id = ImsdClient.parseInt(ImsdClient.value(answer.split(" "), "id"), -1);
        callState = State.INITIATED;
        if (listener != null)
            listener.callSessionInitiating(profile);
    }

    @Override
    public void accept(int callType, ImsStreamMediaProfile mediaProfile) {
        command("answer id=" + id);
    }

    @Override
    public void reject(int reason) {
        command("reject id=" + id);
    }

    @Override
    public void terminate(int reason) {
        callState = State.TERMINATING;
        command("hangup id=" + id);
    }

    @Override
    public void hold(ImsStreamMediaProfile mediaProfile) {
        command("hold id=" + id);
    }

    @Override
    public void resume(ImsStreamMediaProfile mediaProfile) {
        command("resume id=" + id);
    }

    @Override
    public void setMute(boolean muted) {
        command("mute id=" + id + (muted ? " on" : " off"));
    }

    @Override
    public void sendDtmf(char c, Message result) {
        command("dtmf id=" + id + " digits=" + c);
        if (result != null && result.replyTo != null) {
            try {
                result.replyTo.send(result);
            } catch (RemoteException ignored) {
                // the framework's messenger is gone; the DTMF was sent
            }
        }
    }

    @Override
    public void startDtmf(char c) {
        command("dtmf id=" + id + " digits=" + c);
    }

    private void command(String line) {
        String answer = service.command(line);
        if (!answer.startsWith("ok "))
            endedByDaemon(reason(answer));
    }

    private static ImsReasonInfo reason(String answer) {
        return new ImsReasonInfo(ImsReasonInfo.CODE_LOCAL_INTERNAL_ERROR, 0, answer);
    }

    /** A state imsd reports for this call (poll thread); each one acted on once. */
    void update(String imsdState, String number) {
        boolean changed = !imsdState.equals(lastImsdState);
        lastImsdState = imsdState;
        if (imsdState.equals("alerting")) {
            if (changed && listener != null) {
                callState = State.NEGOTIATING;
                listener.callSessionProgressing(mediaProfile());
            }
        } else if (imsdState.equals("active")) {
            if (changed) {
                boolean resumed = wasHeld;
                wasHeld = false;
                callState = State.ESTABLISHED;
                service.pcmStart();          // the sound goes over the PCM socket from now on
                if (listener != null) {
                    if (resumed)
                        listener.callSessionResumed(profile);
                    else
                        listener.callSessionInitiated(profile);
                }
            }
        } else if (imsdState.equals("held")) {
            if (changed) {
                wasHeld = true;
                callState = State.ESTABLISHED;
                service.pcmStop();
                if (listener != null)
                    listener.callSessionHeld(profile);
            }
        } else if (imsdState.equals("ended")) {
            endedByDaemon(new ImsReasonInfo(ImsReasonInfo.CODE_USER_TERMINATED, 0));
        }
        // dialing: nothing new (initiating was sent); incoming: notifyIncomingCall was sent.
    }

    /** The call is over, from imsd: once, whatever says it first. */
    void endedByDaemon(ImsReasonInfo reason) {
        synchronized (this) {
            if (callState == State.TERMINATED)
                return;
            callState = State.TERMINATED;
        }
        service.pcmStop();
        if (listener != null)
            listener.callSessionTerminated(reason);
    }

    private static ImsStreamMediaProfile mediaProfile() {
        return new ImsStreamMediaProfile(ImsStreamMediaProfile.AUDIO_QUALITY_AMR_WB,
                ImsStreamMediaProfile.DIRECTION_SEND_RECEIVE,
                ImsStreamMediaProfile.VIDEO_QUALITY_NONE, ImsStreamMediaProfile.DIRECTION_INACTIVE);
    }
}
