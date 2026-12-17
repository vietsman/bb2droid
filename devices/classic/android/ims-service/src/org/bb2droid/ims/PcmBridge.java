// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors
//
// The Android end of the audio bridge: imsd sends a call's sound over the PCM socket
// (ims-audio.h pcm_socket=PATH: one header line, then S16 mono 20 ms frames both ways) and this
// class moves it between that socket and Android's audio devices.  imsd keeps the SIP and RTP;
// here the microphone goes up and the other side comes out of the earpiece.
//
// The socket is the one imsd connects to, so this side listens: vendor.q20.ims.pcm_socket
// (default the abstract name ims-pcm), and imsd's settings file must name "@ims-pcm".  The rate
// comes from imsd's header (8000 or 16000), so the audio devices are opened per connection.
// Nothing here has run on a phone.

package org.bb2droid.ims;

import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.AudioTrack;
import android.media.MediaRecorder;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.os.SystemProperties;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

final class PcmBridge {

    static final String SOCKET_PROPERTY = "vendor.q20.ims.pcm_socket";
    static final String SOCKET_DEFAULT = "ims-pcm";   // imsd's pcm_socket=@ims-pcm

    private final Object lock = new Object();
    private Thread thread;
    private volatile boolean running;
    private LocalServerSocket server;
    private LocalSocket link;
    private AudioRecord record;
    private AudioTrack track;

    /** Listens for imsd's PCM connection; returns at once. */
    void start() {
        synchronized (lock) {
            if (running)
                return;
            running = true;
            thread = new Thread(this::serve, "ims-pcm");
            thread.setDaemon(true);
            thread.start();
        }
    }

    /** Ends the bridge; imsd sees the socket close. */
    void stop() {
        Thread t;
        synchronized (lock) {
            running = false;
            closeAll();
            t = thread;
            thread = null;
        }
        if (t != null) {
            try {
                t.join(1000);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
        }
    }

    private void serve() {
        String path = SystemProperties.get(SOCKET_PROPERTY, SOCKET_DEFAULT);
        try {
            synchronized (lock) {
                // The abstract namespace: API 32's LocalServerSocket takes a name only. imsd reads
                // "@name" as one (ims-audio.h pcm_open).
                server = new LocalServerSocket(path);
            }
            while (running) {
                LocalSocket s = server.accept();      // imsd's connection, once per call
                synchronized (lock) {
                    link = s;
                }
                try {
                    pump(s);
                } finally {
                    synchronized (lock) {
                        releaseAudio();
                        if (link == s)
                            link = null;
                    }
                    try {
                        s.close();
                    } catch (IOException ignored) {
                        // already gone
                    }
                }
            }
        } catch (IOException | RuntimeException e) {
            // no bridge: the call goes on, silent on this side
        } finally {
            synchronized (lock) {
                closeAll();
            }
        }
    }

    private void pump(LocalSocket s) throws IOException {
        InputStream in = s.getInputStream();
        OutputStream out = s.getOutputStream();
        int rate = 16000;
        for (String word : readLine(in).split(" ")) {
            if (word.startsWith("rate="))
                rate = ImsdClient.parseInt(word.substring("rate=".length()), 16000);
        }
        int samples = rate / 50;          // 20 ms
        int bytes = samples * 2;          // S16 mono
        AudioRecord rec = new AudioRecord(MediaRecorder.AudioSource.VOICE_COMMUNICATION, rate,
                AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, bytes * 4);
        AudioTrack tr = new AudioTrack.Builder()
                .setAudioAttributes(new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_VOICE_COMMUNICATION)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
                        .build())
                .setAudioFormat(new AudioFormat.Builder()
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                        .setSampleRate(rate)
                        .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                        .build())
                .setTransferMode(AudioTrack.MODE_STREAM)
                .setBufferSizeInBytes(bytes * 4)
                .build();
        if (rec.getState() != AudioRecord.STATE_INITIALIZED || tr.getState() != AudioTrack.STATE_INITIALIZED) {
            rec.release();
            tr.release();
            return;
        }
        synchronized (lock) {
            record = rec;
            track = tr;
        }
        rec.startRecording();
        tr.play();
        byte[] up = new byte[bytes], down = new byte[bytes];
        while (running) {
            int got = rec.read(up, 0, up.length);
            if (got > 0)
                out.write(up, 0, got);
            int want = 0;
            while (want < down.length) {          // one whole frame, unless imsd is gone
                int n = in.read(down, want, down.length - want);
                if (n <= 0)
                    return;
                want += n;
            }
            tr.write(down, 0, want);
        }
    }

    private static String readLine(InputStream in) throws IOException {
        StringBuilder b = new StringBuilder();
        for (;;) {
            int c = in.read();
            if (c < 0 || c == '\n')
                return b.toString();
            b.append((char) c);
        }
    }

    private void releaseAudio() {
        if (record != null) {
            try {
                record.stop();
            } catch (RuntimeException ignored) {
                // not recording
            }
            record.release();
            record = null;
        }
        if (track != null) {
            try {
                track.stop();
            } catch (RuntimeException ignored) {
                // not playing
            }
            track.release();
            track = null;
        }
    }

    private void closeAll() {
        releaseAudio();
        if (link != null) {
            try {
                link.close();
            } catch (IOException ignored) {
                // already gone
            }
            link = null;
        }
        if (server != null) {
            try {
                server.close();
            } catch (IOException ignored) {
                // already gone
            }
            server = null;
        }
    }
}
