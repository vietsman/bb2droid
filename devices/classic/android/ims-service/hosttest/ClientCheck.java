// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors
//
// Host check of ImsdClient (no Android class): a scripted daemon side, the state lines, a
// command's answer, a refusal, an event that looks like an answer, a closed connection.
// Run by hosttest/run.sh on the JDK.

package org.bb2droid.ims;

import java.io.IOException;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Queue;

public final class ClientCheck {

    /** The daemon's side, scripted: lines to hand out, the lines the client wrote. */
    private static final class Scripted implements ImsdClient.Channel {
        final Queue<String> in = new ArrayDeque<>();
        final List<String> out = new ArrayList<>();
        boolean closed;

        Scripted lines(String... lines) {
            in.addAll(Arrays.asList(lines));
            return this;
        }

        @Override
        public void write(String line) {
            out.add(line);
        }

        @Override
        public String readLine() {
            return in.poll();
        }

        @Override
        public void close() {
            closed = true;
        }
    }

    private static void check(boolean ok, String what) {
        if (!ok)
            throw new AssertionError(what);
    }

    public static void main(String[] args) throws IOException {
        Scripted ch = new Scripted().lines(
                "registration state=registered reason=none expires=600000",
                "datacall state=up",
                "emergency numbers=112,911",
                "audio output=earpiece volume=7 mute=off",
                "ok cmd=status");
        ImsdClient client = new ImsdClient(ch);
        ImsdClient.State state = new ImsdClient.State();
        String answer = client.command("status", state::parse);
        check(answer.equals("ok cmd=status"), "the answer: " + answer);
        check(ch.out.equals(Arrays.asList("status")), "one command sent: " + ch.out);
        check(state.registered(), "registered");
        check(state.dataCallUp, "data call up");
        check(state.emergency.equals("112,911"), "the emergency list");
        check(state.volume == 7 && !state.mute && state.audioOutput.equals("earpiece"), "the audio line");

        // The same state again changes nothing; a new registration state does.
        check(!state.parse("registration state=registered reason=none expires=600000"), "nothing new");
        check(state.parse("registration state=registering reason=refresh_failed expires=0"), "a change");
        check(!state.registered(), "registering is not registered");

        // A call line: present, with its id, state and number.
        check(state.parse("call id=2 state=active direction=mt number=+15550100 presentation=allowed "
                + "cause=none sip_status=200 remote_hold=off codec=amr-wb"), "a call");
        check(state.callPresent && state.callId == 2 && state.callState.equals("active"), "the call parsed");
        check(state.callNumber.equals("+15550100"), "the number");

        // A refusal is the answer; an error event (no cmd=) comes before it and is not taken for one.
        ch.lines("error id=2 reason=hold_failed sip_status=0", "error cmd=hold reason=busy seq=ab12");
        List<String> events = new ArrayList<>();
        answer = client.command("hold id=2 seq=ab12", events::add);
        check(answer.equals("error cmd=hold reason=busy seq=ab12"), "the refusal: " + answer);
        check(events.equals(Arrays.asList("error id=2 reason=hold_failed sip_status=0")), "the event: " + events);

        // The connection closed: an IOException, not a silent answer.
        boolean failed = false;
        try {
            client.command("status", null);
        } catch (IOException e) {
            failed = true;
        }
        check(failed, "the end of the connection");

        client.close();
        check(ch.closed, "close reaches the channel");
        System.out.println("ClientCheck ok");
    }
}
