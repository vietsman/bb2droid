// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors
//
// The Android side of ImsdClient.Channel: imsd's Unix socket, opened through LocalSocket (a file
// system path, so a socket made by -u or by init's "socket" line both work).

package org.bb2droid.ims;

import android.net.LocalSocket;
import android.net.LocalSocketAddress;

import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;

final class ImsdSocket implements ImsdClient.Channel {

    private final LocalSocket socket = new LocalSocket();
    private final BufferedReader in;
    private final OutputStream out;

    ImsdSocket(String path) throws IOException {
        socket.connect(new LocalSocketAddress(path, LocalSocketAddress.Namespace.FILESYSTEM));
        in = new BufferedReader(new InputStreamReader(socket.getInputStream(), StandardCharsets.UTF_8));
        out = socket.getOutputStream();
    }

    @Override
    public void write(String line) throws IOException {
        out.write((line + "\n").getBytes(StandardCharsets.UTF_8));
        out.flush();
    }

    @Override
    public String readLine() throws IOException {
        return in.readLine();
    }

    @Override
    public void close() throws IOException {
        socket.close();
    }
}
