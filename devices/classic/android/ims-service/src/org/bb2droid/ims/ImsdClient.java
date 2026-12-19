// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors
//
// imsd's control protocol (tools/ims-probe/README.md, "The socket"), in plain Java: lines of words
// over a Channel, one answer per command, events in between. No Android class and no socket of its
// own, so the host test can drive it (hosttest/ClientCheck.java); ImsdSocket is the Android side.

package org.bb2droid.ims;

import java.io.Closeable;
import java.io.IOException;

public final class ImsdClient implements Closeable {

    /** A connection to the daemon: one line out, whole lines in, null at the end. */
    public interface Channel extends Closeable {
        void write(String line) throws IOException;
        String readLine() throws IOException;
    }

    /** Every line that is not the answer to a command: the daemon's events and its state dump. */
    public interface Listener {
        void onEvent(String line);
    }

    /**
     * The state imsd sends on connect, for "status", and as events when something changes. A field
     * keeps its last value; parse() says whether a line changed anything.
     */
    public static final class State {
        public String registration = "unregistered";
        public String registrationReason = "starting";
        public int expires;
        public boolean dataCallUp;
        public String emergency = "none";
        public int callId = -1;
        public String callState = "none";
        public String callDirection = "";
        public String callNumber = "";
        public String callCause = "none";
        public boolean callPresent;   // a call line was seen since the last status
        public String audioOutput = "";
        public int volume = -1;
        public boolean mute;

        public boolean registered() {
            return registration.equals("registered");
        }

        /** Updates the fields a line names; true when one of them changed. */
        public boolean parse(String line) {
            if (line == null)
                return false;
            String[] w = line.split(" ");
            boolean changed = false;
            if (w[0].equals("registration")) {
                String st = value(w, "state"), rs = value(w, "reason");
                changed |= st != null && (!st.equals(registration) || (rs != null && !rs.equals(registrationReason)));
                if (st != null)
                    registration = st;
                if (rs != null)
                    registrationReason = rs;
                String e = value(w, "expires");
                if (e != null && parseInt(e, -1) != expires) {
                    expires = parseInt(e, -1);
                    changed = true;
                }
            } else if (w[0].equals("datacall")) {
                boolean up = "up".equals(value(w, "state"));
                changed |= up != dataCallUp;
                dataCallUp = up;
            } else if (w[0].equals("emergency")) {
                String n = value(w, "numbers");
                if (n != null && !n.equals(emergency)) {
                    emergency = n;
                    changed = true;
                }
            } else if (w[0].equals("call")) {
                int id = parseInt(value(w, "id"), callId);
                boolean fresh = id != callId;
                callPresent = true;
                callId = id;
                callState = value(w, "state") != null ? value(w, "state") : callState;
                callDirection = value(w, "direction") != null ? value(w, "direction") : callDirection;
                callNumber = value(w, "number") != null ? value(w, "number") : callNumber;
                callCause = value(w, "cause") != null ? value(w, "cause") : callCause;
                changed |= fresh;
            } else if (w[0].equals("audio")) {
                String o = value(w, "output");
                if (o != null && !o.equals(audioOutput)) {
                    audioOutput = o;
                    changed = true;
                }
                int v = parseInt(value(w, "volume"), volume);
                if (v != volume) {
                    volume = v;
                    changed = true;
                }
                boolean m = "on".equals(value(w, "mute"));
                changed |= m != mute;
                mute = m;
            }
            return changed;
        }
    }

    private final Channel channel;

    public ImsdClient(Channel channel) {
        this.channel = channel;
    }

    /**
     * Sends one command and reads until its answer ("ok ..." or "error ..." with cmd=), handing
     * every line in between to the listener first. Returns the answer line.
     */
    public String command(String line, Listener events) throws IOException {
        channel.write(line);
        for (;;) {
            String s = channel.readLine();
            if (s == null)
                throw new IOException("imsd closed the connection");
            boolean answer = (s.startsWith("ok ") || s.startsWith("error ")) && s.contains(" cmd=");
            if (answer)
                return s;
            if (events != null)
                events.onEvent(s);
        }
    }

    @Override
    public void close() throws IOException {
        channel.close();
    }

    /** The value of key= in a line split into words, or null. */
    public static String value(String[] words, String key) {
        String prefix = key + "=";
        for (String w : words) {
            if (w.startsWith(prefix))
                return w.substring(prefix.length());
        }
        return null;
    }

    public static int parseInt(String s, int fallback) {
        if (s == null)
            return fallback;
        try {
            return Integer.parseInt(s);
        } catch (NumberFormatException e) {
            return fallback;
        }
    }
}
